// Host-side unit test for Android VideoDecoder GOP overflow protection and
// cooldown-gated keyframe request recovery. Compiled with stub NDK headers by
// apps/common/tests/run_android_io_test.sh.

#include "video_decoder.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <poll.h>
#include <thread>
#include <unistd.h>
#include <vector>

struct ANativeWindow {
  int dummy{0};
};

struct AMediaFormat {
  int32_t width{0};
  int32_t height{0};
  int32_t color_range{-1};
  int32_t color_transfer{-1};
  int32_t color_standard{-1};
};

struct AMediaCodec {
  int dummy{0};
};

namespace {

struct RecordedInput {
  uint64_t pts_us{};
  uint32_t flags{};
  uint8_t first_byte{};
  size_t size{};
};

struct FakeCodecState {
  std::atomic<bool> stall_input{false};
  std::atomic<bool> fail_next_dequeue{false};
  std::atomic<bool> fail_next_queue{false};
  std::atomic<bool> small_next_buffer{false};
  std::atomic<bool> fail_next_create_by_name{false};
  std::atomic<int> emit_output_count{0};
  std::atomic<int> dequeue_calls{0};
  std::atomic<int> returned_empty_slots{0};
  std::mutex mutex;
  std::vector<RecordedInput> inputs;
  std::vector<uint8_t> staging_buffer = std::vector<uint8_t>(4096, 0);
  uint64_t last_pts_us{0};
  int32_t configured_color_range{-1};
  int32_t configured_color_transfer{-1};
  int32_t configured_color_standard{-1};
  std::string last_created_by_name;
  int create_by_type_calls{0};

  void reset() {
    stall_input.store(false);
    fail_next_dequeue.store(false);
    fail_next_queue.store(false);
    small_next_buffer.store(false);
    fail_next_create_by_name.store(false);
    emit_output_count.store(0);
    dequeue_calls.store(0);
    returned_empty_slots.store(0);
    std::lock_guard lock(mutex);
    inputs.clear();
    last_pts_us = 0;
    configured_color_range = -1;
    configured_color_transfer = -1;
    configured_color_standard = -1;
    last_created_by_name.clear();
    create_by_type_calls = 0;
  }
} g_codec;

int failures = 0;

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__,    \
                   #condition);                                                \
      ++failures;                                                              \
      return;                                                                  \
    }                                                                          \
  } while (false)

}  // namespace

extern "C" {

AMediaFormat* AMediaFormat_new() { return new AMediaFormat(); }

void AMediaFormat_delete(AMediaFormat* format) { delete format; }

void AMediaFormat_setString(AMediaFormat*, const char*, const char*) {}

void AMediaFormat_setInt32(AMediaFormat* format, const char* name,
                           int32_t value) {
  if (format == nullptr || name == nullptr) {
    return;
  }
  if (std::strcmp(name, AMEDIAFORMAT_KEY_WIDTH) == 0) {
    format->width = value;
  } else if (std::strcmp(name, AMEDIAFORMAT_KEY_HEIGHT) == 0) {
    format->height = value;
  } else if (std::strcmp(name, "color-range") == 0) {
    format->color_range = value;
  } else if (std::strcmp(name, "color-transfer") == 0) {
    format->color_transfer = value;
  } else if (std::strcmp(name, "color-standard") == 0) {
    format->color_standard = value;
  }
}

bool AMediaFormat_getInt32(AMediaFormat* format, const char* name,
                           int32_t* out) {
  if (format == nullptr || name == nullptr || out == nullptr) {
    return false;
  }
  if (std::strcmp(name, AMEDIAFORMAT_KEY_WIDTH) == 0) {
    *out = format->width;
    return true;
  }
  if (std::strcmp(name, AMEDIAFORMAT_KEY_HEIGHT) == 0) {
    *out = format->height;
    return true;
  }
  return false;
}

AMediaCodec* AMediaCodec_createCodecByName(const char* name) {
  if (g_codec.fail_next_create_by_name.exchange(false,
                                                std::memory_order_acq_rel)) {
    return nullptr;
  }
  std::lock_guard lock(g_codec.mutex);
  g_codec.last_created_by_name = name != nullptr ? name : "";
  return new AMediaCodec();
}

AMediaCodec* AMediaCodec_createDecoderByType(const char*) {
  std::lock_guard lock(g_codec.mutex);
  ++g_codec.create_by_type_calls;
  return new AMediaCodec();
}

media_status_t AMediaCodec_configure(AMediaCodec*, const AMediaFormat* format,
                                     ANativeWindow*, void*, uint32_t) {
  if (format != nullptr) {
    std::lock_guard lock(g_codec.mutex);
    g_codec.configured_color_range = format->color_range;
    g_codec.configured_color_transfer = format->color_transfer;
    g_codec.configured_color_standard = format->color_standard;
  }
  return AMEDIA_OK;
}

media_status_t AMediaCodec_start(AMediaCodec*) { return AMEDIA_OK; }

media_status_t AMediaCodec_stop(AMediaCodec*) { return AMEDIA_OK; }

media_status_t AMediaCodec_delete(AMediaCodec* codec) {
  delete codec;
  return AMEDIA_OK;
}

ssize_t AMediaCodec_dequeueInputBuffer(AMediaCodec*, int64_t timeoutUs) {
  g_codec.dequeue_calls.fetch_add(1, std::memory_order_acq_rel);
  if (g_codec.fail_next_dequeue.exchange(false, std::memory_order_acq_rel)) {
    return -10000;
  }
  if (g_codec.stall_input.load(std::memory_order_acquire)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return AMEDIACODEC_INFO_TRY_AGAIN_LATER;
  }
  (void)timeoutUs;
  return 0;
}

uint8_t* AMediaCodec_getInputBuffer(AMediaCodec*, size_t, size_t* out_size) {
  if (g_codec.small_next_buffer.exchange(false, std::memory_order_acq_rel)) {
    if (out_size != nullptr) {
      *out_size = 1;
    }
    return g_codec.staging_buffer.data();
  }
  if (out_size != nullptr) {
    *out_size = g_codec.staging_buffer.size();
  }
  return g_codec.staging_buffer.data();
}

media_status_t AMediaCodec_queueInputBuffer(AMediaCodec*, size_t, off_t,
                                          size_t size, uint64_t time,
                                          uint32_t flags) {
  if (g_codec.fail_next_queue.exchange(false, std::memory_order_acq_rel)) {
    return -10000;
  }
  if (size == 0 && time == 0 && flags == 0) {
    g_codec.returned_empty_slots.fetch_add(1, std::memory_order_relaxed);
    return AMEDIA_OK;
  }
  std::lock_guard lock(g_codec.mutex);
  g_codec.inputs.push_back(RecordedInput{
      time, flags, size > 0 ? g_codec.staging_buffer[0] : uint8_t{0}, size});
  g_codec.last_pts_us = time;
  g_codec.emit_output_count.fetch_add(1, std::memory_order_release);
  return AMEDIA_OK;
}

ssize_t AMediaCodec_dequeueOutputBuffer(AMediaCodec*,
                                        AMediaCodecBufferInfo* info, int64_t) {
  int count = g_codec.emit_output_count.load(std::memory_order_acquire);
  while (count > 0) {
    if (g_codec.emit_output_count.compare_exchange_weak(
            count, count - 1, std::memory_order_acq_rel)) {
      if (info != nullptr) {
        std::lock_guard lock(g_codec.mutex);
        info->offset = 0;
        info->size = 64;
        info->presentationTimeUs = static_cast<int64_t>(g_codec.last_pts_us);
        info->flags = 0;
      }
      return 0;
    }
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(1));
  return AMEDIACODEC_INFO_TRY_AGAIN_LATER;
}

media_status_t AMediaCodec_releaseOutputBufferAtTime(AMediaCodec*, size_t,
                                                     int64_t) {
  return AMEDIA_OK;
}

media_status_t AMediaCodec_releaseOutputBuffer(AMediaCodec*, size_t, bool) {
  return AMEDIA_OK;
}

AMediaFormat* AMediaCodec_getOutputFormat(AMediaCodec*) {
  return new AMediaFormat();
}

}  // extern "C"

namespace {

struct WakePipe {
  int read_fd{-1};
  int write_fd{-1};

  WakePipe() {
    int fds[2]{};
    if (::pipe(fds) == 0) {
      read_fd = fds[0];
      write_fd = fds[1];
      const int flags = ::fcntl(read_fd, F_GETFL, 0);
      if (flags >= 0) {
        (void)::fcntl(read_fd, F_SETFL, flags | O_NONBLOCK);
      }
    }
  }
  ~WakePipe() {
    if (read_fd >= 0) {
      ::close(read_fd);
    }
    if (write_fd >= 0) {
      ::close(write_fd);
    }
  }
  bool drain() {
    pollfd pfd{read_fd, POLLIN, 0};
    if (::poll(&pfd, 1, 50) <= 0 || (pfd.revents & POLLIN) == 0) {
      return false;
    }
    std::uint64_t buf = 0;
    while (::read(read_fd, &buf, sizeof(buf)) > 0) {
    }
    return true;
  }
};

std::vector<std::uint8_t> make_au(std::uint8_t tag) {
  return std::vector<std::uint8_t>{tag, 0x01, 0x02, 0x03};
}

template <typename Predicate>
bool wait_until(Predicate&& pred, int timeout_ms = 1000) {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < deadline) {
    if (pred()) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return pred();
}

std::size_t input_count() {
  std::lock_guard lock(g_codec.mutex);
  return g_codec.inputs.size();
}

void test_overflow_preserves_gop_and_requests_idr_with_cooldown() {
  g_codec.reset();
  WakePipe wake;
  CHECK(wake.write_fd >= 0);

  deskmate::android::VideoDecoder decoder(wake.write_fd);
  deskmate::android::DecoderConfig cfg{"video/avc", 1920, 1080, 60.0};
  ANativeWindow window;
  std::string error;
  CHECK(decoder.open(cfg, &window, error));

  // Initial P-frames before first IDR must be dropped without requesting IDR.
  CHECK(!decoder.push(make_au(0x10), 1, false));
  CHECK(decoder.stats().dropped == 1);
  CHECK(!decoder.consume_keyframe_request());

  // Decode I0 first, then stall input_loop deterministically on P1 so queued_
  // starts empty and absorbs P2..P33 (32 frames) without scheduler races.
  CHECK(decoder.push(make_au(0x01), 100, true));
  CHECK(wait_until([] { return input_count() == 1; }));
  g_codec.dequeue_calls.store(0, std::memory_order_release);
  g_codec.stall_input.store(true, std::memory_order_release);
  CHECK(decoder.push(make_au(0x01), 101, false));
  CHECK(wait_until([] {
    return g_codec.dequeue_calls.load(std::memory_order_acquire) >= 1;
  }));
  for (int i = 2; i <= 33; ++i) {
    CHECK(decoder.push(make_au(static_cast<std::uint8_t>(i)), 100 + i, false));
  }

  // P34 hits queue full: must NOT pop_front() P2, must drop P34, set
  // awaiting_keyframe_, and trigger consume_keyframe_request() once.
  const std::uint64_t dropped_before = decoder.stats().dropped;
  CHECK(!decoder.push(make_au(0x77), 134, false));
  CHECK(decoder.stats().dropped == dropped_before + 1);
  CHECK(wake.drain());
  deskmate::android::VideoDecoder::KeyframeRequestReason reason =
      deskmate::android::VideoDecoder::KeyframeRequestReason::None;
  CHECK(decoder.consume_keyframe_request_with_reason(reason));
  CHECK(reason ==
        deskmate::android::VideoDecoder::KeyframeRequestReason::QueueOverflow);
  CHECK(decoder.stats().idr_cooldown_rejects == 0);

  // Subsequent P-frame within 2s cooldown is dropped without re-requesting IDR.
  CHECK(!decoder.push(make_au(0x78), 135, false));
  CHECK(decoder.stats().dropped == dropped_before + 2);
  CHECK(!decoder.consume_keyframe_request());
  CHECK(decoder.stats().idr_cooldown_rejects == 1);

  // Un-stall and verify all 34 frames of the active GOP (I0 + P1..P33) arrive
  // in intact order with zero front-popping.
  g_codec.stall_input.store(false, std::memory_order_release);
  CHECK(wait_until([] { return input_count() == 34; }));
  CHECK(wait_until([&] { return decoder.stats().rendered >= 34; }));
  {
    std::lock_guard lock(g_codec.mutex);
    CHECK(g_codec.inputs.size() == 34);
    CHECK(g_codec.inputs[0].pts_us == 100);
    CHECK((g_codec.inputs[0].flags & AMEDIACODEC_BUFFER_FLAG_KEY_FRAME) != 0);
    for (std::size_t i = 1; i < 34; ++i) {
      CHECK(g_codec.inputs[i].pts_us == 100 + i);
      CHECK(g_codec.inputs[i].flags == 0);
    }
  }

  // Rendering in-flight frames in output_loop must NOT clear awaiting_keyframe_.
  const std::uint64_t dropped_after_render = decoder.stats().dropped;
  CHECK(!decoder.push(make_au(0x79), 136, false));
  CHECK(decoder.stats().dropped == dropped_after_render + 1);

  // Recovery keyframe clears awaiting_keyframe_ and resumes normal P-frames.
  CHECK(decoder.push(make_au(0xAA), 200, true));
  CHECK(decoder.push(make_au(0xAB), 201, false));
  CHECK(wait_until([] { return input_count() == 36; }));
  {
    std::lock_guard lock(g_codec.mutex);
    CHECK(g_codec.inputs[34].pts_us == 200);
    CHECK((g_codec.inputs[34].flags & AMEDIACODEC_BUFFER_FLAG_KEY_FRAME) != 0);
    CHECK(g_codec.inputs[35].pts_us == 201);
  }

  decoder.close();
}

void test_keyframe_clears_long_backlog_and_pending_idr_request() {
  g_codec.reset();
  deskmate::android::VideoDecoder decoder;
  deskmate::android::DecoderConfig cfg{"video/avc", 1920, 1080, 60.0};
  ANativeWindow window;
  std::string error;
  CHECK(decoder.open(cfg, &window, error));

  CHECK(decoder.push(make_au(0x01), 10, true));
  CHECK(wait_until([] { return input_count() == 1; }));
  g_codec.dequeue_calls.store(0, std::memory_order_release);
  g_codec.stall_input.store(true, std::memory_order_release);
  CHECK(decoder.push(make_au(0x01), 11, false));
  CHECK(wait_until([] {
    return g_codec.dequeue_calls.load(std::memory_order_acquire) >= 1;
  }));
  for (int i = 2; i <= 33; ++i) {
    CHECK(decoder.push(make_au(static_cast<std::uint8_t>(i)), 10 + i, false));
  }

  // Overflow sets needs_keyframe_request_ = true (leave unconsumed).
  CHECK(!decoder.push(make_au(0x55), 50, false));
  const std::uint64_t dropped_before_idr = decoder.stats().dropped;

  // Fresh keyframe clears stale backlog (>2 frames) and resets needs_keyframe_request_.
  CHECK(decoder.push(make_au(0x99), 300, true));
  CHECK(!decoder.consume_keyframe_request());
  CHECK(decoder.stats().dropped == dropped_before_idr + 32);

  g_codec.stall_input.store(false, std::memory_order_release);
  CHECK(wait_until([] { return input_count() == 3; }));
  {
    std::lock_guard lock(g_codec.mutex);
    CHECK(g_codec.inputs[0].pts_us == 10);
    CHECK(g_codec.inputs[1].pts_us == 11);
    CHECK(g_codec.inputs[2].pts_us == 300);
  }

  decoder.close();
}

void test_input_error_triggers_keyframe_request_and_close_resets() {
  g_codec.reset();
  WakePipe wake;
  CHECK(wake.write_fd >= 0);

  deskmate::android::VideoDecoder decoder(wake.write_fd);
  deskmate::android::DecoderConfig cfg{"video/avc", 1920, 1080, 60.0};
  ANativeWindow window;
  std::string error;
  CHECK(decoder.open(cfg, &window, error));

  CHECK(decoder.push(make_au(0x01), 10, true));
  CHECK(wait_until([] { return input_count() == 1; }));

  // queueInputBuffer failure triggers awaiting_keyframe_ + keyframe request.
  g_codec.fail_next_queue.store(true, std::memory_order_release);
  CHECK(decoder.push(make_au(0x02), 11, false));
  CHECK(wait_until([&] { return decoder.stats().errors == 1; }));
  CHECK(wake.drain());
  deskmate::android::VideoDecoder::KeyframeRequestReason reason =
      deskmate::android::VideoDecoder::KeyframeRequestReason::None;
  CHECK(decoder.consume_keyframe_request_with_reason(reason));
  CHECK(reason ==
        deskmate::android::VideoDecoder::KeyframeRequestReason::DecoderError);
  CHECK(!decoder.push(make_au(0x03), 12, false));

  // Reopen resets last_idr_request_ns_ and needs_keyframe_request_, allowing
  // immediate trigger on small/unavailable input buffer without waiting 2s.
  CHECK(decoder.open(cfg, &window, error));
  CHECK(!decoder.consume_keyframe_request());
  CHECK(decoder.push(make_au(0x04), 20, true));
  CHECK(wait_until([] { return input_count() == 2; }));

  g_codec.small_next_buffer.store(true, std::memory_order_release);
  CHECK(decoder.push(make_au(0x05), 21, false));
  CHECK(wait_until([&] { return decoder.stats().errors == 1; }));
  CHECK(g_codec.returned_empty_slots.load(std::memory_order_relaxed) == 1);
  CHECK(wake.drain());
  CHECK(!decoder.push(make_au(0x06), 22, false));

  // close() must reset any unconsumed keyframe request.
  decoder.close();
  CHECK(!decoder.consume_keyframe_request());
}

void test_dequeue_error_triggers_awaiting_keyframe_and_idr_request() {
  g_codec.reset();
  WakePipe wake;
  CHECK(wake.write_fd >= 0);

  deskmate::android::VideoDecoder decoder(wake.write_fd);
  deskmate::android::DecoderConfig cfg{"video/avc", 1920, 1080, 60.0};
  ANativeWindow window;
  std::string error;
  CHECK(decoder.open(cfg, &window, error));

  CHECK(decoder.push(make_au(0x01), 10, true));
  CHECK(wait_until([] { return input_count() == 1; }));

  // Non-TRY_AGAIN negative return from dequeueInputBuffer drops the frame,
  // sets awaiting_keyframe_, and triggers a cooled IDR request.
  g_codec.fail_next_dequeue.store(true, std::memory_order_release);
  CHECK(decoder.push(make_au(0x02), 11, false));
  CHECK(wait_until([&] { return decoder.stats().errors == 1; }));
  CHECK(decoder.stats().dropped == 1);
  CHECK(wake.drain());
  CHECK(decoder.consume_keyframe_request());

  // Subsequent P-frame while awaiting_keyframe_ must be dropped without sending
  // a duplicate IDR request during the 2s cooldown.
  CHECK(!decoder.push(make_au(0x03), 12, false));
  CHECK(decoder.stats().dropped == 2);
  CHECK(!decoder.consume_keyframe_request());

  // Recovery keyframe clears awaiting_keyframe_ and resumes decoding.
  CHECK(decoder.push(make_au(0x04), 20, true));
  CHECK(decoder.push(make_au(0x05), 21, false));
  CHECK(wait_until([] { return input_count() == 3; }));

  decoder.close();
}

void test_recovery_pframe_retries_idr_request_after_cooldown() {
  g_codec.reset();
  WakePipe wake;
  CHECK(wake.write_fd >= 0);

  deskmate::android::VideoDecoder decoder(wake.write_fd);
  deskmate::android::DecoderConfig cfg{"video/avc", 1920, 1080, 60.0};
  ANativeWindow window;
  std::string error;
  CHECK(decoder.open(cfg, &window, error));

  // Initial open() before any IDR/recovery must NOT emit keyframe requests.
  CHECK(!decoder.push(make_au(0x10), 1, false));
  CHECK(!decoder.consume_keyframe_request());
  CHECK(!wake.drain());

  // Decode I0, stall input_loop, and fill the 32-frame queue to trigger overflow.
  CHECK(decoder.push(make_au(0x01), 100, true));
  CHECK(wait_until([] { return input_count() == 1; }));
  g_codec.dequeue_calls.store(0, std::memory_order_release);
  g_codec.stall_input.store(true, std::memory_order_release);
  CHECK(decoder.push(make_au(0x01), 101, false));
  CHECK(wait_until([] {
    return g_codec.dequeue_calls.load(std::memory_order_acquire) >= 1;
  }));
  for (int i = 2; i <= 33; ++i) {
    CHECK(decoder.push(make_au(static_cast<std::uint8_t>(i)), 100 + i, false));
  }

  // Overflow sets awaiting_keyframe_ and emits the initial recovery IDR request.
  CHECK(!decoder.push(make_au(0x70), 134, false));
  CHECK(wake.drain());
  CHECK(decoder.consume_keyframe_request());

  // Un-stall so queued GOP finishes; decoder remains awaiting_keyframe_.
  g_codec.stall_input.store(false, std::memory_order_release);
  CHECK(wait_until([] { return input_count() == 34; }));

  // Within the 2s cooldown, incoming P-frames must not re-trigger IDR request.
  CHECK(!decoder.push(make_au(0x71), 135, false));
  CHECK(!decoder.consume_keyframe_request());
  CHECK(!wake.drain());

  // After the 2s cooldown elapses without an IDR arriving, the next P-frame
  // while awaiting_keyframe_ must trigger a fallback IDR request retry.
  std::this_thread::sleep_for(std::chrono::milliseconds(2050));
  CHECK(!decoder.push(make_au(0x72), 136, false));
  CHECK(wake.drain());
  CHECK(decoder.consume_keyframe_request());

  // Subsequent P-frame within the new cooldown window does not duplicate.
  CHECK(!decoder.push(make_au(0x73), 137, false));
  CHECK(!decoder.consume_keyframe_request());

  decoder.close();
}

void test_color_profile_media_format_signaling() {
  g_codec.reset();
  deskmate::android::VideoDecoder decoder;
  ANativeWindow window;
  std::string error;

  // StandardSrgb (1) explicitly locks BT.709 standard (1) + limited range (2) + SDR (3).
  deskmate::android::DecoderConfig srgb_cfg{"video/avc", 1920, 1080, 60.0, 1};
  CHECK(decoder.open(srgb_cfg, &window, error));
  {
    std::lock_guard lock(g_codec.mutex);
    CHECK(g_codec.configured_color_range == 2);
    CHECK(g_codec.configured_color_transfer == 3);
    CHECK(g_codec.configured_color_standard == 1);
  }
  decoder.close();

  // DisplayP3 (2) sets limited range + SDR and leaves color-standard unset so VUI drives P3.
  g_codec.reset();
  deskmate::android::DecoderConfig p3_cfg{"video/hevc", 2560, 1600, 60.0, 2};
  CHECK(decoder.open(p3_cfg, &window, error));
  {
    std::lock_guard lock(g_codec.mutex);
    CHECK(g_codec.configured_color_range == 2);
    CHECK(g_codec.configured_color_transfer == 3);
    CHECK(g_codec.configured_color_standard == -1);
  }
  decoder.close();

  // HDR10 PQ (10-bit, dynamic_range_mode=2) sets BT.2020 (6) + ST2084 (6) + limited (2)
  // and prefers the probed hardware decoder name.
  g_codec.reset();
  deskmate::android::DecoderConfig hdr_cfg{"video/hevc", 2560, 1600, 60.0, 0,
                                           true, 2, "c2.qti.hevc.decoder"};
  CHECK(decoder.open(hdr_cfg, &window, error));
  {
    std::lock_guard lock(g_codec.mutex);
    CHECK(g_codec.configured_color_range == 2);
    CHECK(g_codec.configured_color_standard == 6);
    CHECK(g_codec.configured_color_transfer == 6);
    CHECK(g_codec.last_created_by_name == "c2.qti.hevc.decoder");
    CHECK(g_codec.create_by_type_calls == 0);
  }
  decoder.close();

  // 10-bit SDR (dynamic_range_mode=1) keeps SDR transfer (3) and falls back to
  // createDecoderByType when createCodecByName returns null.
  g_codec.reset();
  g_codec.fail_next_create_by_name.store(true, std::memory_order_release);
  deskmate::android::DecoderConfig sdr10_cfg{"video/hevc", 2560, 1600, 60.0, 2,
                                             true, 1, "c2.missing.hevc"};
  CHECK(decoder.open(sdr10_cfg, &window, error));
  {
    std::lock_guard lock(g_codec.mutex);
    CHECK(g_codec.configured_color_range == 2);
    CHECK(g_codec.configured_color_transfer == 3);
    CHECK(g_codec.configured_color_standard == -1);
    CHECK(g_codec.create_by_type_calls == 1);
  }
  decoder.close();
}

void test_lan_frame_pacer_usb_and_wireless_jitter() {
  constexpr std::int64_t kMs = 1'000'000LL;
  constexpr std::int64_t kPeriod60 = 16'666'667LL;

  // 1) USB mode (!lan_mode): 30% anti-collapse spacing, capped at +period/2.
  {
    deskmate::android::LanFramePacer pacer;
    const std::int64_t t0 = 1'000 * kMs;
    CHECK(pacer.NextRenderTargetNs(t0, 60.0, false, 0) == t0);
    // Burst frame arriving 1ms later is spaced by 30% of 16.67ms = 5ms.
    const std::int64_t t1 = pacer.NextRenderTargetNs(t0 + 1 * kMs, 60.0, false, 0);
    CHECK(t1 == t0 + (kPeriod60 * 30) / 100);
    // Evenly arriving frame passes through with zero added delay.
    const std::int64_t t2 = pacer.NextRenderTargetNs(t0 + 20 * kMs, 60.0, false, 0);
    CHECK(t2 == t0 + 20 * kMs);
  }

  // 2) LAN mode, steady arrivals: zero added latency.
  {
    deskmate::android::LanFramePacer pacer;
    const std::int64_t t0 = 2'000 * kMs;
    CHECK(pacer.NextRenderTargetNs(t0, 60.0, true, 0) == t0);
    CHECK(pacer.NextRenderTargetNs(t0 + kPeriod60, 60.0, true, 0) ==
          t0 + kPeriod60);
  }

  // 3) LAN mode, Wi-Fi burst delivery (queued_depth <= 2): 75% smooth step.
  {
    deskmate::android::LanFramePacer pacer;
    const std::int64_t t0 = 3'000 * kMs;
    CHECK(pacer.NextRenderTargetNs(t0, 60.0, true, 1) == t0);
    const std::int64_t t1 = pacer.NextRenderTargetNs(t0 + 2 * kMs, 60.0, true, 1);
    CHECK(t1 == t0 + (kPeriod60 * 75) / 100);
  }

  // 4) LAN mode, backlog catch-up (queued_depth >= 3): 45% step, <= period/2 ahead.
  {
    deskmate::android::LanFramePacer pacer;
    const std::int64_t t0 = 4'000 * kMs;
    CHECK(pacer.NextRenderTargetNs(t0, 60.0, true, 3) == t0);
    const std::int64_t t1 = pacer.NextRenderTargetNs(t0 + 1 * kMs, 60.0, true, 3);
    CHECK(t1 == t0 + (kPeriod60 * 45) / 100);
  }

  // 5) LAN mode, stale target (> 4 * period elapsed) resets cleanly to now_ns.
  {
    deskmate::android::LanFramePacer pacer;
    const std::int64_t t0 = 5'000 * kMs;
    CHECK(pacer.NextRenderTargetNs(t0, 60.0, true, 0) == t0);
    const std::int64_t t_late = t0 + 100 * kMs;
    CHECK(pacer.NextRenderTargetNs(t_late, 60.0, true, 0) == t_late);
  }
}

}  // namespace

int main() {
  test_overflow_preserves_gop_and_requests_idr_with_cooldown();
  test_keyframe_clears_long_backlog_and_pending_idr_request();
  test_input_error_triggers_keyframe_request_and_close_resets();
  test_dequeue_error_triggers_awaiting_keyframe_and_idr_request();
  test_recovery_pframe_retries_idr_request_after_cooldown();
  test_color_profile_media_format_signaling();
  test_lan_frame_pacer_usb_and_wireless_jitter();
  if (failures != 0) {
    std::fprintf(stderr, "%d video decoder test(s) failed\n", failures);
    return 1;
  }
  std::printf("all Android VideoDecoder tests passed\n");
  return 0;
}
