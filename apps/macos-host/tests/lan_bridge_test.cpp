#include "../Sources/BridgeInternal.hpp"
#include "DMBridge.h"
#include "deskmate/lan_crypto.hpp"
#include "deskmate/lan_transport.hpp"
#include "deskmate/platform/lan_socket.hpp"
#include "deskmate/session.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

struct TestDeviceBoundary final : deskmate::protocol::DeviceBoundary {
  deskmate::protocol::BoundaryResult prepare_stream(
      const deskmate::protocol::StreamProfile &, std::uint32_t) override {
    return deskmate::protocol::BoundaryResult::Ok;
  }
  deskmate::protocol::BoundaryResult commit_stream(
      const deskmate::protocol::StreamProfile &, std::uint32_t,
      std::uint32_t) override {
    return deskmate::protocol::BoundaryResult::Ok;
  }
};

struct IntentEvent {
  std::uint64_t link_id{0};
  std::int32_t capture{0};
  std::int32_t input{0};
};

struct IntentRecorder {
  std::mutex mutex;
  std::vector<IntentEvent> events;

  void record(std::uint64_t link_id, std::int32_t capture, std::int32_t input) {
    std::lock_guard lock(mutex);
    events.push_back(IntentEvent{link_id, capture, input});
  }
  void clear() {
    std::lock_guard lock(mutex);
    events.clear();
  }
  std::vector<IntentEvent> snapshot() {
    std::lock_guard lock(mutex);
    return events;
  }
};

void on_test_link_intent(uint64_t link_id, int32_t capture, int32_t input,
                         void *ctx) {
  if (ctx != nullptr) {
    static_cast<IntentRecorder *>(ctx)->record(link_id, capture, input);
  }
}

void check(bool cond, const char *expr, int line);
std::string take_cstr(char *ptr);

#define CHECK(expr) check((expr), #expr, __LINE__)

struct InputCallbackRecorder {
  std::atomic<int> count{0};
  std::atomic<uint64_t> last_link_id{0};
};

void on_test_link_input(uint64_t link_id, void *ctx) {
  if (ctx != nullptr) {
    auto *rec = static_cast<InputCallbackRecorder *>(ctx);
    rec->last_link_id.store(link_id);
    rec->count.fetch_add(1);
  }
}

std::shared_ptr<DeviceLink> make_test_usb_link(DMBridge *bridge,
                                               std::uint64_t link_id,
                                               const std::string &id,
                                               const std::string &name,
                                               const std::string &serial = "") {
  auto link = std::make_shared<DeviceLink>();
  link->bridge = bridge;
  link->arbiter_session_ready = true;
  link->link_id = link_id;
  link->is_lan_link = false;
  link->active_device_valid = true;
  link->active_device.id = id;
  link->active_device.name = name;
  link->active_device.serial = serial;
  return link;
}

std::shared_ptr<DeviceLink> make_test_lan_link(
    DMBridge *bridge, std::uint64_t link_id, const std::string &name,
    const std::string &fingerprint, deskmate::lan::LanPeerIdentity *peer_out) {
  auto link = std::make_shared<DeviceLink>();
  link->bridge = bridge;
  link->arbiter_session_ready = true;
  link->link_id = link_id;
  link->is_lan_link = true;
  link->lan_fingerprint = fingerprint;
  link->active_device_valid = true;
  link->active_device.id = "lan:" + fingerprint;
  link->active_device.name = name;
  link->active_device.serial = fingerprint;
  if (peer_out != nullptr) {
    peer_out->device_name = name;
    peer_out->fingerprint = fingerprint;
    peer_out->platform = deskmate::protocol::ClientPlatform::Android;
  }
  return link;
}

void test_text_input_callback_and_silence_gating() {
  struct TextRecorder {
    DMBridge *bridge{nullptr};
    std::mutex mutex;
    std::vector<std::tuple<uint64_t, std::string, uint64_t>> items;
    std::atomic<int> gen_valid_checks{0};
  };

  auto callback = [](uint64_t link_id, const char *utf8_text, size_t utf8_len,
                     uint64_t arbiter_gen, void *ctx) {
    auto *rec = static_cast<TextRecorder *>(ctx);
    // Must not deadlock when re-checking generation inside callback.
    const int valid =
        dm_bridge_is_lan_input_generation_valid(rec->bridge, link_id, arbiter_gen);
    rec->gen_valid_checks.fetch_add(valid);
    std::lock_guard lock(rec->mutex);
    rec->items.emplace_back(link_id, std::string(utf8_text, utf8_len),
                            arbiter_gen);
  };

  DMBridgeConfig cfg{};
  cfg.width = 1920;
  cfg.height = 1200;
  cfg.refresh_hz = 60;
  DMBridge *bridge = dm_bridge_create(&cfg);
  CHECK(bridge != nullptr);
  CHECK((bridge->host_capabilities.input_capabilities &
         deskmate::protocol::kInputCapTextInput) != 0);

  TextRecorder rec;
  rec.bridge = bridge;
  dm_bridge_set_link_text_input_callback(bridge, callback, &rec);

  deskmate::lan::LanPeerIdentity peer{};
  auto lan_link =
      make_test_lan_link(bridge, 42, "Pad-Text", "fp-text-01", &peer);
  lan_link->arbiter_generation.store(5, std::memory_order_release);
  lan_link->lan_silenced.store(false, std::memory_order_release);
  {
    std::lock_guard lock(bridge->links_mutex);
    bridge->links[lan_link->link_id] = lan_link;
  }

  const std::vector<deskmate::protocol::TextInputMessage> batch{
      {"你好🚀"}};

  // 1. Active LAN + matching generation delivers text & allows re-entrant gen check.
  CHECK(deskmate::macos_bridge::gate_and_dispatch_text_inputs(
      bridge, lan_link, batch, /*silenced_before_pump=*/false, 5));
  CHECK(rec.items.size() == 1);
  CHECK(std::get<0>(rec.items[0]) == 42);
  CHECK(std::get<1>(rec.items[0]) == "你好🚀");
  CHECK(std::get<2>(rec.items[0]) == 5);
  CHECK(rec.gen_valid_checks.load() == 1);

  // 2. silenced_before_pump blocks delivery.
  CHECK(!deskmate::macos_bridge::gate_and_dispatch_text_inputs(
      bridge, lan_link, batch, /*silenced_before_pump=*/true, 5));
  CHECK(rec.items.size() == 1);

  // 3. Stale generation (cross-generation replug/arbiter switch) blocks delivery.
  lan_link->arbiter_generation.store(6, std::memory_order_release);
  CHECK(!deskmate::macos_bridge::gate_and_dispatch_text_inputs(
      bridge, lan_link, batch, /*silenced_before_pump=*/false, 5));
  CHECK(rec.items.size() == 1);

  // 4. Silenced LAN blocks delivery even with matching generation.
  lan_link->lan_silenced.store(true, std::memory_order_release);
  CHECK(!deskmate::macos_bridge::gate_and_dispatch_text_inputs(
      bridge, lan_link, batch, /*silenced_before_pump=*/false, 6));
  CHECK(rec.items.size() == 1);

  dm_bridge_set_link_text_input_callback(bridge, nullptr, nullptr);
  dm_bridge_destroy(bridge);
}

void test_ordered_text_and_key_fifo_delivery() {
  struct OrderRecorder {
    std::mutex mutex;
    std::vector<std::string> events;
  };
  OrderRecorder rec;

  DMBridgeConfig cfg{};
  cfg.width = 1920;
  cfg.height = 1200;
  cfg.refresh_hz = 60;
  DMBridge *bridge = dm_bridge_create(&cfg);
  CHECK(bridge != nullptr);

  deskmate::lan::LanPeerIdentity peer{};
  auto lan_link =
      make_test_lan_link(bridge, 43, "Pad-FIFO", "fp-fifo-01", &peer);
  lan_link->arbiter_generation.store(7, std::memory_order_release);
  lan_link->lan_silenced.store(false, std::memory_order_release);
  {
    std::lock_guard lock(bridge->links_mutex);
    bridge->links[lan_link->link_id] = lan_link;
  }

  dm_bridge_set_link_text_input_callback(
      bridge,
      [](uint64_t, const char *utf8_text, size_t utf8_len, uint64_t,
         void *ctx) {
        auto *r = static_cast<OrderRecorder *>(ctx);
        std::lock_guard lock(r->mutex);
        r->events.push_back("text:" + std::string(utf8_text, utf8_len));
      },
      &rec);

  // Path 1: dm_bridge_take_ordered_input_or_text_for_link preserves strict FIFO.
  deskmate::protocol::InputEvent bs{};
  bs.kind = deskmate::protocol::InputKind::Key;
  bs.keycode = 0x2A;
  {
    std::lock_guard lock(lan_link->input_mutex);
    lan_link->pending_inputs.push_back(
        DeviceLink::QueuedInputItem{{}, 7, true, "中"});
    lan_link->pending_inputs.push_back(
        DeviceLink::QueuedInputItem{bs, 7, false, {}});
    lan_link->pending_inputs.push_back(
        DeviceLink::QueuedInputItem{{}, 7, true, "文"});
  }
  std::vector<std::string> seen;
  for (;;) {
    DMInputEvent ev{};
    int32_t is_text = 0;
    char buf[128]{};
    size_t len = 0;
    uint64_t gen = 0;
    const int32_t rc = dm_bridge_take_ordered_input_or_text_for_link(
        bridge, lan_link->link_id, &ev, &is_text, buf, sizeof(buf), &len, &gen);
    if (rc <= 0) {
      break;
    }
    CHECK(gen == 7);
    if (is_text != 0) {
      seen.push_back("text:" + std::string(buf, len));
    } else {
      seen.push_back("key:" + std::to_string(ev.keycode));
    }
  }
  CHECK(seen.size() == 3);
  CHECK(seen[0] == "text:中");
  CHECK(seen[1] == "key:42");
  CHECK(seen[2] == "text:文");

  // Path 2: Legacy dm_bridge_take_input_with_gen_for_link dispatches text barrier
  // BEFORE returning the following key event.
  {
    std::lock_guard lock(lan_link->input_mutex);
    lan_link->pending_inputs.push_back(
        DeviceLink::QueuedInputItem{{}, 7, true, "中"});
    lan_link->pending_inputs.push_back(
        DeviceLink::QueuedInputItem{bs, 7, false, {}});
  }
  DMInputEvent out_ev{};
  uint64_t out_gen = 0;
  CHECK(dm_bridge_take_input_with_gen_for_link(bridge, lan_link->link_id,
                                               &out_ev, 4, &out_gen) == 1);
  CHECK(out_ev.keycode == 0x2A);
  CHECK(rec.events.size() == 1 && rec.events[0] == "text:中");

  // Path 3: Silenced LAN clears both queued text and key items atomically.
  {
    std::lock_guard lock(lan_link->input_mutex);
    lan_link->pending_inputs.push_back(
        DeviceLink::QueuedInputItem{{}, 7, true, "dropped"});
    lan_link->pending_inputs.push_back(
        DeviceLink::QueuedInputItem{bs, 7, false, {}});
  }
  lan_link->lan_silenced.store(true, std::memory_order_release);
  int32_t is_text = 0;
  size_t len = 0;
  char buf[64]{};
  CHECK(dm_bridge_take_ordered_input_or_text_for_link(
            bridge, lan_link->link_id, &out_ev, &is_text, buf, sizeof(buf),
            &len, &out_gen) == -1);
  CHECK(lan_link->pending_inputs.empty());

  dm_bridge_set_link_text_input_callback(bridge, nullptr, nullptr);
  dm_bridge_destroy(bridge);
}

void test_unready_usb_cannot_hold_lan_in_standby() {
  DMBridge *bridge = dm_bridge_create(nullptr);
  CHECK(bridge != nullptr);
  if (bridge == nullptr) {
    return;
  }
  auto usb = make_test_usb_link(bridge, 811, "usb:stale", "HDC Device", "stale");
  usb->arbiter_session_ready = false;
  deskmate::macos_bridge::bind_arbiter_device_identity(bridge, "usb:serial:stale",
                                                      "fp-stale");
  deskmate::macos_bridge::register_and_attach_usb_link(bridge, usb);
  deskmate::lan::LanPeerIdentity peer{};
  auto lan = make_test_lan_link(bridge, 812, "HUAWEI MatePad Pro", "fp-stale", &peer);
  deskmate::macos_bridge::register_and_attach_lan_link(bridge, lan, peer);
  CHECK(usb->arbiter_device_key == lan->arbiter_device_key);
  CHECK(!lan->is_link_silenced());
  CHECK(usb->is_link_silenced());

  deskmate::macos_bridge::update_arbiter_session_ready(usb, true);
  CHECK(lan->is_link_silenced());
  CHECK(!usb->is_link_silenced());

  deskmate::macos_bridge::update_arbiter_session_ready(usb, false);
  CHECK(!lan->is_link_silenced());
  CHECK(usb->is_link_silenced());
  CHECK(dm_bridge_needs_keyframe_for_link(bridge, lan->link_id) == 1);
  dm_bridge_destroy(bridge);
}

void test_delayed_client_hello_platform_merge() {
  DMBridge *b = dm_bridge_create(nullptr);
  CHECK(b != nullptr);
  if (b == nullptr) {
    return;
  }

  // Exact real-device sequence:
  // 1. LAN connects first with platform=Unknown, name="HUAWEI MatePad"
  deskmate::lan::LanPeerIdentity lan_peer{};
  auto lan_link = make_test_lan_link(b, 801, "HUAWEI MatePad",
                                     "fp_delayed_hw", &lan_peer);
  lan_peer.platform = deskmate::protocol::ClientPlatform::Unknown;
  bool lan_silenced = true;
  deskmate::macos_bridge::register_and_attach_lan_link(b, lan_link, lan_peer,
                                                       &lan_silenced);
  CHECK(!lan_silenced);

  // 2. USB connects with platform=Unknown, name="HUAWEI MatePad Pro"
  auto usb_link = make_test_usb_link(b, 802, "usb:delayed-hw",
                                     "HUAWEI MatePad Pro", "SER-DELAYED-HW");
  {
    std::lock_guard snap_lock(usb_link->snapshot_mutex);
    usb_link->cached_client_platform = "unknown";
  }
  deskmate::macos_bridge::register_and_attach_usb_link(b, usb_link);
  CHECK(usb_link->arbiter_device_key != lan_link->arbiter_device_key);
  CHECK(!lan_link->is_link_silenced());
  CHECK(!usb_link->is_link_silenced());

  // 3. USB receives ClientHello(HarmonyOS) -> notify_arbiter_usb_connected
  //    (LAN is still Unknown so still not merged).
  {
    std::lock_guard snap_lock(usb_link->snapshot_mutex);
    usb_link->cached_client_platform = "harmonyos";
  }
  deskmate::macos_bridge::notify_arbiter_usb_connected(b, usb_link);
  CHECK(usb_link->arbiter_device_key != lan_link->arbiter_device_key);
  CHECK(!lan_link->is_link_silenced());

  // 4. LAN receives ClientHello(HarmonyOS) -> notify_arbiter_lan_updated
  //    Must auto-merge into same arbiter_key and silence LAN (USB wins).
  {
    std::lock_guard snap_lock(lan_link->snapshot_mutex);
    lan_link->cached_client_platform = "harmonyos";
  }
  deskmate::macos_bridge::notify_arbiter_lan_updated(b, lan_link);
  CHECK(usb_link->arbiter_device_key == lan_link->arbiter_device_key);
  CHECK(!usb_link->is_link_silenced());
  CHECK(lan_link->is_link_silenced());

  // 5. Snapshot exposes both transports on the active link.
  std::string snap = take_cstr(dm_bridge_snapshot(b));
  CHECK(snap.find("\"availableTransports\":[") != std::string::npos);
  CHECK(snap.find("\"kind\":\"usb_aoa\"") != std::string::npos);
  CHECK(snap.find("\"kind\":\"lan\"") != std::string::npos);

  // 6. Manual switch to LAN flips winner cleanly.
  CHECK(dm_bridge_switch_link_transport(b, 802, "lan") == 0);
  CHECK(usb_link->is_link_silenced());
  CHECK(!lan_link->is_link_silenced());

  deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_link);
  deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_link);
  {
    std::lock_guard lock(b->links_mutex);
    b->links.erase(801);
    b->links.erase(802);
  }
  dm_bridge_destroy(b);
  std::cout << "PASS delayed ClientHello LAN+USB auto-merge and switch\n";
}

void test_generic_hdc_usb_alias_merge() {
  DMBridge *b = dm_bridge_create(nullptr);
  CHECK(b != nullptr);
  if (b == nullptr) {
    return;
  }

  // Real-device HarmonyOS USB reports "\"HDC Device\"" while PairedDeviceStore
  // holds custom alias "HUAWEI MatePad Pro 12.2", and LAN reports "HUAWEI MatePad Pro".
  {
    auto usb = make_test_usb_link(b, 851, "usb:59GYD25716204513",
                                  "\"HDC Device\"", "59GYD25716204513");
    {
      std::lock_guard snap_lock(usb->snapshot_mutex);
      usb->cached_client_platform = "harmonyos";
    }
    deskmate::macos_bridge::register_and_attach_usb_link(b, usb);

    deskmate::lan::LanPeerIdentity peer{};
    auto lan = make_test_lan_link(b, 852, "HUAWEI MatePad Pro",
                                  "7a48c6f81c356676", &peer);
    peer.platform = deskmate::protocol::ClientPlatform::HarmonyOS;
    bool lan_silenced = true;
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan, peer,
                                                         &lan_silenced);
    // Before alias sync, generic "\"HDC Device\"" does not merge.
    CHECK(!lan_silenced);
    CHECK(usb->arbiter_device_key != lan->arbiter_device_key);

    // Syncing PairedDeviceStore alias merges immediately and silences LAN.
    const char *ids[] = {"usb:59GYD25716204513"};
    const char *names[] = {"HUAWEI MatePad Pro 12.2"};
    dm_bridge_set_device_aliases(b, ids, names, 1);
    CHECK(usb->arbiter_device_key == lan->arbiter_device_key);
    CHECK(!usb->is_link_silenced());
    CHECK(lan->is_link_silenced());
    CHECK(dm_bridge_is_lan_silenced_for_link(b, 851) == 0);
    CHECK(dm_bridge_is_lan_silenced_for_link(b, 852) == 1);

    // Manual switch to LAN silences USB and dm_bridge_is_lan_silenced_for_link reports 1 for USB.
    CHECK(dm_bridge_switch_link_transport(b, 851, "lan") == 0);
    CHECK(usb->is_link_silenced());
    CHECK(!lan->is_link_silenced());
    CHECK(dm_bridge_is_lan_silenced_for_link(b, 851) == 1);
    CHECK(dm_bridge_is_lan_silenced_for_link(b, 852) == 0);
    const auto usb_gen = dm_bridge_arbiter_generation_for_link(b, 851);
    CHECK(dm_bridge_is_lan_input_generation_valid(b, 851, usb_gen) == 0);

    // Clear aliases and tear down.
    dm_bridge_set_device_aliases(b, nullptr, nullptr, 0);
    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan);
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb);
    std::lock_guard lock(b->links_mutex);
    b->links.erase(851);
    b->links.erase(852);
  }

  dm_bridge_destroy(b);
  std::cout << "PASS generic HDC USB alias merge\n";
}

void test_same_model_usb_and_lan_devices_stay_independent() {
  DMBridge *bridge = dm_bridge_create(nullptr);
  CHECK(bridge != nullptr);
  if (bridge == nullptr) {
    return;
  }

  // Two MatePad Pros with identical display specs, but distinct hardware IDs.
  // One of them exposes only the generic HDC descriptor over USB.
  auto usb = make_test_usb_link(bridge, 861, "usb:matepad-a", "HDC Device",
                                "matepad-a");
  usb->cached_client_platform = "harmonyos";
  usb->cached_negotiated = "HEVC 2800x1840@120";
  deskmate::macos_bridge::register_and_attach_usb_link(bridge, usb);

  deskmate::lan::LanPeerIdentity peer{};
  auto lan = make_test_lan_link(bridge, 862, "HUAWEI MatePad Pro", "matepad-b", &peer);
  peer.platform = deskmate::protocol::ClientPlatform::HarmonyOS;
  bool lan_silenced = true;
  deskmate::macos_bridge::register_and_attach_lan_link(bridge, lan, peer, &lan_silenced);
  CHECK(!lan_silenced);

  // Reconcile again once both sessions have reported their platform and display.
  lan->cached_client_platform = "harmonyos";
  lan->cached_negotiated = usb->cached_negotiated;
  deskmate::macos_bridge::notify_arbiter_lan_updated(bridge, lan);
  deskmate::macos_bridge::notify_arbiter_usb_connected(bridge, usb);
  CHECK(!usb->arbiter_device_key.empty());
  CHECK(!lan->arbiter_device_key.empty());
  CHECK(usb->arbiter_device_key != lan->arbiter_device_key);
  CHECK(!usb->is_link_silenced());
  CHECK(!lan->is_link_silenced());

  deskmate::macos_bridge::notify_arbiter_lan_disconnected(bridge, lan);
  deskmate::macos_bridge::notify_arbiter_usb_disconnected(bridge, usb);
  {
    std::lock_guard lock(bridge->links_mutex);
    bridge->links.erase(861);
    bridge->links.erase(862);
  }
  dm_bridge_destroy(bridge);
  std::cout << "PASS same-model USB and LAN devices stay independent\n";
}

void test_same_platform_prefix_merge_and_ambiguity_guard() {
  DMBridge *b = dm_bridge_create(nullptr);
  CHECK(b != nullptr);
  if (b == nullptr) {
    return;
  }

  // Case 1: "HUAWEI MatePad Pro" (USB, HarmonyOS) + "HUAWEI MatePad Pro 12.2" (LAN, HarmonyOS)
  // must merge cleanly via unambiguous word-boundary prefix match and allow manual switching.
  auto usb1 =
      make_test_usb_link(b, 701, "usb:hw-1", "HUAWEI MatePad Pro", "SER-HW-1");
  {
    std::lock_guard snap_lock(usb1->snapshot_mutex);
    usb1->cached_client_platform = "harmonyos";
  }
  deskmate::macos_bridge::register_and_attach_usb_link(b, usb1);

  deskmate::lan::LanPeerIdentity lan1_peer{};
  auto lan1 = make_test_lan_link(b, 702, "HUAWEI MatePad Pro 12.2",
                                 "fp_hw_12_2", &lan1_peer);
  lan1_peer.platform = deskmate::protocol::ClientPlatform::HarmonyOS;
  bool lan1_silenced = false;
  deskmate::macos_bridge::register_and_attach_lan_link(b, lan1, lan1_peer,
                                                       &lan1_silenced);
  CHECK(lan1_silenced);
  CHECK(usb1->arbiter_device_key == lan1->arbiter_device_key);
  CHECK(dm_bridge_switch_link_transport(b, 701, "lan") == 0);
  CHECK(usb1->is_link_silenced());
  CHECK(!lan1->is_link_silenced());
  CHECK(dm_bridge_switch_link_transport(b, 702, "usb_aoa") == 0);
  CHECK(!usb1->is_link_silenced());
  CHECK(lan1->is_link_silenced());

  // Case 2: Cross-platform same-name device (Android) must NOT merge with HarmonyOS.
  deskmate::lan::LanPeerIdentity lan_android_peer{};
  auto lan_android = make_test_lan_link(b, 703, "HUAWEI MatePad Pro",
                                        "fp_android_1", &lan_android_peer);
  lan_android_peer.platform = deskmate::protocol::ClientPlatform::Android;
  bool lan_android_silenced = true;
  deskmate::macos_bridge::register_and_attach_lan_link(
      b, lan_android, lan_android_peer, &lan_android_silenced);
  CHECK(!lan_android_silenced);
  CHECK(lan_android->arbiter_device_key != usb1->arbiter_device_key);

  // Case 3: Ambiguous two same-name USB devices must NOT auto-merge a new LAN link.
  auto usb_a =
      make_test_usb_link(b, 711, "usb:dup-a", "Xiaomi Pad 6S", "SER-DUP-A");
  auto usb_b =
      make_test_usb_link(b, 712, "usb:dup-b", "Xiaomi Pad 6S", "SER-DUP-B");
  {
    std::lock_guard snap_lock(usb_a->snapshot_mutex);
    usb_a->cached_client_platform = "android";
  }
  {
    std::lock_guard snap_lock(usb_b->snapshot_mutex);
    usb_b->cached_client_platform = "android";
  }
  deskmate::macos_bridge::register_and_attach_usb_link(b, usb_a);
  deskmate::macos_bridge::register_and_attach_usb_link(b, usb_b);
  deskmate::lan::LanPeerIdentity lan_dup_peer{};
  auto lan_dup =
      make_test_lan_link(b, 713, "Xiaomi Pad 6S", "fp_dup_1", &lan_dup_peer);
  lan_dup_peer.platform = deskmate::protocol::ClientPlatform::Android;
  bool lan_dup_silenced = true;
  deskmate::macos_bridge::register_and_attach_lan_link(b, lan_dup, lan_dup_peer,
                                                       &lan_dup_silenced);
  CHECK(!lan_dup_silenced);
  CHECK(lan_dup->arbiter_device_key != usb_a->arbiter_device_key);
  CHECK(lan_dup->arbiter_device_key != usb_b->arbiter_device_key);

  deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan1);
  deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb1);
  deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_android);
  deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_dup);
  deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_a);
  deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_b);
  {
    std::lock_guard lock(b->links_mutex);
    for (uint64_t id : {701ULL, 702ULL, 703ULL, 711ULL, 712ULL, 713ULL}) {
      b->links.erase(id);
    }
  }
  dm_bridge_destroy(b);
  std::cout << "PASS same-platform prefix merge and cross-platform/ambiguity guards\n";
}

void test_manual_transport_switch_and_disconnect_fallback() {
  DMBridge *b = dm_bridge_create(nullptr);
  CHECK(b != nullptr);
  if (b == nullptr) {
    return;
  }

  deskmate::lan::LanPeerIdentity wifi_peer{};
  auto wifi_link =
      make_test_lan_link(b, 601, "MatePad-Switch", "fp_sw_01", &wifi_peer);
  wifi_link->is_usb_ip_link = false;
  auto usb_link =
      make_test_usb_link(b, 602, "usb:sw-01", "MatePad-Switch", "SER-SW-01");
  deskmate::macos_bridge::bind_arbiter_device_identity(
      b, "usb:serial:ser-sw-01", "fp_sw_01");

  bool wifi_silenced = true;
  deskmate::macos_bridge::register_and_attach_lan_link(
      b, wifi_link, wifi_peer, &wifi_silenced);
  CHECK(!wifi_silenced);
  deskmate::macos_bridge::register_and_attach_usb_link(b, usb_link);
  // Default priority: USB AOA wins over Wi-Fi LAN.
  CHECK(!usb_link->is_link_silenced());
  CHECK(wifi_link->is_link_silenced());

  // Snapshot exposes transportKind and both availableTransports.
  std::string snap = take_cstr(dm_bridge_snapshot(b));
  CHECK(snap.find("\"transportKind\":\"usb_aoa\"") != std::string::npos);
  CHECK(snap.find("\"availableTransports\":[") != std::string::npos);
  CHECK(snap.find("\"kind\":\"lan\"") != std::string::npos);
  CHECK(snap.find("\"kind\":\"usb_aoa\"") != std::string::npos);

  // Manual switch to offline usb_ip returns -2 without disturbing active USB AOA.
  CHECK(dm_bridge_switch_link_transport(b, 602, "usb_ip") == -2);
  CHECK(!usb_link->is_link_silenced());
  CHECK(wifi_link->is_link_silenced());

  // Manual switch to online Wi-Fi LAN succeeds and silences USB AOA.
  CHECK(dm_bridge_switch_link_transport(b, 602, "lan") == 0);
  CHECK(usb_link->is_link_silenced());
  CHECK(!wifi_link->is_link_silenced());

  // Disconnect preferred Wi-Fi LAN -> automatic fallback to USB AOA.
  deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, wifi_link);
  CHECK(!usb_link->is_link_silenced());

  // Clean up USB link.
  deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_link);
  {
    std::lock_guard lock(b->links_mutex);
    b->links.erase(601);
    b->links.erase(602);
  }
  dm_bridge_destroy(b);
  std::cout << "PASS manual dual-link transport switching and disconnect fallback\n";
}

void test_arbiter_usb_ip_priority() {
  DMBridgeConfig cfg{};
  cfg.width = 1920;
  cfg.height = 1080;
  cfg.refresh_hz = 60;
  DMBridge *b = dm_bridge_create(&cfg);
  CHECK(b != nullptr);
  if (b == nullptr) {
    return;
  }

  // Verify 120 Mbps ceiling is accepted for IP-over-USB senders.
  {
    std::array<std::uint8_t, deskmate::lan::kAeadKeySize> key{};
    key.fill(0x22U);
    deskmate::platform::LanUdpVideoSender sender(key, 0xABCDEF01U);
    sender.set_max_bitrate_kbps(deskmate::macos_bridge::kUsbIpMaxBitrateKbps);
    CHECK(sender.metrics().target_bitrate_kbps <= 120000U);
    deskmate::protocol::LanTransportFeedbackMessage good{};
    good.rx_bitrate_kbps = 120000U;
    good.loss_ppm = 0;
    std::uint32_t target = 0;
    for (int i = 0; i < 60; ++i) {
      target = sender.on_transport_feedback(good);
    }
    CHECK(target > 80000U);
    CHECK(target <= 120000U);
  }

  // 1) Escalation & fallback: Wi-Fi LAN -> USB AOA -> IP-over-USB
  //    -> disconnect IP-over-USB (USB AOA resumes, Wi-Fi stays silenced)
  //    -> disconnect USB AOA (Wi-Fi resumes).
  {
    deskmate::lan::LanPeerIdentity wifi_peer{}, usbip_peer{};
    auto wifi_link =
        make_test_lan_link(b, 501, "Pad-Prio", "fp_prio_01", &wifi_peer);
    wifi_link->is_usb_ip_link = false;
    auto usb_link =
        make_test_usb_link(b, 502, "usb:prio-01", "Pad-Prio", "SER-PRIO-01");
    auto usbip_link =
        make_test_lan_link(b, 503, "Pad-Prio", "fp_prio_01", &usbip_peer);
    usbip_link->is_usb_ip_link = true;
    usbip_link->lan_peer_ip = "192.168.42.129";

    deskmate::macos_bridge::bind_arbiter_device_identity(
        b, "usb:serial:ser-prio-01", "fp_prio_01");

    bool wifi_silenced = true;
    deskmate::macos_bridge::register_and_attach_lan_link(
        b, wifi_link, wifi_peer, &wifi_silenced);
    CHECK(!wifi_silenced);
    CHECK(!wifi_link->is_link_silenced());

    // USB AOA arrives -> silences Wi-Fi LAN.
    deskmate::macos_bridge::register_and_attach_usb_link(b, usb_link);
    CHECK(wifi_link->is_link_silenced());
    CHECK(!usb_link->is_link_silenced());

    // IP-over-USB arrives -> silences BOTH USB AOA and Wi-Fi LAN.
    bool usbip_silenced = true;
    deskmate::macos_bridge::register_and_attach_lan_link(
        b, usbip_link, usbip_peer, &usbip_silenced);
    CHECK(!usbip_silenced);
    CHECK(!usbip_link->is_link_silenced());
    CHECK(usb_link->is_link_silenced());
    CHECK(wifi_link->is_link_silenced());

    // Disconnect IP-over-USB -> USB AOA resumes, Wi-Fi stays silenced.
    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, usbip_link);
    CHECK(!usb_link->is_link_silenced());
    CHECK(usb_link->needs_keyframe.load(std::memory_order_acquire));
    CHECK(wifi_link->is_link_silenced());

    // Disconnect USB AOA -> Wi-Fi resumes.
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_link);
    CHECK(!wifi_link->is_link_silenced());
    CHECK(wifi_link->needs_keyframe.load(std::memory_order_acquire));

    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, wifi_link);
    std::lock_guard lock(b->links_mutex);
    b->links.erase(501);
    b->links.erase(502);
    b->links.erase(503);
  }

  // 2) IP-over-USB already online -> USB AOA and Wi-Fi both start silenced.
  {
    deskmate::lan::LanPeerIdentity usbip_peer{}, wifi_peer{};
    auto usbip_link =
        make_test_lan_link(b, 511, "Pad-Prio2", "fp_prio_02", &usbip_peer);
    usbip_link->is_usb_ip_link = true;
    auto usb_link =
        make_test_usb_link(b, 512, "usb:prio-02", "Pad-Prio2", "SER-PRIO-02");
    auto wifi_link =
        make_test_lan_link(b, 513, "Pad-Prio2", "fp_prio_02", &wifi_peer);
    wifi_link->is_usb_ip_link = false;

    deskmate::macos_bridge::bind_arbiter_device_identity(
        b, "usb:serial:ser-prio-02", "fp_prio_02");

    bool s_usbip = true;
    deskmate::macos_bridge::register_and_attach_lan_link(
        b, usbip_link, usbip_peer, &s_usbip);
    CHECK(!s_usbip);

    deskmate::macos_bridge::register_and_attach_usb_link(b, usb_link);
    CHECK(!usbip_link->is_link_silenced());
    CHECK(usb_link->is_link_silenced());

    bool s_wifi = false;
    deskmate::macos_bridge::register_and_attach_lan_link(
        b, wifi_link, wifi_peer, &s_wifi);
    CHECK(s_wifi);
    CHECK(!usbip_link->is_link_silenced());
    CHECK(usb_link->is_link_silenced());
    CHECK(wifi_link->is_link_silenced());

    // Disconnect USB AOA while IP-over-USB is active -> IP-over-USB stays active.
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_link);
    CHECK(!usbip_link->is_link_silenced());
    CHECK(wifi_link->is_link_silenced());

    // Disconnect IP-over-USB -> Wi-Fi resumes.
    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, usbip_link);
    CHECK(!wifi_link->is_link_silenced());

    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, wifi_link);
    std::lock_guard lock(b->links_mutex);
    b->links.erase(511);
    b->links.erase(512);
    b->links.erase(513);
  }

  dm_bridge_destroy(b);
}

void test_media_recovery_and_diag_contracts() {
  DMBridgeConfig cfg{};
  cfg.width = 1920;
  cfg.height = 1080;
  cfg.refresh_hz = 60;
  DMBridge *b = dm_bridge_create(&cfg);
  CHECK(b != nullptr);
  if (b == nullptr) {
    return;
  }

  // 1. P1-3 debounce on request_bridge_keyframe.
  auto link = std::make_shared<DeviceLink>();
  link->bridge = b;
  link->link_id = 700;
  link->is_lan_link = true;
  {
    std::lock_guard lock(b->links_mutex);
    b->links.emplace(link->link_id, link);
  }
  CHECK(deskmate::macos_bridge::request_bridge_keyframe(
      link, 1'000'000'000ULL, 100'000'000ULL));
  const std::uint32_t first_id =
      dm_bridge_keyframe_request_id_for_link(b, link->link_id);
  CHECK(first_id != 0);
  CHECK(!deskmate::macos_bridge::request_bridge_keyframe(
      link, 1'050'000'000ULL, 100'000'000ULL));
  CHECK(deskmate::macos_bridge::request_bridge_keyframe(
      link, 1'120'000'000ULL, 100'000'000ULL));
  const std::uint32_t second_id =
      dm_bridge_keyframe_request_id_for_link(b, link->link_id);
  CHECK(second_id != 0 && second_id != first_id);
  // Immediate override (min_interval_ns == 0) bypasses debounce.
  CHECK(deskmate::macos_bridge::request_bridge_keyframe(
      link, 1'125'000'000ULL, 0));
  link->force_keyframe_pending.store(false);
  link->needs_keyframe.store(false);
  link->keyframe_request_id.store(0);
  link->last_force_keyframe_ns.store(0);

  // 2. P1-4 16-frame queue full drop returns -2 and triggers IDR recovery.
  const std::array<std::uint8_t, 5> p_frame = {0x00, 0x00, 0x00, 0x01, 0x41};
  for (int i = 0; i < 16; ++i) {
    CHECK(dm_bridge_submit_video_for_link(
              b, link->link_id, p_frame.data(), p_frame.size(),
              static_cast<std::uint64_t>(i * 1000), 0) == 0);
  }
  CHECK(dm_bridge_submit_video_for_link(
            b, link->link_id, p_frame.data(), p_frame.size(), 16000U, 0) == -2);
  CHECK(link->frames_dropped_backlog.load() == 1U);
  CHECK(link->backlog_drop_keyframe_requests.load() == 1U);
  CHECK(dm_bridge_needs_keyframe_for_link(b, link->link_id) == 1);

  // 3. P1-4 TCP WouldBlock backoff predicate.
  CHECK(deskmate::macos_bridge::should_backoff_lan_tcp_write(
      true, 100, 100, 50, 50, false));
  CHECK(!deskmate::macos_bridge::should_backoff_lan_tcp_write(
      true, 100, 120, 50, 50, false));
  CHECK(!deskmate::macos_bridge::should_backoff_lan_tcp_write(
      true, 100, 100, 50, 60, false));
  CHECK(!deskmate::macos_bridge::should_backoff_lan_tcp_write(
      true, 100, 100, 50, 50, true));
  CHECK(!deskmate::macos_bridge::should_backoff_lan_tcp_write(
      false, 100, 100, 50, 50, false));

  // 4. P2-3 Snapshot transport string distinguishes UDP+FEC / TCP Fallback / TCP
  //    and exposes total txBytes (TCP + UDP).
  link->lan_tcp_bytes_sent.store(1200);
  link->lan_udp_bytes_sent.store(8800);
  link->tx_bytes.store(1200 + 8800);
  link->lan_udp_bound.store(true);
  link->lan_fallback_tcp.store(false);
  link->lan_active_fallback_reason.store(static_cast<std::uint8_t>(
      deskmate::platform::LanUdpFallbackReason::None));
  std::string snap = take_cstr(dm_bridge_snapshot(b));
  CHECK(snap.find("\"transport\":\"LAN UDP+FEC\"") != std::string::npos);
  CHECK(snap.find("\"txBytes\":10000") != std::string::npos);
  CHECK(snap.find("\"lanTcpBytesSent\":1200") != std::string::npos);
  CHECK(snap.find("\"lanUdpBytesSent\":8800") != std::string::npos);
  CHECK(snap.find("\"lanActiveFallbackReason\":\"none\"") != std::string::npos);

  link->lan_fallback_tcp.store(true);
  link->lan_active_fallback_reason.store(static_cast<std::uint8_t>(
      deskmate::platform::LanUdpFallbackReason::ClientFallbackTcpFlag));
  snap = take_cstr(dm_bridge_snapshot(b));
  CHECK(snap.find("\"transport\":\"LAN TCP (Fallback)\"") != std::string::npos);
  CHECK(snap.find("\"lanActiveFallbackReason\":\"client_fallback_tcp_flag\"") !=
        std::string::npos);

  link->lan_udp_bound.store(false);
  link->lan_fallback_tcp.store(false);
  link->lan_active_fallback_reason.store(static_cast<std::uint8_t>(
      deskmate::platform::LanUdpFallbackReason::None));
  snap = take_cstr(dm_bridge_snapshot(b));
  CHECK(snap.find("\"transport\":\"LAN TCP\"") != std::string::npos);

  {
    std::lock_guard lock(b->links_mutex);
    b->links.erase(link->link_id);
  }
  // F. Concurrent silence vs input/pen enqueue/dequeue stress test using
  //    generation-tagged QueuedInputItem + production dequeue/validation APIs.
  //    Once USB takeover completes, zero residual input/pen events may leak
  //    and any batch captured before takeover fails generation validation.
  {
    deskmate::lan::LanPeerIdentity p_race{};
    auto lan_race =
        make_test_lan_link(b, 60, "RaceTab", "fp_race_1", &p_race);
    auto usb_race =
        make_test_usb_link(b, 61, "usb:race-1", "RaceTab", "SER-RACE-1");
    deskmate::macos_bridge::bind_arbiter_device_identity(
        b, "usb:serial:ser-race-1", "fp_race_1");
    bool s_race = true;
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan_race, p_race,
                                                         &s_race);
    CHECK(!s_race);

    std::atomic<bool> done{false};
    std::thread producer([&]() {
      for (int i = 0; i < 4000 && !done.load(std::memory_order_relaxed); ++i) {
        const auto gen_before =
            lan_race->arbiter_generation.load(std::memory_order_acquire);
        std::scoped_lock lock(b->lan_mutex, lan_race->input_mutex);
        if (!lan_race->lan_silenced.load(std::memory_order_acquire) &&
            lan_race->arbiter_generation.load(std::memory_order_acquire) ==
                gen_before) {
          deskmate::protocol::InputEvent ev{};
          ev.kind = deskmate::protocol::InputKind::TouchMove;
          ev.x = static_cast<float>(i % 100) / 100.0F;
          lan_race->pending_inputs.push_back(
              DeviceLink::QueuedInputItem{ev, gen_before});
          deskmate::protocol::PenInputEvent pen{};
          pen.phase = deskmate::protocol::PenPhase::Move;
          pen.x = ev.x;
          lan_race->pending_pen_inputs.push_back(
              DeviceLink::QueuedPenInputItem{pen, gen_before});
        }
      }
    });
    for (int round = 0; round < 50; ++round) {
      deskmate::macos_bridge::notify_arbiter_usb_connected(b, usb_race);
      CHECK(lan_race->lan_silenced.load(std::memory_order_acquire));
      DMInputEvent out_ev[8];
      DMPenInputEvent out_pen[8];
      uint64_t g_in = 999, g_pen = 999;
      CHECK(dm_bridge_take_input_with_gen_for_link(b, lan_race->link_id, out_ev,
                                                   8, &g_in) == 0);
      CHECK(dm_bridge_take_pen_input_with_gen_for_link(
                b, lan_race->link_id, out_pen, 8, &g_pen) == 0);
      CHECK(dm_bridge_is_lan_input_generation_valid(b, lan_race->link_id,
                                                    g_in) == 0);
      deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_race);
    }
    done.store(true, std::memory_order_relaxed);
    producer.join();
    // Final takeover must leave zero residual events.
    deskmate::macos_bridge::notify_arbiter_usb_connected(b, usb_race);
    DMInputEvent out_ev[8];
    DMPenInputEvent out_pen[8];
    uint64_t g_in = 0, g_pen = 0;
    CHECK(dm_bridge_take_input_with_gen_for_link(b, lan_race->link_id, out_ev,
                                                 8, &g_in) == 0);
    CHECK(dm_bridge_take_pen_input_with_gen_for_link(b, lan_race->link_id,
                                                     out_pen, 8, &g_pen) == 0);

    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_race);
    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_race);
    std::lock_guard lock(b->links_mutex);
    b->links.erase(60);
    b->links.erase(61);
  }

  // G. Control wakeup sets tx_wakeup under lock and wakes immediately (<5ms).
  {
    auto wk_link = std::make_shared<DeviceLink>();
    wk_link->bridge = b;
    wk_link->link_id = 70;
    std::atomic<bool> ready{false};
    std::atomic<bool> woke_by_flag{false};
    std::chrono::microseconds wait_us{0};
    std::thread waiter([&]() {
      std::unique_lock vlock(wk_link->video_mutex);
      ready.store(true, std::memory_order_release);
      const auto t0 = std::chrono::steady_clock::now();
      const bool ok = wk_link->wake_cv.wait_for(
          vlock, std::chrono::milliseconds(50), [&]() {
            return wk_link->tx_wakeup;
          });
      wait_us = std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now() - t0);
      woke_by_flag.store(ok && wk_link->tx_wakeup, std::memory_order_release);
    });
    while (!ready.load(std::memory_order_acquire)) {
      std::this_thread::yield();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    deskmate::macos_bridge::signal_link_tx_wakeup(wk_link);
    waiter.join();
    CHECK(woke_by_flag.load());
    CHECK(wait_us.count() < 20000);
  }

  // H. Concurrent publish_authoritative_link_intent serialization + stale input
  //    batch generation invalidation + atomic config triple reads.
  {
    IntentRecorder rec;
    dm_bridge_set_link_intent_callback(b, on_test_link_intent, &rec);

    deskmate::lan::LanPeerIdentity p_ser{};
    auto lan_ser = make_test_lan_link(b, 80, "SerialTab", "fp_serial_80", &p_ser);
    auto usb_ser =
        make_test_usb_link(b, 81, "usb:serial-80", "SerialTab", "SER-SER-80");
    deskmate::macos_bridge::bind_arbiter_device_identity(
        b, "usb:serial:ser-ser-80", "fp_serial_80");
    bool s_ser = true;
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan_ser, p_ser,
                                                         &s_ser);
    CHECK(!s_ser);

    // Take a valid input item with generation before USB takeover.
    const auto g0 = lan_ser->arbiter_generation.load(std::memory_order_acquire);
    {
      std::scoped_lock lock(b->lan_mutex, lan_ser->input_mutex);
      deskmate::protocol::InputEvent ev{};
      ev.kind = deskmate::protocol::InputKind::TouchDown;
      ev.x = 0.2F;
      ev.y = 0.3F;
      lan_ser->pending_inputs.push_back(DeviceLink::QueuedInputItem{ev, g0});
    }
    DMInputEvent out_ev{};
    uint64_t batch_gen = 9999;
    CHECK(dm_bridge_take_input_with_gen_for_link(b, lan_ser->link_id, &out_ev,
                                                 1, &batch_gen) == 1);
    CHECK(batch_gen == g0);
    CHECK(dm_bridge_is_lan_input_generation_valid(b, lan_ser->link_id,
                                                  batch_gen) == 1);

    // Rapid USB takeover + disconnect invalidates batch_gen permanently.
    deskmate::macos_bridge::notify_arbiter_usb_connected(b, usb_ser);
    CHECK(dm_bridge_is_lan_input_generation_valid(b, lan_ser->link_id,
                                                  batch_gen) == 0);
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_ser);
    CHECK(dm_bridge_is_lan_input_generation_valid(b, lan_ser->link_id,
                                                  batch_gen) == 0);

    // Concurrent publish_authoritative_link_intent: final dispatched intent
    // must match final authoritative silenced state.
    std::vector<std::thread> workers;
    for (int t = 0; t < 4; ++t) {
      workers.emplace_back([&]() {
        for (int i = 0; i < 40; ++i) {
          deskmate::macos_bridge::publish_authoritative_link_intent(b, lan_ser);
          std::this_thread::yield();
        }
      });
    }
    for (int round = 0; round < 15; ++round) {
      deskmate::macos_bridge::notify_arbiter_usb_connected(b, usb_ser);
      deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_ser);
    }
    for (auto &th : workers) {
      th.join();
    }
    // End in silenced state and verify authoritative publish converges to (0, 0).
    deskmate::macos_bridge::notify_arbiter_usb_connected(b, usb_ser);
    deskmate::macos_bridge::publish_authoritative_link_intent(b, lan_ser);
    CHECK(lan_ser->last_dispatched_capture_intent.load() == 0);
    CHECK(lan_ser->last_dispatched_input_intent.load() == 0);
    {
      const auto evs = rec.snapshot();
      CHECK(!evs.empty());
      if (!evs.empty()) {
        CHECK(evs.back().capture == 0 && evs.back().input == 0);
      }
    }

    // Atomic quality/color state triples (including unknown raw dynamic range 255).
    {
      std::lock_guard slock(lan_ser->snapshot_mutex);
      lan_ser->cached_quality_preset = 1;
      lan_ser->cached_max_bitrate_mbps = 18;
      lan_ser->cached_quality_revision = 7;
      lan_ser->cached_color_profile_mode = 2;
      lan_ser->cached_dynamic_range_mode = 255;
      lan_ser->cached_color_profile_revision = 9;
    }
    int32_t qp = 0, qmax = 0, cm = 0, cdr = 0;
    uint64_t qrev = 0, crev = 0;
    CHECK(dm_bridge_quality_state_for_link(b, lan_ser->link_id, &qp, &qmax,
                                           &qrev) != 0);
    CHECK(qp == 1 && qmax == 18 && qrev == 7);
    CHECK(dm_bridge_color_profile_state_for_link(b, lan_ser->link_id, &cm, &cdr,
                                                 &crev) != 0);
    CHECK(cm == 2 && cdr == 255 && crev == 9);

    dm_bridge_set_link_intent_callback(b, nullptr, nullptr);
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_ser);
    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_ser);
    std::lock_guard lock(b->links_mutex);
    b->links.erase(80);
    b->links.erase(81);
  }

  dm_bridge_destroy(b);
}

void test_arbiter_edge_cases() {
  DMBridgeConfig cfg{};
  cfg.width = 1920;
  cfg.height = 1080;
  cfg.refresh_hz = 60;
  DMBridge *b = dm_bridge_create(&cfg);
  CHECK(b != nullptr);
  if (b == nullptr) {
    return;
  }

  // A. USB already online -> explicitly paired LAN link starts silenced atomically.
  {
    auto usb = make_test_usb_link(b, 1, "usb:alpha", "AlphaPad", "SER-ALPHA-1");
    deskmate::macos_bridge::bind_arbiter_device_identity(
        b, "usb:serial:ser-alpha-1", "fp_alpha_1");
    deskmate::macos_bridge::register_and_attach_usb_link(b, usb);

    deskmate::lan::LanPeerIdentity peer{};
    auto lan = make_test_lan_link(b, 2, "AlphaPad", "fp_alpha_1", &peer);
    bool start_silenced = false;
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan, peer,
                                                         &start_silenced);
    CHECK(start_silenced);
    CHECK(lan->lan_silenced.load(std::memory_order_acquire));
    CHECK(deskmate::macos_bridge::find_link(b, 2) == lan);

    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb);
    CHECK(!lan->lan_silenced.load(std::memory_order_acquire));
    CHECK(lan->needs_keyframe.load(std::memory_order_acquire));

    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan);
    std::lock_guard lock(b->links_mutex);
    b->links.erase(1);
    b->links.erase(2);
  }

  // B. Name normalization collision, generic placeholder names ("DeskMate 设备",
  //    "DeskMate Device", "HDC Device", "Huawei 设备"), and LAN A -> USB B -> LAN B
  //    same-name different-device scenario must NOT falsely silence A or miss B.
  {
    deskmate::lan::LanPeerIdentity peer_hyphen{};
    auto lan_hyphen =
        make_test_lan_link(b, 10, "iPad-Pro", "fp_ipad_hyphen", &peer_hyphen);
    bool silenced = true;
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan_hyphen,
                                                         peer_hyphen, &silenced);
    CHECK(!silenced);

    auto usb_space =
        make_test_usb_link(b, 11, "usb:ipad-space", "iPad Pro", "SER-IPAD-SPC");
    deskmate::macos_bridge::register_and_attach_usb_link(b, usb_space);
    CHECK(!lan_hyphen->lan_silenced.load(std::memory_order_acquire));

    deskmate::lan::LanPeerIdentity peer_cjk{};
    auto lan_cjk =
        make_test_lan_link(b, 12, "我的平板 Pro", "fp_cjk_mine", &peer_cjk);
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan_cjk, peer_cjk,
                                                         &silenced);
    CHECK(!silenced);

    auto usb_cjk =
        make_test_usb_link(b, 13, "usb:cjk-yours", "你的平板 Pro", "SER-CJK-2");
    deskmate::macos_bridge::register_and_attach_usb_link(b, usb_cjk);
    CHECK(!lan_cjk->lan_silenced.load(std::memory_order_acquire));

    const std::vector<std::string> generic_names = {
        "Tablet", "DeskMate 设备", "DeskMate Device", "HDC Device",
        "LAN Device", "HUAWEI 设备"};
    uint64_t gid = 100;
    for (const auto &gname : generic_names) {
      deskmate::lan::LanPeerIdentity pg{};
      auto lg = make_test_lan_link(b, gid, gname, "fp_gen_" + std::to_string(gid), &pg);
      deskmate::macos_bridge::register_and_attach_lan_link(b, lg, pg, &silenced);
      CHECK(!silenced);
      auto ug = make_test_usb_link(b, gid + 1, "usb:gen:" + std::to_string(gid), gname, "");
      deskmate::macos_bridge::register_and_attach_usb_link(b, ug);
      CHECK(!lg->lan_silenced.load(std::memory_order_acquire));
      deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lg);
      deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, ug);
      {
        std::lock_guard lock(b->links_mutex);
        b->links.erase(gid);
        b->links.erase(gid + 1);
      }
      gid += 2;
    }

    // AC2 R3: Same-name serial-less USB B (NO manual binding) MUST NOT silence LAN A.
    {
      deskmate::lan::LanPeerIdentity pa_nl{};
      auto lan_a_nl = make_test_lan_link(b, 14, "UniquePad", "fp_uniq_a", &pa_nl);
      auto usb_b_nl = make_test_usb_link(b, 15, "usb:uniq-b", "UniquePad", "");
      bool s_nl = true;
      deskmate::macos_bridge::register_and_attach_lan_link(b, lan_a_nl, pa_nl, &s_nl);
      CHECK(!s_nl);
      deskmate::macos_bridge::register_and_attach_usb_link(b, usb_b_nl);
      CHECK(!lan_a_nl->lan_silenced.load(std::memory_order_acquire));
      deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_b_nl);
      deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_a_nl);
      std::lock_guard lock(b->links_mutex);
      b->links.erase(14);
      b->links.erase(15);
    }

    // Exact review sequence: LAN A ("MatePad", fp_a) -> USB B ("MatePad", SER-B)
    // -> LAN B ("MatePad", fp_b) where B is explicitly bound.
    // A MUST stay unsilenced; B MUST be silenced.
    deskmate::lan::LanPeerIdentity pa{}, pb{};
    auto lan_a = make_test_lan_link(b, 16, "MatePad", "fp_seq_a", &pa);
    auto usb_b = make_test_usb_link(b, 17, "usb:seq-b", "MatePad", "SER-SEQ-B");
    auto lan_b = make_test_lan_link(b, 18, "MatePad", "fp_seq_b", &pb);
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan_a, pa, &silenced);
    CHECK(!silenced);
    deskmate::macos_bridge::register_and_attach_usb_link(b, usb_b);
    CHECK(!lan_a->lan_silenced.load(std::memory_order_acquire));
    deskmate::macos_bridge::bind_arbiter_device_identity(
        b, "usb:serial:ser-seq-b", "fp_seq_b");
    deskmate::macos_bridge::notify_arbiter_usb_connected(b, usb_b);
    CHECK(!lan_a->lan_silenced.load(std::memory_order_acquire));
    bool b_silenced = false;
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan_b, pb, &b_silenced);
    CHECK(b_silenced);
    CHECK(lan_b->lan_silenced.load(std::memory_order_acquire));
    CHECK(!lan_a->lan_silenced.load(std::memory_order_acquire));

    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_hyphen);
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_space);
    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_cjk);
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_cjk);
    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_a);
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_b);
    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_b);
    std::lock_guard lock(b->links_mutex);
    for (uint64_t id : {10ULL, 11ULL, 12ULL, 13ULL, 16ULL, 17ULL, 18ULL}) {
      b->links.erase(id);
    }
  }

  // C. Two identical-name LAN devices with distinct fingerprints:
  //    neither should be falsely silenced when an unmatched USB peer arrives,
  //    and disconnecting one LAN peer must not clear the other.
  {
    deskmate::lan::LanPeerIdentity p1{}, p2{};
    auto lan1 = make_test_lan_link(b, 20, "MatePad Pro", "fp_mp_1", &p1);
    auto lan2 = make_test_lan_link(b, 21, "MatePad Pro", "fp_mp_2", &p2);
    bool s1 = true, s2 = true;
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan1, p1, &s1);
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan2, p2, &s2);
    CHECK(!s1 && !s2);

    auto usb_unknown =
        make_test_usb_link(b, 22, "usb:mp-unk", "MatePad Pro", "SER-MP-UNK");
    deskmate::macos_bridge::register_and_attach_usb_link(b, usb_unknown);
    CHECK(!lan1->lan_silenced.load(std::memory_order_acquire));
    CHECK(!lan2->lan_silenced.load(std::memory_order_acquire));

    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan1);
    {
      std::lock_guard lock(b->lan_mutex);
      CHECK(b->transport_arbiter.active_transport("lan:fp_mp_2") ==
            deskmate::lan::TransportKind::Lan);
    }

    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan2);
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_unknown);
    std::lock_guard lock(b->links_mutex);
    b->links.erase(20);
    b->links.erase(21);
    b->links.erase(22);
  }

  // D. Exact serial == fingerprint match silences LAN even with different names.
  {
    deskmate::lan::LanPeerIdentity peer{};
    auto lan = make_test_lan_link(b, 30, "LAN Alias", "fp_exact_99", &peer);
    bool silenced = true;
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan, peer,
                                                         &silenced);
    CHECK(!silenced);

    auto usb =
        make_test_usb_link(b, 31, "usb:exact", "USB Alias", "fp_exact_99");
    deskmate::macos_bridge::register_and_attach_usb_link(b, usb);
    CHECK(lan->lan_silenced.load(std::memory_order_acquire));

    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb);
    CHECK(!lan->lan_silenced.load(std::memory_order_acquire));

    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan);
    std::lock_guard lock(b->links_mutex);
    b->links.erase(30);
    b->links.erase(31);
  }

  // E. Delayed stale LAN exit must not clobber new LAN registration;
  //    delayed stale USB exit must not unsilence LAN while new USB is active.
  {
    deskmate::lan::LanPeerIdentity p_old{}, p_new{};
    deskmate::macos_bridge::bind_arbiter_device_identity(
        b, "usb:serial:ser-rec", "fp_reconnect");
    auto lan_old =
        make_test_lan_link(b, 40, "ReconnectTab", "fp_reconnect", &p_old);
    auto usb1 =
        make_test_usb_link(b, 41, "usb:rec-1", "ReconnectTab", "SER-REC");
    auto lan_new =
        make_test_lan_link(b, 42, "ReconnectTab", "fp_reconnect", &p_new);
    bool s_old = true, s_new = false;
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan_old, p_old,
                                                         &s_old);
    CHECK(!s_old);
    deskmate::macos_bridge::register_and_attach_usb_link(b, usb1);
    CHECK(lan_old->lan_silenced.load(std::memory_order_acquire));
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan_new, p_new,
                                                         &s_new);
    CHECK(s_new);

    // Delayed exit of lan_old (called twice) must NOT clear lan_new.
    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_old);
    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_old);
    {
      std::lock_guard lock(b->lan_mutex);
      CHECK(b->transport_arbiter.link_state("lan:fp_reconnect").has_value());
      CHECK(b->transport_arbiter.link_state("lan:fp_reconnect")->lan_connected);
    }

    // New USB attaches, old USB exits late -> lan_new MUST stay silenced.
    auto usb2 =
        make_test_usb_link(b, 43, "usb:rec-1", "ReconnectTab", "SER-REC");
    deskmate::macos_bridge::register_and_attach_usb_link(b, usb2);
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb1);
    CHECK(lan_new->lan_silenced.load(std::memory_order_acquire));

    // Standby resume updates USB link_id from 43 -> 44.
    deskmate::macos_bridge::update_arbiter_usb_link_id(b, usb2, 43, 44);
    usb2->link_id = 44;
    // Stale disconnect with old id 43 is ignored.
    auto stale_usb_43 =
        make_test_usb_link(b, 43, "usb:rec-1", "ReconnectTab", "SER-REC");
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, stale_usb_43);
    CHECK(lan_new->lan_silenced.load(std::memory_order_acquire));

    // Real disconnect with updated id 44 resumes lan_new.
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb2);
    CHECK(!lan_new->lan_silenced.load(std::memory_order_acquire));

    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_new);
    std::lock_guard lock(b->links_mutex);
    for (uint64_t id : {40ULL, 41ULL, 42ULL, 43ULL, 44ULL}) {
      b->links.erase(id);
    }
  }

  // F. Concurrent silence vs input/pen enqueue/dequeue stress test using
  //    generation-tagged QueuedInputItem + production dequeue/validation APIs.
  //    Once USB takeover completes, zero residual input/pen events may leak
  //    and any batch captured before takeover fails generation validation.
  {
    deskmate::lan::LanPeerIdentity p_race{};
    auto lan_race =
        make_test_lan_link(b, 60, "RaceTab", "fp_race_1", &p_race);
    auto usb_race =
        make_test_usb_link(b, 61, "usb:race-1", "RaceTab", "SER-RACE-1");
    deskmate::macos_bridge::bind_arbiter_device_identity(
        b, "usb:serial:ser-race-1", "fp_race_1");
    bool s_race = true;
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan_race, p_race,
                                                         &s_race);
    CHECK(!s_race);

    std::atomic<bool> done{false};
    std::thread producer([&]() {
      for (int i = 0; i < 4000 && !done.load(std::memory_order_relaxed); ++i) {
        const auto gen_before =
            lan_race->arbiter_generation.load(std::memory_order_acquire);
        std::scoped_lock lock(b->lan_mutex, lan_race->input_mutex);
        if (!lan_race->lan_silenced.load(std::memory_order_acquire) &&
            lan_race->arbiter_generation.load(std::memory_order_acquire) ==
                gen_before) {
          deskmate::protocol::InputEvent ev{};
          ev.kind = deskmate::protocol::InputKind::TouchMove;
          ev.x = static_cast<float>(i % 100) / 100.0F;
          lan_race->pending_inputs.push_back(
              DeviceLink::QueuedInputItem{ev, gen_before});
          deskmate::protocol::PenInputEvent pen{};
          pen.phase = deskmate::protocol::PenPhase::Move;
          pen.x = ev.x;
          lan_race->pending_pen_inputs.push_back(
              DeviceLink::QueuedPenInputItem{pen, gen_before});
        }
      }
    });
    for (int round = 0; round < 50; ++round) {
      deskmate::macos_bridge::notify_arbiter_usb_connected(b, usb_race);
      CHECK(lan_race->lan_silenced.load(std::memory_order_acquire));
      DMInputEvent out_ev[8];
      DMPenInputEvent out_pen[8];
      uint64_t g_in = 999, g_pen = 999;
      CHECK(dm_bridge_take_input_with_gen_for_link(b, lan_race->link_id, out_ev,
                                                   8, &g_in) == 0);
      CHECK(dm_bridge_take_pen_input_with_gen_for_link(
                b, lan_race->link_id, out_pen, 8, &g_pen) == 0);
      CHECK(dm_bridge_is_lan_input_generation_valid(b, lan_race->link_id,
                                                    g_in) == 0);
      deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_race);
    }
    done.store(true, std::memory_order_relaxed);
    producer.join();
    // Final takeover must leave zero residual events.
    deskmate::macos_bridge::notify_arbiter_usb_connected(b, usb_race);
    DMInputEvent out_ev[8];
    DMPenInputEvent out_pen[8];
    uint64_t g_in = 0, g_pen = 0;
    CHECK(dm_bridge_take_input_with_gen_for_link(b, lan_race->link_id, out_ev,
                                                 8, &g_in) == 0);
    CHECK(dm_bridge_take_pen_input_with_gen_for_link(b, lan_race->link_id,
                                                     out_pen, 8, &g_pen) == 0);

    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_race);
    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_race);
    std::lock_guard lock(b->links_mutex);
    b->links.erase(60);
    b->links.erase(61);
  }

  // G. Control wakeup sets tx_wakeup under lock and wakes immediately (<5ms).
  {
    auto wk_link = std::make_shared<DeviceLink>();
    wk_link->bridge = b;
    wk_link->link_id = 70;
    std::atomic<bool> ready{false};
    std::atomic<bool> woke_by_flag{false};
    std::chrono::microseconds wait_us{0};
    std::thread waiter([&]() {
      std::unique_lock vlock(wk_link->video_mutex);
      ready.store(true, std::memory_order_release);
      const auto t0 = std::chrono::steady_clock::now();
      const bool ok = wk_link->wake_cv.wait_for(
          vlock, std::chrono::milliseconds(50), [&]() {
            return wk_link->tx_wakeup;
          });
      wait_us = std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now() - t0);
      woke_by_flag.store(ok && wk_link->tx_wakeup, std::memory_order_release);
    });
    while (!ready.load(std::memory_order_acquire)) {
      std::this_thread::yield();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    deskmate::macos_bridge::signal_link_tx_wakeup(wk_link);
    waiter.join();
    CHECK(woke_by_flag.load());
    CHECK(wait_us.count() < 20000);
  }

  // H. Concurrent publish_authoritative_link_intent serialization + stale input
  //    batch generation invalidation + atomic config triple reads.
  {
    IntentRecorder rec;
    dm_bridge_set_link_intent_callback(b, on_test_link_intent, &rec);

    deskmate::lan::LanPeerIdentity p_ser{};
    auto lan_ser = make_test_lan_link(b, 80, "SerialTab", "fp_serial_80", &p_ser);
    auto usb_ser =
        make_test_usb_link(b, 81, "usb:serial-80", "SerialTab", "SER-SER-80");
    deskmate::macos_bridge::bind_arbiter_device_identity(
        b, "usb:serial:ser-ser-80", "fp_serial_80");
    bool s_ser = true;
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan_ser, p_ser,
                                                         &s_ser);
    CHECK(!s_ser);

    // Take a valid input item with generation before USB takeover.
    const auto g0 = lan_ser->arbiter_generation.load(std::memory_order_acquire);
    {
      std::scoped_lock lock(b->lan_mutex, lan_ser->input_mutex);
      deskmate::protocol::InputEvent ev{};
      ev.kind = deskmate::protocol::InputKind::TouchDown;
      ev.x = 0.2F;
      ev.y = 0.3F;
      lan_ser->pending_inputs.push_back(DeviceLink::QueuedInputItem{ev, g0});
    }
    DMInputEvent out_ev{};
    uint64_t batch_gen = 9999;
    CHECK(dm_bridge_take_input_with_gen_for_link(b, lan_ser->link_id, &out_ev,
                                                 1, &batch_gen) == 1);
    CHECK(batch_gen == g0);
    CHECK(dm_bridge_is_lan_input_generation_valid(b, lan_ser->link_id,
                                                  batch_gen) == 1);

    // Rapid USB takeover + disconnect invalidates batch_gen permanently.
    deskmate::macos_bridge::notify_arbiter_usb_connected(b, usb_ser);
    CHECK(dm_bridge_is_lan_input_generation_valid(b, lan_ser->link_id,
                                                  batch_gen) == 0);
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_ser);
    CHECK(dm_bridge_is_lan_input_generation_valid(b, lan_ser->link_id,
                                                  batch_gen) == 0);

    // Concurrent publish_authoritative_link_intent: final dispatched intent
    // must match final authoritative silenced state.
    std::vector<std::thread> workers;
    for (int t = 0; t < 4; ++t) {
      workers.emplace_back([&]() {
        for (int i = 0; i < 40; ++i) {
          deskmate::macos_bridge::publish_authoritative_link_intent(b, lan_ser);
          std::this_thread::yield();
        }
      });
    }
    for (int round = 0; round < 15; ++round) {
      deskmate::macos_bridge::notify_arbiter_usb_connected(b, usb_ser);
      deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_ser);
    }
    for (auto &th : workers) {
      th.join();
    }
    // End in silenced state and verify authoritative publish converges to (0, 0).
    deskmate::macos_bridge::notify_arbiter_usb_connected(b, usb_ser);
    deskmate::macos_bridge::publish_authoritative_link_intent(b, lan_ser);
    CHECK(lan_ser->last_dispatched_capture_intent.load() == 0);
    CHECK(lan_ser->last_dispatched_input_intent.load() == 0);
    {
      const auto evs = rec.snapshot();
      CHECK(!evs.empty());
      if (!evs.empty()) {
        CHECK(evs.back().capture == 0 && evs.back().input == 0);
      }
    }

    // Atomic quality/color state triples (including unknown raw dynamic range 255).
    {
      std::lock_guard slock(lan_ser->snapshot_mutex);
      lan_ser->cached_quality_preset = 1;
      lan_ser->cached_max_bitrate_mbps = 18;
      lan_ser->cached_quality_revision = 7;
      lan_ser->cached_color_profile_mode = 2;
      lan_ser->cached_dynamic_range_mode = 255;
      lan_ser->cached_color_profile_revision = 9;
    }
    int32_t qp = 0, qmax = 0, cm = 0, cdr = 0;
    uint64_t qrev = 0, crev = 0;
    CHECK(dm_bridge_quality_state_for_link(b, lan_ser->link_id, &qp, &qmax,
                                           &qrev) != 0);
    CHECK(qp == 1 && qmax == 18 && qrev == 7);
    CHECK(dm_bridge_color_profile_state_for_link(b, lan_ser->link_id, &cm, &cdr,
                                                 &crev) != 0);
    CHECK(cm == 2 && cdr == 255 && crev == 9);

    dm_bridge_set_link_intent_callback(b, nullptr, nullptr);
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_ser);
    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_ser);
    std::lock_guard lock(b->links_mutex);
    b->links.erase(80);
    b->links.erase(81);
  }

  dm_bridge_destroy(b);
}

int g_failures = 0;

void check(bool cond, const char *expr, int line) {
  if (!cond) {
    std::cerr << "FAIL line " << line << ": " << expr << "\n";
    ++g_failures;
  }
}

std::string take_cstr(char *ptr) {
  if (ptr == nullptr) {
    return {};
  }
  std::string out(ptr);
  std::free(ptr);
  return out;
}

std::string extract_json_string(const std::string &json,
                                const std::string &key) {
  const std::string needle = "\"" + key + "\":\"";
  const auto pos = json.find(needle);
  if (pos == std::string::npos) {
    return {};
  }
  const auto start = pos + needle.size();
  const auto end = json.find('"', start);
  if (end == std::string::npos) {
    return {};
  }
  return json.substr(start, end - start);
}

int extract_json_int(const std::string &json, const std::string &key) {
  const std::string needle = "\"" + key + "\":";
  const auto pos = json.find(needle);
  if (pos == std::string::npos) {
    return -1;
  }
  const auto start = pos + needle.size();
  return std::atoi(json.c_str() + start);
}

bool drive_client_handshake(deskmate::lan::LanHandshake &hs,
                            int timeout_ms = 3000) {
  hs.start();
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < deadline) {
    hs.pump();
    if (hs.state() == deskmate::lan::LanHandshakeState::Completed) {
      return true;
    }
    if (hs.state() == deskmate::lan::LanHandshakeState::Failed) {
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return false;
}

}  // namespace

int main() {
  const std::string trust_path =
      "/tmp/deskmate_macos_lan_bridge_test_" + std::to_string(::getpid()) +
      ".json";
  std::remove(trust_path.c_str());

  DMBridgeConfig cfg{};
  cfg.width = 1920;
  cfg.height = 1080;
  cfg.refresh_hz = 60;
  cfg.prefer_hevc = 1;
  cfg.auto_match_device_resolution = 1;

  DMBridge *bridge = dm_bridge_create(&cfg);
  CHECK(bridge != nullptr);
  if (bridge == nullptr) {
    return 1;
  }

  dm_bridge_set_host_name(bridge, "TestMacHost");
  dm_bridge_set_lan_test_config(bridge, trust_path.c_str(), 0, 0, 0, 1, 1000);
  CHECK(dm_bridge_set_lan_enabled(bridge, 1) == 0);
  CHECK(dm_bridge_get_lan_enabled(bridge) == 1);
  CHECK(dm_bridge_start(bridge) == 0);

  // 1. Verify LAN server started on ephemeral port with valid PIN & QR URI.
  std::string status = take_cstr(dm_bridge_lan_status_json(bridge));
  const int tcp_port = extract_json_int(status, "tcpPort");
  const std::string pin = extract_json_string(status, "pin");
  const std::string qr_uri = extract_json_string(status, "qrUri");
  CHECK(status.find("\"running\":true") != std::string::npos);
  CHECK(tcp_port > 0);
  CHECK(pin.size() == 6);
  CHECK(qr_uri.rfind("deskmate://pair?", 0) == 0);
  CHECK(extract_json_int(status, "trustedCount") == 0);

  // 2. Refresh pairing and verify PIN/QR updated cleanly.
  CHECK(dm_bridge_lan_refresh_pairing(bridge) == 0);
  status = take_cstr(dm_bridge_lan_status_json(bridge));
  const std::string active_pin = extract_json_string(status, "pin");
  CHECK(active_pin.size() == 6);
  CHECK(status.find("\"localIps\":[") != std::string::npos);
  CHECK(status.find("\"usbIps\":[") != std::string::npos);
  CHECK(status.find("\"localInterfaces\":[") != std::string::npos);
  CHECK(status.find("\"usbTetherDeviceDetected\":false") != std::string::npos);
  CHECK(status.find("\"usbTetherRndisDetected\":false") != std::string::npos);

  // 2b. Multi-IP selection: switch to Tailscale IP, reject invalid/unknown, auto-fallback.
  {
    {
      std::lock_guard lock(bridge->lan_mutex);
      bridge->lan_cached_local_ips = {"192.168.10.20", "100.88.12.34"};
      bridge->lan_selected_local_ip.clear();
    }
    CHECK(dm_bridge_select_lan_ip(bridge, "8.8.8.8") == -1);
    CHECK(dm_bridge_select_lan_ip(bridge, "10.99.99.99") == -1);
    CHECK(dm_bridge_select_lan_ip(bridge, "100.88.12.34") == 0);
    std::string ts_status = take_cstr(dm_bridge_lan_status_json(bridge));
    CHECK(extract_json_string(ts_status, "localIp") == "100.88.12.34");
    CHECK(extract_json_string(ts_status, "qrUri").find("ip=100.88.12.34&") !=
          std::string::npos);
    CHECK(ts_status.find("\"192.168.10.20\",\"100.88.12.34\"") !=
          std::string::npos);
    // Simulate selected Tailscale IP disappearing -> auto fallback to preferred RFC1918 IP.
    {
      std::lock_guard lock(bridge->lan_mutex);
      bridge->lan_cached_local_ips = {"192.168.10.20"};
    }
    std::string fb_status = take_cstr(dm_bridge_lan_status_json(bridge));
    CHECK(extract_json_string(fb_status, "localIp") == "192.168.10.20");
    CHECK(extract_json_string(fb_status, "qrUri").find("ip=192.168.10.20&") !=
          std::string::npos);
    CHECK(dm_bridge_select_lan_ip(bridge, "") == 0);
    {
      std::lock_guard lock(bridge->lan_mutex);
      bridge->lan_cached_local_ips.clear();
    }
  }

  // 3. First-pair via 6-digit PIN over loopback TCP.
  std::array<std::uint8_t, deskmate::lan::kEd25519SeedSize> client_seed{};
  CHECK(deskmate::platform::fill_os_random(client_seed));
  std::array<std::uint8_t, deskmate::lan::kEd25519PublicKeySize> client_pub{};
  deskmate::lan::ed25519_derive_public_key(client_seed, client_pub);

  std::array<std::uint8_t, deskmate::lan::kEd25519PublicKeySize> host_pub{};
  bool have_host_pub = false;

  {
    deskmate::platform::TcpByteIo io;
    CHECK(deskmate::platform::TcpByteIo::connect(
        "127.0.0.1", static_cast<std::uint16_t>(tcp_port), io, true, 3000));
    if (io.is_open()) {
      deskmate::lan::LanHandshakeConfig hs_cfg;
      hs_cfg.role = deskmate::lan::LanHandshakeRole::Device;
      hs_cfg.mode = deskmate::lan::LanHandshakeMode::FirstPairPin;
      hs_cfg.ed25519_seed = client_seed;
      hs_cfg.ed25519_public = client_pub;
      CHECK(deskmate::platform::fill_os_random(hs_cfg.ephemeral_x25519_private));
      CHECK(deskmate::platform::fill_os_random(hs_cfg.random_nonce));
      hs_cfg.device_name = "TestTablet";
      hs_cfg.platform = deskmate::protocol::ClientPlatform::Android;
      hs_cfg.pin = active_pin;
      hs_cfg.pbkdf2_iterations = 1000;
      deskmate::lan::LanHandshake hs(io, hs_cfg);
      CHECK(drive_client_handshake(hs));
      if (hs.session_keys().has_value()) {
        host_pub = hs.session_keys()->peer.ed25519_public;
        have_host_pub = true;
      }
    }
  }
  CHECK(have_host_pub);

  // Wait briefly for server worker to persist peer & attach link.
  bool became_trusted = false;
  for (int i = 0; i < 60; ++i) {
    status = take_cstr(dm_bridge_lan_status_json(bridge));
    if (extract_json_int(status, "trustedCount") == 1) {
      became_trusted = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  CHECK(became_trusted);

  // Seed stale manual-disconnect state for this LAN peer to verify
  // attach_lan_peer() clears it on reconnect.
  const std::string client_fp =
      deskmate::lan::compute_device_fingerprint(client_pub);
  const std::string client_dev_id = "lan:" + client_fp;
  {
    std::lock_guard lock(bridge->device_policy_mutex);
    bridge->manually_disconnected_ids.insert(client_dev_id);
    bridge->manually_disconnected_names[client_dev_id] = "TestTablet";
  }
  {
    std::lock_guard snap_lock(bridge->snapshot_mutex);
    bridge->manually_disconnected_device_ids.push_back(client_dev_id);
    bridge->manually_disconnected_device_names.push_back("TestTablet");
  }

  IntentRecorder intent_recorder;
  dm_bridge_set_link_intent_callback(bridge, on_test_link_intent,
                                     &intent_recorder);

  // 4. Reconnect via TrustedReconnect (1-RTT), bring session to Streaming,
  //    verify stale manual-disconnect cleared, and verify USB plug/unplug
  //    silences and then restores LAN capture/input intent.
  {
    deskmate::platform::TcpByteIo io;
    CHECK(deskmate::platform::TcpByteIo::connect(
        "127.0.0.1", static_cast<std::uint16_t>(tcp_port), io, true, 3000));
    if (io.is_open()) {
      deskmate::lan::LanHandshakeConfig hs_cfg;
      hs_cfg.role = deskmate::lan::LanHandshakeRole::Device;
      hs_cfg.mode = deskmate::lan::LanHandshakeMode::TrustedReconnect;
      hs_cfg.ed25519_seed = client_seed;
      hs_cfg.ed25519_public = client_pub;
      CHECK(deskmate::platform::fill_os_random(hs_cfg.ephemeral_x25519_private));
      CHECK(deskmate::platform::fill_os_random(hs_cfg.random_nonce));
      hs_cfg.device_name = "TestTablet";
      hs_cfg.platform = deskmate::protocol::ClientPlatform::Android;
      hs_cfg.trust_verifier =
          [&](std::span<const std::uint8_t,
                        deskmate::lan::kEd25519PublicKeySize> pub) {
            return std::memcmp(pub.data(), host_pub.data(), host_pub.size()) ==
                   0;
          };
      deskmate::lan::LanHandshake hs(io, hs_cfg);
      CHECK(drive_client_handshake(hs));
      CHECK(hs.session_keys().has_value());

      bool found_lan_link = false;
      std::shared_ptr<DeviceLink> lan_link;
      for (int i = 0; i < 60; ++i) {
        const std::string snap = take_cstr(dm_bridge_snapshot(bridge));
        if (snap.find("\"isLan\":true") != std::string::npos) {
          found_lan_link = true;
          for (const auto &lk : deskmate::macos_bridge::snapshot_links(bridge)) {
            if (lk != nullptr && lk->is_lan_link &&
                lk->lan_fingerprint == client_fp) {
              lan_link = lk;
              break;
            }
          }
          if (lan_link != nullptr) {
            break;
          }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      CHECK(found_lan_link);
      CHECK(lan_link != nullptr);
      {
        const std::string snap = take_cstr(dm_bridge_snapshot(bridge));
        CHECK(snap.find("\"sessionGeneration\":") != std::string::npos);
        CHECK(snap.find("\"sendWindowFrames\":") != std::string::npos);
        CHECK(snap.find("\"lanUdpWindowBytes\":") != std::string::npos);
        CHECK(snap.find("\"lanTcpWindowBytes\":") != std::string::npos);
        CHECK(snap.find("\"lanFallbackNoBindFrames\":") != std::string::npos);
        CHECK(snap.find("\"idrRecoveryRequests\":") != std::string::npos);
        CHECK(snap.find("\"idrRecoveryLastSource\":") != std::string::npos);
        CHECK(snap.find("\"lastReconnectDurationMs\":") != std::string::npos);
        CHECK(snap.find("\"lastDisconnectValid\":") != std::string::npos);
        CHECK(snap.find("\"lastDisconnectReason\":") != std::string::npos);
        CHECK(snap.find("\"lastDisconnectGeneration\":") != std::string::npos);
        CHECK(snap.find("\"lastDisconnectLinkId\":") != std::string::npos);
        CHECK(snap.find("\"lastDisconnectAtUnixMs\":") != std::string::npos);
        CHECK(snap.find("\"lastReconnectAttempts\":") != std::string::npos);
        CHECK(lan_link->session_generation.load(std::memory_order_relaxed) >= 1);
      }
      {
        std::lock_guard lock(bridge->device_policy_mutex);
        CHECK(bridge->manually_disconnected_ids.count(client_dev_id) == 0);
      }

      if (hs.session_keys().has_value() && lan_link != nullptr) {
        const auto &keys = *hs.session_keys();
        deskmate::lan::EncryptedByteIo enc_io(
            io, keys.k_tcp_c2h, keys.k_tcp_h2c, keys.session_nonce);
        deskmate::protocol::SteadyClock dev_clock;
        deskmate::protocol::DeviceSessionConfig dev_cfg;
        dev_cfg.session_nonce = keys.session_nonce;
        dev_cfg.client_platform = deskmate::protocol::ClientPlatform::Android;
        dev_cfg.capabilities.encoders = {deskmate::protocol::VideoEncoder::H264};
        dev_cfg.capabilities.pixel_formats = {
            deskmate::protocol::PixelFormat::Nv12};
        dev_cfg.capabilities.resolutions = {{1920, 1080, 60}, {1280, 720, 60}};
        TestDeviceBoundary dev_boundary;
        deskmate::protocol::SurfaceOwner surface;
        (void)surface.attach();
        deskmate::protocol::DeviceSession dev_session(
            enc_io, dev_clock, dev_cfg, &dev_boundary, &surface);
        (void)dev_session.attach_surface();
        dev_session.start();

        bool lan_streaming = false;
        for (int i = 0; i < 300; ++i) {
          dev_session.pump();
          (void)enc_io.flush_tx();
          if (lan_link->last_dispatched_capture_intent.load() == 1) {
            lan_streaming = true;
            break;
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(lan_streaming);
        {
          // Exercise live macOS BridgeSession LAN fallback accounting:
          // 1) P-frame before first IDR -> UDP falls back (no bind) and TCP
          //    rejects with IdrRequired (attempt=1, rejected=1, queued=0).
          const std::array<std::uint8_t, 8> p_frame = {
              0x00, 0x00, 0x00, 0x01, 0x41, 0x11, 0x22, 0x33};
          CHECK(dm_bridge_submit_video_for_link(
                    bridge, lan_link->link_id, p_frame.data(), p_frame.size(),
                    1000U, 0) == 0);
          for (int i = 0; i < 60 &&
                          lan_link->lan_fallback_attempts.load() < 1U;
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          CHECK(lan_link->lan_fallback_attempts.load() >= 1U);
          CHECK(lan_link->lan_fallback_tcp_rejected_frames.load() >= 1U);
          CHECK(lan_link->lan_fallback_tcp_queued_frames.load() == 0U);
          CHECK(lan_link->lan_udp_frames_sent.load() == 0U);
          // P1-3: IdrRequired rejection MUST immediately request a keyframe.
          CHECK(lan_link->idr_required_recovery_requests.load() >= 1U);
          CHECK(lan_link->force_keyframe_pending.load(std::memory_order_acquire));
          CHECK(dm_bridge_needs_keyframe_for_link(bridge, lan_link->link_id) == 1);
          CHECK(dm_bridge_keyframe_request_id_for_link(bridge, lan_link->link_id) != 0);

          // 2) IDR frame -> UDP falls back (no bind) and TCP enqueues + writes.
          const std::array<std::uint8_t, 8> idr_frame = {
              0x00, 0x00, 0x00, 0x01, 0x65, 0x44, 0x55, 0x66};
          CHECK(dm_bridge_submit_video_for_link(
                    bridge, lan_link->link_id, idr_frame.data(),
                    idr_frame.size(), 2000U, 1) == 0);
          for (int i = 0; i < 100 &&
                          lan_link->scheduler_video_frames_completed.load() < 1U;
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          CHECK(lan_link->lan_fallback_tcp_queued_frames.load() >= 1U);
          CHECK(lan_link->scheduler_video_frames_enqueued.load() >= 1U);
          CHECK(lan_link->scheduler_video_frames_completed.load() >= 1U);
          CHECK(lan_link->lan_udp_frames_sent.load() == 0U);
          CHECK(!lan_link->force_keyframe_pending.load(std::memory_order_acquire));

          DMLanLinkMetrics lm{};
          CHECK(dm_bridge_link_lan_metrics(bridge, lan_link->link_id, &lm) != 0);
          CHECK(lm.fallback_attempts >= 2U);
          CHECK(lm.fallback_tcp_queued_frames >= 1U);
          CHECK(lm.fallback_tcp_rejected_frames >= 1U);
          CHECK(lm.fallback_resolved_attempts == lm.fallback_attempts);

          const std::string snap = take_cstr(dm_bridge_snapshot(bridge));
          const std::uint64_t expected_tcp_frames =
              lan_link->scheduler_video_frames_completed.load();
          const std::uint64_t expected_tcp_bytes =
              lan_link->scheduler_video_bytes_completed.load();
          CHECK(expected_tcp_frames >= 1U);
          CHECK(expected_tcp_bytes > 0U);
          CHECK(snap.find("\"lanUdpBytesSent\":0") != std::string::npos);
          CHECK(snap.find("\"udpFramesCompleted\":0") != std::string::npos);
          CHECK(snap.find("\"udpFramesCompletedWindow\":0") !=
                std::string::npos);
          CHECK(snap.find("\"lanFallbackAttempts\":" +
                          std::to_string(lm.fallback_attempts)) !=
                std::string::npos);
          CHECK(snap.find("\"lanFallbackTcpQueuedFrames\":" +
                          std::to_string(lm.fallback_tcp_queued_frames)) !=
                std::string::npos);
          CHECK(snap.find("\"lanFallbackTcpRejectedFrames\":" +
                          std::to_string(lm.fallback_tcp_rejected_frames)) !=
                std::string::npos);
          CHECK(snap.find("\"lanFallbackResolvedAttempts\":" +
                          std::to_string(lm.fallback_resolved_attempts)) !=
                std::string::npos);
          CHECK(snap.find("\"tcpFramesWritten\":" +
                          std::to_string(expected_tcp_frames)) !=
                std::string::npos);
          CHECK(snap.find("\"tcpFramesWrittenWindow\":") != std::string::npos);
          CHECK(snap.find("\"tcpBytesWritten\":" +
                          std::to_string(expected_tcp_bytes)) !=
                std::string::npos);
          CHECK(snap.find("\"schedulerBytesCompleted\":" +
                          std::to_string(expected_tcp_bytes)) !=
                std::string::npos);
          CHECK(snap.find("\"usbFramesSubmitAccepted\":0") !=
                std::string::npos);
          CHECK(snap.find("\"usbBytesSubmitAccepted\":0") != std::string::npos);
          CHECK(snap.find("\"usbCompletionAvailable\":false") !=
                std::string::npos);
          CHECK(snap.find("\"schedulerFramesEnqueued\":") != std::string::npos);
          CHECK(snap.find("\"schedulerFramesFailed\":") != std::string::npos);
          CHECK(snap.find("\"schedulerFramesDropped\":") != std::string::npos);
          CHECK(snap.find("\"lanUdpDataBytesSent\":0") != std::string::npos);
          CHECK(snap.find("\"lanUdpFecBytesSent\":0") != std::string::npos);
          CHECK(snap.find("\"lanUdpDatagramsSent\":0") != std::string::npos);
          CHECK(snap.find("\"lanUdpFramesFailed\":0") != std::string::npos);
          CHECK(snap.find("\"lanUdpPartialBytesSent\":0") != std::string::npos);
          CHECK(snap.find("\"lanFallbackConfigFrames\":") != std::string::npos);
          CHECK(snap.find("\"lanFallbackTooLargeFrames\":") != std::string::npos);
          CHECK(snap.find("\"lanFallbackSessionGateFrames\":") !=
                std::string::npos);
          CHECK(snap.find("\"lanFallbackStreamMismatchFrames\":") !=
                std::string::npos);
          CHECK(snap.find("\"lanFallbackSendErrorFrames\":") !=
                std::string::npos);
          CHECK(snap.find("\"idrRecoveryFirstWriteSemantics\":\"record_written\"") !=
                std::string::npos);
          CHECK(snap.find("\"configFirstFrameRequests\":0") !=
                std::string::npos);
          CHECK(snap.find("\"lanTcpBytesSent\":") != std::string::npos);
          CHECK(snap.find("\"lanUdpOpen\":") != std::string::npos);
          CHECK(snap.find("\"lanUdpState\":") != std::string::npos);
          CHECK(snap.find("\"lanFirstFallbackReason\":") != std::string::npos);
          CHECK(snap.find("\"lanActiveFallbackReason\":") != std::string::npos);
          CHECK(snap.find("\"lanLatestFallbackReason\":") != std::string::npos);
          CHECK(snap.find("\"lanHasDiagOriginNs\":") != std::string::npos);
          CHECK(snap.find("\"lanDiagOriginNs\":") != std::string::npos);
          CHECK(snap.find("\"lanDiagVideoStreamId\":") != std::string::npos);
          CHECK(snap.find("\"lanDiagKeyEpoch\":") != std::string::npos);
          CHECK(snap.find("\"lanWriteBackpressureWaits\":") != std::string::npos);
          CHECK(snap.find("\"idrRequiredRecoveryRequests\":") !=
                std::string::npos);
          CHECK(snap.find("\"transportSwitchKeyframeRequests\":") !=
                std::string::npos);
          CHECK(snap.find("\"backlogDropKeyframeRequests\":") !=
                std::string::npos);

          // 3) Peer IDR request over live LAN session -> verify paired source,
          //    wait tracking, and non-mutating repeated dm_bridge_snapshot().
          for (int i = 0;
               i < 100 &&
               dev_session.state() != deskmate::protocol::SessionState::Streaming;
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          CHECK(dev_session.state() ==
                deskmate::protocol::SessionState::Streaming);
          CHECK(dev_session.request_idr() ==
                deskmate::protocol::SessionCommandStatus::Ok);
          for (int i = 0; i < 60; ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            {
              std::lock_guard lock(lan_link->idr_diag_mutex);
              if (lan_link->idr_recovery_stats.requests >= 1U) {
                break;
              }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          CHECK(dm_bridge_submit_video_for_link(
                    bridge, lan_link->link_id, idr_frame.data(),
                    idr_frame.size(), 3000U, 1) == 0);
          for (int i = 0; i < 100; ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            {
              std::lock_guard lock(lan_link->idr_diag_mutex);
              if (lan_link->idr_recovery_stats.completed >= 1U) {
                break;
              }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          const std::string snap_idr1 = take_cstr(dm_bridge_snapshot(bridge));
          const std::string snap_idr2 = take_cstr(dm_bridge_snapshot(bridge));
          CHECK(snap_idr1.find("\"idrRecoveryRequests\":1") !=
                std::string::npos);
          CHECK(snap_idr1.find("\"idrRecoveryPeerRequests\":1") !=
                std::string::npos);
          CHECK(snap_idr1.find("\"idrRecoveryCongestionRequests\":0") !=
                std::string::npos);
          CHECK(snap_idr1.find("\"idrRecoveryLocalModeRequests\":0") !=
                std::string::npos);
          CHECK(snap_idr1.find("\"idrRecoveryFirstWrites\":1") !=
                std::string::npos);
          CHECK(snap_idr1.find("\"idrRecoveryCompleted\":1") !=
                std::string::npos);
          CHECK(snap_idr1.find("\"idrRecoveryHasLastWait\":true") !=
                std::string::npos);
          CHECK(snap_idr1.find("\"idrRecoveryLastSource\":\"peer_request\"") !=
                std::string::npos);
          CHECK(snap_idr1.find("\"idrRecoveryLastWaitSource\":\"peer_request\"") !=
                std::string::npos);
          CHECK(snap_idr1.find("\"idrRecoveryLastCompletedSource\":\"peer_request\"") !=
                std::string::npos);
          CHECK(snap_idr1.find("\"idrRecoveryFirstWriteSemantics\":\"record_written\"") !=
                std::string::npos);
          // Repeated snapshot reads must not mutate recovery counts or wait.
          CHECK(extract_json_int(snap_idr2, "idrRecoveryRequests") ==
                extract_json_int(snap_idr1, "idrRecoveryRequests"));
          CHECK(extract_json_int(snap_idr2, "idrRecoveryCompleted") ==
                extract_json_int(snap_idr1, "idrRecoveryCompleted"));
          CHECK(extract_json_int(snap_idr2, "idrRecoveryLastWaitNs") ==
                extract_json_int(snap_idr1, "idrRecoveryLastWaitNs"));

          // 4) Live LanVideoConfig fallback TCP <-> re-negotiate UDP triggers forced IDR.
          std::uint32_t stream_id = 1U;
          {
            std::lock_guard slock(lan_link->session_mutex);
            if (lan_link->session != nullptr &&
                lan_link->session->active_video_stream().has_value()) {
              stream_id =
                  lan_link->session->active_video_stream()->video_stream_id;
            }
          }
          deskmate::protocol::LanVideoConfigMessage cfg_udp_init{};
          cfg_udp_init.version =
              deskmate::protocol::kLanVideoConfigEncodingVersion;
          cfg_udp_init.flags = 0;
          cfg_udp_init.udp_port = 19821;
          cfg_udp_init.max_shard_payload = 1200;
          cfg_udp_init.video_stream_id = stream_id;
          CHECK(dev_session.send_lan_video_config(cfg_udp_init) ==
                deskmate::protocol::SessionCommandStatus::Ok);
          for (int i = 0; i < 60 &&
                          lan_link->lan_diag_video_stream_id.load() != stream_id;
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          // Clear any initial keyframe pending before testing explicit transitions.
          lan_link->force_keyframe_pending.store(false);
          const auto before_switches =
              lan_link->transport_switch_keyframe_requests.load();

    // Switch to TCP fallback via client flag.
          deskmate::protocol::LanVideoConfigMessage cfg_tcp{};
          cfg_tcp.version = deskmate::protocol::kLanVideoConfigEncodingVersion;
          cfg_tcp.flags = deskmate::protocol::kLanVideoConfigFlagFallbackTcp;
          cfg_tcp.max_shard_payload = 1200;
          cfg_tcp.video_stream_id = stream_id;
          CHECK(dev_session.send_lan_video_config(cfg_tcp) ==
                deskmate::protocol::SessionCommandStatus::Ok);
          for (int i = 0; i < 80 &&
                          lan_link->transport_switch_keyframe_requests.load() <=
                              before_switches;
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          CHECK(lan_link->transport_switch_keyframe_requests.load() >=
                before_switches + 1U);
          CHECK(lan_link->force_keyframe_pending.load(std::memory_order_acquire));
          CHECK(lan_link->pending_lan_idr_channel.load(
                    std::memory_order_acquire) ==
                static_cast<std::uint8_t>(DeviceLink::PendingLanIdrChannel::Tcp));
          {
            // While TCP fallback owes its first IDR, a P-frame must be gated
            // (perf_idr_wait increments and TCP does NOT queue it).
            const auto prev_tcp_q =
                lan_link->lan_fallback_tcp_queued_frames.load();
            const auto prev_idr_wait = lan_link->perf_idr_wait.load();
            CHECK(dm_bridge_submit_video_for_link(
                      bridge, lan_link->link_id, p_frame.data(), p_frame.size(),
                      4000U, 0) == 0);
            for (int i = 0;
                 i < 60 && lan_link->perf_idr_wait.load() <= prev_idr_wait;
                 ++i) {
              dev_session.pump();
              (void)enc_io.flush_tx();
              std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            CHECK(lan_link->perf_idr_wait.load() >= prev_idr_wait + 1U);
            CHECK(lan_link->lan_fallback_tcp_queued_frames.load() == prev_tcp_q);
            // Sending an IDR clears DeviceLink::PendingLanIdrChannel::Tcp -> None.
            CHECK(dm_bridge_submit_video_for_link(
                      bridge, lan_link->link_id, idr_frame.data(),
                      idr_frame.size(), 5000U, 1) == 0);
            for (int i = 0;
                 i < 80 &&
                 lan_link->pending_lan_idr_channel.load(
                     std::memory_order_acquire) !=
                     static_cast<std::uint8_t>(DeviceLink::PendingLanIdrChannel::None);
                 ++i) {
              dev_session.pump();
              (void)enc_io.flush_tx();
              std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            CHECK(lan_link->pending_lan_idr_channel.load(
                      std::memory_order_acquire) ==
                  static_cast<std::uint8_t>(DeviceLink::PendingLanIdrChannel::None));
            const std::string fb_snap = take_cstr(dm_bridge_snapshot(bridge));
            CHECK(fb_snap.find("\"transport\":\"LAN TCP (Fallback)\"") !=
                  std::string::npos);
            CHECK(fb_snap.find(
                      "\"lanActiveFallbackReason\":\"client_fallback_tcp_flag\"") !=
                  std::string::npos);
          }

          // Re-negotiate back to UDP on same stream (delayed bind: udp_bound is still false).
          // Must set pending_lan_idr_channel=Udp AND NOT clear it on TCP IDR.
          lan_link->force_keyframe_pending.store(false);
          const auto before_udp_resume =
              lan_link->transport_switch_keyframe_requests.load();
          CHECK(dev_session.send_lan_video_config(cfg_udp_init) ==
                deskmate::protocol::SessionCommandStatus::Ok);
          for (int i = 0;
               i < 80 &&
               lan_link->pending_lan_idr_channel.load(
                   std::memory_order_acquire) !=
                   static_cast<std::uint8_t>(
                       DeviceLink::PendingLanIdrChannel::Udp);
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          // Under R3 AC4, delayed bind must NOT spam IDR requests before bind completes.
          CHECK(lan_link->transport_switch_keyframe_requests.load() ==
                before_udp_resume);
          CHECK(lan_link->pending_lan_idr_channel.load(
                    std::memory_order_acquire) ==
                static_cast<std::uint8_t>(DeviceLink::PendingLanIdrChannel::Udp));

          // Early IDR queued over TCP while UDP bind is still pending MUST NOT
          // clear DeviceLink::PendingLanIdrChannel::Udp!
          const auto pre_early_idr_tcp =
              lan_link->scheduler_video_frames_completed.load();
          CHECK(dm_bridge_submit_video_for_link(
                    bridge, lan_link->link_id, idr_frame.data(),
                    idr_frame.size(), 6000U, 1) == 0);
          for (int i = 0;
               i < 80 &&
               lan_link->scheduler_video_frames_completed.load() <=
                   pre_early_idr_tcp;
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          CHECK(lan_link->pending_lan_idr_channel.load(
                    std::memory_order_acquire) ==
                static_cast<std::uint8_t>(DeviceLink::PendingLanIdrChannel::Udp));

          // R4 M3: Real UDP renegotiation WITHOUT bind triggers 600ms timeout;
          // pending_lan_idr_channel must converge Udp -> Tcp and clear cleanly
          // after 1 TCP IDR with zero 100ms keyframe storm.
          {
            bool hit_bind_timeout = false;
            for (int i = 0; i < 180; ++i) {
              dev_session.pump();
              (void)enc_io.flush_tx();
              if (lan_link->lan_active_fallback_reason.load(
                      std::memory_order_acquire) ==
                  static_cast<std::uint8_t>(
                      deskmate::platform::LanUdpFallbackReason::
                          HostBindTimeout)) {
                hit_bind_timeout = true;
                break;
              }
              std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            CHECK(hit_bind_timeout);
            CHECK(lan_link->pending_lan_idr_channel.load(
                      std::memory_order_acquire) ==
                  static_cast<std::uint8_t>(
                      DeviceLink::PendingLanIdrChannel::Tcp));
            CHECK(dm_bridge_submit_video_for_link(
                      bridge, lan_link->link_id, idr_frame.data(),
                      idr_frame.size(), 6100U, 1) == 0);
            for (int i = 0;
                 i < 80 &&
                 lan_link->pending_lan_idr_channel.load(
                     std::memory_order_acquire) !=
                     static_cast<std::uint8_t>(
                         DeviceLink::PendingLanIdrChannel::None);
                 ++i) {
              dev_session.pump();
              (void)enc_io.flush_tx();
              std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            CHECK(lan_link->pending_lan_idr_channel.load(
                      std::memory_order_acquire) ==
                  static_cast<std::uint8_t>(
                      DeviceLink::PendingLanIdrChannel::None));
            CHECK(!lan_link->force_keyframe_pending.load(
                std::memory_order_acquire));
            CHECK(!lan_link->needs_keyframe.load(std::memory_order_acquire));
            const auto sw_kf_after =
                lan_link->transport_switch_keyframe_requests.load();
            const auto idr_rec_after =
                lan_link->idr_required_recovery_requests.load();
            std::this_thread::sleep_for(std::chrono::milliseconds(220));
            CHECK(dm_bridge_submit_video_for_link(
                      bridge, lan_link->link_id, p_frame.data(), p_frame.size(),
                      6200U, 0) == 0);
            for (int i = 0; i < 20; ++i) {
              dev_session.pump();
              (void)enc_io.flush_tx();
              std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            CHECK(lan_link->transport_switch_keyframe_requests.load() ==
                  sw_kf_after);
            CHECK(lan_link->idr_required_recovery_requests.load() ==
                  idr_rec_after);
            CHECK(!lan_link->needs_keyframe.load(std::memory_order_acquire));
          }

          // Re-negotiate UDP again (same stream, still unbound) and now send a
          // REAL DMBD UDP bind packet from loopback -> host must bind, trigger
          // IDR, gate P-frames until UDP sends IDR, then clear to None with
          // needs_keyframe == false.
          const auto before_real_bind_reqs =
              lan_link->transport_switch_keyframe_requests.load();
          CHECK(dev_session.send_lan_video_config(cfg_udp_init) ==
                deskmate::protocol::SessionCommandStatus::Ok);
          for (int i = 0;
               i < 80 &&
               lan_link->pending_lan_idr_channel.load(
                   std::memory_order_acquire) !=
                   static_cast<std::uint8_t>(
                       DeviceLink::PendingLanIdrChannel::Udp);
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          deskmate::platform::UdpSocket udp_peer;
          CHECK(udp_peer.bind(0, false, "127.0.0.1", true, true));
          const auto udp_port = lan_link->lan_udp_video != nullptr
                                    ? lan_link->lan_udp_video->local_port()
                                    : static_cast<std::uint16_t>(0);
          CHECK(udp_port > 0);
          const auto bind_pkt = deskmate::platform::build_udp_bind_packet(
              keys.k_udp_video, keys.session_nonce);
          (void)udp_peer.send_to(bind_pkt, "127.0.0.1", udp_port, true);
          bool udp_bound_ok = false;
          for (int i = 0; i < 80; ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            if (lan_link->lan_last_udp_bound.load(std::memory_order_acquire)) {
              udp_bound_ok = true;
              break;
            }
            (void)udp_peer.send_to(bind_pkt, "127.0.0.1", udp_port, true);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          CHECK(udp_bound_ok);
          CHECK(lan_link->transport_switch_keyframe_requests.load() >=
                before_real_bind_reqs + 1U);
          CHECK(lan_link->pending_lan_idr_channel.load(
                    std::memory_order_acquire) ==
                static_cast<std::uint8_t>(DeviceLink::PendingLanIdrChannel::Udp));
          CHECK(lan_link->needs_keyframe.load(std::memory_order_acquire));

          // P-frame while UDP owes its first IDR must be gated (not sent over UDP).
          const auto pre_udp_p_sent = lan_link->lan_udp_frames_sent.load();
          const auto pre_udp_p_wait = lan_link->perf_idr_wait.load();
          CHECK(dm_bridge_submit_video_for_link(
                    bridge, lan_link->link_id, p_frame.data(), p_frame.size(),
                    6500U, 0) == 0);
          for (int i = 0; i < 40 && lan_link->perf_idr_wait.load() <= pre_udp_p_wait;
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          CHECK(lan_link->lan_udp_frames_sent.load() == pre_udp_p_sent);

          // First IDR sent over UDP clears DeviceLink::PendingLanIdrChannel::Udp -> None and needs_keyframe -> false.
          const auto pre_udp_idr_sent = lan_link->lan_udp_frames_sent.load();
          CHECK(dm_bridge_submit_video_for_link(
                    bridge, lan_link->link_id, idr_frame.data(),
                    idr_frame.size(), 7000U, 1) == 0);
          for (int i = 0; i < 80 &&
                          lan_link->lan_udp_frames_sent.load() <= pre_udp_idr_sent;
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          CHECK(lan_link->lan_udp_frames_sent.load() >= pre_udp_idr_sent + 1U);
          CHECK(lan_link->pending_lan_idr_channel.load(
                    std::memory_order_acquire) ==
                static_cast<std::uint8_t>(DeviceLink::PendingLanIdrChannel::None));
          CHECK(!lan_link->needs_keyframe.load(std::memory_order_acquire));

          // Bound UDP key_epoch bump sets ONLY Udp (never Tcp) and clears cleanly on UDP IDR.
          deskmate::protocol::LanVideoConfigMessage cfg_epoch = cfg_udp_init;
          cfg_epoch.key_epoch = 1;
          CHECK(dev_session.send_lan_video_config(cfg_epoch) ==
                deskmate::protocol::SessionCommandStatus::Ok);
          for (int i = 0; i < 80 && lan_link->lan_diag_key_epoch.load() != 1;
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          CHECK(lan_link->lan_diag_key_epoch.load() == 1);
          CHECK(lan_link->pending_lan_idr_channel.load(
                    std::memory_order_acquire) ==
                static_cast<std::uint8_t>(DeviceLink::PendingLanIdrChannel::Udp));
          const auto pre_epoch_udp = lan_link->lan_udp_frames_sent.load();
          CHECK(dm_bridge_submit_video_for_link(
                    bridge, lan_link->link_id, idr_frame.data(),
                    idr_frame.size(), 8000U, 1) == 0);
          for (int i = 0; i < 80 &&
                          lan_link->lan_udp_frames_sent.load() <= pre_epoch_udp;
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          CHECK(lan_link->pending_lan_idr_channel.load(
                    std::memory_order_acquire) ==
                static_cast<std::uint8_t>(DeviceLink::PendingLanIdrChannel::None));
          CHECK(!lan_link->needs_keyframe.load(std::memory_order_acquire));

          // Send a real UDP tail batch right before switching stream ID; verify
          // lan_udp_bytes_total is strictly monotonic (preserves tail bytes) and
          // idr_reject_window is rebased/zeroed on stream switch.
          const auto pre_tail_udp_total =
              lan_link->lan_udp_bytes_total.load(std::memory_order_acquire);
          CHECK(pre_tail_udp_total > 0);
          // Exact R4 AC8/AC9: wait for tail UDP IDR to complete, record
          // tail_before_switch, bump key_epoch on active stream_id (so
          // HostSession and LanUdpVideoSender match stream_id for real UDP
          // sends while still triggering reset_stream_metrics_locked(true)),
          // verify lan_udp_bytes_total == tail_before_switch, then send 1 new
          // UDP IDR and verify lan_udp_bytes_total == tail_before_switch + new_bytes.
          const auto pre_switch_tx = lan_link->tx_bytes.load();
          const auto pre_tail_frames = lan_link->lan_udp_frames_sent.load();
          CHECK(dm_bridge_submit_video_for_link(
                    bridge, lan_link->link_id, idr_frame.data(),
                    idr_frame.size(), 8500U, 1) == 0);
          for (int i = 0; i < 80 &&
                          lan_link->lan_udp_frames_sent.load() <= pre_tail_frames;
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          const auto tail_before_switch =
              lan_link->lan_udp_bytes_total.load(std::memory_order_acquire);
          CHECK(tail_before_switch > 0);
          deskmate::protocol::LanVideoConfigMessage cfg_stream2 = cfg_udp_init;
          cfg_stream2.video_stream_id = stream_id;
          cfg_stream2.key_epoch = 2;
          CHECK(dev_session.send_lan_video_config(cfg_stream2) ==
                deskmate::protocol::SessionCommandStatus::Ok);
          for (int i = 0; i < 80 && lan_link->lan_diag_key_epoch.load() != 2;
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          CHECK(lan_link->lan_diag_key_epoch.load() == 2);
          CHECK(lan_link->tx_bytes.load() >= pre_switch_tx);
          CHECK(lan_link->lan_udp_bytes_total.load(std::memory_order_acquire) ==
                tail_before_switch);
          const auto pre_s2_frames = lan_link->lan_udp_frames_sent.load();
          CHECK(dm_bridge_submit_video_for_link(
                    bridge, lan_link->link_id, idr_frame.data(),
                    idr_frame.size(), 8800U, 1) == 0);
          for (int i = 0;
               i < 80 &&
               lan_link->lan_udp_frames_sent.load() <= pre_s2_frames;
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          const auto new_stream_bytes =
              lan_link->lan_udp_bytes_sent.load(std::memory_order_acquire);
          CHECK(new_stream_bytes > 0);
          CHECK(lan_link->lan_udp_bytes_total.load(
                    std::memory_order_acquire) ==
                tail_before_switch + new_stream_bytes);
          {
            const std::string sw_snap = take_cstr(dm_bridge_snapshot(bridge));
            CHECK(extract_json_int(sw_snap, "idrRejectWindow") == 0);
          }

          // Minor AC5: production mic-stop and resolution-reconfigure APIs must
          // set link->tx_wakeup = true for immediate wakeup (no 2ms/5ms stall).
          {
            {
              std::lock_guard vlock(lan_link->video_mutex);
              lan_link->tx_wakeup = false;
            }
            lan_link->mic_enabled.store(true, std::memory_order_release);
            dm_bridge_silence_virtual_mic(bridge);
            {
              std::lock_guard vlock(lan_link->video_mutex);
              CHECK(lan_link->tx_wakeup);
              lan_link->tx_wakeup = false;
            }
            const int32_t rc_res = dm_bridge_request_resolution_for_link(
                bridge, lan_link->link_id, 1280, 720, 60);
            CHECK(rc_res == 1);
            {
              std::lock_guard vlock(lan_link->video_mutex);
              CHECK(lan_link->tx_wakeup);
            }
            for (int i = 0; i < 80; ++i) {
              dev_session.pump();
              (void)enc_io.flush_tx();
              bool back_streaming = false;
              {
                std::lock_guard slock(lan_link->session_mutex);
                back_streaming = lan_link->session != nullptr &&
                                 lan_link->session->state() ==
                                     deskmate::protocol::SessionState::Streaming;
              }
              if (back_streaming) {
                break;
              }
              std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
          }

          // Clear test flags before subsequent unrelated checks.
          lan_link->pending_lan_idr_channel.store(
              static_cast<std::uint8_t>(DeviceLink::PendingLanIdrChannel::None));
          lan_link->force_keyframe_pending.store(false);
          udp_peer.close();
        }

        // P1-1: System wake recovery must NOT retire a live LAN link,
        // while still retiring an absent USB link.
        {
          auto absent_usb = make_test_usb_link(bridge, 99901, "usb:absent-wake",
                                               "AbsentUsb", "SER-ABSENT");
          absent_usb->active_bus = 250;
          absent_usb->active_address = 250;
          {
            std::lock_guard lock(bridge->links_mutex);
            bridge->links.emplace(absent_usb->link_id, absent_usb);
          }
          dm_bridge_handle_system_wake(bridge);
          for (int i = 0; i < 150 &&
                          !absent_usb->stop_requested.load();
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
          }
          CHECK(absent_usb->stop_requested.load());
          CHECK(!lan_link->stop_requested.load());
          {
            std::lock_guard lock(bridge->links_mutex);
            bridge->links.erase(absent_usb->link_id);
          }
        }

        // Simulate same-device USB plug-in -> LAN must be silenced with intent (0, 0),
        // and reverse input/pen injection from the silenced LAN link must be suppressed.
        InputCallbackRecorder input_recorder;
        dm_bridge_set_link_input_callback(bridge, on_test_link_input,
                                          &input_recorder);
        intent_recorder.clear();
        auto usb_link = std::make_shared<DeviceLink>();
        usb_link->bridge = bridge;
        usb_link->link_id = 99902;
        usb_link->arbiter_session_ready = true;
        usb_link->is_lan_link = false;
        usb_link->active_device_valid = true;
        usb_link->active_device.id = "usb:test-serial";
        usb_link->active_device.name = "TestTablet";
        // AC2 R3: Unbound same-name USB device MUST NOT silence the live LAN link.
        deskmate::macos_bridge::notify_arbiter_usb_connected(bridge, usb_link);
        CHECK(!lan_link->lan_silenced.load(std::memory_order_acquire));
        deskmate::macos_bridge::notify_arbiter_usb_disconnected(bridge, usb_link);

        // Now give usb_link an explicit serial binding matching client_fp and
        // confirm USB priority silences LAN and suppresses reverse input.
        usb_link->active_device.serial = "SER-TEST-TABLET";
        deskmate::macos_bridge::bind_arbiter_device_identity(
            bridge, "usb:serial:ser-test-tablet", client_fp);
        intent_recorder.clear();
        deskmate::macos_bridge::notify_arbiter_usb_connected(bridge, usb_link);
        CHECK(lan_link->lan_silenced.load(std::memory_order_acquire));
        CHECK(lan_link->last_dispatched_capture_intent.load() == 0);
        CHECK(lan_link->last_dispatched_input_intent.load() == 0);
        {
          const auto evs = intent_recorder.snapshot();
          bool saw_silence = false;
          for (const auto &ev : evs) {
            if (ev.link_id == lan_link->link_id && ev.capture == 0 &&
                ev.input == 0) {
              saw_silence = true;
            }
          }
          CHECK(saw_silence);
        }
        {
          // Seed generation-tagged queued input + pen events and confirm C API
          // drops them while silenced and rejects stale generations.
          const auto pre_gen =
              lan_link->arbiter_generation.load(std::memory_order_acquire);
          {
            std::scoped_lock lock(bridge->lan_mutex, lan_link->input_mutex);
            deskmate::protocol::InputEvent ev{};
            ev.kind = deskmate::protocol::InputKind::TouchMove;
            ev.x = 0.5F;
            ev.y = 0.5F;
            lan_link->pending_inputs.push_back(
                DeviceLink::QueuedInputItem{ev, pre_gen});
            deskmate::protocol::PenInputEvent pen{};
            pen.phase = deskmate::protocol::PenPhase::Move;
            pen.x = 0.5F;
            pen.y = 0.5F;
            lan_link->pending_pen_inputs.push_back(
                DeviceLink::QueuedPenInputItem{pen, pre_gen});
          }
          DMInputEvent out_ev{};
          DMPenInputEvent out_pen{};
          uint64_t g_in = 0, g_pen = 0;
          CHECK(dm_bridge_take_input_with_gen_for_link(bridge, lan_link->link_id,
                                                       &out_ev, 1, &g_in) == 0);
          CHECK(dm_bridge_take_pen_input_with_gen_for_link(
                    bridge, lan_link->link_id, &out_pen, 1, &g_pen) == 0);
          CHECK(dm_bridge_is_lan_input_generation_valid(
                    bridge, lan_link->link_id, pre_gen) == 0);

          // R4 B1/M1/M2: Concurrent live input from dev_session + USB
          // plug/unplug + publish_authoritative_link_intent must NEVER deadlock,
          // must NEVER leak silenced-period input across USB unplug, and
          // dm_bridge_current_link_intent_for_link must reflect force_disable.
          {
            std::atomic<bool> stop_churn{false};
            std::thread churn([&]() {
              for (int i = 0; i < 40 && !stop_churn.load(); ++i) {
                deskmate::macos_bridge::notify_arbiter_usb_connected(bridge,
                                                                     usb_link);
                deskmate::macos_bridge::publish_authoritative_link_intent(
                    bridge, lan_link);
                deskmate::macos_bridge::notify_arbiter_usb_disconnected(
                    bridge, usb_link);
                deskmate::macos_bridge::publish_authoritative_link_intent(
                    bridge, lan_link);
              }
            });
            for (int i = 0; i < 40; ++i) {
              deskmate::protocol::InputEvent ev{};
              ev.kind = deskmate::protocol::InputKind::TouchMove;
              ev.x = 0.4F;
              ev.y = 0.6F;
              (void)dev_session.send_input(ev);
              dev_session.pump();
              (void)enc_io.flush_tx();
            }
            stop_churn.store(true);
            churn.join();
            // M1: silence -> live touch + pen input pumped while silenced -> unplug -> zero leak.
            deskmate::macos_bridge::notify_arbiter_usb_connected(bridge,
                                                                 usb_link);
            CHECK(lan_link->lan_silenced.load(std::memory_order_acquire));
            deskmate::protocol::InputEvent silenced_ev{};
            silenced_ev.kind = deskmate::protocol::InputKind::TouchMove;
            silenced_ev.x = 0.77F;
            silenced_ev.y = 0.88F;
            (void)dev_session.send_input(silenced_ev);
            deskmate::protocol::PenInputEvent silenced_pen{};
            silenced_pen.phase = deskmate::protocol::PenPhase::Move;
            silenced_pen.x = 0.33F;
            silenced_pen.y = 0.44F;
            (void)dev_session.send_pen_input(silenced_pen);
            for (int i = 0; i < 15; ++i) {
              dev_session.pump();
              (void)enc_io.flush_tx();
              std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            // M2: unplug -> authoritative state resumes to (1, 1) with matching gen;
            // even if a stale snapshot claims lanSilenced=true, authoritative query
            // wins. Non-silenced force_disable transitions (1, 1) -> (0, 0).
            deskmate::macos_bridge::notify_arbiter_usb_disconnected(bridge,
                                                                    usb_link);
            DMInputEvent leaked_ev{};
            DMPenInputEvent leaked_pen{};
            uint64_t leaked_gen = 0;
            CHECK(dm_bridge_take_input_with_gen_for_link(
                      bridge, lan_link->link_id, &leaked_ev, 1, &leaked_gen) ==
                  0);
            CHECK(dm_bridge_take_pen_input_with_gen_for_link(
                      bridge, lan_link->link_id, &leaked_pen, 1, &leaked_gen) ==
                  0);
            int32_t auth_cap = -1, auth_inp = -1;
            uint64_t auth_gen = 0;
            CHECK(dm_bridge_current_link_intent_for_link(
                      bridge, lan_link->link_id, &auth_cap, &auth_inp,
                      &auth_gen) == 1);
            CHECK(auth_cap == 1 && auth_inp == 1);
            const auto live_arb_gen =
                dm_bridge_arbiter_generation_for_link(bridge, lan_link->link_id);
            CHECK(live_arb_gen == auth_gen);
            CHECK(dm_bridge_is_lan_silenced_for_link(bridge, lan_link->link_id) ==
                  0);
            // Non-silenced force_disable (standby/teardown path) transitions (1,1) -> (0,0).
            deskmate::macos_bridge::publish_authoritative_link_intent(
                bridge, lan_link, /*force_disable=*/true);
            CHECK(dm_bridge_current_link_intent_for_link(
                      bridge, lan_link->link_id, &auth_cap, &auth_inp,
                      &auth_gen) == 1);
            CHECK(auth_cap == 0 && auth_inp == 0);
            // Re-publish normal state, then simulate arbiter bump without publish:
            // liveArbiterGen > liveIntentGen signals a stale intent callback.
            deskmate::macos_bridge::publish_authoritative_link_intent(
                bridge, lan_link);
            CHECK(dm_bridge_current_link_intent_for_link(
                      bridge, lan_link->link_id, &auth_cap, &auth_inp,
                      &auth_gen) == 1);
            CHECK(auth_cap == 1 && auth_inp == 1);
            {
              std::lock_guard lan_lock(bridge->lan_mutex);
              lan_link->arbiter_generation.fetch_add(1, std::memory_order_acq_rel);
            }
            CHECK(dm_bridge_arbiter_generation_for_link(bridge, lan_link->link_id) >
                  auth_gen);
            // Re-silence via USB takeover for the next block.
            deskmate::macos_bridge::notify_arbiter_usb_connected(bridge,
                                                                 usb_link);
          }

          // Live input and text-input packets sent by the silenced LAN peer must not fire callbacks.
          std::atomic<int> silenced_text_count{0};
          dm_bridge_set_link_text_input_callback(
              bridge,
              [](uint64_t, const char *, size_t, uint64_t, void *ctx) {
                static_cast<std::atomic<int> *>(ctx)->fetch_add(1);
              },
              &silenced_text_count);
          deskmate::protocol::InputEvent live_ev{};
          live_ev.kind = deskmate::protocol::InputKind::TouchMove;
          live_ev.x = 0.25F;
          live_ev.y = 0.25F;
          (void)dev_session.send_input(live_ev);
          CHECK(dev_session.peer_supports_text_input());
          // Resume LAN unconditionally to verify a live non-silenced text input
          // arrives while Streaming, then re-silence and verify silenced text is blocked.
          deskmate::macos_bridge::notify_arbiter_usb_disconnected(bridge,
                                                                  usb_link);
          if (dev_session.state() != deskmate::protocol::SessionState::Streaming) {
            const std::array<std::uint8_t, 5> kf = {0x00, 0x00, 0x00, 0x01, 0x65};
            CHECK(dm_bridge_submit_video_for_link(bridge, lan_link->link_id,
                                                  kf.data(), kf.size(), 99000U, 1) == 0);
            for (int i = 0;
                 i < 60 &&
                 dev_session.state() != deskmate::protocol::SessionState::Streaming;
                 ++i) {
              dev_session.pump();
              (void)enc_io.flush_tx();
              std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
          }
          CHECK(dev_session.state() == deskmate::protocol::SessionState::Streaming);
          // Non-silenced delivery check (runs unconditionally).
          CHECK(dev_session.send_text_input("live-ok").has_value());
          bool saw_live_text = false;
          for (int i = 0; i < 40 && !saw_live_text; ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            DMInputEvent ev_tmp{};
            int32_t is_tx = 0;
            char tx_buf[64]{};
            size_t tx_len = 0;
            uint64_t tx_gen = 0;
            while (dm_bridge_take_ordered_input_or_text_for_link(
                       bridge, lan_link->link_id, &ev_tmp, &is_tx, tx_buf,
                       sizeof(tx_buf), &tx_len, &tx_gen) == 1) {
              if (is_tx != 0 && std::string(tx_buf, tx_len) == "live-ok") {
                saw_live_text = true;
              }
            }
            if (!saw_live_text) {
              std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
          }
          CHECK(saw_live_text);
          // Reset callback counter before re-silencing (runs unconditionally).
          input_recorder.count.store(0);
          silenced_text_count.store(0);
          deskmate::macos_bridge::notify_arbiter_usb_connected(bridge,
                                                               usb_link);
          CHECK(dev_session.state() == deskmate::protocol::SessionState::Streaming);
          CHECK(dev_session.send_text_input("silenced-text").has_value());
          for (int i = 0; i < 20; ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          CHECK(input_recorder.count.load() == 0);
          CHECK(silenced_text_count.load() == 0);
          CHECK(dm_bridge_take_input_with_gen_for_link(bridge, lan_link->link_id,
                                                       &out_ev, 1, &g_in) == 0);
          dm_bridge_set_link_text_input_callback(bridge, nullptr, nullptr);
        }
        dm_bridge_set_link_input_callback(bridge, nullptr, nullptr);

        // Simulate USB unplug -> LAN must resume and re-dispatch capture/input intent (1, 1).
        intent_recorder.clear();
        deskmate::macos_bridge::notify_arbiter_usb_disconnected(bridge,
                                                                usb_link);
        CHECK(!lan_link->lan_silenced.load(std::memory_order_acquire));
        CHECK(lan_link->needs_keyframe.load(std::memory_order_acquire));
        CHECK(lan_link->last_dispatched_capture_intent.load() == 1);
        CHECK(lan_link->last_dispatched_input_intent.load() == 1);
        {
          const auto evs = intent_recorder.snapshot();
          bool saw_resume = false;
          for (const auto &ev : evs) {
            if (ev.link_id == lan_link->link_id && ev.capture == 1 &&
                ev.input == 1) {
              saw_resume = true;
            }
          }
          CHECK(saw_resume);
        }
      }
    }
  }
  dm_bridge_set_link_intent_callback(bridge, nullptr, nullptr);

  // 5. Clear trusted devices and stop LAN service.
  CHECK(dm_bridge_lan_clear_trusted_devices(bridge) == 0);
  status = take_cstr(dm_bridge_lan_status_json(bridge));
  CHECK(extract_json_int(status, "trustedCount") == 0);

  CHECK(dm_bridge_set_lan_enabled(bridge, 0) == 0);
  status = take_cstr(dm_bridge_lan_status_json(bridge));
  CHECK(status.find("\"running\":false") != std::string::npos);

  dm_bridge_stop(bridge);
  dm_bridge_destroy(bridge);
  std::remove(trust_path.c_str());

  test_arbiter_edge_cases();
  test_arbiter_usb_ip_priority();
  test_manual_transport_switch_and_disconnect_fallback();
  test_same_platform_prefix_merge_and_ambiguity_guard();
  test_delayed_client_hello_platform_merge();
  test_unready_usb_cannot_hold_lan_in_standby();
  test_generic_hdc_usb_alias_merge();
  test_same_model_usb_and_lan_devices_stay_independent();
  test_text_input_callback_and_silence_gating();
  test_ordered_text_and_key_fifo_delivery();
  test_media_recovery_and_diag_contracts();

  // P0 #05 regression: LAN revoke/clear must disconnect active links immediately
  // and return non-zero when persisting to disk fails (and succeed on retry).
  {
    namespace fs = std::filesystem;
    const fs::path dir =
        fs::temp_directory_path() /
        ("deskmate_macos_revoke_fail_" + std::to_string(getpid()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path trust_file = dir / "lan_trust.json";
    const fs::path backup_file = dir / "lan_trust.json.bak";
    {
      std::ofstream out(trust_file);
      out << "{\n"
          << "  \"version\": 2,\n"
          << "  \"host_ed25519_seed\": \"" << std::string(64, '2') << "\",\n"
          << "  \"trusted_devices\": [\n"
          << "    {\n"
          << "      \"fingerprint\": \"placeholder\",\n"
          << "      \"ed25519_public\": \"" << std::string(64, '4') << "\",\n"
          << "      \"device_name\": \"Test Tablet\",\n"
          << "      \"platform\": 2,\n"
          << "      \"last_seen_epoch_s\": 1700000001\n"
          << "    }\n"
          << "  ]\n"
          << "}\n";
    }

    DMBridge *fail_bridge = dm_bridge_create(nullptr);
    CHECK(fail_bridge != nullptr);
    dm_bridge_set_lan_test_config(fail_bridge, trust_file.c_str(), 0, 0, 0, 1,
                                  1000);
    CHECK(dm_bridge_lan_refresh_pairing(fail_bridge) == 0);
    std::string fp;
    {
      std::lock_guard lock(fail_bridge->lan_mutex);
      CHECK(fail_bridge->lan_identity_store.trusted_count() == 1);
      fp = fail_bridge->lan_identity_store.trusted_devices()[0].fingerprint;
    }
    CHECK(!fp.empty());

    deskmate::lan::LanPeerIdentity peer{};
    auto active_lan =
        make_test_lan_link(fail_bridge, 9001, "Test Tablet", fp, &peer);
    {
      std::lock_guard lock(fail_bridge->links_mutex);
      fail_bridge->links[active_lan->link_id] = active_lan;
    }

    // Replace trust file with directory so atomic rename fails deterministically.
    fs::rename(trust_file, backup_file, ec);
    CHECK(!ec);
    fs::create_directory(trust_file, ec);
    CHECK(!ec);

    CHECK(dm_bridge_lan_revoke_device(fail_bridge, fp.c_str()) != 0);
    CHECK(active_lan->disconnect_requested.load());
    {
      std::lock_guard lock(fail_bridge->lan_mutex);
      CHECK(fail_bridge->lan_identity_store.trusted_count() == 0);
    }
    // Retrying while still unwritable must continue returning error.
    CHECK(dm_bridge_lan_revoke_device(fail_bridge, fp.c_str()) != 0);

    // Restore file and verify retry persists cleanly.
    fs::remove(trust_file, ec);
    fs::rename(backup_file, trust_file, ec);
    CHECK(!ec);
    CHECK(dm_bridge_lan_revoke_device(fail_bridge, fp.c_str()) == 0);

    // clear_trusted_devices must also disconnect active links and report error.
    active_lan->disconnect_requested.store(false);
    fs::rename(trust_file, backup_file, ec);
    fs::create_directory(trust_file, ec);
    CHECK(dm_bridge_lan_clear_trusted_devices(fail_bridge) != 0);
    CHECK(active_lan->disconnect_requested.load());

    fs::remove(trust_file, ec);
    fs::rename(backup_file, trust_file, ec);
    CHECK(dm_bridge_lan_clear_trusted_devices(fail_bridge) == 0);

    {
      std::lock_guard lock(fail_bridge->links_mutex);
      fail_bridge->links.clear();
    }
    dm_bridge_stop(fail_bridge);
    dm_bridge_destroy(fail_bridge);
    fs::remove_all(dir, ec);
  }

  if (g_failures == 0) {
    std::cout << "lan_bridge_test: ALL PASSED\n";
  }
  return g_failures == 0 ? 0 : 1;
}
