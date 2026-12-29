#include "../Sources/BridgeInternal.hpp"
#include "DMBridge.h"
#include "DeskMateMicShm.hpp"

#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

using namespace deskmate::macos_bridge;

constexpr std::int16_t kSigA = 10000;
constexpr std::int16_t kSigB = -10000;
constexpr std::int16_t kSigNewA = 20000;
constexpr float kFloatSigA = static_cast<float>(kSigA) / 32768.0F;
constexpr float kFloatSigB = static_cast<float>(kSigB) / 32768.0F;
constexpr float kFloatSigNewA = static_cast<float>(kSigNewA) / 32768.0F;

int g_failures = 0;

void check(bool cond, const char *expr, int line) {
  if (!cond) {
    std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
    ++g_failures;
  }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

struct ScopedTempShm {
  std::string dir;
  std::string path;

  ScopedTempShm() {
    char tmpl[] = "/tmp/dm_mic_preempt_XXXXXX";
    char *created = ::mkdtemp(tmpl);
    assert(created != nullptr);
    dir = created;
    path = dir + "/mic_ring_v2.shm";
    assert(::chmod(dir.c_str(), 0750) == 0);
    deskmate::macos_mic::SharedMicRing init;
    assert(init.open(/*create_if_missing=*/true, path.c_str()));
    init.close();
  }

  ~ScopedTempShm() {
    ::unlink(path.c_str());
    ::rmdir(dir.c_str());
  }
};

std::vector<deskmate::protocol::ReceivedAudioFrame> make_pcm_batch(
    std::int16_t sample_value, std::size_t frame_count = 96) {
  deskmate::protocol::ReceivedAudioFrame item{};
  item.frame.codec = deskmate::protocol::AudioCodec::PcmS16Le;
  item.frame.sample_rate_hz = 48000U;
  item.frame.channels = 1U;
  item.frame.data.resize(frame_count * sizeof(std::int16_t));
  for (std::size_t i = 0; i < frame_count; ++i) {
    std::memcpy(item.frame.data.data() + i * sizeof(std::int16_t),
                &sample_value, sizeof(sample_value));
  }
  return {std::move(item)};
}

DMBridge *make_test_bridge() {
  DMBridgeConfig cfg{};
  return dm_bridge_create(&cfg);
}

std::shared_ptr<DeviceLink> make_link(DMBridge *bridge, std::uint64_t id) {
  auto link = std::make_shared<DeviceLink>();
  link->bridge = bridge;
  link->link_id = id;
  std::lock_guard lock(bridge->links_mutex);
  bridge->links[id] = link;
  return link;
}

std::uint64_t acquire_owner_like_bridge(
    DMBridge *bridge, const std::shared_ptr<DeviceLink> &target) {
  std::vector<std::shared_ptr<DeviceLink>> stopped_links;
  std::uint64_t my_gen = 0ULL;
  {
    std::lock_guard owner_lock(bridge->mic_owner_mutex);
    stop_other_active_mic_links_locked(bridge, target->link_id, 48000U, 1U,
                                       stopped_links);
    my_gen = ++bridge->mic_owner_gen;
    bridge->active_mic_link_id.store(target->link_id, std::memory_order_release);
    {
      std::lock_guard mic_lock(bridge->virtual_mic_mutex);
      activate_virtual_mic_owner_locked(bridge, target->link_id, my_gen);
    }
    target->mic_owner_gen.store(my_gen, std::memory_order_release);
    target->mic_muted.store(false, std::memory_order_release);
    target->mic_permission_denied.store(false, std::memory_order_release);
    target->mic_enabled.store(true, std::memory_order_release);
  }
  return my_gen;
}

bool near_float(float a, float b) { return std::fabs(a - b) < 1e-4F; }

void read_ring_samples(deskmate::macos_mic::SharedMicRing &reader,
                       std::vector<float> &out) {
  std::fill(out.begin(), out.end(), 0.0F);
  reader.read_float_frames(out.data(), static_cast<std::uint32_t>(out.size()),
                           1U);
}

void test_residual_buffer_cleared_on_switch_and_stop() {
  ScopedTempShm shm;
  DMBridge *bridge = make_test_bridge();
  CHECK(bridge != nullptr);
  {
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    bridge->virtual_mic_shm_path_override = shm.path;
    CHECK(ensure_virtual_mic_shm_open_locked(bridge));
  }
  deskmate::macos_mic::SharedMicRing reader;
  CHECK(reader.open(/*create_if_missing=*/false, shm.path.c_str()));

  auto link_a = make_link(bridge, 1);
  auto link_b = make_link(bridge, 2);

  const auto batch_a = make_pcm_batch(kSigA, 128);
  const auto batch_b = make_pcm_batch(kSigB, 128);

  const std::uint64_t gen_a = acquire_owner_like_bridge(bridge, link_a);
  bool shm_ok = false;
  CHECK(write_uplink_pcm_batch_if_owner(link_a, gen_a, batch_a, &shm_ok));
  CHECK(shm_ok);

  // Switch A -> B: residual PCM from A must be cleared before B writes.
  const std::uint64_t gen_b = acquire_owner_like_bridge(bridge, link_b);
  CHECK(gen_b > gen_a);
  CHECK(!link_a->mic_enabled.load(std::memory_order_acquire));
  CHECK(link_a->mic_owner_gen.load(std::memory_order_acquire) == 0ULL);

  std::vector<float> buf(256, 1.0F);
  read_ring_samples(reader, buf);
  for (float s : buf) {
    CHECK(s == 0.0F);
  }

  // Late write from A with old gen must be dropped without touching SHM or RMS.
  link_a->mic_rms_level.store(0.0F, std::memory_order_release);
  CHECK(!write_uplink_pcm_batch_if_owner(link_a, gen_a, batch_a, &shm_ok));
  CHECK(link_a->mic_rms_level.load(std::memory_order_acquire) == 0.0F);

  // B writes its signature and only B's samples appear.
  CHECK(write_uplink_pcm_batch_if_owner(link_b, gen_b, batch_b, &shm_ok));
  CHECK(shm_ok);
  buf.assign(128, 0.0F);
  read_ring_samples(reader, buf);
  for (float s : buf) {
    CHECK(!near_float(s, kFloatSigA));
    CHECK(near_float(s, kFloatSigB));
  }

  // Clear owner by matching A must NOT clear B.
  clear_mic_owner_if_matches(bridge, link_a->link_id);
  CHECK(bridge->active_mic_link_id.load(std::memory_order_acquire) ==
        link_b->link_id);

  // Clear owner by matching B clears owner and silences buffer.
  CHECK(write_uplink_pcm_batch_if_owner(link_b, gen_b, batch_b, &shm_ok));
  clear_mic_owner_if_matches(bridge, link_b->link_id);
  CHECK(bridge->active_mic_link_id.load(std::memory_order_acquire) == 0ULL);
  CHECK(!write_uplink_pcm_batch_if_owner(link_b, gen_b, batch_b, &shm_ok));
  buf.assign(128, 1.0F);
  read_ring_samples(reader, buf);
  for (float s : buf) {
    CHECK(s == 0.0F);
  }

  reader.close();
  dm_bridge_destroy(bridge);
  std::puts("PASS macOS residual buffer cleared on A->B switch and stop");
}

void test_aba_preemption_rejects_stale_gen() {
  ScopedTempShm shm;
  DMBridge *bridge = make_test_bridge();
  {
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    bridge->virtual_mic_shm_path_override = shm.path;
    CHECK(ensure_virtual_mic_shm_open_locked(bridge));
  }
  deskmate::macos_mic::SharedMicRing reader;
  CHECK(reader.open(false, shm.path.c_str()));

  auto link_a = make_link(bridge, 10);
  auto link_b = make_link(bridge, 20);

  const auto stale_a_batch = make_pcm_batch(kSigA, 96);
  const auto new_a_batch = make_pcm_batch(kSigNewA, 96);
  const auto b_batch = make_pcm_batch(kSigB, 96);

  // A (gen1) -> B (gen2) -> A (gen3)
  const std::uint64_t gen_a1 = acquire_owner_like_bridge(bridge, link_a);
  const std::uint64_t gen_b = acquire_owner_like_bridge(bridge, link_b);
  CHECK(write_uplink_pcm_batch_if_owner(link_b, gen_b, b_batch));
  const std::uint64_t gen_a2 = acquire_owner_like_bridge(bridge, link_a);
  CHECK(gen_a2 > gen_b && gen_b > gen_a1);

  // Stale packet captured under gen_a1 MUST be rejected even though A owns again.
  link_a->mic_rms_level.store(0.0F, std::memory_order_release);
  CHECK(!write_uplink_pcm_batch_if_owner(link_a, gen_a1, stale_a_batch));
  CHECK(link_a->mic_rms_level.load(std::memory_order_acquire) == 0.0F);

  std::vector<float> buf(96, 1.0F);
  read_ring_samples(reader, buf);
  for (float s : buf) {
    CHECK(s == 0.0F);
  }

  // Fresh packet with gen_a2 succeeds.
  CHECK(write_uplink_pcm_batch_if_owner(link_a, gen_a2, new_a_batch));
  CHECK(link_a->mic_rms_level.load(std::memory_order_acquire) > 0.0F);
  buf.assign(96, 0.0F);
  read_ring_samples(reader, buf);
  for (float s : buf) {
    CHECK(!near_float(s, kFloatSigA));
    CHECK(!near_float(s, kFloatSigB));
    CHECK(near_float(s, kFloatSigNewA));
  }

  // Mute drops write and preserves 0 RMS.
  link_a->mic_muted.store(true, std::memory_order_release);
  link_a->mic_rms_level.store(0.0F, std::memory_order_release);
  CHECK(!write_uplink_pcm_batch_if_owner(link_a, gen_a2, new_a_batch));
  CHECK(link_a->mic_rms_level.load(std::memory_order_acquire) == 0.0F);

  reader.close();
  dm_bridge_destroy(bridge);
  std::puts("PASS macOS ABA preemption rejects stale gen1 PCM and mute drops write");
}

void test_concurrent_dual_device_preemption_stress() {
  ScopedTempShm shm;
  DMBridge *bridge = make_test_bridge();
  {
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    bridge->virtual_mic_shm_path_override = shm.path;
    CHECK(ensure_virtual_mic_shm_open_locked(bridge));
  }
  deskmate::macos_mic::SharedMicRing reader;
  CHECK(reader.open(false, shm.path.c_str()));

  auto link_a = make_link(bridge, 100);
  auto link_b = make_link(bridge, 200);
  const auto batch_a = make_pcm_batch(kSigA, 64);
  const auto batch_b = make_pcm_batch(kSigB, 64);

  std::atomic<bool> stop{false};
  std::atomic<std::uint64_t> a_gen_shared{acquire_owner_like_bridge(bridge, link_a)};
  std::atomic<std::uint64_t> b_gen_shared{0};
  std::atomic<std::uint64_t> stale_contaminations{0};

  // Writer A constantly writes with its latest observed gen (including stale races).
  std::thread writer_a([&]() {
    while (!stop.load(std::memory_order_acquire)) {
      const std::uint64_t g = a_gen_shared.load(std::memory_order_acquire);
      if (g != 0ULL) {
        (void)write_uplink_pcm_batch_if_owner(link_a, g, batch_a);
      }
    }
  });
  std::thread writer_b([&]() {
    while (!stop.load(std::memory_order_acquire)) {
      const std::uint64_t g = b_gen_shared.load(std::memory_order_acquire);
      if (g != 0ULL) {
        (void)write_uplink_pcm_batch_if_owner(link_b, g, batch_b);
      }
    }
  });

  // Preemption thread alternates ownership A -> B -> A -> B and asserts right
  // after every switch (before updating the new owner's writer gen!) that zero
  // stale samples from the previous owner exist in the ring buffer.
  std::vector<float> snap(256, 0.0F);
  for (int i = 0; i < 400; ++i) {
    const bool pick_b = (i % 2 == 0);
    if (pick_b) {
      b_gen_shared.store(0ULL, std::memory_order_release);
      const std::uint64_t g = acquire_owner_like_bridge(bridge, link_b);
      read_ring_samples(reader, snap);
      for (float s : snap) {
        if (s != 0.0F) {
          stale_contaminations.fetch_add(1, std::memory_order_relaxed);
        }
      }
      b_gen_shared.store(g, std::memory_order_release);
      std::this_thread::yield();
    } else {
      a_gen_shared.store(0ULL, std::memory_order_release);
      const std::uint64_t g = acquire_owner_like_bridge(bridge, link_a);
      read_ring_samples(reader, snap);
      for (float s : snap) {
        if (s != 0.0F) {
          stale_contaminations.fetch_add(1, std::memory_order_relaxed);
        }
      }
      a_gen_shared.store(g, std::memory_order_release);
      std::this_thread::yield();
    }
  }

  // Silence under concurrent writers must leave zero samples.
  dm_bridge_silence_virtual_mic(bridge);
  a_gen_shared.store(0ULL, std::memory_order_release);
  b_gen_shared.store(0ULL, std::memory_order_release);
  stop.store(true, std::memory_order_release);
  writer_a.join();
  writer_b.join();

  read_ring_samples(reader, snap);
  for (float s : snap) {
    if (s != 0.0F) {
      stale_contaminations.fetch_add(1, std::memory_order_relaxed);
    }
  }
  CHECK(stale_contaminations.load() == 0ULL);

  reader.close();
  dm_bridge_destroy(bridge);
  std::puts("PASS macOS concurrent dual-device preemption stress (0 stale samples)");
}

void test_handle_mic_control_mute_unmute_owner_check() {
  ScopedTempShm shm;
  DMBridge *bridge = make_test_bridge();
  {
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    bridge->virtual_mic_shm_path_override = shm.path;
    CHECK(ensure_virtual_mic_shm_open_locked(bridge));
  }
  deskmate::macos_mic::SharedMicRing reader;
  CHECK(reader.open(false, shm.path.c_str()));

  auto link_a = make_link(bridge, 101);
  auto link_b = make_link(bridge, 202);
  const auto batch_b = make_pcm_batch(kSigB, 64);

  const std::uint64_t gen_b = acquire_owner_like_bridge(bridge, link_b);
  // Mute from non-owner A must NOT mute B's shared ring.
  deskmate::protocol::MicControlMessage mute_msg{};
  mute_msg.command = deskmate::protocol::MicControlCommand::Mute;
  handle_mic_control_message_locked(link_a, mute_msg);
  CHECK(write_uplink_pcm_batch_if_owner(link_b, gen_b, batch_b));
  std::vector<float> buf(64, 0.0F);
  read_ring_samples(reader, buf);
  for (float s : buf) {
    CHECK(near_float(s, kFloatSigB));
  }

  // Mute from owner B mutes output.
  handle_mic_control_message_locked(link_b, mute_msg);
  CHECK(link_b->mic_muted.load(std::memory_order_acquire));
  CHECK(!write_uplink_pcm_batch_if_owner(link_b, gen_b, batch_b));

  // Unmute from non-owner A must NOT unmute B.
  deskmate::protocol::MicControlMessage unmute_msg{};
  unmute_msg.command = deskmate::protocol::MicControlCommand::Unmute;
  handle_mic_control_message_locked(link_a, unmute_msg);
  CHECK(!write_uplink_pcm_batch_if_owner(link_b, gen_b, batch_b));

  // Unmute from owner B allows writes again.
  handle_mic_control_message_locked(link_b, unmute_msg);
  CHECK(write_uplink_pcm_batch_if_owner(link_b, gen_b, batch_b));
  read_ring_samples(reader, buf);
  for (float s : buf) {
    CHECK(near_float(s, kFloatSigB));
  }

  reader.close();
  dm_bridge_destroy(bridge);
  std::puts("PASS macOS Mute/Unmute honors owner link and generation");
}

}  // namespace

int main() {
  test_residual_buffer_cleared_on_switch_and_stop();
  test_aba_preemption_rejects_stale_gen();
  test_concurrent_dual_device_preemption_stress();
  test_handle_mic_control_mute_unmute_owner_check();
  if (g_failures != 0) {
    std::fprintf(stderr, "macOS virtual mic preemption test failed (%d)\n",
                 g_failures);
    return 1;
  }
  std::puts("all macOS virtual mic preemption tests passed");
  return 0;
}
