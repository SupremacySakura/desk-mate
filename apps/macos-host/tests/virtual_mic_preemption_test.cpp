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
#include <deque>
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

struct MemoryPipeBuffer {
  std::mutex mutex;
  std::deque<std::uint8_t> bytes;
};

class MemoryPipeByteIo final : public deskmate::protocol::ByteIo {
 public:
  MemoryPipeByteIo(std::shared_ptr<MemoryPipeBuffer> rx,
                   std::shared_ptr<MemoryPipeBuffer> tx)
      : rx_(std::move(rx)), tx_(std::move(tx)) {}

  deskmate::protocol::IoResult read(
      std::span<std::uint8_t> destination) override {
    std::lock_guard lock(rx_->mutex);
    if (rx_->bytes.empty()) {
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    const std::size_t take = std::min(destination.size(), rx_->bytes.size());
    for (std::size_t i = 0; i < take; ++i) {
      destination[i] = rx_->bytes.front();
      rx_->bytes.pop_front();
    }
    return {deskmate::protocol::IoStatus::Ok, take};
  }

  deskmate::protocol::IoResult write(
      std::span<const std::uint8_t> source) override {
    std::lock_guard lock(tx_->mutex);
    tx_->bytes.insert(tx_->bytes.end(), source.begin(), source.end());
    return {deskmate::protocol::IoStatus::Ok, source.size()};
  }

 private:
  std::shared_ptr<MemoryPipeBuffer> rx_;
  std::shared_ptr<MemoryPipeBuffer> tx_;
};

struct TestSessionPair {
  std::shared_ptr<MemoryPipeBuffer> h2d = std::make_shared<MemoryPipeBuffer>();
  std::shared_ptr<MemoryPipeBuffer> d2h = std::make_shared<MemoryPipeBuffer>();
  MemoryPipeByteIo host_io{d2h, h2d};
  MemoryPipeByteIo dev_io{h2d, d2h};
  deskmate::protocol::ManualClock clock{1'000'000'000ULL};
  std::unique_ptr<deskmate::protocol::DeviceSession> device;
  std::uint64_t next_idr_pts_us{1000ULL};

  void attach_and_stream(const std::shared_ptr<DeviceLink> &link,
                         std::uint32_t stream_id, std::uint32_t config_id) {
    using namespace deskmate::protocol;
    CapabilitySet caps{
        {VideoEncoder::H264},
        {PixelFormat::Nv12},
        {{1920, 1200, 60}, {1280, 800, 60}},
    };
    DeviceSessionConfig dev_cfg;
    dev_cfg.session_nonce = 0x44550000U + stream_id;
    dev_cfg.capabilities = caps;
    device = std::make_unique<DeviceSession>(dev_io, clock, dev_cfg, nullptr);
    device->start();
    device->pump();

    HostSessionConfig host_cfg;
    host_cfg.video_stream_id = stream_id;
    host_cfg.initial_config_id = config_id;
    host_cfg.accept_device_resolution = true;
    host_cfg.host_capabilities.input_capabilities = kInputCapMicUplink;
    host_cfg.capabilities = caps;
    link->next_config_id = config_id;
    link->session =
        std::make_unique<HostSession>(host_io, clock, host_cfg, nullptr);
    link->session->start();
    pump_to_streaming(link);
  }

  void pump_to_streaming(const std::shared_ptr<DeviceLink> &link) {
    using namespace deskmate::protocol;
    const std::array<std::uint8_t, 4> idr{0x00, 0x00, 0x00, 0x01};
    bool sent_idr = false;
    for (int i = 0; i < 24; ++i) {
      link->session->pump();
      device->pump();
      if (link->session->state() == SessionState::Streaming &&
          device->state() == SessionState::Streaming) {
        return;
      }
      const bool host_ready_for_idr =
          (link->session->state() == SessionState::Streaming &&
           device->state() == SessionState::AwaitingFirstIdr) ||
          (link->session->state() == SessionState::Reconfiguring &&
           link->session->reconfiguration().has_value() &&
           link->session->reconfiguration()->phase ==
               ReconfigurationPhase::AwaitingFirstIdr);
      if (host_ready_for_idr && !sent_idr) {
        if (link->session->send_video_frame(idr, next_idr_pts_us, true) ==
            VideoSendStatus::Sent) {
          next_idr_pts_us += 16667ULL;
          sent_idr = true;
        }
      }
    }
  }

  void pump_both(const std::shared_ptr<DeviceLink> &link, int rounds = 4) {
    for (int i = 0; i < rounds; ++i) {
      link->session->pump();
      device->pump();
    }
  }
};

void test_p0_02_start_rollback_and_deferred_stop() {
  using namespace deskmate::protocol;
  ScopedTempShm shm;
  DMBridge *bridge = make_test_bridge();
  CHECK(bridge != nullptr);
  {
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    bridge->virtual_mic_shm_path_override = shm.path;
    CHECK(ensure_virtual_mic_shm_open_locked(bridge));
  }
  deskmate::macos_mic::SharedMicRing reader;
  CHECK(reader.open(false, shm.path.c_str()));

  auto link_a = make_link(bridge, 301);
  auto link_b = make_link(bridge, 302);
  TestSessionPair pair_a;
  TestSessionPair pair_b;
  pair_a.attach_and_stream(link_a, 0x30000001U, 10U);
  pair_b.attach_and_stream(link_b, 0x30000002U, 20U);
  CHECK(link_a->session->state() == SessionState::Streaming);
  CHECK(link_b->session->state() == SessionState::Streaming);

  // 1) Start on link_a in Streaming succeeds.
  CHECK(dm_bridge_send_mic_control_for_link(bridge, link_a->link_id, 1, 0,
                                            48000, 1) == 0);
  CHECK(link_a->mic_enabled.load(std::memory_order_acquire));
  const std::uint64_t gen_a = link_a->mic_owner_gen.load(std::memory_order_acquire);
  CHECK(gen_a != 0ULL);
  pair_a.pump_both(link_a);
  auto dev_a_msgs = pair_a.device->take_mic_control_messages();
  CHECK(!dev_a_msgs.empty() && dev_a_msgs.back().command == MicControlCommand::Start);

  // Write PCM from A to verify ring has non-zero samples.
  const auto batch_a = make_pcm_batch(kSigA, 96);
  CHECK(write_uplink_pcm_batch_if_owner(link_a, gen_a, batch_a));

  // 2) Put link_b into Reconfiguring (non-Streaming). Attempting Start on B
  // must fail, leave B disabled, stop A, and roll back owner to 0 (matching
  // existing macOS AppController/usb_byte_io_test rollback contract).
  StreamProfile reconf_b{
      VideoEncoder::H264, PixelFormat::Nv12, {1280, 800, 60}};
  CHECK(link_b->session->reconfigure(reconf_b, ++link_b->next_config_id,
                                     0x30000012U) == SessionCommandStatus::Ok);
  CHECK(link_b->session->state() != SessionState::Streaming);
  CHECK(dm_bridge_send_mic_control_for_link(bridge, link_b->link_id, 1, 0,
                                            48000, 1) == -1);
  CHECK(!link_b->mic_enabled.load(std::memory_order_acquire));
  CHECK(link_b->mic_owner_gen.load(std::memory_order_acquire) == 0ULL);
  CHECK(bridge->active_mic_link_id.load(std::memory_order_acquire) == 0ULL);
  CHECK(!link_a->mic_enabled.load(std::memory_order_acquire));

  // Re-enable A while Streaming before testing deferred Stop on A.
  CHECK(dm_bridge_send_mic_control_for_link(bridge, link_a->link_id, 1, 0,
                                            48000, 1) == 0);
  const std::uint64_t gen_a_retry =
      link_a->mic_owner_gen.load(std::memory_order_acquire);
  CHECK(gen_a_retry != 0ULL);
  CHECK(write_uplink_pcm_batch_if_owner(link_a, gen_a_retry, batch_a));

  // 3) Put link_a into Reconfiguring (non-Streaming). Stop on A must return 1
  // (deferred), IMMEDIATELY silence local ring & clear ownership, latch
  // mic_stop_pending, and flush Stop once A returns to Streaming.
  StreamProfile reconf_a{
      VideoEncoder::H264, PixelFormat::Nv12, {1280, 800, 60}};
  CHECK(link_a->session->reconfigure(reconf_a, ++link_a->next_config_id,
                                     0x30000011U) == SessionCommandStatus::Ok);
  CHECK(link_a->session->state() != SessionState::Streaming);
  CHECK(dm_bridge_send_mic_control_for_link(bridge, link_a->link_id, 2, 0,
                                            48000, 1) == 1);
  CHECK(!link_a->mic_enabled.load(std::memory_order_acquire));
  CHECK(link_a->mic_owner_gen.load(std::memory_order_acquire) == 0ULL);
  CHECK(bridge->active_mic_link_id.load(std::memory_order_acquire) == 0ULL);
  CHECK(link_a->mic_stop_pending.load(std::memory_order_acquire));
  CHECK(!write_uplink_pcm_batch_if_owner(link_a, gen_a_retry, batch_a));
  std::vector<float> buf(96, 1.0F);
  read_ring_samples(reader, buf);
  for (float s : buf) {
    CHECK(s == 0.0F);
  }
  // Still non-Streaming -> deferred Stop must NOT flush yet.
  CHECK(!flush_pending_mic_stop_for_link(link_a));
  CHECK(link_a->mic_stop_pending.load(std::memory_order_acquire));

  // Complete reconfiguration so link_a returns to Streaming -> flush delivers Stop.
  pair_a.pump_to_streaming(link_a);
  CHECK(link_a->session->state() == SessionState::Streaming);
  CHECK(flush_pending_mic_stop_for_link(link_a));
  CHECK(!link_a->mic_stop_pending.load(std::memory_order_acquire));
  link_a->session->pump();
  pair_a.device->pump();
  dev_a_msgs = pair_a.device->take_mic_control_messages();
  CHECK(!dev_a_msgs.empty() &&
        dev_a_msgs.back().command == MicControlCommand::Stop);

  // 4) Preemption when old owner A is non-Streaming: B starts, A is silenced
  // immediately and mic_stop_pending is latched on A until A returns to Streaming.
  pair_b.pump_to_streaming(link_b);
  CHECK(link_b->session->state() == SessionState::Streaming);
  CHECK(dm_bridge_send_mic_control_for_link(bridge, link_a->link_id, 1, 0,
                                            48000, 1) == 0);
  StreamProfile reconf_a2{
      VideoEncoder::H264, PixelFormat::Nv12, {1920, 1200, 60}};
  CHECK(link_a->session->reconfigure(reconf_a2, ++link_a->next_config_id,
                                     0x30000021U) == SessionCommandStatus::Ok);
  CHECK(link_a->session->state() != SessionState::Streaming);
  CHECK(dm_bridge_send_mic_control_for_link(bridge, link_b->link_id, 1, 0,
                                            48000, 1) == 0);
  CHECK(!link_a->mic_enabled.load(std::memory_order_acquire));
  CHECK(link_a->mic_stop_pending.load(std::memory_order_acquire));
  CHECK(link_b->mic_enabled.load(std::memory_order_acquire));
  pair_a.pump_to_streaming(link_a);
  CHECK(link_a->session->state() == SessionState::Streaming);
  CHECK(flush_pending_mic_stop_for_link(link_a));
  CHECK(!link_a->mic_stop_pending.load(std::memory_order_acquire));
  link_a->session->pump();
  pair_a.device->pump();
  dev_a_msgs = pair_a.device->take_mic_control_messages();
  CHECK(!dev_a_msgs.empty() &&
        dev_a_msgs.back().command == MicControlCommand::Stop);

  // Clean up link sessions before destroying bridge.
  link_a->session.reset();
  link_b->session.reset();
  reader.close();
  dm_bridge_destroy(bridge);
  std::puts("PASS macOS P0-02 Start rollback & deferred Stop on Streaming");
}

}  // namespace

int main() {
  test_residual_buffer_cleared_on_switch_and_stop();
  test_aba_preemption_rejects_stale_gen();
  test_concurrent_dual_device_preemption_stress();
  test_handle_mic_control_mute_unmute_owner_check();
  test_p0_02_start_rollback_and_deferred_stop();
  if (g_failures != 0) {
    std::fprintf(stderr, "macOS virtual mic preemption test failed (%d)\n",
                 g_failures);
    return 1;
  }
  std::puts("all macOS virtual mic preemption tests passed");
  return 0;
}
