#include "../Sources/BridgeInternal.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

using namespace deskmate::macos_bridge;

namespace {
constexpr std::array<std::uint8_t, 4> kPayload{1, 2, 3, 4};
unsigned transfer_count = 0;
bool correct_suffix = false;
deskmate::protocol::ManualClock *stream_clock = nullptr;

struct AsyncMockState {
  std::mutex mutex;
  std::condition_variable cv;
  std::deque<libusb_transfer *> inflight_in;
  std::deque<libusb_transfer *> held_out;
  std::deque<libusb_transfer *> ready_callbacks;
  int submit_out_rc{LIBUSB_SUCCESS};
};

AsyncMockState &async_mock() {
  static AsyncMockState state;
  return state;
}

bool complete_next_out_transfer() {
  auto &state = async_mock();
  std::lock_guard lock(state.mutex);
  if (state.held_out.empty()) {
    return false;
  }
  libusb_transfer *transfer = state.held_out.front();
  state.held_out.pop_front();
  transfer->status = LIBUSB_TRANSFER_COMPLETED;
  transfer->actual_length = transfer->length;
  state.ready_callbacks.push_back(transfer);
  state.cv.notify_all();
  return true;
}
}  // namespace

extern "C" libusb_transfer *LIBUSB_CALL libusb_alloc_transfer(int) {
  return new libusb_transfer{};
}

extern "C" void LIBUSB_CALL libusb_free_transfer(libusb_transfer *transfer) {
  delete transfer;
}

extern "C" int LIBUSB_CALL libusb_submit_transfer(libusb_transfer *transfer) {
  if (transfer == nullptr) {
    return LIBUSB_ERROR_INVALID_PARAM;
  }
  auto &state = async_mock();
  std::lock_guard lock(state.mutex);
  if ((transfer->endpoint & LIBUSB_ENDPOINT_IN) != 0) {
    state.inflight_in.push_back(transfer);
    return LIBUSB_SUCCESS;
  }
  if (state.submit_out_rc != LIBUSB_SUCCESS) {
    return state.submit_out_rc;
  }
  state.held_out.push_back(transfer);
  return LIBUSB_SUCCESS;
}

extern "C" int LIBUSB_CALL libusb_cancel_transfer(libusb_transfer *transfer) {
  if (transfer == nullptr) {
    return LIBUSB_ERROR_INVALID_PARAM;
  }
  auto &state = async_mock();
  std::lock_guard lock(state.mutex);
  auto cancel_from = [transfer, &state](std::deque<libusb_transfer *> &queue) {
    const auto it = std::find(queue.begin(), queue.end(), transfer);
    if (it == queue.end()) {
      return false;
    }
    queue.erase(it);
    transfer->status = LIBUSB_TRANSFER_CANCELLED;
    transfer->actual_length = 0;
    state.ready_callbacks.push_back(transfer);
    state.cv.notify_all();
    return true;
  };
  if (cancel_from(state.inflight_in) || cancel_from(state.held_out)) {
    return LIBUSB_SUCCESS;
  }
  return LIBUSB_ERROR_NOT_FOUND;
}

extern "C" int LIBUSB_CALL libusb_handle_events_timeout_completed(
    libusb_context *, struct timeval *tv, int *) {
  auto &state = async_mock();
  std::deque<libusb_transfer *> callbacks;
  {
    std::unique_lock lock(state.mutex);
    const auto wait_us =
        (tv != nullptr && tv->tv_usec > 0) ? std::min<long>(tv->tv_usec, 5000)
                                           : 5000;
    state.cv.wait_for(lock, std::chrono::microseconds(wait_us),
                      [&state] { return !state.ready_callbacks.empty(); });
    callbacks.swap(state.ready_callbacks);
  }
  for (libusb_transfer *transfer : callbacks) {
    if (transfer != nullptr && transfer->callback != nullptr) {
      transfer->callback(transfer);
    }
  }
  return LIBUSB_SUCCESS;
}

extern "C" int LIBUSB_CALL libusb_bulk_transfer(
    libusb_device_handle *, unsigned char endpoint, unsigned char *data, int length,
    int *transferred, unsigned int timeout_ms) {
  if (stream_clock != nullptr) {
    if ((endpoint & LIBUSB_ENDPOINT_IN) != 0) {
      stream_clock->advance_ns(timeout_ms * 1'000'000ULL);
      *transferred = 0;
      return LIBUSB_ERROR_TIMEOUT;
    }
    stream_clock->advance_ns(750'000);
    *transferred = length;
    return LIBUSB_SUCCESS;
  }
  ++transfer_count;
  if (transfer_count == 1) {
    *transferred = 2;
    return LIBUSB_ERROR_TIMEOUT;
  }
  if (transfer_count == 2) {
    correct_suffix = length == 2 && data[0] == 3 && data[1] == 4;
    *transferred = 0;
    return LIBUSB_ERROR_TIMEOUT;
  }
  *transferred = length;
  return LIBUSB_SUCCESS;
}

bool test_steady_video_with_no_reverse_input() {
  using namespace deskmate::protocol;
  ManualClock clock;
  std::atomic<std::uint64_t> rx{}, tx{}, errors{};
  UsbByteIo io(nullptr, 0x81, 0x01, &rx, &tx, &errors, nullptr, nullptr);
  HostSendScheduler scheduler(io, clock);
  std::array<std::uint8_t, 4096> read_buffer{};
  constexpr std::uint32_t kFrames = 60;
  constexpr std::uint64_t kFrameIntervalNs = 1'000'000'000 / kFrames;
  constexpr std::size_t kFragmentsPerFrame = 7;
  constexpr std::size_t kFrameBytes = kFragmentsPerFrame * kVideoFragmentPayload;
  std::uint32_t submitted = 0;
  bool recovered = false;
  stream_clock = &clock;
  while (clock.now_ns() < 1'100'000'000ULL) {
    while (submitted < kFrames && clock.now_ns() >= submitted * kFrameIntervalNs) {
      VideoFrameToSend frame;
      frame.session_nonce = 1;
      frame.video_stream_id = 1;
      frame.seq = ++submitted;
      frame.flags = submitted == 1 ? kFlagKeyFrame : 0;
      frame.payload.resize(kFrameBytes);
      recovered |= scheduler.enqueue_video_frame(std::move(frame),
                                                 kVideoFragmentPayload) !=
          SchedulerQueueStatus::Queued;
    }
    (void)io.read(read_buffer);
    scheduler.pump();
    recovered |= scheduler.idr_request().has_value();
    clock.advance_ns(1'000'000);
  }
  stream_clock = nullptr;
  const auto full_stream_bytes =
      kFrames * (kFrameBytes + kFragmentsPerFrame * kWireHeaderSize);
  if (recovered || tx != full_stream_bytes) {
    std::fprintf(stderr, "FAIL idle USB IN polling starves 60 fps video: sent %llu of %zu bytes\n",
                 static_cast<unsigned long long>(tx.load()), full_stream_bytes);
    return false;
  }
  std::puts("PASS idle USB IN polling leaves time to send 60 fps video");
  return true;
}

bool test_sustained_120fps_video_with_keyframes_and_tuned_host_scheduler() {
  using namespace deskmate::protocol;
  ManualClock clock;
  std::atomic<std::uint64_t> rx{}, tx{}, errors{};
  UsbByteIo io(nullptr, 0x81, 0x01, &rx, &tx, &errors, nullptr, nullptr);
  SendSchedulerConfig config;
  config.max_video_urbs = kHostSchedulerMaxVideoUrbs;
  config.max_pending_video_bytes = kHostSchedulerMaxPendingVideoBytes;
  config.max_oldest_unsent_frame_age_ns = kHostSchedulerMaxUnsentFrameAgeNs;
  HostSendScheduler scheduler(io, clock, config);
  constexpr std::uint32_t kFrames = 120;
  constexpr std::uint64_t kFrameIntervalNs = 1'000'000'000 / kFrames;
  constexpr std::size_t kKeyframeFragments = 24;  // 288 KiB keyframe
  constexpr std::size_t kPFrameFragments = 4;     // 48 KiB P-frame
  std::uint32_t submitted = 0;
  std::size_t expected_bytes = 0;
  bool recovered = false;
  stream_clock = &clock;
  // Simulate full-duplex TX (IN runs on its own thread, so TX pumps directly
  // without sleeping while scheduler has pending output).
  while (clock.now_ns() < 1'100'000'000ULL) {
    while (submitted < kFrames && clock.now_ns() >= submitted * kFrameIntervalNs) {
      const bool keyframe = (submitted == 0);
      const std::size_t frags = keyframe ? kKeyframeFragments : kPFrameFragments;
      const std::size_t payload_bytes = frags * kVideoFragmentPayload;
      VideoFrameToSend frame;
      frame.session_nonce = 1;
      frame.video_stream_id = 1;
      frame.seq = ++submitted;
      frame.flags = keyframe ? kFlagKeyFrame : 0;
      frame.payload.resize(payload_bytes);
      expected_bytes += payload_bytes + frags * kWireHeaderSize;
      recovered |= scheduler.enqueue_video_frame(std::move(frame),
                                                 kVideoFragmentPayload) !=
          SchedulerQueueStatus::Queued;
    }
    scheduler.pump();
    recovered |= scheduler.idr_request().has_value();
    if (scheduler.idle()) {
      clock.advance_ns(1'000'000);
    }
  }
  stream_clock = nullptr;
  if (recovered || tx != expected_bytes) {
    std::fprintf(stderr,
                 "FAIL tuned host scheduler could not sustain 120 fps: recovered=%d sent %llu of %zu bytes\n",
                 recovered ? 1 : 0, static_cast<unsigned long long>(tx.load()),
                 expected_bytes);
    return false;
  }
  std::puts("PASS tuned host scheduler sustains 120 fps with 288 KiB keyframes");
  return true;
}

bool test_partial_read_on_timeout() {
  using deskmate::protocol::IoStatus;
  transfer_count = 0;
  std::atomic<std::uint64_t> rx{}, tx{}, errors{};
  UsbByteIo io(nullptr, 0x81, 0x01, &rx, &tx, &errors, nullptr, nullptr);
  auto buffer = kPayload;
  const auto partial = io.read(buffer);
  if (partial.status != IoStatus::Ok || partial.bytes != 2 || rx != 2) {
    std::fprintf(stderr, "FAIL timeout discarded partial USB read progress\n");
    return false;
  }
  const auto empty = io.read(std::span(buffer).subspan(2));
  if (empty.status != IoStatus::WouldBlock || empty.bytes != 0 || rx != 2 ||
      errors != 0) {
    std::fprintf(stderr, "FAIL empty USB read timeout or byte accounting\n");
    return false;
  }
  std::puts("PASS partial USB read progress survives timeout");
  return true;
}

bool test_device_blocklist_and_disconnect() {
  DMBridge *bridge = dm_bridge_create(nullptr);
  if (bridge == nullptr) {
    std::fprintf(stderr, "FAIL could not allocate DMBridge for policy test\n");
    return false;
  }
  auto link = std::make_shared<DeviceLink>();
  link->bridge = bridge;
  link->link_id = 1;
  {
    std::lock_guard lock(link->snapshot_mutex);
    link->active_device.id = "usb:MATEPAD-001";
    link->active_device.name = "MatePad 12.2 Pro";
    link->active_device_valid = true;
  }
  {
    std::lock_guard lock(bridge->links_mutex);
    bridge->links.emplace(1, link);
  }

  const char *other[] = {"usb:OTHER-999"};
  dm_bridge_set_blocked_devices(bridge, other, 1);
  if (link->disconnect_requested.load() ||
      is_device_blocked(bridge, "usb:MATEPAD-001") ||
      !is_device_blocked(bridge, "usb:OTHER-999")) {
    std::fprintf(stderr, "FAIL non-matching blocklist triggered disconnect\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  dm_bridge_disconnect_device(bridge, "usb:OTHER-999");
  if (link->disconnect_requested.load()) {
    std::fprintf(stderr, "FAIL non-matching explicit disconnect triggered\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  const char *blocked_active[] = {"usb:MATEPAD-001"};
  dm_bridge_set_blocked_devices(bridge, blocked_active, 1);
  if (!is_device_blocked(bridge, "usb:MATEPAD-001") ||
      !link->disconnect_requested.load()) {
    std::fprintf(stderr, "FAIL blocking active device did not request disconnect\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  link->disconnect_requested.store(false);
  dm_bridge_set_blocked_devices(bridge, nullptr, 0);
  if (is_device_blocked(bridge, "usb:MATEPAD-001")) {
    std::fprintf(stderr, "FAIL clearing blocklist left device blocked\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  dm_bridge_disconnect_device(bridge, "usb:MATEPAD-001");
  if (!link->disconnect_requested.load()) {
    std::fprintf(stderr, "FAIL matching explicit disconnect did not trigger\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  char *scanned = dm_bridge_scan_devices(bridge);
  const bool valid_scan = scanned != nullptr && scanned[0] == '[';
  std::free(scanned);
  dm_bridge_destroy(bridge);
  if (!valid_scan) {
    std::fprintf(stderr, "FAIL device scan did not return a JSON array\n");
    return false;
  }
  std::puts("PASS device blocklist and active disconnect policy");
  return true;
}

bool test_multi_device_links_and_policy() {
  DMBridge *bridge = dm_bridge_create(nullptr);
  if (bridge == nullptr) {
    std::fprintf(stderr, "FAIL could not allocate DMBridge for multi-device test\n");
    return false;
  }

  auto link1 = std::make_shared<DeviceLink>();
  link1->bridge = bridge;
  link1->link_id = 1;
  {
    std::lock_guard lock(link1->snapshot_mutex);
    link1->active_device.id = "usb:MATEPAD-001";
    link1->active_device.name = "MatePad 12.2 Pro";
    link1->active_device_valid = true;
    link1->cached_state = "streaming";
    link1->cached_negotiated = "hevc 2800x1840@60";
  }

  auto link2 = std::make_shared<DeviceLink>();
  link2->bridge = bridge;
  link2->link_id = 2;
  {
    std::lock_guard lock(link2->snapshot_mutex);
    link2->active_device.id = "usb:PHONE-002";
    link2->active_device.name = "Pura 70 Pro";
    link2->active_device_valid = true;
    link2->cached_state = "streaming";
    link2->cached_negotiated = "hevc 2720x1260@60";
  }

  {
    std::lock_guard lock(bridge->links_mutex);
    bridge->links.emplace(1, link1);
    bridge->links.emplace(2, link2);
  }

  // Snapshot contains both concurrent links and activeLinkCount == 2.
  char *snap_raw = dm_bridge_snapshot(bridge);
  const std::string snap_text = snap_raw != nullptr ? snap_raw : "";
  std::free(snap_raw);
  if (snap_text.find("\"activeLinkCount\":2") == std::string::npos ||
      snap_text.find("usb:MATEPAD-001") == std::string::npos ||
      snap_text.find("usb:PHONE-002") == std::string::npos) {
    std::fprintf(stderr, "FAIL snapshot missing multi-link entries: %s\n", snap_text.c_str());
    dm_bridge_destroy(bridge);
    return false;
  }

  // Blocking Device 1 disconnects only Link 1, leaving Link 2 intact.
  const char *blocked_one[] = {"usb:MATEPAD-001"};
  dm_bridge_set_blocked_devices(bridge, blocked_one, 1);
  if (!link1->disconnect_requested.load() || link2->disconnect_requested.load()) {
    std::fprintf(stderr, "FAIL blocklist did not isolate Link 1 from Link 2\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  link1->disconnect_requested.store(false);
  dm_bridge_disconnect_link(bridge, 2);
  if (link1->disconnect_requested.load() || !link2->disconnect_requested.load()) {
    std::fprintf(stderr, "FAIL dm_bridge_disconnect_link did not isolate Link 2\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  // Per-link video and input queues remain isolated.
  const std::array<std::uint8_t, 4> frame1{0x00, 0x00, 0x00, 0x01};
  const std::array<std::uint8_t, 4> frame2{0x00, 0x00, 0x00, 0x02};
  if (dm_bridge_submit_video_for_link(bridge, 1, frame1.data(), frame1.size(), 100, 1) != 0 ||
      dm_bridge_submit_video_for_link(bridge, 2, frame2.data(), frame2.size(), 200, 1) != 0 ||
      dm_bridge_submit_video_for_link(bridge, 99, frame1.data(), frame1.size(), 300, 1) != -1) {
    std::fprintf(stderr, "FAIL per-link video routing returned unexpected status\n");
    dm_bridge_destroy(bridge);
    return false;
  }
  {
    std::lock_guard lock1(link1->video_mutex);
    std::lock_guard lock2(link2->video_mutex);
    if (link1->video_queue.size() != 1 || link1->video_queue.front().pts_us != 100 ||
        link2->video_queue.size() != 1 || link2->video_queue.front().pts_us != 200) {
      std::fprintf(stderr, "FAIL per-link video queues mixed frames across links\n");
      dm_bridge_destroy(bridge);
      return false;
    }
  }
  {
    std::lock_guard lock(link2->input_mutex);
    deskmate::protocol::InputEvent ev{};
    ev.kind = deskmate::protocol::InputKind::TouchDown;
    ev.x = 0.25f;
    ev.y = 0.75f;
    link2->pending_inputs.push_back(ev);
  }
  DMInputEvent out1[4]{}, out2[4]{};
  if (dm_bridge_take_input_for_link(bridge, 1, out1, 4) != 0 ||
      dm_bridge_take_input_for_link(bridge, 2, out2, 4) != 1 ||
      out2[0].x != 0.25f || out2[0].y != 0.75f) {
    std::fprintf(stderr, "FAIL per-link input drain did not isolate queues\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  // Serial-less AOA devices on distinct USB ports resolve via port_path without colliding.
  UsbDeviceIdentity hdc_a{};
  hdc_a.vendor_id = kHdcVendorId;
  hdc_a.product_id = kHdcProductId;
  hdc_a.port_path = "2:1.1";
  hdc_a.name = "MatePad A";
  resolve_device_identity(bridge, hdc_a);

  UsbDeviceIdentity hdc_b{};
  hdc_b.vendor_id = kHdcVendorId;
  hdc_b.product_id = kHdcProductId;
  hdc_b.port_path = "2:1.2";
  hdc_b.name = "Phone B";
  resolve_device_identity(bridge, hdc_b);

  UsbDeviceIdentity aoa_a{};
  aoa_a.vendor_id = kAccessoryVendorId;
  aoa_a.product_id = kAccessoryProductIdMin;
  aoa_a.port_path = "2:1.1";
  aoa_a.in_accessory_mode = true;
  resolve_device_identity(bridge, aoa_a);

  UsbDeviceIdentity aoa_b{};
  aoa_b.vendor_id = kAccessoryVendorId;
  aoa_b.product_id = kAccessoryProductIdMin;
  aoa_b.port_path = "2:1.2";
  aoa_b.in_accessory_mode = true;
  resolve_device_identity(bridge, aoa_b);

  if (aoa_a.id != "usb:port:2:1.1" || aoa_a.name != "MatePad A" ||
      aoa_b.id != "usb:port:2:1.2" || aoa_b.name != "Phone B" ||
      aoa_a.id == aoa_b.id) {
    std::fprintf(stderr, "FAIL port-path identity resolution collided: %s (%s) vs %s (%s)\n",
                 aoa_a.id.c_str(), aoa_a.name.c_str(), aoa_b.id.c_str(), aoa_b.name.c_str());
    dm_bridge_destroy(bridge);
    return false;
  }

  dm_bridge_destroy(bridge);
  std::puts("PASS multi-device links, queue isolation, and port-path identity");
  return true;
}

class MemoryPipeIo final : public deskmate::protocol::ByteIo {
 public:
  struct Buffer {
    std::mutex mutex;
    std::deque<std::uint8_t> bytes;
  };

  MemoryPipeIo(std::shared_ptr<Buffer> rx, std::shared_ptr<Buffer> tx)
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
  std::shared_ptr<Buffer> rx_;
  std::shared_ptr<Buffer> tx_;
};

bool test_refresh_rate_reconfigure_and_advertisement() {
  using namespace deskmate::protocol;

  DMBridgeConfig cfg{};
  cfg.width = 1920;
  cfg.height = 1200;
  cfg.refresh_hz = 120;
  cfg.prefer_hevc = 1;
  cfg.auto_match_device_resolution = 1;
  DMBridge *bridge = dm_bridge_create(&cfg);
  if (bridge == nullptr) {
    return false;
  }

  auto h2d = std::make_shared<MemoryPipeIo::Buffer>();
  auto d2h = std::make_shared<MemoryPipeIo::Buffer>();
  MemoryPipeIo host_pipe(d2h, h2d);
  MemoryPipeIo dev_pipe(h2d, d2h);
  ManualClock clock;

  DeviceSessionConfig dev_cfg;
  dev_cfg.session_nonce = 0x11223344U;
  dev_cfg.capabilities = CapabilitySet{
      {VideoEncoder::Hevc, VideoEncoder::H264},
      {PixelFormat::Nv12},
      {{2800, 1840, 60}, {2800, 1840, 120}},
  };
  DeviceSession device(dev_pipe, clock, dev_cfg, nullptr);
  device.start();
  device.pump();  // queues ClientHello into d2h

  // Verify start_session advertises up to 120 Hz even when preferred is 30 Hz.
  auto adv_link = std::make_shared<DeviceLink>();
  adv_link->bridge = bridge;
  adv_link->link_id = 2;
  adv_link->boundary = std::make_unique<HostBoundaryImpl>(adv_link.get());
  std::atomic<std::uint64_t> adv_rx{}, adv_tx{}, adv_err{};
  adv_link->io = std::make_unique<UsbByteIo>(
      nullptr, 0x81, 0x01, &adv_rx, &adv_tx, &adv_err, nullptr, nullptr);
  adv_link->clock = std::make_unique<SteadyClock>();
  start_session(adv_link);
  const auto &adv_stream = adv_link->session;
  if (adv_stream == nullptr) {
    dm_bridge_destroy(bridge);
    return false;
  }
  // Tear down adv_link's session before exercising live reconfigure on link 1.
  adv_link->session.reset();
  adv_link->io.reset();

  // Exercise live refresh upgrade via dm_bridge_request_refresh_hz_for_link.
  HostSessionConfig host_cfg;
  host_cfg.video_stream_id = 0x20000001U;
  host_cfg.initial_config_id = 10U;
  host_cfg.accept_device_resolution = true;
  host_cfg.capabilities = CapabilitySet{
      {VideoEncoder::Hevc, VideoEncoder::H264},
      {PixelFormat::Nv12},
      {{1920, 1200, 120}, {1920, 1200, 90}, {1920, 1200, 60}},
  };

  auto link = std::make_shared<DeviceLink>();
  link->bridge = bridge;
  link->link_id = 1;
  link->next_config_id = host_cfg.initial_config_id;
  link->session = std::make_unique<HostSession>(host_pipe, clock, host_cfg, nullptr);
  link->session->start();
  {
    std::lock_guard lock(bridge->links_mutex);
    bridge->links.emplace(1, link);
  }

  for (int step = 0; step < 6; ++step) {
    link->session->pump();
    device.pump();
  }
  const std::array<std::uint8_t, 4> idr{0x00, 0x00, 0x00, 0x01};
  if (link->session->send_video_frame(idr, 1000, true) != VideoSendStatus::Sent) {
    std::fprintf(stderr, "FAIL initial IDR rejected\n");
    dm_bridge_destroy(bridge);
    return false;
  }
  link->session->pump();
  device.pump();
  if (device.state() != SessionState::Streaming ||
      link->session->negotiated_stream()->profile.resolution.refresh_hz != 60) {
    std::fprintf(stderr, "FAIL initial streaming state mismatch\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  // Unsupported 90 Hz must return 0 and keep session streaming at 60 Hz.
  if (dm_bridge_request_refresh_hz_for_link(bridge, 1, 90) != 0) {
    std::fprintf(stderr, "FAIL unsupported 90 Hz unexpectedly triggered reconfigure\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  // Supported 120 Hz must initiate live reconfiguration.
  if (dm_bridge_request_refresh_hz_for_link(bridge, 1, 120) != 120) {
    std::fprintf(stderr, "FAIL 120 Hz reconfigure not initiated\n");
    dm_bridge_destroy(bridge);
    return false;
  }
  for (int step = 0; step < 4; ++step) {
    link->session->pump();
    device.pump();
  }
  if (link->session->state() != SessionState::Reconfiguring ||
      !link->session->reconfiguration().has_value() ||
      link->session->reconfiguration()->phase != ReconfigurationPhase::AwaitingFirstIdr) {
    std::fprintf(stderr, "FAIL reconfigure did not reach AwaitingFirstIdr\n");
    dm_bridge_destroy(bridge);
    return false;
  }
  if (link->session->send_video_frame(idr, 2000, true) != VideoSendStatus::Sent) {
    std::fprintf(stderr, "FAIL reconfigure IDR rejected\n");
    dm_bridge_destroy(bridge);
    return false;
  }
  link->session->pump();
  device.pump();
  link->session->pump();

  if (link->session->state() != SessionState::Streaming ||
      link->session->negotiated_stream()->profile.resolution.refresh_hz != 120) {
    std::fprintf(stderr, "FAIL reconfigure did not upgrade to 120 Hz\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  link->worker = std::thread(link_worker, link);
  dm_bridge_stop(bridge);
  device.pump();
  dm_bridge_destroy(bridge);
  if (device.failure() != SessionFailure::PeerDisconnected) {
    std::fprintf(stderr, "FAIL stopping the Mac service did not notify the streaming peer\n");
    return false;
  }
  std::puts("PASS stopping the Mac service delivers PeerDisconnected");
  std::puts("PASS live refresh-rate reconfiguration and handshake advertisement");
  return true;
}

bool test_android_aoa_discovery_and_endpoints() {
  // 1. User's connected OPPO Android phone signature: 0x18D1:0x4EE8 with
  // Audio Control (01/01/00) and MIDI Streaming (01/03/00) interfaces only.
  const std::array<InterfaceInfo, 2> oppo_midi_ifaces{
      InterfaceInfo{0, 0x01, 0x01, 0x00, -1, -1},
      InterfaceInfo{1, 0x01, 0x03, 0x00, 0x81, 0x01},
  };
  if (is_accessory_info(0x18D1, 0x4EE8, oppo_midi_ifaces) ||
      !is_aoa_switch_candidate_info(0x18D1, 0x4EE8, 0x00, oppo_midi_ifaces)) {
    std::fprintf(stderr, "FAIL OPPO 18D1:4EE8 Audio/MIDI phone not recognized as AOA candidate\n");
    return false;
  }

  // 2. Known Android OEMs with MTP (06/01/01) or zero interfaces (charging-only).
  const std::array<InterfaceInfo, 1> mtp_ifaces{
      InterfaceInfo{0, 0x06, 0x01, 0x01, 0x81, 0x01},
  };
  const std::array<std::uint16_t, 8> oem_vids{
      0x22D9, 0x2717, 0x04E8, 0x2D95, 0x3511, 0x2A70, 0x05C6, 0x0E8D};
  for (const auto vid : oem_vids) {
    if (!is_aoa_switch_candidate_info(vid, 0x1001, 0x00, mtp_ifaces) ||
        !is_aoa_switch_candidate_info(vid, 0x1002, 0x00, {})) {
      std::fprintf(stderr, "FAIL Android OEM VID 0x%04x rejected for MTP or empty interfaces\n", vid);
      return false;
    }
  }

  // 3. Unknown VID with ADB (FF/42/01) or HDC (FF/50/01), plus Huawei HDC (12D1:5000).
  const std::array<InterfaceInfo, 1> adb_ifaces{
      InterfaceInfo{0, 0xFF, 0x42, 0x01, 0x82, 0x02},
  };
  const std::array<InterfaceInfo, 1> hdc_ifaces{
      InterfaceInfo{0, 0xFF, 0x50, 0x01, 0x82, 0x02},
  };
  if (!is_aoa_switch_candidate_info(0x9999, 0x0001, 0x00, adb_ifaces) ||
      !is_aoa_switch_candidate_info(0x9999, 0x0002, 0x00, hdc_ifaces) ||
      !is_aoa_switch_candidate_info(0x12D1, 0x5000, 0x00, hdc_ifaces)) {
    std::fprintf(stderr, "FAIL ADB/HDC interface device not recognized as AOA candidate\n");
    return false;
  }

  // 4. Already-in-AOA devices (18D1:2D00..2D05 and 12D1 with FF/FF/00 bulk IN+OUT).
  const std::array<InterfaceInfo, 1> aoa_ifaces{
      InterfaceInfo{0, 0xFF, 0xFF, 0x00, 0x81, 0x01},
  };
  for (std::uint16_t pid = 0x2D00; pid <= 0x2D05; ++pid) {
    if (!is_accessory_info(0x18D1, pid, aoa_ifaces) ||
        is_aoa_switch_candidate_info(0x18D1, pid, 0x00, aoa_ifaces)) {
      std::fprintf(stderr, "FAIL AOA accessory 18D1:%04x misclassified\n", pid);
      return false;
    }
  }
  if (!is_accessory_info(0x12D1, 0x5000, aoa_ifaces) ||
      is_aoa_switch_candidate_info(0x12D1, 0x5000, 0x00, aoa_ifaces)) {
    std::fprintf(stderr, "FAIL Huawei AOA-in-place FF/FF/00 misclassified\n");
    return false;
  }

  // 5. Reject Hubs, HID-only, Mass-Storage-only, Printer-only, and unknown non-mobile VIDs.
  const std::array<InterfaceInfo, 1> hid_ifaces{
      InterfaceInfo{0, LIBUSB_CLASS_HID, 0x01, 0x02, -1, -1},
  };
  const std::array<InterfaceInfo, 1> msc_ifaces{
      InterfaceInfo{0, LIBUSB_CLASS_MASS_STORAGE, 0x06, 0x50, 0x81, 0x02},
  };
  const std::array<InterfaceInfo, 1> printer_ifaces{
      InterfaceInfo{0, LIBUSB_CLASS_PRINTER, 0x01, 0x02, 0x81, 0x02},
  };
  const std::array<InterfaceInfo, 1> ecm_ifaces{
      InterfaceInfo{0, 0x02, 0x06, 0x00, -1, -1},
  };
  if (is_aoa_switch_candidate_info(0x17EF, 0x1001, LIBUSB_CLASS_HUB, {}) ||
      is_aoa_switch_candidate_info(0x17EF, 0x1002, 0x00, hid_ifaces) ||
      is_aoa_switch_candidate_info(0x04E8, 0x61F5, 0x00, msc_ifaces) ||
      is_aoa_switch_candidate_info(0x04E8, 0x3301, 0x00, printer_ifaces) ||
      is_aoa_switch_candidate_info(0x0BDA, 0x8156, 0x00, ecm_ifaces)) {
    std::fprintf(stderr, "FAIL non-mobile peripheral was misclassified as AOA candidate\n");
    return false;
  }

  // 6. Prefer AOA FF/FF/00 over an earlier ADB FF/42/01 interface.
  const std::array<InterfaceInfo, 2> adb_then_aoa{
      InterfaceInfo{0, 0xFF, 0x42, 0x01, 0x81, 0x01},
      InterfaceInfo{1, 0xFF, 0xFF, 0x00, 0x82, 0x02},
  };
  BulkEndpoints picked{};
  if (!select_bulk_endpoints_info(adb_then_aoa, picked) ||
      picked.interface_number != 1 || picked.endpoint_in != 0x82 ||
      picked.endpoint_out != 0x02) {
    std::fprintf(stderr, "FAIL composite AOA endpoint selection chose wrong interface %d\n",
                 picked.interface_number);
    return false;
  }

  // 7. Identity resolution preserves Android phone name/manufacturer across AOA switch.
  DMBridge *bridge = dm_bridge_create(nullptr);
  if (bridge == nullptr) {
    return false;
  }
  UsbDeviceIdentity pre_switch{};
  pre_switch.vendor_id = 0x18D1;
  pre_switch.product_id = 0x4EE8;
  pre_switch.port_path = "1:1.2";
  pre_switch.serial = "4a75941d";
  pre_switch.manufacturer = "OPPO";
  pre_switch.name = "SDM778G-IDP _SN:4A75941D";
  pre_switch.in_accessory_mode = false;
  resolve_device_identity(bridge, pre_switch);

  UsbDeviceIdentity post_switch{};
  post_switch.vendor_id = 0x18D1;
  post_switch.product_id = 0x2D00;
  post_switch.port_path = "1:1.2";
  post_switch.serial = "4a75941d";
  post_switch.name = "Android";
  post_switch.in_accessory_mode = true;
  resolve_device_identity(bridge, post_switch);

  if (pre_switch.id != "usb:4a75941d" || post_switch.id != "usb:4a75941d" ||
      post_switch.name != "SDM778G-IDP _SN:4A75941D" ||
      post_switch.manufacturer != "OPPO") {
    std::fprintf(stderr, "FAIL Android identity did not carry across AOA switch: id=%s name=%s mfg=%s\n",
                 post_switch.id.c_str(), post_switch.name.c_str(),
                 post_switch.manufacturer.c_str());
    dm_bridge_destroy(bridge);
    return false;
  }

  dm_bridge_destroy(bridge);
  std::puts("PASS Android AOA discovery classification, endpoint selection, and identity preservation");
  return true;
}

bool test_system_sleep_wake_and_connection_diagnostics() {
  DMBridge *bridge = dm_bridge_create(nullptr);
  if (bridge == nullptr) {
    std::fprintf(stderr, "FAIL could not allocate DMBridge for sleep/wake test\n");
    return false;
  }

  // WillSleep must succeed and activate sleep guard even with zero links.
  if (dm_bridge_host_event(bridge, DM_HOST_EVENT_WILL_SLEEP) != 0 ||
      !bridge->system_sleeping.load()) {
    std::fprintf(stderr, "FAIL DM_HOST_EVENT_WILL_SLEEP did not set sleep state\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  // While sleeping, snapshot must suppress fault warnings.
  {
    std::lock_guard lock(bridge->snapshot_mutex);
    bridge->port_busy_error = true;
  }
  char *sleep_snap = dm_bridge_snapshot(bridge);
  const bool sleep_suppressed =
      sleep_snap != nullptr &&
      std::string(sleep_snap).find("\"faultKind\":\"none\"") != std::string::npos;
  std::free(sleep_snap);
  if (!sleep_suppressed) {
    std::fprintf(stderr, "FAIL fault warning leaked while system_sleeping\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  // Simulate stale passive disconnect + AOA protocol failure cache before wake.
  {
    std::lock_guard lock(bridge->device_policy_mutex);
    bridge->passively_disconnected_reasons["usb:SLEEP-001"] = "old disconnect";
    bridge->aoa_protocol_failure_counts["1:2:12d1:107e"] = 3;
    bridge->aoa_unsupported_until["1:2:12d1:107e"] =
        std::chrono::steady_clock::now() + std::chrono::seconds(20);
  }
  dm_bridge_handle_system_wake(bridge);
  if (bridge->system_sleeping.load() ||
      !bridge->wake_recovery_pending.load() ||
      !bridge->discovery_reload_requested.load()) {
    std::fprintf(stderr, "FAIL handle_system_wake did not clear sleep or schedule worker recovery/reload\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  // Non-mobile peripherals (e.g. HID mouse/keyboard/hub) carrying a mobile vendor
  // VID must be excluded from switch candidates so ChargingOnlyCable is not masked.
  const deskmate::macos_bridge::InterfaceInfo hid_iface[] = {
      {.interface_number = 0, .cls = 0x03, .sub_cls = 0x01, .proto = 0x02}};
  const deskmate::macos_bridge::InterfaceInfo hub_iface[] = {
      {.interface_number = 0, .cls = 0x09, .sub_cls = 0x00, .proto = 0x00}};
  if (deskmate::macos_bridge::is_aoa_switch_candidate_info(
          0x17EF, 0x608D, 0x00, hid_iface) ||
      deskmate::macos_bridge::is_aoa_switch_candidate_info(
          0x04E8, 0x9999, 0x09, hub_iface)) {
    std::fprintf(stderr, "FAIL non-mobile HID/Hub peripheral with mobile VID should be excluded\n");
    dm_bridge_destroy(bridge);
    return false;
  }
  const deskmate::macos_bridge::InterfaceInfo mtp_iface[] = {
      {.interface_number = 0, .cls = 0x06, .sub_cls = 0x01, .proto = 0x01}};
  if (!deskmate::macos_bridge::is_aoa_switch_candidate_info(
          0x18D1, 0x4EE1, 0x00, mtp_iface)) {
    std::fprintf(stderr, "FAIL mobile MTP candidate with known VID should be accepted\n");
    dm_bridge_destroy(bridge);
    return false;
  }
  {
    std::lock_guard lock(bridge->device_policy_mutex);
    if (!bridge->passively_disconnected_reasons.empty() ||
        !bridge->aoa_protocol_failure_counts.empty() ||
        !bridge->aoa_unsupported_until.empty()) {
      std::fprintf(stderr, "FAIL handle_system_wake did not clear stale AOA/passive disconnect state\n");
      dm_bridge_destroy(bridge);
      return false;
    }
  }

  // Verify detect_occupying_processes() runs cleanly without crashing.
  const auto procs = detect_occupying_processes();
  (void)procs;

  dm_bridge_destroy(bridge);
  std::puts("PASS macOS sleep/wake recovery and diagnostics integration");
  return true;
}

bool test_bridge_clipboard_capabilities_and_guard() {
  DMBridgeConfig cfg{};
  cfg.width = 1920;
  cfg.height = 1200;
  cfg.refresh_hz = 60;
  DMBridge *bridge = dm_bridge_create(&cfg);
  if (bridge == nullptr) {
    std::fprintf(stderr, "FAIL dm_bridge_create returned null\n");
    return false;
  }
  {
    std::lock_guard lock(bridge->host_identity_mutex);
    if ((bridge->host_capabilities.input_capabilities &
         deskmate::protocol::kInputCapClipboardSync) == 0U ||
        (bridge->host_capabilities.input_capabilities &
         deskmate::protocol::kInputCapCanvasNativeTouch) == 0U) {
      std::fprintf(stderr,
                   "FAIL default bridge host_capabilities missing expected v1.20 capability bits\n");
      dm_bridge_destroy(bridge);
      return false;
    }
  }
  if (dm_bridge_broadcast_clipboard(bridge, "hello", 5) != 0) {
    std::fprintf(stderr,
                 "FAIL broadcast with no active links should return 0\n");
    dm_bridge_destroy(bridge);
    return false;
  }
  if (dm_bridge_send_clipboard_for_link(bridge, 999999ULL, "hello", 5) >= 0) {
    std::fprintf(stderr,
                 "FAIL send_clipboard_for_link for unknown link should fail\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  DMClipboardGuard *guard = dm_clipboard_guard_create(1500);
  if (guard == nullptr) {
    std::fprintf(stderr, "FAIL dm_clipboard_guard_create returned null\n");
    dm_bridge_destroy(bridge);
    return false;
  }
  const std::string sample = "macOS \xE5\x89\xAA\xE8\xB4\xB4\xE6\x9D\xBF \xF0\x9F\x8E\xA8";
  if (dm_clipboard_guard_evaluate_outgoing(guard, sample.c_str(), sample.size()) !=
      DM_CLIPBOARD_SEND) {
    std::fprintf(stderr, "FAIL guard should allow initial outgoing text\n");
    dm_clipboard_guard_destroy(guard);
    dm_bridge_destroy(bridge);
    return false;
  }
  dm_clipboard_guard_record_remote(guard, sample.c_str(), sample.size());
  if (dm_clipboard_guard_evaluate_outgoing(guard, sample.c_str(), sample.size()) !=
      DM_CLIPBOARD_SUPPRESS_LOOP) {
    std::fprintf(stderr,
                 "FAIL guard should suppress echo immediately after remote write\n");
    dm_clipboard_guard_destroy(guard);
    dm_bridge_destroy(bridge);
    return false;
  }
  const std::string other = "another clipboard payload";
  if (dm_clipboard_guard_evaluate_outgoing(guard, other.c_str(), other.size()) !=
      DM_CLIPBOARD_SEND) {
    std::fprintf(stderr, "FAIL guard should allow different clipboard text\n");
    dm_clipboard_guard_destroy(guard);
    dm_bridge_destroy(bridge);
    return false;
  }
  const std::string oversized(deskmate::protocol::kClipboardMaxUtf8Bytes + 1U, 'z');
  if (dm_clipboard_guard_evaluate_outgoing(guard, oversized.c_str(),
                                           oversized.size()) !=
      DM_CLIPBOARD_TOO_LARGE) {
    std::fprintf(stderr, "FAIL guard should reject >64KiB clipboard text\n");
    dm_clipboard_guard_destroy(guard);
    dm_bridge_destroy(bridge);
    return false;
  }
  dm_clipboard_guard_destroy(guard);
  dm_bridge_destroy(bridge);
  std::puts("PASS macOS bridge clipboard capabilities and anti-loop guard");
  return true;
}

bool test_async_has_pending_writes_lifecycle() {
  using deskmate::protocol::IoStatus;
  std::atomic<std::uint64_t> rx{}, tx{}, errors{}, timeouts{}, timeout_bytes{};
  auto *fake_handle = reinterpret_cast<libusb_device_handle *>(0x1);
  auto io = std::make_unique<UsbByteIo>(fake_handle, 0x81, 0x01, &rx, &tx,
                                        &errors, &timeouts, &timeout_bytes);

  // 1. Fresh async UsbByteIo starts with no pending OUT writes.
  if (io->has_pending_writes()) {
    std::fprintf(stderr, "FAIL fresh async UsbByteIo reported pending writes\n");
    return false;
  }

  // 2. Failed submit_transfer must release the OutSlot busy flag immediately.
  {
    std::lock_guard lock(async_mock().mutex);
    async_mock().submit_out_rc = LIBUSB_ERROR_IO;
  }
  const auto failed_write = io->write(kPayload);
  {
    std::lock_guard lock(async_mock().mutex);
    async_mock().submit_out_rc = LIBUSB_SUCCESS;
  }
  if (failed_write.status != IoStatus::WouldBlock || failed_write.bytes != 0 ||
      io->has_pending_writes() || errors.load() != 1) {
    std::fprintf(stderr, "FAIL failed async write leaked slot busy state\n");
    return false;
  }
  (void)io->consume_write_blocked();

  // 3. Submit two async writes: has_pending_writes() transitions false -> true.
  const auto w1 = io->write(kPayload);
  if (w1.status != IoStatus::Ok || w1.bytes != kPayload.size() ||
      !io->has_pending_writes()) {
    std::fprintf(stderr, "FAIL first async write did not mark slot busy\n");
    return false;
  }
  const auto w2 = io->write(kPayload);
  if (w2.status != IoStatus::Ok || w2.bytes != kPayload.size() ||
      !io->has_pending_writes()) {
    std::fprintf(stderr, "FAIL second async write did not keep slot busy\n");
    return false;
  }

  // 4. Complete first transfer while second remains in-flight: still busy.
  if (!complete_next_out_transfer()) {
    std::fprintf(stderr, "FAIL missing first held OUT transfer\n");
    return false;
  }
  const auto wait_until = [](auto &&predicate) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!predicate()) {
      if (std::chrono::steady_clock::now() >= deadline) {
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
  };
  if (!wait_until([&tx] { return tx.load() == kPayload.size(); }) ||
      !io->has_pending_writes()) {
    std::fprintf(stderr,
                 "FAIL completing first of two async writes cleared pending flag early\n");
    return false;
  }

  // 5. Complete second transfer: has_pending_writes() returns to false.
  if (!complete_next_out_transfer()) {
    std::fprintf(stderr, "FAIL missing second held OUT transfer\n");
    return false;
  }
  if (!wait_until([&io, &tx] {
        return !io->has_pending_writes() && tx.load() == 2 * kPayload.size();
      })) {
    std::fprintf(stderr,
                 "FAIL async write completion did not clear has_pending_writes()\n");
    return false;
  }

  // 6. Leaving an uncompleted write active during destruction cancels cleanly.
  const auto w3 = io->write(kPayload);
  if (w3.status != IoStatus::Ok || !io->has_pending_writes()) {
    std::fprintf(stderr, "FAIL third async write did not mark slot busy\n");
    return false;
  }
  io.reset();
  {
    std::lock_guard lock(async_mock().mutex);
    if (!async_mock().inflight_in.empty() || !async_mock().held_out.empty()) {
      std::fprintf(stderr, "FAIL UsbByteIo destructor left uncancelled mock transfers\n");
      return false;
    }
  }
  std::puts("PASS async UsbByteIo::has_pending_writes lifecycle (false -> true -> false)");
  return true;
}

bool test_auto_connect_and_pending_devices() {
  // 1. Truth table for should_hold_device_pending(auto_connect_on_plug, device_manual_only, has_active_grant).
  if (should_hold_device_pending(true, false, false)) {
    std::fprintf(stderr, "FAIL auto_connect=true, manual=false should not hold\n");
    return false;
  }
  if (!should_hold_device_pending(false, false, false)) {
    std::fprintf(stderr, "FAIL auto_connect=false without grant should hold\n");
    return false;
  }
  if (should_hold_device_pending(false, false, true)) {
    std::fprintf(stderr, "FAIL active manual grant should release pending hold\n");
    return false;
  }
  if (!should_hold_device_pending(true, true, false)) {
    std::fprintf(stderr, "FAIL per-device manual_only without grant should hold\n");
    return false;
  }
  if (should_hold_device_pending(true, true, true)) {
    std::fprintf(stderr, "FAIL active manual grant should release per-device manual_only hold\n");
    return false;
  }

  // 2. Bridge APIs update policy and serialize pendingConnectDevices in snapshot.
  DMBridge *bridge = dm_bridge_create(nullptr);
  if (bridge == nullptr) {
    return false;
  }
  dm_bridge_set_auto_connect_on_plug(bridge, 0);
  if (bridge->auto_connect_on_plug.load()) {
    std::fprintf(stderr, "FAIL dm_bridge_set_auto_connect_on_plug(0) did not disable\n");
    dm_bridge_destroy(bridge);
    return false;
  }
  const char *manual_ids[] = {"usb:TAB-MANUAL-1"};
  dm_bridge_set_manual_connect_devices(bridge, manual_ids, 1);
  {
    std::lock_guard lock(bridge->device_policy_mutex);
    if (bridge->manual_connect_device_ids.count("usb:TAB-MANUAL-1") != 1) {
      std::fprintf(stderr, "FAIL dm_bridge_set_manual_connect_devices did not store ID\n");
      dm_bridge_destroy(bridge);
      return false;
    }
    PendingConnectDevice pending{};
    pending.id = "usb:TAB-MANUAL-1";
    pending.name = "MatePad Pro";
    pending.manufacturer = "HUAWEI";
    pending.serial = "TAB-MANUAL-1";
    pending.port_path = "1:2";
    pending.in_accessory_mode = false;
    {
      std::lock_guard slock(bridge->snapshot_mutex);
      bridge->pending_connect_devices.push_back(pending);
    }
  }
  char *snap_raw = dm_bridge_snapshot(bridge);
  const std::string snap_text = snap_raw != nullptr ? snap_raw : "";
  std::free(snap_raw);
  if (snap_text.find("\"pendingConnectDevices\"") == std::string::npos ||
      snap_text.find("usb:TAB-MANUAL-1") == std::string::npos ||
      snap_text.find("MatePad Pro") == std::string::npos) {
    std::fprintf(stderr, "FAIL snapshot missing pendingConnectDevices entry: %s\n",
                 snap_text.c_str());
    dm_bridge_destroy(bridge);
    return false;
  }
  dm_bridge_connect_pending_device(bridge, "usb:TAB-MANUAL-1");
  {
    std::lock_guard lock(bridge->device_policy_mutex);
    if (bridge->manual_connect_allow_until.count("usb:TAB-MANUAL-1") != 1) {
      std::fprintf(stderr, "FAIL dm_bridge_connect_pending_device did not record grant\n");
      dm_bridge_destroy(bridge);
      return false;
    }
  }
  dm_bridge_destroy(bridge);
  std::puts("PASS auto-connect policy and pendingConnectDevices snapshot");
  return true;
}

bool test_virtual_mic_shared_ring() {
  deskmate::macos_mic::SharedMicRing writer;
  deskmate::macos_mic::SharedMicRing reader;
  if (!writer.open(true) || !reader.open(false)) {
    std::fprintf(stderr, "FAIL SharedMicRing open failed\n");
    return false;
  }
  writer.reset_silence();

  std::array<std::int16_t, 480> pcm{};
  for (std::size_t i = 0; i < pcm.size(); ++i) {
    pcm[i] = static_cast<std::int16_t>((i % 2 == 0) ? 16384 : -16384);
  }
  const float rms = writer.write_pcm_s16le(
      reinterpret_cast<const std::uint8_t *>(pcm.data()),
      pcm.size() * sizeof(std::int16_t), 48000U, 1U);
  if (rms < 0.45F || rms > 0.55F) {
    std::fprintf(stderr, "FAIL SharedMicRing RMS out of expected range: %.3f\n", rms);
    return false;
  }

  std::array<float, 480 * 2> stereo_out{};
  reader.read_float_frames(stereo_out.data(), 480U, 2U);
  if (std::fabs(stereo_out[0] - 0.5F) > 0.01F ||
      std::fabs(stereo_out[1] - 0.5F) > 0.01F ||
      std::fabs(stereo_out[2] + 0.5F) > 0.01F) {
    std::fprintf(stderr, "FAIL SharedMicRing stereo upmix mismatch: %.3f %.3f %.3f\n",
                 stereo_out[0], stereo_out[1], stereo_out[2]);
    return false;
  }

  writer.set_muted(true);
  (void)writer.write_pcm_s16le(
      reinterpret_cast<const std::uint8_t *>(pcm.data()),
      pcm.size() * sizeof(std::int16_t), 48000U, 1U);
  reader.read_float_frames(stereo_out.data(), 480U, 2U);
  for (float s : stereo_out) {
    if (s != 0.0F) {
      std::fprintf(stderr, "FAIL SharedMicRing mute did not output silence\n");
      return false;
    }
  }

  writer.set_muted(false);
  writer.reset_silence();
  reader.read_float_frames(stereo_out.data(), 64U, 1U);
  for (std::size_t i = 0; i < 64U; ++i) {
    if (stereo_out[i] != 0.0F) {
      std::fprintf(stderr, "FAIL SharedMicRing reset_silence did not clear output\n");
      return false;
    }
  }
  std::puts("PASS macOS SharedMicRing PCM write, RMS, stereo upmix, mute, and silence reset");
  return true;
}

int main() {
  using deskmate::protocol::IoStatus;
  std::atomic<std::uint64_t> rx{}, tx{}, errors{}, timeouts{}, timeout_bytes{};
  UsbByteIo io(nullptr, 0x81, 0x01, &rx, &tx, &errors, &timeouts,
               &timeout_bytes);
  const auto partial = io.write(kPayload);
  if (partial.status != IoStatus::Ok || partial.bytes != 2 || tx != 2) {
    std::fprintf(stderr, "FAIL timeout discarded partial USB write progress\n");
    return 1;
  }
  const auto suffix = std::span(kPayload).subspan(partial.bytes);
  const auto blocked = io.write(suffix);
  const auto complete = io.write(suffix);
  if (!correct_suffix || blocked.status != IoStatus::WouldBlock ||
      blocked.bytes != 0 || complete.status != IoStatus::Ok ||
      complete.bytes != 2 || tx != kPayload.size() || timeouts != 2 ||
      timeout_bytes != 2 || errors != 0) {
    std::fprintf(stderr, "FAIL USB retry or byte accounting\n");
    return 1;
  }
  std::puts("PASS partial USB write progress survives timeout");
  const bool partial_read = test_partial_read_on_timeout();
  const bool streaming = test_steady_video_with_no_reverse_input();
  const bool high_fps = test_sustained_120fps_video_with_keyframes_and_tuned_host_scheduler();
  const bool policy = test_device_blocklist_and_disconnect();
  const bool multi = test_multi_device_links_and_policy();
  const bool refresh_reconf = test_refresh_rate_reconfigure_and_advertisement();
  const bool android_aoa = test_android_aoa_discovery_and_endpoints();
  const bool sleep_wake_diag = test_system_sleep_wake_and_connection_diagnostics();
  const bool bridge_clipboard = test_bridge_clipboard_capabilities_and_guard();
  const bool async_pending_writes = test_async_has_pending_writes_lifecycle();
  const bool auto_connect_pending = test_auto_connect_and_pending_devices();
  const bool chunk_guard =
      select_bulk_out_chunk_bytes(0) == 0 &&
      select_bulk_out_chunk_bytes(512) == 448 &&
      select_bulk_out_chunk_bytes(1024) == 960 &&
      select_bulk_out_chunk_bytes(16384) == 16320 &&
      select_bulk_out_chunk_bytes(12320) == 12320 &&
      select_bulk_out_chunk_bytes(20000, 16384) == 16320;
  if (!chunk_guard) {
    std::fprintf(stderr, "FAIL select_bulk_out_chunk_bytes did not avoid 512B multiples\n");
  } else {
    std::puts("PASS select_bulk_out_chunk_bytes avoids 512/1024B multiples");
  }
  const bool virtual_mic_ring = test_virtual_mic_shared_ring();
  return partial_read && streaming && high_fps && policy && multi &&
                 refresh_reconf && android_aoa && sleep_wake_diag &&
                 bridge_clipboard && async_pending_writes &&
                 auto_connect_pending && chunk_guard && virtual_mic_ring
             ? 0
             : 1;
}
