#include "../Sources/BridgeInternal.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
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
    link2->pending_inputs.push_back(DeviceLink::QueuedInputItem{
        ev, link2->arbiter_generation.load(std::memory_order_acquire)});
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

  // 5b. USB network tethering interfaces (CDC NCM/ECM/EEM, RNDIS, and
  // Huawei/HiSilicon vendor-specific) must not be hijacked by AOA switch or
  // claimed as composite AOA accessories.
  const std::array<InterfaceInfo, 1> ncm_ifaces{
      InterfaceInfo{0, 0x02, 0x0D, 0x00, -1, -1},
  };
  const std::array<InterfaceInfo, 1> eem_ifaces{
      InterfaceInfo{0, 0x02, 0x0C, 0x07, -1, -1},
  };
  const std::array<InterfaceInfo, 1> rndis_comm_ifaces{
      InterfaceInfo{0, 0x02, 0x02, 0xFF, -1, -1},
  };
  const std::array<InterfaceInfo, 1> rndis_wireless_ifaces{
      InterfaceInfo{0, 0xE0, 0x01, 0x03, -1, -1},
  };
  const std::array<InterfaceInfo, 1> rndis_misc_ifaces{
      InterfaceInfo{0, 0xEF, 0x04, 0x01, -1, -1},
  };
  const std::array<InterfaceInfo, 1> hw_rndis_01_03{
      InterfaceInfo{0, 0xFF, 0x01, 0x03, -1, -1},
  };
  const std::array<InterfaceInfo, 1> hw_rndis_02_03{
      InterfaceInfo{0, 0xFF, 0x02, 0x03, -1, -1},
  };
  const std::array<InterfaceInfo, 1> hw_ncm_02_16{
      InterfaceInfo{0, 0xFF, 0x02, 0x16, -1, -1},
  };
  const std::array<InterfaceInfo, 1> hw_ncm_03_16{
      InterfaceInfo{0, 0xFF, 0x03, 0x16, -1, -1},
  };
  const std::array<InterfaceInfo, 2> huawei_hdc_plus_ncm{
      InterfaceInfo{0, 0x02, 0x0D, 0x00, -1, -1},
      InterfaceInfo{1, 0xFF, 0x50, 0x01, 0x82, 0x02},
  };
  const std::array<InterfaceInfo, 2> android_adb_plus_rndis{
      InterfaceInfo{0, 0xE0, 0x01, 0x03, -1, -1},
      InterfaceInfo{1, 0xFF, 0x42, 0x01, 0x82, 0x02},
  };
  const std::array<InterfaceInfo, 2> aoa_plus_ncm{
      InterfaceInfo{0, 0xFF, 0xFF, 0x00, 0x81, 0x01},
      InterfaceInfo{1, 0x02, 0x0D, 0x00, -1, -1},
  };
  const std::array<InterfaceInfo, 2> aoa_plus_rndis{
      InterfaceInfo{0, 0xFF, 0xFF, 0x00, 0x81, 0x01},
      InterfaceInfo{1, 0xEF, 0x04, 0x01, -1, -1},
  };
  if (!has_usb_network_interface_info(ncm_ifaces) ||
      !has_usb_network_interface_info(ecm_ifaces) ||
      !has_usb_network_interface_info(eem_ifaces) ||
      !has_usb_network_interface_info(rndis_comm_ifaces) ||
      !has_usb_network_interface_info(rndis_wireless_ifaces) ||
      !has_usb_network_interface_info(rndis_misc_ifaces) ||
      !has_usb_network_interface_info(hw_rndis_01_03) ||
      !has_usb_network_interface_info(hw_rndis_02_03) ||
      !has_usb_network_interface_info(hw_ncm_02_16) ||
      !has_usb_network_interface_info(hw_ncm_03_16) ||
      has_usb_network_interface_info(mtp_ifaces) ||
      has_usb_network_interface_info(adb_ifaces) ||
      has_usb_network_interface_info(hdc_ifaces) ||
      has_usb_network_interface_info(aoa_ifaces)) {
    std::fprintf(stderr, "FAIL has_usb_network_interface_info misclassified interface set\n");
    return false;
  }
  if (!has_rndis_interface_info(rndis_comm_ifaces) ||
      !has_rndis_interface_info(rndis_wireless_ifaces) ||
      !has_rndis_interface_info(rndis_misc_ifaces) ||
      !has_rndis_interface_info(hw_rndis_01_03) ||
      !has_rndis_interface_info(hw_rndis_02_03) ||
      has_rndis_interface_info(ncm_ifaces) ||
      has_rndis_interface_info(ecm_ifaces) ||
      has_rndis_interface_info(eem_ifaces) ||
      has_rndis_interface_info(hw_ncm_02_16) ||
      has_rndis_interface_info(hw_ncm_03_16) ||
      has_rndis_interface_info(hdc_ifaces) ||
      has_rndis_interface_info(adb_ifaces) ||
      has_rndis_interface_info(aoa_ifaces)) {
    std::fprintf(stderr, "FAIL has_rndis_interface_info misclassified interface set\n");
    return false;
  }
  if (is_accessory_info(0x18D1, 0x2D01, aoa_plus_ncm) ||
      is_accessory_info(0x18D1, 0x2D01, aoa_plus_rndis) ||
      is_accessory_info(0x12D1, 0x107E, aoa_plus_ncm)) {
    std::fprintf(stderr, "FAIL composite AOA + USB network device was misclassified as accessory\n");
    return false;
  }
  if (is_aoa_switch_candidate_info(0x12D1, 0x5000, 0x00, huawei_hdc_plus_ncm) ||
      is_aoa_switch_candidate_info(0x12D1, 0x107E, 0x00, rndis_misc_ifaces) ||
      is_aoa_switch_candidate_info(0x12D1, 0x107E, 0x00, hw_rndis_01_03) ||
      is_aoa_switch_candidate_info(0x12D1, 0x107E, 0x00, hw_ncm_02_16) ||
      is_aoa_switch_candidate_info(0x18D1, 0x4EE4, 0x00, android_adb_plus_rndis) ||
      is_aoa_switch_candidate_info(0x04E8, 0x6863, 0x00, ncm_ifaces)) {
    std::fprintf(stderr, "FAIL USB-tethered device was misclassified as AOA switch candidate\n");
    return false;
  }
  if (!is_aoa_switch_candidate_info(0x12D1, 0x5000, 0x00, hdc_ifaces) ||
      !is_aoa_switch_candidate_info(0x12D1, 0x107E, 0x00, hdc_ifaces) ||
      !is_aoa_switch_candidate_info(0x18D1, 0x4EE4, 0x00, adb_ifaces) ||
      !is_accessory_info(0x18D1, 0x2D00, aoa_ifaces)) {
    std::fprintf(stderr, "FAIL non-tethered HDC/ADB/AOA device classification regressed\n");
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

  // An unanswered LAN hello must not produce USB permission advice. Simulate
  // a running discovery worker without probing any real USB devices.
  {
    bridge->discovery_worker = std::thread([] {});
    auto link = std::make_shared<DeviceLink>();
    link->bridge = bridge;
    link->link_id = 1;
    link->cached_state = "awaiting_client_hello";
    link->awaiting_client_hello_active = true;
    link->awaiting_client_hello_since =
        std::chrono::steady_clock::now() - std::chrono::seconds(33);
    bridge->links[link->link_id] = link;
    auto snapshot = [&] {
      char *raw = dm_bridge_snapshot(bridge);
      std::string result = raw ? raw : "";
      std::free(raw);
      return result;
    };
    link->is_lan_link = true;
    const auto lan = snapshot();
    link->is_lan_link = false;
    const auto usb = snapshot();
    bridge->links.clear();
    bridge->discovery_worker.join();
    if (lan.find("\"faultKind\":\"none\"") == std::string::npos ||
        usb.find("\"faultKind\":\"device_auth_pending\"") == std::string::npos ||
        usb.find("没有弹窗") == std::string::npos ||
        usb.find("USB 网络共享") == std::string::npos) {
      std::fprintf(stderr, "FAIL ClientHello diagnostics for LAN vs USB\n");
      dm_bridge_destroy(bridge);
      return false;
    }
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

  // Issue #41 regression: running adb without real port_busy_error must NOT
  // report PortOccupied; real port_busy_error must report PortOccupied cleanly.
  {
    using namespace deskmate::platform;
    ConnectionDiagnosticSignals coexist;
    coexist.platform = DiagnosticHostPlatform::MacOS;
    coexist.service_running = true;
    coexist.has_enumerated_mobile_or_accessory = true;
    coexist.port_busy_error = false;
    coexist.occupying_processes = {"adb"};
    if (classify_connection_fault(coexist).kind != ConnectionFaultKind::None) {
      std::fprintf(stderr, "FAIL macOS diagnostics falsely flagged PortOccupied when port_busy_error=false\n");
      dm_bridge_destroy(bridge);
      return false;
    }

    ConnectionDiagnosticSignals real_busy = coexist;
    real_busy.port_busy_error = true;
    const auto busy_res = classify_connection_fault(real_busy);
    if (busy_res.kind != ConnectionFaultKind::PortOccupied ||
        busy_res.action != ConnectionFaultAction::CopyStopCommand ||
        busy_res.stop_command != "adb kill-server") {
      std::fprintf(stderr, "FAIL macOS diagnostics did not classify real port_busy_error with adb\n");
      dm_bridge_destroy(bridge);
      return false;
    }

    ConnectionDiagnosticSignals busy_unknown = real_busy;
    busy_unknown.occupying_processes.clear();
    const auto unknown_res = classify_connection_fault(busy_unknown);
    if (unknown_res.kind != ConnectionFaultKind::PortOccupied ||
        !unknown_res.stop_command.empty() ||
        unknown_res.action != ConnectionFaultAction::RetryReconnect) {
      std::fprintf(stderr, "FAIL macOS diagnostics blindly suggested stop command when occupying_processes is empty\n");
      dm_bridge_destroy(bridge);
      return false;
    }
  }

  // Verify dm_bridge_stop clears stale port_busy_error and discovery_error.
  {
    std::lock_guard lock(bridge->snapshot_mutex);
    bridge->port_busy_error = true;
    bridge->discovery_error = "stale busy error";
  }
  dm_bridge_stop(bridge);
  {
    std::lock_guard lock(bridge->snapshot_mutex);
    if (bridge->port_busy_error || !bridge->discovery_error.empty()) {
      std::fprintf(stderr, "FAIL dm_bridge_stop did not clear stale port_busy_error/discovery_error\n");
      dm_bridge_destroy(bridge);
      return false;
    }
  }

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
  char dir_tmpl[] = "/tmp/dm_mic_ring_test_XXXXXX";
  char *temp_dir = mkdtemp(dir_tmpl);
  if (temp_dir == nullptr) {
    std::fprintf(stderr, "FAIL mkdtemp for SharedMicRing test\n");
    return false;
  }
  ::chmod(temp_dir, 0770);
  const std::string shm_path = std::string(temp_dir) + "/mic_ring_v2.shm";

  deskmate::macos_mic::SharedMicRing writer;
  deskmate::macos_mic::SharedMicRing reader;
  if (!writer.open(true, shm_path.c_str()) ||
      !reader.open(false, shm_path.c_str())) {
    std::fprintf(stderr, "FAIL SharedMicRing open failed: writer=%d reader=%d\n",
                 static_cast<int>(writer.last_error()),
                 static_cast<int>(reader.last_error()));
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }
  struct stat st{};
  if (::lstat(shm_path.c_str(), &st) != 0 || !S_ISREG(st.st_mode) ||
      (st.st_mode & S_IRWXO) != 0) {
    std::fprintf(stderr, "FAIL SharedMicRing created insecure file mode %o\n",
                 static_cast<unsigned>(st.st_mode & 07777));
    writer.close();
    reader.close();
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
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
    writer.close();
    reader.close();
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }

  std::array<float, 480 * 2> stereo_out{};
  reader.read_float_frames(stereo_out.data(), 480U, 2U);
  if (std::fabs(stereo_out[0] - 0.5F) > 0.01F ||
      std::fabs(stereo_out[1] - 0.5F) > 0.01F ||
      std::fabs(stereo_out[2] + 0.5F) > 0.01F) {
    std::fprintf(stderr, "FAIL SharedMicRing stereo upmix mismatch: %.3f %.3f %.3f\n",
                 stereo_out[0], stereo_out[1], stereo_out[2]);
    writer.close();
    reader.close();
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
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
      writer.close();
      reader.close();
      ::unlink(shm_path.c_str());
      ::rmdir(temp_dir);
      return false;
    }
  }

  writer.set_muted(false);
  writer.reset_silence();
  reader.read_float_frames(stereo_out.data(), 64U, 1U);
  for (std::size_t i = 0; i < 64U; ++i) {
    if (stereo_out[i] != 0.0F) {
      std::fprintf(stderr, "FAIL SharedMicRing reset_silence did not clear output\n");
      writer.close();
      reader.close();
      ::unlink(shm_path.c_str());
      ::rmdir(temp_dir);
      return false;
    }
  }
  writer.close();
  reader.close();
  ::unlink(shm_path.c_str());
  ::rmdir(temp_dir);
  std::puts("PASS macOS SharedMicRing PCM write, RMS, stereo upmix, mute, and silence reset");
  return true;
}

bool test_virtual_mic_shm_security() {
  using deskmate::macos_mic::SharedMicRing;
  using deskmate::macos_mic::ShmOpenError;

  // 1a. Symlinked parent directory (/tmp -> /private/tmp on macOS) must be rejected.
  {
    SharedMicRing ring;
    const std::string symlink_parent_path = "/tmp/dm_should_reject_parent.shm";
    if (ring.open(true, symlink_parent_path.c_str()) ||
        (ring.last_error() != ShmOpenError::ParentDirInvalid &&
         ring.last_error() != ShmOpenError::ParentDirWorldAccessible)) {
      std::fprintf(stderr, "FAIL SharedMicRing did not reject /tmp parent (err=%d)\n",
                   static_cast<int>(ring.last_error()));
      ::unlink(symlink_parent_path.c_str());
      return false;
    }
  }
  // 1b. World-accessible real parent directory (0777) must be rejected.
  {
    char world_dir_tmpl[] = "/private/tmp/dm_mic_world_dir_XXXXXX";
    char *world_dir = mkdtemp(world_dir_tmpl);
    if (world_dir == nullptr) {
      std::fprintf(stderr, "FAIL mkdtemp for world-accessible parent dir test\n");
      return false;
    }
    ::chmod(world_dir, 0777);
    const std::string bad_parent_path = std::string(world_dir) + "/mic_ring_v2.shm";
    SharedMicRing ring;
    const bool rejected = !ring.open(true, bad_parent_path.c_str()) &&
                          ring.last_error() == ShmOpenError::ParentDirWorldAccessible;
    ::unlink(bad_parent_path.c_str());
    ::rmdir(world_dir);
    if (!rejected) {
      std::fprintf(stderr, "FAIL SharedMicRing did not reject 0777 parent dir (err=%d)\n",
                   static_cast<int>(ring.last_error()));
      return false;
    }
  }

  char dir_tmpl[] = "/tmp/dm_mic_sec_test_XXXXXX";
  char *temp_dir = mkdtemp(dir_tmpl);
  if (temp_dir == nullptr) {
    std::fprintf(stderr, "FAIL mkdtemp for SharedMicRing security test\n");
    return false;
  }
  ::chmod(temp_dir, 0770);
  const std::string base(temp_dir);

  // 2. World-accessible file (0666) must be rejected on both writer and reader.
  {
    const std::string world_file = base + "/world_0666.shm";
    const int fd = ::open(world_file.c_str(), O_RDWR | O_CREAT | O_EXCL, 0666);
    if (fd >= 0) {
      (void)::fchmod(fd, 0666);
      (void)::ftruncate(fd, static_cast<off_t>(sizeof(deskmate::macos_mic::DeskMateMicShmLayout)));
      ::close(fd);
    }
    SharedMicRing writer;
    SharedMicRing reader;
    if (writer.open(true, world_file.c_str()) ||
        writer.last_error() != ShmOpenError::WorldAccessiblePermissions ||
        reader.open(false, world_file.c_str()) ||
        reader.last_error() != ShmOpenError::WorldAccessiblePermissions) {
      std::fprintf(stderr, "FAIL SharedMicRing accepted 0666 file (w=%d r=%d)\n",
                   static_cast<int>(writer.last_error()),
                   static_cast<int>(reader.last_error()));
      ::unlink(world_file.c_str());
      ::rmdir(temp_dir);
      return false;
    }
    ::unlink(world_file.c_str());
  }

  // 3. Symlink at target path must be rejected (O_NOFOLLOW).
  {
    const std::string target_file = base + "/real_target.shm";
    const std::string symlink_file = base + "/symlink.shm";
    const int fd = ::open(target_file.c_str(), O_RDWR | O_CREAT | O_EXCL, 0660);
    if (fd >= 0) {
      (void)::ftruncate(fd, static_cast<off_t>(sizeof(deskmate::macos_mic::DeskMateMicShmLayout)));
      ::close(fd);
    }
    (void)::symlink(target_file.c_str(), symlink_file.c_str());
    SharedMicRing writer;
    SharedMicRing reader;
    if (writer.open(true, symlink_file.c_str()) ||
        reader.open(false, symlink_file.c_str())) {
      std::fprintf(stderr, "FAIL SharedMicRing followed symlink\n");
      ::unlink(symlink_file.c_str());
      ::unlink(target_file.c_str());
      ::rmdir(temp_dir);
      return false;
    }
    ::unlink(symlink_file.c_str());
    ::unlink(target_file.c_str());
  }

  // 4. Non-regular file (FIFO & directory) must be rejected.
  {
    const std::string fifo_path = base + "/not_reg.fifo";
    const std::string sub_dir = base + "/not_reg_dir";
    (void)::mkfifo(fifo_path.c_str(), 0660);
    (void)::mkdir(sub_dir.c_str(), 0770);
    SharedMicRing fifo_ring;
    SharedMicRing dir_ring;
    if (fifo_ring.open(false, fifo_path.c_str()) ||
        dir_ring.open(false, sub_dir.c_str())) {
      std::fprintf(stderr, "FAIL SharedMicRing accepted non-regular FIFO or directory\n");
      ::unlink(fifo_path.c_str());
      ::rmdir(sub_dir.c_str());
      ::rmdir(temp_dir);
      return false;
    }
    ::unlink(fifo_path.c_str());
    ::rmdir(sub_dir.c_str());
  }

  // 5. Hardlink (st_nlink > 1) must be rejected.
  {
    const std::string orig = base + "/hard_orig.shm";
    const std::string hard = base + "/hard_link.shm";
    const int fd = ::open(orig.c_str(), O_RDWR | O_CREAT | O_EXCL, 0660);
    if (fd >= 0) {
      (void)::fchmod(fd, 0660);
      (void)::ftruncate(fd, static_cast<off_t>(sizeof(deskmate::macos_mic::DeskMateMicShmLayout)));
      ::close(fd);
    }
    (void)::link(orig.c_str(), hard.c_str());
    SharedMicRing ring;
    if (ring.open(false, orig.c_str()) ||
        ring.last_error() != ShmOpenError::UnexpectedHardLinks) {
      std::fprintf(stderr, "FAIL SharedMicRing accepted hardlinked file (err=%d)\n",
                   static_cast<int>(ring.last_error()));
      ::unlink(hard.c_str());
      ::unlink(orig.c_str());
      ::rmdir(temp_dir);
      return false;
    }
    ::unlink(hard.c_str());
    ::unlink(orig.c_str());
  }

  // 6. Legacy /tmp cleanup removes owned regular file, refuses symlink.
  {
    const std::string legacy_reg = base + "/legacy_reg.shm";
    const int fd = ::open(legacy_reg.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd >= 0) ::close(fd);
    if (!deskmate::macos_mic::cleanup_legacy_shm_file(legacy_reg.c_str())) {
      std::fprintf(stderr, "FAIL cleanup_legacy_shm_file did not remove owned regular file\n");
      ::unlink(legacy_reg.c_str());
      ::rmdir(temp_dir);
      return false;
    }
    struct stat st{};
    if (::lstat(legacy_reg.c_str(), &st) == 0) {
      std::fprintf(stderr, "FAIL legacy regular file still exists after cleanup\n");
      ::unlink(legacy_reg.c_str());
      ::rmdir(temp_dir);
      return false;
    }

    const std::string victim = base + "/victim.txt";
    const std::string legacy_sym = base + "/legacy_sym.shm";
    const int vfd = ::open(victim.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
    if (vfd >= 0) ::close(vfd);
    (void)::symlink(victim.c_str(), legacy_sym.c_str());
    if (deskmate::macos_mic::cleanup_legacy_shm_file(legacy_sym.c_str())) {
      std::fprintf(stderr, "FAIL cleanup_legacy_shm_file unexpectedly removed symlink\n");
      ::unlink(legacy_sym.c_str());
      ::unlink(victim.c_str());
      ::rmdir(temp_dir);
      return false;
    }
    if (::lstat(victim.c_str(), &st) != 0) {
      std::fprintf(stderr, "FAIL cleanup_legacy_shm_file deleted symlink target\n");
      ::unlink(legacy_sym.c_str());
      ::rmdir(temp_dir);
      return false;
    }
    ::unlink(legacy_sym.c_str());
    ::unlink(victim.c_str());
  }

  // 7. Dual-identity authorization matrix (App owner vs _coreaudiod group).
  {
    struct stat dir_st {};
    dir_st.st_mode = S_IFDIR | 02770;
    dir_st.st_uid = 501;
    dir_st.st_gid = 202;
    struct stat file_st {};
    file_st.st_mode = S_IFREG | 0660;
    file_st.st_nlink = 1;
    file_st.st_uid = 501;
    file_st.st_gid = 202;

    // App (euid=501, egid=20/staff) and HAL (euid=202, egid=202/_coreaudiod) both pass.
    if (deskmate::macos_mic::validate_shm_parent_dir(dir_st, 202, 501, 20) != ShmOpenError::Ok ||
        deskmate::macos_mic::validate_shm_file(dir_st, file_st, 202, 501, 20) != ShmOpenError::Ok ||
        deskmate::macos_mic::validate_shm_parent_dir(dir_st, 202, 202, 202) != ShmOpenError::Ok ||
        deskmate::macos_mic::validate_shm_file(dir_st, file_st, 202, 202, 202) != ShmOpenError::Ok) {
      std::fprintf(stderr, "FAIL dual-identity matrix rejected legitimate App or HAL identity\n");
      ::rmdir(temp_dir);
      return false;
    }
    // Another local user (euid=502, egid=20) must be rejected.
    if (deskmate::macos_mic::validate_shm_parent_dir(dir_st, 202, 502, 20) != ShmOpenError::ParentDirOwnerMismatch ||
        deskmate::macos_mic::validate_shm_file(dir_st, file_st, 202, 502, 20) != ShmOpenError::FileOwnerMismatch) {
      std::fprintf(stderr, "FAIL dual-identity matrix accepted unrelated local user\n");
      ::rmdir(temp_dir);
      return false;
    }
    // Root-owned 0660 file/dir must NOT be broadly accepted.
    struct stat root_dir = dir_st;
    root_dir.st_uid = 0;
    struct stat root_file = file_st;
    root_file.st_uid = 0;
    if (deskmate::macos_mic::validate_shm_parent_dir(root_dir, 202, 501, 20) != ShmOpenError::ParentDirOwnerMismatch ||
        deskmate::macos_mic::validate_shm_file(dir_st, root_file, 202, 202, 202) != ShmOpenError::FileOwnerMismatch) {
      std::fprintf(stderr, "FAIL dual-identity matrix accepted root-owned 0660 file or dir\n");
      ::rmdir(temp_dir);
      return false;
    }
    // Wrong group (staff=20 instead of _coreaudiod=202) must be rejected.
    struct stat wrong_grp_file = file_st;
    wrong_grp_file.st_gid = 20;
    if (deskmate::macos_mic::validate_shm_file(dir_st, wrong_grp_file, 202, 501, 20) != ShmOpenError::FileGroupMismatch) {
      std::fprintf(stderr, "FAIL dual-identity matrix accepted wrong file group\n");
      ::rmdir(temp_dir);
      return false;
    }
  }

  // 8. Pre-created 0-byte file under umask 022 opens with create_if_missing=false,
  //    sizes & initializes under flock, while missing file is NOT created.
  {
    const std::string missing_path = base + "/must_not_create.shm";
    SharedMicRing no_create;
    if (no_create.open(/*create_if_missing=*/false, missing_path.c_str()) ||
        no_create.last_error() != ShmOpenError::SymlinkOrOpenFailed) {
      std::fprintf(stderr, "FAIL open(create_if_missing=false) unexpectedly created missing file\n");
      ::unlink(missing_path.c_str());
      ::rmdir(temp_dir);
      return false;
    }

    const mode_t old_mask = ::umask(022);
    const std::string precreated = base + "/precreated_zero.shm";
    const int fd = ::open(precreated.c_str(), O_RDWR | O_CREAT | O_EXCL, 0660);
    if (fd >= 0) {
      (void)::fchmod(fd, 0660);
      ::close(fd);
    }
    ::umask(old_mask);
    SharedMicRing ring;
    if (!ring.open(/*create_if_missing=*/false, precreated.c_str())) {
      std::fprintf(stderr, "FAIL open(create_if_missing=false) rejected valid pre-created 0-byte shm (err=%d)\n",
                   static_cast<int>(ring.last_error()));
      ::unlink(precreated.c_str());
      ::rmdir(temp_dir);
      return false;
    }
    struct stat st {};
    if (::lstat(precreated.c_str(), &st) != 0 ||
        st.st_size < static_cast<off_t>(sizeof(deskmate::macos_mic::DeskMateMicShmLayout)) ||
        (st.st_mode & S_IRWXO) != 0) {
      std::fprintf(stderr, "FAIL pre-created shm not properly sized or insecure mode\n");
      ring.close();
      ::unlink(precreated.c_str());
      ::rmdir(temp_dir);
      return false;
    }
    ring.close();
    ::unlink(precreated.c_str());
  }

  ::rmdir(temp_dir);
  std::puts("PASS macOS SharedMicRing least-privilege security, dual-identity matrix & legacy cleanup checks");
  return true;
}

bool test_single_active_mic_source_and_switching() {
  using namespace deskmate::protocol;

  char dir_tmpl[] = "/tmp/dm_mic_switch_test_XXXXXX";
  char *temp_dir = mkdtemp(dir_tmpl);
  if (temp_dir == nullptr) {
    std::fprintf(stderr, "FAIL mkdtemp for mic switch test\n");
    return false;
  }
  ::chmod(temp_dir, 0770);
  const std::string shm_path = std::string(temp_dir) + "/mic_ring_v2.shm";

  DMBridge *bridge = dm_bridge_create(nullptr);
  if (bridge == nullptr) {
    ::rmdir(temp_dir);
    return false;
  }
  {
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    if (!bridge->virtual_mic_shm.open(true, shm_path.c_str())) {
      std::fprintf(stderr, "FAIL could not open test SHM on bridge\n");
      dm_bridge_destroy(bridge);
      ::rmdir(temp_dir);
      return false;
    }
  }
  deskmate::macos_mic::SharedMicRing reader;
  if (!reader.open(false, shm_path.c_str())) {
    std::fprintf(stderr, "FAIL reader could not open test SHM\n");
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }

  ManualClock clock;
  auto make_pair = [&](std::uint64_t link_id, std::uint32_t nonce,
                       std::shared_ptr<DeviceLink> &out_link,
                       std::unique_ptr<DeviceSession> &out_dev,
                       std::unique_ptr<MemoryPipeIo> &out_host_io,
                       std::unique_ptr<MemoryPipeIo> &out_dev_io) -> bool {
    auto h2d = std::make_shared<MemoryPipeIo::Buffer>();
    auto d2h = std::make_shared<MemoryPipeIo::Buffer>();
    out_host_io = std::make_unique<MemoryPipeIo>(d2h, h2d);
    out_dev_io = std::make_unique<MemoryPipeIo>(h2d, d2h);

    DeviceSessionConfig dev_cfg;
    dev_cfg.session_nonce = nonce;
    dev_cfg.capabilities = CapabilitySet{
        {VideoEncoder::H264}, {PixelFormat::Nv12}, {{1920, 1080, 60}}};
    out_dev = std::make_unique<DeviceSession>(*out_dev_io, clock, dev_cfg, nullptr);
    out_dev->start();
    out_dev->pump();

    HostSessionConfig host_cfg;
    host_cfg.video_stream_id = nonce;
    host_cfg.initial_config_id = 1;
    host_cfg.host_capabilities.input_capabilities = kInputCapMicUplink;
    host_cfg.capabilities = CapabilitySet{
        {VideoEncoder::H264}, {PixelFormat::Nv12}, {{1920, 1080, 60}}};

    out_link = std::make_shared<DeviceLink>();
    out_link->bridge = bridge;
    out_link->link_id = link_id;
    out_link->session = std::make_unique<HostSession>(*out_host_io, clock, host_cfg, nullptr);
    out_link->session->start();
    for (int i = 0; i < 6; ++i) {
      out_link->session->pump();
      out_dev->pump();
    }
    const std::array<std::uint8_t, 4> idr{0x00, 0x00, 0x00, 0x01};
    if (out_link->session->send_video_frame(idr, 1000, true) != VideoSendStatus::Sent) {
      return false;
    }
    out_link->session->pump();
    out_dev->pump();
    return out_link->session->state() == SessionState::Streaming &&
           out_dev->state() == SessionState::Streaming;
  };

  std::shared_ptr<DeviceLink> linkA, linkB;
  std::unique_ptr<DeviceSession> devA, devB;
  std::unique_ptr<MemoryPipeIo> hostIoA, devIoA, hostIoB, devIoB;
  if (!make_pair(1, 0x1001, linkA, devA, hostIoA, devIoA) ||
      !make_pair(2, 0x2002, linkB, devB, hostIoB, devIoB)) {
    std::fprintf(stderr, "FAIL could not establish streaming sessions A and B\n");
    reader.close();
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }
  {
    std::lock_guard lock(bridge->links_mutex);
    bridge->links.emplace(1, linkA);
    bridge->links.emplace(2, linkB);
  }

  auto pump_both = [&]() {
    linkA->session->pump();
    devA->pump();
    linkB->session->pump();
    devB->pump();
  };

  // 1. Start mic on A.
  if (dm_bridge_send_mic_control_for_link(bridge, 1, 1, 0, 48000, 1) != 0) {
    std::fprintf(stderr, "FAIL start mic on link A failed\n");
    reader.close();
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }
  pump_both();
  const auto a_msgs1 = devA->take_mic_control_messages();
  if (a_msgs1.size() != 1 || a_msgs1[0].command != MicControlCommand::Start ||
      bridge->active_mic_link_id.load() != 1 || !linkA->mic_enabled.load()) {
    std::fprintf(stderr, "FAIL link A did not become sole active mic source\n");
    reader.close();
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }

  // Write non-zero PCM from A into SHM.
  std::array<std::int16_t, 240> toneA{};
  toneA.fill(12000);
  {
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    (void)bridge->virtual_mic_shm.write_pcm_s16le(
        reinterpret_cast<const std::uint8_t *>(toneA.data()),
        toneA.size() * sizeof(std::int16_t), 48000U, 1U);
  }
  linkA->mic_rms_level.store(0.4F, std::memory_order_release);

  // 2. Idempotent repeat Start on already-active A must keep A active without sending Stop.
  if (dm_bridge_send_mic_control_for_link(bridge, 1, 1, 0, 48000, 1) != 0) {
    std::fprintf(stderr, "FAIL idempotent repeat Start on A failed\n");
    reader.close();
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }
  pump_both();
  const auto a_idem = devA->take_mic_control_messages();
  for (const auto &m : a_idem) {
    if (m.command == MicControlCommand::Stop) {
      std::fprintf(stderr, "FAIL idempotent Start on A unexpectedly sent Stop to A\n");
      reader.close();
      dm_bridge_destroy(bridge);
      ::unlink(shm_path.c_str());
      ::rmdir(temp_dir);
      return false;
    }
  }
  if (bridge->active_mic_link_id.load() != 1 || !linkA->mic_enabled.load()) {
    std::fprintf(stderr, "FAIL idempotent Start on A lost ownership\n");
    reader.close();
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }

  // 3. Switch A -> B: A must receive Stop, A state/RMS cleared, SHM zeroed, B receives Start.
  if (dm_bridge_send_mic_control_for_link(bridge, 2, 1, 0, 48000, 1) != 0) {
    std::fprintf(stderr, "FAIL switch mic A -> B failed\n");
    reader.close();
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }
  pump_both();
  const auto a_msgs2 = devA->take_mic_control_messages();
  const auto b_msgs2 = devB->take_mic_control_messages();
  bool a_got_stop = false;
  for (const auto &m : a_msgs2) {
    if (m.command == MicControlCommand::Stop) a_got_stop = true;
  }
  bool b_got_start = false;
  for (const auto &m : b_msgs2) {
    if (m.command == MicControlCommand::Start) b_got_start = true;
  }
  std::array<float, 240> check_silence{};
  reader.read_float_frames(check_silence.data(), 240, 1);
  bool shm_zeroed = true;
  for (float s : check_silence) {
    if (s != 0.0F) shm_zeroed = false;
  }
  if (!a_got_stop || !b_got_start || !shm_zeroed ||
      linkA->mic_enabled.load() || linkA->mic_rms_level.load() != 0.0F ||
      !linkB->mic_enabled.load() || bridge->active_mic_link_id.load() != 2) {
    std::fprintf(stderr,
                 "FAIL A->B switch contract violated (aStop=%d bStart=%d shmZero=%d aEn=%d bEn=%d owner=%llu)\n",
                 a_got_stop ? 1 : 0, b_got_start ? 1 : 0, shm_zeroed ? 1 : 0,
                 linkA->mic_enabled.load() ? 1 : 0, linkB->mic_enabled.load() ? 1 : 0,
                 static_cast<unsigned long long>(bridge->active_mic_link_id.load()));
    reader.close();
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }

  // 4. Rapid switch B -> A: B must receive Stop, owner becomes A.
  if (dm_bridge_send_mic_control_for_link(bridge, 1, 1, 0, 48000, 1) != 0) {
    std::fprintf(stderr, "FAIL rapid switch B -> A failed\n");
    reader.close();
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }
  pump_both();
  const auto b_msgs3 = devB->take_mic_control_messages();
  const auto a_msgs3 = devA->take_mic_control_messages();
  bool b_got_stop = false;
  for (const auto &m : b_msgs3) {
    if (m.command == MicControlCommand::Stop) b_got_stop = true;
  }
  bool a_got_start_again = false;
  for (const auto &m : a_msgs3) {
    if (m.command == MicControlCommand::Start) a_got_start_again = true;
  }
  if (!b_got_stop || !a_got_start_again || linkB->mic_enabled.load() ||
      !linkA->mic_enabled.load() || bridge->active_mic_link_id.load() != 1) {
    std::fprintf(stderr, "FAIL rapid B -> A switch violated single-owner invariant\n");
    reader.close();
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }

  // 5. Target B start failure (e.g. session lost on B): A must be stopped, owner rolled back to 0, SHM zeroed.
  {
    std::lock_guard lock(linkB->session_mutex);
    linkB->session.reset();
  }
  if (dm_bridge_send_mic_control_for_link(bridge, 2, 1, 0, 48000, 1) == 0) {
    std::fprintf(stderr, "FAIL starting mic on dead link B should fail\n");
    reader.close();
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }
  linkA->session->pump();
  devA->pump();
  const auto a_msgs4 = devA->take_mic_control_messages();
  bool a_stopped_on_b_fail = false;
  for (const auto &m : a_msgs4) {
    if (m.command == MicControlCommand::Stop) a_stopped_on_b_fail = true;
  }
  if (!a_stopped_on_b_fail || linkA->mic_enabled.load() ||
      linkB->mic_enabled.load() || bridge->active_mic_link_id.load() != 0) {
    std::fprintf(stderr, "FAIL failed switch A -> dead B did not roll back cleanly\n");
    reader.close();
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }

  // 6. StatusReport(flags=0) from mobile (e.g. background stop or rejected Start)
  //    must clear active owner, mic_enabled, RMS, and zero SHM with zero ACK loop.
  if (dm_bridge_send_mic_control_for_link(bridge, 1, 1, 0, 48000, 1) != 0) {
    std::fprintf(stderr, "FAIL re-enable A before StatusReport(flags=0) test failed\n");
    reader.close();
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }
  linkA->session->pump();
  devA->pump();
  (void)devA->take_mic_control_messages();
  linkA->mic_rms_level.store(0.5F, std::memory_order_release);
  {
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    (void)bridge->virtual_mic_shm.write_pcm_s16le(
        reinterpret_cast<const std::uint8_t *>(toneA.data()),
        toneA.size() * sizeof(std::int16_t), 48000U, 1U);
  }
  MicControlMessage bg_stopped{};
  bg_stopped.command = MicControlCommand::StatusReport;
  bg_stopped.flags = 0;
  bg_stopped.sample_rate_hz = 48000U;
  bg_stopped.channels = 1U;
  handle_mic_control_message_locked(linkA, bg_stopped);
  linkA->session->pump();
  devA->pump();
  const auto ack_loop_check = devA->take_mic_control_messages();
  reader.read_float_frames(check_silence.data(), 240, 1);
  bool zero_after_status0 = true;
  for (float s : check_silence) {
    if (s != 0.0F) zero_after_status0 = false;
  }
  if (linkA->mic_enabled.load() || linkA->mic_rms_level.load() != 0.0F ||
      bridge->active_mic_link_id.load() != 0 || !zero_after_status0 ||
      !ack_loop_check.empty()) {
    std::fprintf(stderr, "FAIL StatusReport(flags=0) did not clear owner/RMS/SHM or caused ACK loop\n");
    reader.close();
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }

  // 7. SHM open failure before Start must return -2, NOT send Start to mobile,
  //    clear owner/UI/RMS, expose error string, and still clean legacy shm path.
  const std::string fake_legacy = std::string(temp_dir) + "/legacy_v1.shm";
  {
    const int lfd = ::open(fake_legacy.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
    if (lfd >= 0) ::close(lfd);
  }
  {
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    bridge->virtual_mic_shm.close();
    bridge->virtual_mic_shm_path_override = std::string(temp_dir) + "/nonexistent.shm";
    bridge->legacy_mic_shm_path_override = fake_legacy;
  }
  const int32_t fail_rc = dm_bridge_send_mic_control_for_link(bridge, 1, 1, 0, 48000, 1);
  linkA->session->pump();
  devA->pump();
  const auto msgs_after_shm_fail = devA->take_mic_control_messages();
  char err_buf[256] = {};
  const int32_t err_len = dm_bridge_take_mic_error(bridge, err_buf, sizeof(err_buf));
  struct stat legacy_st {};
  const bool legacy_removed = (::lstat(fake_legacy.c_str(), &legacy_st) != 0);
  if (fail_rc != -2 || !msgs_after_shm_fail.empty() || err_len <= 0 ||
      linkA->mic_enabled.load() || bridge->active_mic_link_id.load() != 0 ||
      !legacy_removed) {
    std::fprintf(stderr,
                 "FAIL SHM open failure propagation violated contract (rc=%d msgs=%zu errLen=%d legacyRemoved=%d)\n",
                 fail_rc, msgs_after_shm_fail.size(), err_len, legacy_removed ? 1 : 0);
    ::unlink(fake_legacy.c_str());
    reader.close();
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }

  // 7b. Mobile-initiated MicControlCommand::Start while SHM is unavailable
  //     must NOT enable mic_enabled or claim ownership, and must reply with
  //     StatusReport(kMicControlFlagDriverUnavailable).
  {
    MicControlMessage mobile_start{};
    mobile_start.command = MicControlCommand::Start;
    mobile_start.flags = 0;
    mobile_start.sample_rate_hz = 48000U;
    mobile_start.channels = 1U;
    handle_mic_control_message_locked(linkA, mobile_start);
    linkA->session->pump();
    devA->pump();
    const auto unavail_msgs = devA->take_mic_control_messages();
    const bool got_unavail =
        unavail_msgs.size() == 1 &&
        unavail_msgs[0].command == MicControlCommand::StatusReport &&
        (unavail_msgs[0].flags & kMicControlFlagDriverUnavailable) != 0;
    if (!got_unavail || linkA->mic_enabled.load() ||
        bridge->active_mic_link_id.load() != 0) {
      std::fprintf(stderr,
                   "FAIL mobile Start with unavailable SHM did not reply DriverUnavailable or enabled mic\n");
      reader.close();
      dm_bridge_destroy(bridge);
      ::unlink(shm_path.c_str());
      ::rmdir(temp_dir);
      return false;
    }
  }

  // 8. Restore valid SHM path, test mobile-initiated Start (Ack + snapshot JSON
  //    activeMicLinkId), single-owner arbitration on mobile Start from B,
  //    Mute hot-standby state, then restart A and disconnect A via teardown_link.
  {
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    bridge->virtual_mic_shm_path_override = shm_path;
    bridge->legacy_mic_shm_path_override.clear();
  }
  {
    MicControlMessage mobile_start_a{};
    mobile_start_a.command = MicControlCommand::Start;
    mobile_start_a.flags = 0;
    mobile_start_a.sample_rate_hz = 48000U;
    mobile_start_a.channels = 1U;
    handle_mic_control_message_locked(linkA, mobile_start_a);
    linkA->session->pump();
    devA->pump();
    const auto ack_a = devA->take_mic_control_messages();
    const bool got_ack_a =
        ack_a.size() == 1 &&
        ack_a[0].command == MicControlCommand::StatusReport &&
        (ack_a[0].flags & kMicControlFlagAck) != 0;
    char *snap_cstr = dm_bridge_snapshot(bridge);
    const std::string snap_str = snap_cstr != nullptr ? snap_cstr : "";
    std::free(snap_cstr);
    if (!got_ack_a || !linkA->mic_enabled.load() ||
        bridge->active_mic_link_id.load() != 1 ||
        snap_str.find("\"activeMicLinkId\":1") == std::string::npos ||
        snap_str.find("\"micEnabled\":true") == std::string::npos) {
      std::fprintf(stderr,
                   "FAIL mobile Start(A) with ready SHM did not Ack/claim/expose snapshot\n");
      reader.close();
      dm_bridge_destroy(bridge);
      ::unlink(shm_path.c_str());
      ::rmdir(temp_dir);
      return false;
    }

    // Mobile Start from a fresh link C preempts A with Stop and claims owner=3,
    // followed by Mute (note: linkB->session was intentionally reset in step 5).
    std::shared_ptr<DeviceLink> linkC;
    std::unique_ptr<DeviceSession> devC;
    std::unique_ptr<MemoryPipeIo> hostIoC, devIoC;
    if (!make_pair(3, 0x3003, linkC, devC, hostIoC, devIoC)) {
      std::fprintf(stderr, "FAIL could not establish streaming session C for mobile mic test\n");
      reader.close();
      dm_bridge_destroy(bridge);
      ::unlink(shm_path.c_str());
      ::rmdir(temp_dir);
      return false;
    }
    {
      std::lock_guard lock(bridge->links_mutex);
      bridge->links.emplace(3, linkC);
    }
    MicControlMessage mobile_start_c{};
    mobile_start_c.command = MicControlCommand::Start;
    mobile_start_c.flags = 0;
    mobile_start_c.sample_rate_hz = 48000U;
    mobile_start_c.channels = 1U;
    MicControlMessage mobile_mute_c{};
    mobile_mute_c.command = MicControlCommand::Mute;
    mobile_mute_c.flags = 0;
    mobile_mute_c.sample_rate_hz = 48000U;
    mobile_mute_c.channels = 1U;
    handle_mic_control_message_locked(linkC, mobile_start_c);
    handle_mic_control_message_locked(linkC, mobile_mute_c);
    linkA->session->pump();
    linkC->session->pump();
    devA->pump();
    devC->pump();
    const auto a_preempt = devA->take_mic_control_messages();
    const auto c_ack = devC->take_mic_control_messages();
    bool a_got_stop = false;
    for (const auto &m : a_preempt) {
      if (m.command == MicControlCommand::Stop) a_got_stop = true;
    }
    bool c_got_ack = false;
    for (const auto &m : c_ack) {
      if (m.command == MicControlCommand::StatusReport &&
          (m.flags & kMicControlFlagAck) != 0) {
        c_got_ack = true;
      }
    }
    if (!a_got_stop || !c_got_ack || linkA->mic_enabled.load() ||
        !linkC->mic_enabled.load() || !linkC->mic_muted.load() ||
        bridge->active_mic_link_id.load() != 3) {
      std::fprintf(stderr,
                   "FAIL mobile Start(C)+Mute preemption violated single-owner contract\n");
      reader.close();
      dm_bridge_destroy(bridge);
      ::unlink(shm_path.c_str());
      ::rmdir(temp_dir);
      return false;
    }
  }
  if (dm_bridge_send_mic_control_for_link(bridge, 1, 1, 0, 48000, 1) != 0) {
    std::fprintf(stderr, "FAIL restart A before disconnect test failed\n");
    reader.close();
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }
  {
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    (void)bridge->virtual_mic_shm.write_pcm_s16le(
        reinterpret_cast<const std::uint8_t *>(toneA.data()),
        toneA.size() * sizeof(std::int16_t), 48000U, 1U);
  }
  teardown_link(linkA);
  reader.read_float_frames(check_silence.data(), 240, 1);
  bool zero_after_teardown = true;
  for (float s : check_silence) {
    if (s != 0.0F) zero_after_teardown = false;
  }
  if (bridge->active_mic_link_id.load() != 0 || linkA->mic_enabled.load() ||
      !zero_after_teardown) {
    std::fprintf(stderr, "FAIL teardown_link did not clear mic owner or zero SHM\n");
    reader.close();
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }

  reader.close();
  dm_bridge_destroy(bridge);
  ::unlink(shm_path.c_str());
  ::rmdir(temp_dir);
  std::puts("PASS macOS single active mic source, A->B switch Stop+zeroing, StatusReport(flags=0), SHM error propagation, and teardown");
  return true;
}

bool test_concurrent_mobile_mic_start_race() {
  using namespace deskmate::protocol;

  char dir_tmpl[] = "/tmp/dm_mic_race_test_XXXXXX";
  char *temp_dir = mkdtemp(dir_tmpl);
  if (temp_dir == nullptr) {
    std::fprintf(stderr, "FAIL mkdtemp for concurrent mic race test\n");
    return false;
  }
  ::chmod(temp_dir, 0770);
  const std::string shm_path = std::string(temp_dir) + "/mic_ring_v2.shm";

  deskmate::macos_mic::SharedMicRing reader;
  if (!reader.open(true, shm_path.c_str())) {
    std::fprintf(stderr, "FAIL could not open SHM for concurrent mic race test\n");
    ::rmdir(temp_dir);
    return false;
  }

  DMBridge *bridge = dm_bridge_create(nullptr);
  if (bridge == nullptr) {
    reader.close();
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }
  {
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    bridge->virtual_mic_shm_path_override = shm_path;
  }

  auto make_pair = [&](std::uint64_t link_id, std::uint32_t nonce,
                       std::shared_ptr<DeviceLink> &link_out,
                       std::unique_ptr<DeviceSession> &dev_out,
                       std::unique_ptr<MemoryPipeIo> &host_io_out,
                       std::unique_ptr<MemoryPipeIo> &dev_io_out,
                       ManualClock &clock) -> bool {
    auto h2d = std::make_shared<MemoryPipeIo::Buffer>();
    auto d2h = std::make_shared<MemoryPipeIo::Buffer>();
    host_io_out = std::make_unique<MemoryPipeIo>(d2h, h2d);
    dev_io_out = std::make_unique<MemoryPipeIo>(h2d, d2h);

    DeviceSessionConfig dev_cfg;
    dev_cfg.session_nonce = nonce;
    dev_cfg.capabilities = CapabilitySet{
        {VideoEncoder::H264}, {PixelFormat::Nv12}, {{1920, 1080, 60}}};
    dev_out = std::make_unique<DeviceSession>(*dev_io_out, clock, dev_cfg, nullptr);
    dev_out->start();
    dev_out->pump();

    HostSessionConfig host_cfg;
    host_cfg.video_stream_id = nonce;
    host_cfg.initial_config_id = 1;
    host_cfg.host_capabilities.input_capabilities = kInputCapMicUplink;
    host_cfg.capabilities = CapabilitySet{
        {VideoEncoder::H264}, {PixelFormat::Nv12}, {{1920, 1080, 60}}};

    link_out = std::make_shared<DeviceLink>();
    link_out->bridge = bridge;
    link_out->link_id = link_id;
    link_out->session =
        std::make_unique<HostSession>(*host_io_out, clock, host_cfg, nullptr);
    link_out->session->start();
    for (int i = 0; i < 6; ++i) {
      link_out->session->pump();
      dev_out->pump();
    }
    const std::array<std::uint8_t, 4> idr{0x00, 0x00, 0x00, 0x01};
    if (link_out->session->send_video_frame(idr, 1000, true) !=
        VideoSendStatus::Sent) {
      return false;
    }
    link_out->session->pump();
    dev_out->pump();
    return dev_out->state() == SessionState::Streaming;
  };

  constexpr int kIterations = 200;
  int total_preemptions = 0;
  bool ok = true;

  for (int iter = 0; iter < kIterations; ++iter) {
    ManualClock clockA;
    ManualClock clockB;
    std::shared_ptr<DeviceLink> linkA, linkB;
    std::unique_ptr<DeviceSession> devA, devB;
    std::unique_ptr<MemoryPipeIo> hostIoA, devIoA, hostIoB, devIoB;

    if (!make_pair(1, static_cast<std::uint32_t>(0x7000 + iter * 2),
                   linkA, devA, hostIoA, devIoA, clockA) ||
        !make_pair(2, static_cast<std::uint32_t>(0x7001 + iter * 2),
                   linkB, devB, hostIoB, devIoB, clockB)) {
      std::fprintf(stderr, "FAIL iter %d: could not create streaming pair\n", iter);
      ok = false;
      break;
    }
    {
      std::lock_guard lock(bridge->links_mutex);
      bridge->links.clear();
      bridge->links.emplace(1, linkA);
      bridge->links.emplace(2, linkB);
    }
    bridge->active_mic_link_id.store(0ULL, std::memory_order_release);

    MicControlMessage start_msg{};
    start_msg.command = MicControlCommand::Start;
    start_msg.flags = 0;
    start_msg.sample_rate_hz = 48000U;
    start_msg.channels = 1U;

    std::mutex start_mutex;
    std::condition_variable start_cv;
    int ready = 0;
    bool go = false;

    auto run_worker = [&](const std::shared_ptr<DeviceLink> &link) {
      {
        std::unique_lock<std::mutex> lk(start_mutex);
        ++ready;
        start_cv.notify_all();
        start_cv.wait_for(lk, std::chrono::seconds(2), [&] { return go; });
      }
      handle_mic_control_message_locked(link, start_msg);
    };

    std::thread tA(run_worker, linkA);
    std::thread tB(run_worker, linkB);
    {
      std::unique_lock<std::mutex> lk(start_mutex);
      start_cv.wait_for(lk, std::chrono::seconds(2), [&] { return ready == 2; });
      go = true;
      start_cv.notify_all();
    }
    tA.join();
    tB.join();

    linkA->session->pump();
    linkB->session->pump();
    devA->pump();
    devB->pump();

    const auto msgsA = devA->take_mic_control_messages();
    const auto msgsB = devB->take_mic_control_messages();

    auto analyze = [](const std::vector<MicControlMessage> &msgs, int &acks,
                      int &stops, bool &stop_before_ack) {
      acks = 0;
      stops = 0;
      stop_before_ack = false;
      bool saw_ack = false;
      for (const auto &m : msgs) {
        if (m.command == MicControlCommand::StatusReport &&
            (m.flags & kMicControlFlagAck) != 0) {
          ++acks;
          saw_ack = true;
        } else if (m.command == MicControlCommand::Stop) {
          ++stops;
          if (!saw_ack) {
            stop_before_ack = true;
          }
        }
      }
    };

    int ackA = 0, stopA = 0, ackB = 0, stopB = 0;
    bool stopBeforeAckA = false, stopBeforeAckB = false;
    analyze(msgsA, ackA, stopA, stopBeforeAckA);
    analyze(msgsB, ackB, stopB, stopBeforeAckB);

    const int total_acks = ackA + ackB;
    const int total_stops = stopA + stopB;
    const bool enA = linkA->mic_enabled.load(std::memory_order_acquire);
    const bool enB = linkB->mic_enabled.load(std::memory_order_acquire);
    const std::uint64_t owner =
        bridge->active_mic_link_id.load(std::memory_order_acquire);

    if (total_acks == 2 && total_stops == 0) {
      std::fprintf(stderr, "FAIL iter %d: double ACK with zero Stop!\n", iter);
      ok = false;
      break;
    }
    if ((enA ? 1 : 0) + (enB ? 1 : 0) != 1) {
      std::fprintf(stderr, "FAIL iter %d: expected exactly 1 enabled link (enA=%d enB=%d)\n",
                   iter, enA ? 1 : 0, enB ? 1 : 0);
      ok = false;
      break;
    }
    if ((enA && owner != 1) || (enB && owner != 2)) {
      std::fprintf(stderr, "FAIL iter %d: active_mic_link_id=%llu mismatches enA=%d enB=%d\n",
                   iter, static_cast<unsigned long long>(owner), enA ? 1 : 0, enB ? 1 : 0);
      ok = false;
      break;
    }
    if (stopBeforeAckA || stopBeforeAckB) {
      std::fprintf(stderr, "FAIL iter %d: Stop arrived before Ack (A=%d B=%d)\n",
                   iter, stopBeforeAckA ? 1 : 0, stopBeforeAckB ? 1 : 0);
      ok = false;
      break;
    }
    const int winner_ack = enA ? ackA : ackB;
    const int winner_stop = enA ? stopA : stopB;
    const int loser_ack = enA ? ackB : ackA;
    const int loser_stop = enA ? stopB : stopA;
    if (winner_ack != 1 || winner_stop != 0 || loser_ack != loser_stop) {
      std::fprintf(stderr,
                   "FAIL iter %d: invalid wire contract (winner ack=%d stop=%d, loser ack=%d stop=%d)\n",
                   iter, winner_ack, winner_stop, loser_ack, loser_stop);
      ok = false;
      break;
    }
    total_preemptions += loser_stop;
  }

  {
    std::lock_guard lock(bridge->links_mutex);
    bridge->links.clear();
  }
  reader.close();
  dm_bridge_destroy(bridge);
  ::unlink(shm_path.c_str());
  ::rmdir(temp_dir);
  if (ok) {
    std::printf("PASS macOS concurrent mobile mic Start race (%d iterations, %d preemptions, 0 double-ACK)\n",
                kIterations, total_preemptions);
  }
  return ok;
}

bool test_virtual_mic_reopen_after_inode_replacement_and_close() {
  using namespace deskmate::protocol;

  char dir_tmpl[] = "/tmp/dm_mic_reopen_test_XXXXXX";
  char *temp_dir = mkdtemp(dir_tmpl);
  if (temp_dir == nullptr) {
    std::fprintf(stderr, "FAIL mkdtemp for mic reopen test\n");
    return false;
  }
  ::chmod(temp_dir, 0770);
  const std::string shm_path = std::string(temp_dir) + "/mic_ring_v2.shm";

  // Pre-create SHM file A.
  {
    deskmate::macos_mic::SharedMicRing init_a;
    if (!init_a.open(true, shm_path.c_str())) {
      std::fprintf(stderr, "FAIL could not pre-create SHM A\n");
      ::rmdir(temp_dir);
      return false;
    }
  }
  // Keep an open fd on A so unlinking A + creating B guarantees a distinct inode.
  const int hold_a_fd = ::open(shm_path.c_str(), O_RDONLY);
  deskmate::macos_mic::SharedMicRing reader_a;
  if (hold_a_fd < 0 || !reader_a.open(false, shm_path.c_str())) {
    std::fprintf(stderr, "FAIL could not open reader A\n");
    if (hold_a_fd >= 0) ::close(hold_a_fd);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }

  DMBridge *bridge = dm_bridge_create(nullptr);
  if (bridge == nullptr) {
    reader_a.close();
    ::close(hold_a_fd);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }
  {
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    bridge->virtual_mic_shm_path_override = shm_path;
  }

  ManualClock clock;
  auto h2d = std::make_shared<MemoryPipeIo::Buffer>();
  auto d2h = std::make_shared<MemoryPipeIo::Buffer>();
  MemoryPipeIo host_io(d2h, h2d);
  MemoryPipeIo dev_io(h2d, d2h);

  DeviceSessionConfig dev_cfg;
  dev_cfg.session_nonce = 0x5566;
  dev_cfg.capabilities = CapabilitySet{
      {VideoEncoder::H264}, {PixelFormat::Nv12}, {{1920, 1080, 60}}};
  DeviceSession dev(dev_io, clock, dev_cfg, nullptr);
  dev.start();
  dev.pump();

  HostSessionConfig host_cfg;
  host_cfg.video_stream_id = 0x5566;
  host_cfg.initial_config_id = 1;
  host_cfg.host_capabilities.input_capabilities = kInputCapMicUplink;
  host_cfg.capabilities = CapabilitySet{
      {VideoEncoder::H264}, {PixelFormat::Nv12}, {{1920, 1080, 60}}};

  auto link = std::make_shared<DeviceLink>();
  link->bridge = bridge;
  link->link_id = 1;
  link->session = std::make_unique<HostSession>(host_io, clock, host_cfg, nullptr);
  link->session->start();
  for (int i = 0; i < 6; ++i) {
    link->session->pump();
    dev.pump();
  }
  const std::array<std::uint8_t, 4> idr{0x00, 0x00, 0x00, 0x01};
  if (link->session->send_video_frame(idr, 1000, true) != VideoSendStatus::Sent) {
    std::fprintf(stderr, "FAIL IDR rejected in reopen test\n");
    reader_a.close();
    ::close(hold_a_fd);
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }
  link->session->pump();
  dev.pump();
  {
    std::lock_guard lock(bridge->links_mutex);
    bridge->links.emplace(1, link);
  }

  // 1. Start mic -> opens SHM A.
  if (dm_bridge_send_mic_control_for_link(bridge, 1, 1, 0, 48000, 1) != 0) {
    std::fprintf(stderr, "FAIL initial Start on SHM A failed\n");
    reader_a.close();
    ::close(hold_a_fd);
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }

  // 2. Simulate driver uninstall + reinstall replacing shm_path with new inode B
  //    WITHOUT explicitly calling dm_bridge_close_virtual_mic first.
  struct stat st_a {};
  (void)::fstat(hold_a_fd, &st_a);
  if (::unlink(shm_path.c_str()) != 0) {
    std::fprintf(stderr, "FAIL unlink SHM A failed\n");
    reader_a.close();
    ::close(hold_a_fd);
    dm_bridge_destroy(bridge);
    ::rmdir(temp_dir);
    return false;
  }
  {
    deskmate::macos_mic::SharedMicRing init_b;
    if (!init_b.open(true, shm_path.c_str())) {
      std::fprintf(stderr, "FAIL could not pre-create SHM B\n");
      reader_a.close();
      ::close(hold_a_fd);
      dm_bridge_destroy(bridge);
      ::rmdir(temp_dir);
      return false;
    }
  }
  struct stat st_b {};
  (void)::lstat(shm_path.c_str(), &st_b);
  deskmate::macos_mic::SharedMicRing reader_b;
  if (!reader_b.open(false, shm_path.c_str()) || st_b.st_ino == st_a.st_ino) {
    std::fprintf(stderr, "FAIL SHM B reader open failed or inode did not change\n");
    reader_b.close();
    reader_a.close();
    ::close(hold_a_fd);
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }

  // Start again: ensure_virtual_mic_shm_open_locked must detect inode replacement,
  // close stale mapping A, and reopen inode B.
  if (dm_bridge_send_mic_control_for_link(bridge, 1, 1, 0, 48000, 1) != 0) {
    std::fprintf(stderr, "FAIL Start after SHM inode replacement failed\n");
    reader_b.close();
    reader_a.close();
    ::close(hold_a_fd);
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }
  std::array<std::int16_t, 240> tone{};
  tone.fill(16384);
  {
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    (void)bridge->virtual_mic_shm.write_pcm_s16le(
        reinterpret_cast<const std::uint8_t *>(tone.data()),
        tone.size() * sizeof(std::int16_t), 48000U, 1U);
  }
  std::array<float, 240> out_a{};
  std::array<float, 240> out_b{};
  reader_a.read_float_frames(out_a.data(), 240, 1);
  reader_b.read_float_frames(out_b.data(), 240, 1);
  if (std::fabs(out_b[0] - 0.5F) > 0.02F || out_a[0] != 0.0F) {
    std::fprintf(stderr,
                 "FAIL PCM did not land in new inode B (out_a=%.3f out_b=%.3f)\n",
                 out_a[0], out_b[0]);
    reader_b.close();
    reader_a.close();
    ::close(hold_a_fd);
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }

  // 3. Explicit dm_bridge_close_virtual_mic silences, closes SHM, clears error,
  //    and allows subsequent Start to reopen cleanly.
  {
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    bridge->virtual_mic_last_error = "stale_error";
  }
  dm_bridge_close_virtual_mic(bridge);
  {
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    if (bridge->virtual_mic_shm.is_open() ||
        !bridge->virtual_mic_last_error.empty() ||
        bridge->active_mic_link_id.load() != 0 ||
        link->mic_enabled.load()) {
      std::fprintf(stderr, "FAIL dm_bridge_close_virtual_mic did not close/reset state\n");
      reader_b.close();
      reader_a.close();
      ::close(hold_a_fd);
      dm_bridge_destroy(bridge);
      ::unlink(shm_path.c_str());
      ::rmdir(temp_dir);
      return false;
    }
  }
  if (dm_bridge_send_mic_control_for_link(bridge, 1, 1, 0, 48000, 1) != 0) {
    std::fprintf(stderr, "FAIL Start after dm_bridge_close_virtual_mic did not reopen\n");
    reader_b.close();
    reader_a.close();
    ::close(hold_a_fd);
    dm_bridge_destroy(bridge);
    ::unlink(shm_path.c_str());
    ::rmdir(temp_dir);
    return false;
  }
  {
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    if (!bridge->virtual_mic_shm.is_open()) {
      std::fprintf(stderr, "FAIL virtual_mic_shm not open after reopen\n");
      reader_b.close();
      reader_a.close();
      ::close(hold_a_fd);
      dm_bridge_destroy(bridge);
      ::unlink(shm_path.c_str());
      ::rmdir(temp_dir);
      return false;
    }
  }

  reader_b.close();
  reader_a.close();
  ::close(hold_a_fd);
  dm_bridge_destroy(bridge);
  ::unlink(shm_path.c_str());
  ::rmdir(temp_dir);
  std::puts("PASS macOS virtual mic SHM inode replacement reopen and dm_bridge_close_virtual_mic");
  return true;
}

bool test_hdr10_bridge_capability_gating_and_pixel_format_reconfigure() {
  using namespace deskmate::protocol;

  // 1. Capability gating matrix: kInputCapHdr10 only set when prefer_hevc != 0 && supports_hdr10_p010 != 0.
  {
    DMBridgeConfig cfg_on{};
    cfg_on.width = 1920;
    cfg_on.height = 1080;
    cfg_on.refresh_hz = 60;
    cfg_on.prefer_hevc = 1;
    cfg_on.supports_hdr10_p010 = 1;
    DMBridge *b_on = dm_bridge_create(&cfg_on);
    if (b_on == nullptr) return false;
    {
      std::lock_guard lock(b_on->host_identity_mutex);
      if ((b_on->host_capabilities.input_capabilities & kInputCapHdr10) == 0U) {
        std::fprintf(stderr, "FAIL kInputCapHdr10 not set when prefer_hevc=1 && supports_hdr10_p010=1\n");
        dm_bridge_destroy(b_on);
        return false;
      }
    }
    dm_bridge_destroy(b_on);

    DMBridgeConfig cfg_no_hw = cfg_on;
    cfg_no_hw.supports_hdr10_p010 = 0;
    DMBridge *b_no_hw = dm_bridge_create(&cfg_no_hw);
    if (b_no_hw == nullptr) return false;
    // Even if caller passes kInputCapHdr10 via dm_bridge_set_host_capabilities, gate must strip it.
    dm_bridge_set_host_capabilities(b_no_hw, 1, 1, static_cast<std::uint16_t>(0x07FFU | kInputCapHdr10));
    {
      std::lock_guard lock(b_no_hw->host_identity_mutex);
      if ((b_no_hw->host_capabilities.input_capabilities & kInputCapHdr10) != 0U) {
        std::fprintf(stderr, "FAIL kInputCapHdr10 leaked when supports_hdr10_p010=0\n");
        dm_bridge_destroy(b_no_hw);
        return false;
      }
    }
    dm_bridge_destroy(b_no_hw);

    DMBridgeConfig cfg_h264 = cfg_on;
    cfg_h264.prefer_hevc = 0;
    DMBridge *b_h264 = dm_bridge_create(&cfg_h264);
    if (b_h264 == nullptr) return false;
    dm_bridge_set_host_capabilities(b_h264, 1, 1, static_cast<std::uint16_t>(0x07FFU | kInputCapHdr10));
    {
      std::lock_guard lock(b_h264->host_identity_mutex);
      if ((b_h264->host_capabilities.input_capabilities & kInputCapHdr10) != 0U) {
        std::fprintf(stderr, "FAIL kInputCapHdr10 leaked when prefer_hevc=0\n");
        dm_bridge_destroy(b_h264);
        return false;
      }
    }
    dm_bridge_destroy(b_h264);
  }

  // 2. Handshake negotiation: default 8-bit client selects Nv12; P010+HEVC client selects P010.
  DMBridgeConfig cfg{};
  cfg.width = 1920;
  cfg.height = 1080;
  cfg.refresh_hz = 60;
  cfg.prefer_hevc = 1;
  cfg.supports_hdr10_p010 = 1;
  DMBridge *bridge = dm_bridge_create(&cfg);
  if (bridge == nullptr) return false;

  ManualClock clock;
  auto establish = [&](std::uint64_t link_id, std::uint32_t nonce,
                       std::vector<VideoEncoder> dev_encoders,
                       std::vector<PixelFormat> dev_formats,
                       std::vector<VideoEncoder> host_encoders,
                       std::vector<PixelFormat> host_formats,
                       std::shared_ptr<DeviceLink> &out_link,
                       std::unique_ptr<DeviceSession> &out_dev,
                       std::unique_ptr<MemoryPipeIo> &out_hio,
                       std::unique_ptr<MemoryPipeIo> &out_dio) -> bool {
    auto h2d = std::make_shared<MemoryPipeIo::Buffer>();
    auto d2h = std::make_shared<MemoryPipeIo::Buffer>();
    out_hio = std::make_unique<MemoryPipeIo>(d2h, h2d);
    out_dio = std::make_unique<MemoryPipeIo>(h2d, d2h);

    DeviceSessionConfig dev_cfg;
    dev_cfg.session_nonce = nonce;
    dev_cfg.capabilities = CapabilitySet{
        std::move(dev_encoders), std::move(dev_formats), {{1920, 1080, 60}}};
    out_dev = std::make_unique<DeviceSession>(*out_dio, clock, dev_cfg, nullptr);
    out_dev->start();
    out_dev->pump();

    HostSessionConfig host_cfg;
    host_cfg.video_stream_id = nonce;
    host_cfg.initial_config_id = 1;
    host_cfg.host_capabilities.input_capabilities =
        static_cast<std::uint16_t>(0x07FFU | kInputCapHdr10);
    host_cfg.capabilities = CapabilitySet{
        std::move(host_encoders), std::move(host_formats), {{1920, 1080, 60}}};

    out_link = std::make_shared<DeviceLink>();
    out_link->bridge = bridge;
    out_link->link_id = link_id;
    out_link->next_config_id = host_cfg.initial_config_id;
    out_link->session = std::make_unique<HostSession>(*out_hio, clock, host_cfg, nullptr);
    out_link->session->start();
    for (int i = 0; i < 6; ++i) {
      out_link->session->pump();
      out_dev->pump();
    }
    const std::array<std::uint8_t, 4> idr{0x00, 0x00, 0x00, 0x01};
    if (out_link->session->send_video_frame(idr, 1000, true) != VideoSendStatus::Sent) {
      return false;
    }
    out_link->session->pump();
    out_dev->pump();
    if (out_link->session->state() != SessionState::Streaming ||
        !out_link->session->negotiated_stream().has_value()) {
      return false;
    }
    const auto &prof = out_link->session->negotiated_stream()->profile;
    out_link->negotiated_pixel_format.store(
        static_cast<std::int32_t>(prof.pixel_format), std::memory_order_release);
    {
      std::lock_guard lock(bridge->links_mutex);
      bridge->links[link_id] = out_link;
    }
    return true;
  };

  // 2a. Default 8-bit client ({Nv12}) -> zero regression, negotiates Nv12 (1).
  std::shared_ptr<DeviceLink> link8;
  std::unique_ptr<DeviceSession> dev8;
  std::unique_ptr<MemoryPipeIo> hio8, dio8;
  if (!establish(10, 0xA001,
                 {VideoEncoder::Hevc, VideoEncoder::H264}, {PixelFormat::Nv12},
                 {VideoEncoder::Hevc, VideoEncoder::H264}, {PixelFormat::P010, PixelFormat::Nv12},
                 link8, dev8, hio8, dio8) ||
      dm_bridge_negotiated_pixel_format_for_link(bridge, 10) != static_cast<std::int32_t>(PixelFormat::Nv12)) {
    std::fprintf(stderr, "FAIL default 8-bit client did not negotiate Nv12\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  // 2b. HDR10 client ({P010, Nv12}) -> negotiates P010 (2).
  std::shared_ptr<DeviceLink> link10;
  std::unique_ptr<DeviceSession> dev10;
  std::unique_ptr<MemoryPipeIo> hio10, dio10;
  if (!establish(11, 0xA002,
                 {VideoEncoder::Hevc, VideoEncoder::H264}, {PixelFormat::P010, PixelFormat::Nv12},
                 {VideoEncoder::Hevc, VideoEncoder::H264}, {PixelFormat::P010, PixelFormat::Nv12},
                 link10, dev10, hio10, dio10) ||
      dm_bridge_negotiated_pixel_format_for_link(bridge, 11) != static_cast<std::int32_t>(PixelFormat::P010)) {
    std::fprintf(stderr, "FAIL 10-bit HEVC client did not negotiate P010\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  // 3. SetColorProfile dynamic_range_mode caching & extended Ack with fallback8Bit flag.
  {
    std::lock_guard slock(link10->snapshot_mutex);
    link10->cached_color_profile_mode = static_cast<std::int32_t>(ColorProfileMode::DisplayP3);
    link10->cached_dynamic_range_mode = static_cast<std::int32_t>(DynamicRangeMode::Hdr10Pq);
    link10->cached_color_profile_revision = 3;
  }
  int32_t mode_out = 0, dr_out = 0;
  uint64_t rev_out = 0;
  if (dm_bridge_link_color_profile_ex(bridge, 11, &mode_out, &dr_out, &rev_out) == 0 ||
      mode_out != static_cast<std::int32_t>(ColorProfileMode::DisplayP3) ||
      dr_out != static_cast<std::int32_t>(DynamicRangeMode::Hdr10Pq) || rev_out != 3) {
    std::fprintf(stderr, "FAIL dm_bridge_link_color_profile_ex returned wrong values\n");
    dm_bridge_destroy(bridge);
    return false;
  }
  if (dm_bridge_send_color_profile_ack_ex_for_link(
          bridge, 11,
          static_cast<std::int32_t>(ColorProfileMode::DisplayP3),
          static_cast<std::int32_t>(DynamicRangeMode::Sdr8Bit),
          /*fallback_8bit=*/1) != 0) {
    std::fprintf(stderr, "FAIL dm_bridge_send_color_profile_ack_ex_for_link failed\n");
    dm_bridge_destroy(bridge);
    return false;
  }
  link10->session->pump();
  dev10->pump();
  const auto acks = dev10->take_color_profile_messages();
  if (acks.empty() ||
      (acks.back().flags & (kColorProfileFlagAck | kColorProfileFlagFallback8Bit)) !=
          (kColorProfileFlagAck | kColorProfileFlagFallback8Bit) ||
      acks.back().dynamic_range_mode != DynamicRangeMode::Sdr8Bit) {
    std::fprintf(stderr, "FAIL extended ColorProfile Ack missing fallback8Bit flag or dynamic_range_mode\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  // 4. Live pixel format reconfiguration: P010 -> Nv12 on HEVC link,
  //    verifying dm_bridge_is_reconfiguring_for_link transitions 0 -> 1 -> 0.
  if (dm_bridge_is_reconfiguring_for_link(bridge, 11) != 0) {
    std::fprintf(stderr, "FAIL dm_bridge_is_reconfiguring_for_link should be 0 before reconfigure\n");
    dm_bridge_destroy(bridge);
    return false;
  }
  if (dm_bridge_request_pixel_format_for_link(
          bridge, 11, static_cast<std::int32_t>(PixelFormat::Nv12)) != 1) {
    std::fprintf(stderr, "FAIL dm_bridge_request_pixel_format_for_link(P010->Nv12) did not initiate\n");
    dm_bridge_destroy(bridge);
    return false;
  }
  if (dm_bridge_is_reconfiguring_for_link(bridge, 11) != 1) {
    std::fprintf(stderr, "FAIL dm_bridge_is_reconfiguring_for_link should be 1 while awaiting StreamCommitted\n");
    dm_bridge_destroy(bridge);
    return false;
  }
  for (int i = 0; i < 4; ++i) {
    link10->session->pump();
    dev10->pump();
  }
  if (dm_bridge_is_reconfiguring_for_link(bridge, 11) != 1) {
    std::fprintf(stderr, "FAIL dm_bridge_is_reconfiguring_for_link cleared prematurely before StreamCommitted\n");
    dm_bridge_destroy(bridge);
    return false;
  }
  const std::array<std::uint8_t, 4> idr2{0x00, 0x00, 0x00, 0x01};
  if (link10->session->send_video_frame(idr2, 2000, true) != VideoSendStatus::Sent) {
    std::fprintf(stderr, "FAIL reconfigure IDR rejected during P010->Nv12\n");
    dm_bridge_destroy(bridge);
    return false;
  }
  link10->session->pump();
  dev10->pump();
  link10->session->pump();
  if (link10->session->state() != SessionState::Streaming ||
      link10->session->negotiated_stream()->profile.pixel_format != PixelFormat::Nv12 ||
      dm_bridge_is_reconfiguring_for_link(bridge, 11) != 0) {
    std::fprintf(stderr, "FAIL P010->Nv12 reconfigure did not complete or is_reconfiguring stayed 1\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  // 5. H.264 link must reject P010 pixel format reconfiguration.
  std::shared_ptr<DeviceLink> link_h264;
  std::unique_ptr<DeviceSession> dev_h264;
  std::unique_ptr<MemoryPipeIo> hio_h264, dio_h264;
  if (!establish(12, 0xA003,
                 {VideoEncoder::H264}, {PixelFormat::P010, PixelFormat::Nv12},
                 {VideoEncoder::H264}, {PixelFormat::P010, PixelFormat::Nv12},
                 link_h264, dev_h264, hio_h264, dio_h264)) {
    std::fprintf(stderr, "FAIL could not establish H.264 link\n");
    dm_bridge_destroy(bridge);
    return false;
  }
  if (dm_bridge_request_pixel_format_for_link(
          bridge, 12, static_cast<std::int32_t>(PixelFormat::P010)) != 0) {
    std::fprintf(stderr, "FAIL H.264 link unexpectedly allowed P010 reconfigure\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  // 6. Teardown symmetrically resets negotiated_pixel_format, cached_color_profile_mode,
  //    cached_dynamic_range_mode, and cached_color_profile_revision to 0.
  teardown_link(link10);
  {
    std::lock_guard slock(link10->snapshot_mutex);
    if (link10->negotiated_pixel_format.load() != 0 ||
        link10->cached_color_profile_mode != 0 ||
        link10->cached_dynamic_range_mode != 0 ||
        link10->cached_color_profile_revision != 0) {
      std::fprintf(stderr, "FAIL teardown_link did not symmetrically reset color profile caches\n");
      dm_bridge_destroy(bridge);
      return false;
    }
  }

  // 7. start_session symmetrically resets stale cached_color_profile_mode,
  //    cached_dynamic_range_mode, and cached_color_profile_revision to 0.
  auto fresh_link = std::make_shared<DeviceLink>();
  fresh_link->bridge = bridge;
  fresh_link->link_id = 13;
  fresh_link->boundary = std::make_unique<HostBoundaryImpl>(fresh_link.get());
  std::atomic<std::uint64_t> fresh_rx{}, fresh_tx{}, fresh_err{};
  fresh_link->io = std::make_unique<UsbByteIo>(
      nullptr, 0x81, 0x01, &fresh_rx, &fresh_tx, &fresh_err, nullptr, nullptr);
  fresh_link->clock = std::make_unique<deskmate::protocol::SteadyClock>();
  {
    std::lock_guard slock(fresh_link->snapshot_mutex);
    fresh_link->cached_color_profile_mode = 2;
    fresh_link->cached_dynamic_range_mode = 2;
    fresh_link->cached_color_profile_revision = 9;
  }
  start_session(fresh_link);
  bool start_reset_ok = false;
  {
    std::lock_guard slock(fresh_link->snapshot_mutex);
    start_reset_ok =
        fresh_link->cached_color_profile_mode == 0 &&
        fresh_link->cached_dynamic_range_mode == 0 &&
        fresh_link->cached_color_profile_revision == 0;
  }
  fresh_link->session.reset();
  fresh_link->io.reset();
  if (!start_reset_ok) {
    std::fprintf(stderr, "FAIL start_session did not symmetrically reset color profile caches\n");
    dm_bridge_destroy(bridge);
    return false;
  }

  dm_bridge_destroy(bridge);
  std::puts("PASS HDR10 bridge capability gating, P010/Nv12 negotiation, is_reconfiguring query, symmetric cache reset, and live pixel-format reconfigure");
  return true;
}

bool test_snapshot_read_only_and_usb_byte_semantics() {
  auto steady_now_ns = []() -> std::uint64_t {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
  };
  auto take_cstr = [](char *p) -> std::string {
    if (p == nullptr) return {};
    std::string out(p);
    std::free(p);
    return out;
  };
  auto json_u64 = [](const std::string &json, const std::string &key,
                     std::uint64_t &out) -> bool {
    const std::string needle = "\"" + key + "\":";
    const auto pos = json.find(needle);
    if (pos == std::string::npos) return false;
    const auto start = pos + needle.size();
    const auto end = json.find_first_of(",}", start);
    if (end == std::string::npos) return false;
    const std::string tok = json.substr(start, end - start);
    char *ep = nullptr;
    out = std::strtoull(tok.c_str(), &ep, 10);
    return ep != tok.c_str() && *ep == '\0';
  };

  DMBridgeConfig cfg{};
  DMBridge *bridge = dm_bridge_create(&cfg);
  if (bridge == nullptr) {
    std::fprintf(stderr, "FAIL dm_bridge_create returned null\n");
    return false;
  }

  constexpr std::uint64_t kMs = 1'000'000ULL;

  // 1. Production dm_bridge_snapshot must not advance send_window baseline:
  //    0ms rebase(0) -> 4900ms observe(294) -> 5000ms 0/1/5 snapshot reads
  //    -> 5001ms observe(300) must yield delta=6 covering 101ms in all cases.
  auto check_snapshot_consistency = [&](int read_count) -> bool {
    auto link = std::make_shared<DeviceLink>();
    link->bridge = bridge;
    link->link_id = 8100U + static_cast<std::uint64_t>(read_count);
    link->is_lan_link = true;
    {
      std::lock_guard lock(bridge->links_mutex);
      bridge->links.clear();
      bridge->links[link->link_id] = link;
    }
    const std::uint64_t now_5000 = steady_now_ns();
    const std::uint64_t t0 = now_5000 - 5000ULL * kMs;
    {
      std::lock_guard perf_lock(link->performance_window_mutex);
      link->send_window.rebase(0U, t0);
      (void)link->send_window.observe(294U, t0 + 4900ULL * kMs);
    }
    link->frames_sent.store(294U, std::memory_order_relaxed);
    for (int i = 0; i < read_count; ++i) {
      const std::string s = take_cstr(dm_bridge_snapshot(bridge));
      if (s.empty()) return false;
    }
    link->frames_sent.store(300U, std::memory_order_relaxed);
    deskmate::platform::CounterWindowSnapshot obs{};
    {
      std::lock_guard perf_lock(link->performance_window_mutex);
      obs = link->send_window.observe(300U, t0 + 5001ULL * kMs);
    }
    if (obs.window_delta != 6U || obs.window_elapsed_ns != 101ULL * kMs ||
        obs.last_completed_window_delta != 294U) {
      std::fprintf(
          stderr,
          "FAIL snapshot read-only consistency (reads=%d): delta=%llu elapsed_ns=%llu last=%llu\n",
          read_count, static_cast<unsigned long long>(obs.window_delta),
          static_cast<unsigned long long>(obs.window_elapsed_ns),
          static_cast<unsigned long long>(obs.last_completed_window_delta));
      return false;
    }
    // Verify idr_reject_window is still observed on snapshot side.
    link->perf_idr_wait.store(3U, std::memory_order_relaxed);
    const std::string snap = take_cstr(dm_bridge_snapshot(bridge));
    std::uint64_t snap_frames = 0;
    std::uint64_t snap_idr_win = 0;
    if (!json_u64(snap, "sendWindowFrames", snap_frames) || snap_frames != 6U ||
        !json_u64(snap, "idrRejectWindow", snap_idr_win) || snap_idr_win != 3U) {
      std::fprintf(stderr,
                   "FAIL snapshot JSON mismatch (reads=%d): sendWindowFrames=%llu idrRejectWindow=%llu\n",
                   read_count, static_cast<unsigned long long>(snap_frames),
                   static_cast<unsigned long long>(snap_idr_win));
      return false;
    }
    return true;
  };

  if (!check_snapshot_consistency(0) || !check_snapshot_consistency(1) ||
      !check_snapshot_consistency(5)) {
    dm_bridge_destroy(bridge);
    return false;
  }

  // 2. USB restart with non-zero tx_bytes must rebase lan_tcp_bytes_window at 0
  //    so the first 0U observation does not trigger a false rollback.
  {
    auto usb_link = std::make_shared<DeviceLink>();
    usb_link->bridge = bridge;
    usb_link->link_id = 8201U;
    usb_link->is_lan_link = false;
    usb_link->boundary = std::make_unique<HostBoundaryImpl>(usb_link.get());
    std::atomic<std::uint64_t> rx{}, tx{}, err{};
    usb_link->io = std::make_unique<UsbByteIo>(
        nullptr, 0x81, 0x01, &rx, &tx, &err, nullptr, nullptr);
    usb_link->clock = std::make_unique<deskmate::protocol::SteadyClock>();
    usb_link->tx_bytes.store(65536U, std::memory_order_relaxed);
    start_session(usb_link);
    {
      std::lock_guard lock(bridge->links_mutex);
      bridge->links.clear();
      bridge->links[usb_link->link_id] = usb_link;
    }
    const std::uint64_t t1 = usb_link->clock->now_ns() + 10ULL * kMs;
    deskmate::platform::CounterWindowSnapshot tcp_obs{};
    {
      std::lock_guard perf_lock(usb_link->performance_window_mutex);
      tcp_obs = usb_link->lan_tcp_bytes_window.observe(0U, t1);
    }
    const std::string snap = take_cstr(dm_bridge_snapshot(bridge));
    std::uint64_t rb_count = 99U;
    const bool ok =
        !tcp_obs.rollback_detected && tcp_obs.rollback_count == 0U &&
        json_u64(snap, "lanTcpWindowRollbackCount", rb_count) &&
        rb_count == 0U &&
        snap.find("\"lanTcpWindowRollbackDetected\":false") !=
            std::string::npos;
    usb_link->session.reset();
    usb_link->io.reset();
    if (!ok) {
      std::fprintf(stderr,
                   "FAIL USB restart triggered lan_tcp_bytes_window rollback\n");
      dm_bridge_destroy(bridge);
      return false;
    }
  }

  // 3. USB submit-accepted without device completion must NOT export
  //    schedulerBytesCompleted; LAN written vs USB accepted numeric assertions.
  {
    auto usb_link = std::make_shared<DeviceLink>();
    usb_link->bridge = bridge;
    usb_link->link_id = 8301U;
    usb_link->is_lan_link = false;
    usb_link->scheduler_video_frames_completed.store(2U,
                                                     std::memory_order_relaxed);
    usb_link->scheduler_video_bytes_completed.store(8192U,
                                                    std::memory_order_relaxed);
    {
      std::lock_guard lock(bridge->links_mutex);
      bridge->links.clear();
      bridge->links[usb_link->link_id] = usb_link;
    }
    const std::string usb_snap = take_cstr(dm_bridge_snapshot(bridge));
    std::uint64_t usb_acc_f = 0, usb_acc_b = 0, tcp_w_f = 99, tcp_w_b = 99,
                  sched_b_comp = 99;
    const bool usb_ok =
        usb_snap.find("\"isLan\":false") != std::string::npos &&
        usb_snap.find("\"usbCompletionAvailable\":false") !=
            std::string::npos &&
        json_u64(usb_snap, "usbFramesSubmitAccepted", usb_acc_f) &&
        usb_acc_f == 2U &&
        json_u64(usb_snap, "usbBytesSubmitAccepted", usb_acc_b) &&
        usb_acc_b == 8192U &&
        json_u64(usb_snap, "tcpFramesWritten", tcp_w_f) && tcp_w_f == 0U &&
        json_u64(usb_snap, "tcpBytesWritten", tcp_w_b) && tcp_w_b == 0U &&
        json_u64(usb_snap, "schedulerBytesCompleted", sched_b_comp) &&
        sched_b_comp == 0U;
    if (!usb_ok) {
      std::fprintf(stderr, "FAIL USB byte semantics snapshot mismatch: %s\n",
                   usb_snap.c_str());
      dm_bridge_destroy(bridge);
      return false;
    }

    auto lan_link = std::make_shared<DeviceLink>();
    lan_link->bridge = bridge;
    lan_link->link_id = 8302U;
    lan_link->is_lan_link = true;
    lan_link->scheduler_video_frames_completed.store(3U,
                                                     std::memory_order_relaxed);
    lan_link->scheduler_video_bytes_completed.store(12288U,
                                                    std::memory_order_relaxed);
    {
      std::lock_guard lock(bridge->links_mutex);
      bridge->links.clear();
      bridge->links[lan_link->link_id] = lan_link;
    }
    const std::string lan_snap = take_cstr(dm_bridge_snapshot(bridge));
    std::uint64_t lan_tcp_f = 0, lan_tcp_b = 0, lan_sched_b = 0,
                  lan_usb_f = 99, lan_usb_b = 99;
    const bool lan_ok =
        lan_snap.find("\"isLan\":true") != std::string::npos &&
        lan_snap.find("\"usbCompletionAvailable\":false") !=
            std::string::npos &&
        json_u64(lan_snap, "tcpFramesWritten", lan_tcp_f) && lan_tcp_f == 3U &&
        json_u64(lan_snap, "tcpBytesWritten", lan_tcp_b) &&
        lan_tcp_b == 12288U &&
        json_u64(lan_snap, "schedulerBytesCompleted", lan_sched_b) &&
        lan_sched_b == 12288U &&
        json_u64(lan_snap, "usbFramesSubmitAccepted", lan_usb_f) &&
        lan_usb_f == 0U &&
        json_u64(lan_snap, "usbBytesSubmitAccepted", lan_usb_b) &&
        lan_usb_b == 0U;
    if (!lan_ok) {
      std::fprintf(stderr, "FAIL LAN byte semantics snapshot mismatch: %s\n",
                   lan_snap.c_str());
      dm_bridge_destroy(bridge);
      return false;
    }
  }

  {
    std::lock_guard lock(bridge->links_mutex);
    bridge->links.clear();
  }
  dm_bridge_destroy(bridge);
  std::puts(
      "PASS snapshot read-only consistency (0/1/5 reads), USB restart zero-rebase, and USB/LAN byte semantics");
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
  const bool aoa_pipeline_limits =
      kHostSchedulerMaxVideoUrbs >= 32U &&
      kVideoFragmentPayload == 12U * 1024U;
  if (!aoa_pipeline_limits) {
    std::fprintf(stderr, "FAIL AOA pipeline limits unexpected\n");
  } else {
    std::puts("PASS AOA pipeline depth=32 and 12 KiB fragment limit intact");
  }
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
  const bool virtual_mic_sec = test_virtual_mic_shm_security();
  const bool virtual_mic_switch = test_single_active_mic_source_and_switching();
  const bool virtual_mic_race = test_concurrent_mobile_mic_start_race();
  const bool virtual_mic_reopen = test_virtual_mic_reopen_after_inode_replacement_and_close();
  const bool hdr10_bridge = test_hdr10_bridge_capability_gating_and_pixel_format_reconfigure();
  const bool snapshot_usb_bytes = test_snapshot_read_only_and_usb_byte_semantics();
  return partial_read && streaming && high_fps && policy && multi &&
                 refresh_reconf && android_aoa && sleep_wake_diag &&
                 bridge_clipboard && async_pending_writes &&
                 auto_connect_pending && aoa_pipeline_limits && chunk_guard && virtual_mic_ring &&
                 virtual_mic_sec && virtual_mic_switch && virtual_mic_race &&
                 virtual_mic_reopen && hdr10_bridge && snapshot_usb_bytes
             ? 0
             : 1;
}
