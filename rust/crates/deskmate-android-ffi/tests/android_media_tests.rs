//! Host-side tests for Android media Rust FFI wrappers (`video_decoder` & `audio_player`).
//!
//! Ports all assertions from `apps/android-client/app/src/main/cpp/video_decoder_test.cpp`
//! and adds coverage for `AMediaFormat` low-latency/HDR/SDR signaling, fallback paths,
//! `ANativeWindow` acquire/release + `set_surface` / `flush` / `close` lifecycle safety,
//! LTPO `ANativeWindow_setFrameRate`, and `AudioPlayer` state machine / SPSC callback.

use std::sync::atomic::Ordering;
use std::thread;
use std::time::{Duration, Instant};

use deskmate_android_ffi::audio_player::AudioPlayer;
use deskmate_android_ffi::mic_capturer::MicCapturer;
use deskmate_android_ffi::sys::mock::{audio_mock, codec_mock, reset_all_mocks, test_lock};
use deskmate_android_ffi::sys::{
    ANativeWindow, AAUDIO_CALLBACK_RESULT_CONTINUE, AAUDIO_DIRECTION_INPUT,
    AAUDIO_DIRECTION_OUTPUT, AAUDIO_FORMAT_PCM_I16, AAUDIO_INPUT_PRESET_VOICE_COMMUNICATION,
    AAUDIO_PERFORMANCE_MODE_LOW_LATENCY, AAUDIO_SHARING_MODE_EXCLUSIVE, AAUDIO_SHARING_MODE_SHARED,
    AAUDIO_USAGE_GAME, AMEDIACODEC_BUFFER_FLAG_KEY_FRAME,
    ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE,
};
use deskmate_android_ffi::video_decoder::{
    Counters, DecoderConfig, KeyframeRequestReason, VideoDecoder,
};
use deskmate_mobile_engine::video_recovery_policy::LanFramePacer;
use deskmate_protocol::protocol::{ColorProfileMode, DynamicRangeMode};
use std::ffi::c_void;
use std::sync::Arc;

#[cfg(unix)]
struct WakePipe {
    read_fd: i32,
    write_fd: i32,
}

#[cfg(unix)]
impl WakePipe {
    fn new() -> Self {
        extern "C" {
            fn pipe(fds: *mut i32) -> i32;
            fn fcntl(fd: i32, cmd: i32, ...) -> i32;
        }
        #[cfg(target_os = "macos")]
        const F_GETFL: i32 = 3;
        #[cfg(target_os = "macos")]
        const F_SETFL: i32 = 4;
        #[cfg(target_os = "macos")]
        const O_NONBLOCK: i32 = 0x0004;

        #[cfg(not(target_os = "macos"))]
        const F_GETFL: i32 = 3;
        #[cfg(not(target_os = "macos"))]
        const F_SETFL: i32 = 4;
        #[cfg(not(target_os = "macos"))]
        const O_NONBLOCK: i32 = 0x0800;

        let mut fds = [-1i32; 2];
        unsafe {
            assert_eq!(pipe(fds.as_mut_ptr()), 0);
            let flags = fcntl(fds[0], F_GETFL, 0);
            if flags >= 0 {
                let _ = fcntl(fds[0], F_SETFL, flags | O_NONBLOCK);
            }
        }
        Self {
            read_fd: fds[0],
            write_fd: fds[1],
        }
    }

    fn drain(&self) -> bool {
        #[repr(C)]
        struct PollFd {
            fd: i32,
            events: i16,
            revents: i16,
        }
        const POLLIN: i16 = 0x0001;
        extern "C" {
            fn poll(fds: *mut PollFd, nfds: usize, timeout: i32) -> i32;
            fn read(fd: i32, buf: *mut c_void, count: usize) -> isize;
        }
        let mut pfd = PollFd {
            fd: self.read_fd,
            events: POLLIN,
            revents: 0,
        };
        unsafe {
            if poll(&mut pfd, 1, 50) <= 0 || (pfd.revents & POLLIN) == 0 {
                return false;
            }
            let mut buf = [0u8; 8];
            while read(self.read_fd, buf.as_mut_ptr().cast::<c_void>(), buf.len()) > 0 {}
        }
        true
    }
}

#[cfg(unix)]
impl Drop for WakePipe {
    fn drop(&mut self) {
        extern "C" {
            fn close(fd: i32) -> i32;
        }
        unsafe {
            if self.read_fd >= 0 {
                let _ = close(self.read_fd);
            }
            if self.write_fd >= 0 {
                let _ = close(self.write_fd);
            }
        }
    }
}

fn make_au(tag: u8) -> Vec<u8> {
    vec![tag, 0x01, 0x02, 0x03]
}

fn fake_window(id: usize) -> *mut ANativeWindow {
    id as *mut ANativeWindow
}

fn wait_until<F: Fn() -> bool>(pred: F, timeout_ms: u64) -> bool {
    let deadline = Instant::now() + Duration::from_millis(timeout_ms);
    while Instant::now() < deadline {
        if pred() {
            return true;
        }
        thread::sleep(Duration::from_millis(2));
    }
    pred()
}

fn input_count() -> usize {
    codec_mock().data.lock().unwrap().inputs.len()
}

// ---------------------------------------------------------------------------
// VideoDecoder tests (ported from video_decoder_test.cpp + extended lifecycle)
// ---------------------------------------------------------------------------

#[test]
fn overflow_preserves_gop_and_requests_idr_with_cooldown() {
    let _guard = test_lock();
    reset_all_mocks();
    let wake = WakePipe::new();

    let mut decoder = VideoDecoder::new(wake.write_fd);
    let cfg = DecoderConfig {
        mime: "video/avc".to_string(),
        width: 1920,
        height: 1080,
        frame_rate: 60.0,
        ..DecoderConfig::default()
    };
    unsafe {
        decoder.open(&cfg, fake_window(0x1001), None).unwrap();
    }

    // Initial P-frames before first IDR must be dropped without requesting IDR.
    assert!(!decoder.push(make_au(0x10), 1, false));
    assert_eq!(decoder.stats().dropped, 1);
    assert!(!decoder.consume_keyframe_request());

    // Decode I0 first, then stall input_loop deterministically on P1.
    assert!(decoder.push(make_au(0x01), 100, true));
    assert!(wait_until(|| input_count() == 1, 1000));
    codec_mock().dequeue_calls.store(0, Ordering::Release);
    codec_mock().stall_input.store(true, Ordering::Release);
    assert!(decoder.push(make_au(0x01), 101, false));
    assert!(wait_until(
        || codec_mock().dequeue_calls.load(Ordering::Acquire) >= 1,
        1000
    ));
    for i in 2..=33 {
        assert!(decoder.push(make_au(i as u8), 100 + i, false));
    }

    // P34 hits queue full: drop P34, set awaiting_keyframe, trigger QueueOverflow IDR.
    let dropped_before = decoder.stats().dropped;
    assert!(!decoder.push(make_au(0x77), 134, false));
    assert_eq!(decoder.stats().dropped, dropped_before + 1);
    assert!(wake.drain());
    assert_eq!(
        decoder.consume_keyframe_request_with_reason(),
        Some(KeyframeRequestReason::QueueOverflow)
    );
    assert_eq!(decoder.stats().idr_cooldown_rejects, 0);

    // Subsequent P-frame within 2s cooldown is dropped without re-requesting IDR.
    assert!(!decoder.push(make_au(0x78), 135, false));
    assert_eq!(decoder.stats().dropped, dropped_before + 2);
    assert!(!decoder.consume_keyframe_request());
    assert_eq!(decoder.stats().idr_cooldown_rejects, 1);

    // Un-stall and verify all 34 frames arrive in intact GOP order.
    codec_mock().stall_input.store(false, Ordering::Release);
    assert!(wait_until(|| input_count() == 34, 1500));
    assert!(wait_until(|| decoder.stats().rendered >= 34, 1500));
    {
        let d = codec_mock().data.lock().unwrap();
        assert_eq!(d.inputs.len(), 34);
        assert_eq!(d.inputs[0].pts_us, 100);
        assert_ne!(d.inputs[0].flags & AMEDIACODEC_BUFFER_FLAG_KEY_FRAME, 0);
        for (i, input) in d.inputs.iter().enumerate().skip(1) {
            assert_eq!(input.pts_us, 100 + i as u64);
            assert_eq!(input.flags, 0);
        }
    }

    // Rendering in-flight frames must NOT clear awaiting_keyframe.
    let dropped_after_render = decoder.stats().dropped;
    assert!(!decoder.push(make_au(0x79), 136, false));
    assert_eq!(decoder.stats().dropped, dropped_after_render + 1);

    // Recovery keyframe clears awaiting_keyframe and resumes P-frames.
    assert!(decoder.push(make_au(0xAA), 200, true));
    assert!(decoder.push(make_au(0xAB), 201, false));
    assert!(wait_until(|| input_count() == 36, 1000));
    {
        let d = codec_mock().data.lock().unwrap();
        assert_eq!(d.inputs[34].pts_us, 200);
        assert_ne!(d.inputs[34].flags & AMEDIACODEC_BUFFER_FLAG_KEY_FRAME, 0);
        assert_eq!(d.inputs[35].pts_us, 201);
    }

    decoder.close();
}

#[test]
fn keyframe_clears_long_backlog_and_pending_idr_request() {
    let _guard = test_lock();
    reset_all_mocks();

    let mut decoder = VideoDecoder::default();
    let cfg = DecoderConfig {
        mime: "video/avc".to_string(),
        width: 1920,
        height: 1080,
        frame_rate: 60.0,
        ..DecoderConfig::default()
    };
    unsafe {
        decoder.open(&cfg, fake_window(0x1002), None).unwrap();
    }

    assert!(decoder.push(make_au(0x01), 10, true));
    assert!(wait_until(|| input_count() == 1, 1000));
    codec_mock().dequeue_calls.store(0, Ordering::Release);
    codec_mock().stall_input.store(true, Ordering::Release);
    assert!(decoder.push(make_au(0x01), 11, false));
    assert!(wait_until(
        || codec_mock().dequeue_calls.load(Ordering::Acquire) >= 1,
        1000
    ));
    for i in 2..=33 {
        assert!(decoder.push(make_au(i as u8), 10 + i, false));
    }

    assert!(!decoder.push(make_au(0x55), 50, false));
    let dropped_before_idr = decoder.stats().dropped;

    assert!(decoder.push(make_au(0x99), 300, true));
    assert!(!decoder.consume_keyframe_request());
    assert_eq!(decoder.stats().dropped, dropped_before_idr + 32);

    codec_mock().stall_input.store(false, Ordering::Release);
    assert!(wait_until(|| input_count() == 3, 1000));
    {
        let d = codec_mock().data.lock().unwrap();
        assert_eq!(d.inputs[0].pts_us, 10);
        assert_eq!(d.inputs[1].pts_us, 11);
        assert_eq!(d.inputs[2].pts_us, 300);
    }

    decoder.close();
}

#[test]
fn input_error_triggers_keyframe_request_and_close_resets() {
    let _guard = test_lock();
    reset_all_mocks();
    let wake = WakePipe::new();

    let mut decoder = VideoDecoder::new(wake.write_fd);
    let cfg = DecoderConfig {
        mime: "video/avc".to_string(),
        width: 1920,
        height: 1080,
        frame_rate: 60.0,
        ..DecoderConfig::default()
    };
    unsafe {
        decoder.open(&cfg, fake_window(0x1003), None).unwrap();
    }

    assert!(decoder.push(make_au(0x01), 10, true));
    assert!(wait_until(|| input_count() == 1, 1000));

    codec_mock().fail_next_queue.store(true, Ordering::Release);
    assert!(decoder.push(make_au(0x02), 11, false));
    assert!(wait_until(|| decoder.stats().errors == 1, 1000));
    assert!(wake.drain());
    assert_eq!(
        decoder.consume_keyframe_request_with_reason(),
        Some(KeyframeRequestReason::DecoderError)
    );
    assert!(!decoder.push(make_au(0x03), 12, false));

    // Reopen resets cooldown and pending IDR request.
    unsafe {
        decoder.open(&cfg, fake_window(0x1003), None).unwrap();
    }
    assert!(!decoder.consume_keyframe_request());
    assert!(decoder.push(make_au(0x04), 20, true));
    assert!(wait_until(|| input_count() == 2, 1000));

    codec_mock()
        .small_next_buffer
        .store(true, Ordering::Release);
    assert!(decoder.push(make_au(0x05), 21, false));
    assert!(wait_until(|| decoder.stats().errors == 1, 1000));
    assert_eq!(codec_mock().returned_empty_slots.load(Ordering::Relaxed), 1);
    assert!(wake.drain());
    assert!(!decoder.push(make_au(0x06), 22, false));

    decoder.close();
    assert!(!decoder.consume_keyframe_request());
}

#[test]
fn dequeue_error_triggers_awaiting_keyframe_and_idr_request() {
    let _guard = test_lock();
    reset_all_mocks();
    let wake = WakePipe::new();

    let mut decoder = VideoDecoder::new(wake.write_fd);
    let cfg = DecoderConfig {
        mime: "video/avc".to_string(),
        width: 1920,
        height: 1080,
        frame_rate: 60.0,
        ..DecoderConfig::default()
    };
    unsafe {
        decoder.open(&cfg, fake_window(0x1004), None).unwrap();
    }

    assert!(decoder.push(make_au(0x01), 10, true));
    assert!(wait_until(|| input_count() == 1, 1000));

    codec_mock()
        .fail_next_dequeue
        .store(true, Ordering::Release);
    assert!(decoder.push(make_au(0x02), 11, false));
    assert!(wait_until(|| decoder.stats().errors == 1, 1000));
    assert_eq!(decoder.stats().dropped, 1);
    assert!(wake.drain());
    assert_eq!(
        decoder.consume_keyframe_request_with_reason(),
        Some(KeyframeRequestReason::InputFailure)
    );

    assert!(!decoder.push(make_au(0x03), 12, false));
    assert_eq!(decoder.stats().dropped, 2);
    assert!(!decoder.consume_keyframe_request());

    assert!(decoder.push(make_au(0x04), 20, true));
    assert!(decoder.push(make_au(0x05), 21, false));
    assert!(wait_until(|| input_count() == 3, 1000));

    decoder.close();
}

#[test]
fn recovery_pframe_retries_idr_request_after_cooldown() {
    let _guard = test_lock();
    reset_all_mocks();
    let wake = WakePipe::new();

    let mut decoder = VideoDecoder::new(wake.write_fd);
    let cfg = DecoderConfig {
        mime: "video/avc".to_string(),
        width: 1920,
        height: 1080,
        frame_rate: 60.0,
        ..DecoderConfig::default()
    };
    unsafe {
        decoder.open(&cfg, fake_window(0x1005), None).unwrap();
    }

    assert!(!decoder.push(make_au(0x10), 1, false));
    assert!(!decoder.consume_keyframe_request());
    assert!(!wake.drain());

    assert!(decoder.push(make_au(0x01), 100, true));
    assert!(wait_until(|| input_count() == 1, 1000));
    codec_mock().dequeue_calls.store(0, Ordering::Release);
    codec_mock().stall_input.store(true, Ordering::Release);
    assert!(decoder.push(make_au(0x01), 101, false));
    assert!(wait_until(
        || codec_mock().dequeue_calls.load(Ordering::Acquire) >= 1,
        1000
    ));
    for i in 2..=33 {
        assert!(decoder.push(make_au(i as u8), 100 + i, false));
    }

    assert!(!decoder.push(make_au(0x70), 134, false));
    assert!(wake.drain());
    assert!(decoder.consume_keyframe_request());

    codec_mock().stall_input.store(false, Ordering::Release);
    assert!(wait_until(|| input_count() == 34, 1500));

    assert!(!decoder.push(make_au(0x71), 135, false));
    assert!(!decoder.consume_keyframe_request());
    assert!(!wake.drain());

    thread::sleep(Duration::from_millis(2050));
    assert!(!decoder.push(make_au(0x72), 136, false));
    assert!(wake.drain());
    assert!(decoder.consume_keyframe_request());

    assert!(!decoder.push(make_au(0x73), 137, false));
    assert!(!decoder.consume_keyframe_request());

    decoder.close();
}

#[test]
fn color_profile_and_low_latency_media_format_signaling() {
    let _guard = test_lock();
    reset_all_mocks();
    let mut decoder = VideoDecoder::default();

    // StandardSrgb locks BT.709 (1), limited range (2), SDR transfer (3), 4 MiB max input,
    // low-latency=1, priority=0, operating-rate=60, and sets LTPO window rate 60Hz FIXED_SOURCE.
    let srgb_cfg = DecoderConfig {
        mime: "video/avc".to_string(),
        width: 1920,
        height: 1080,
        frame_rate: 60.0,
        color_mode: ColorProfileMode::StandardSrgb as i32,
        ..DecoderConfig::default()
    };
    unsafe {
        decoder.open(&srgb_cfg, fake_window(0x2001), None).unwrap();
    }
    {
        let d = codec_mock().data.lock().unwrap();
        assert_eq!(d.configured_mime, "video/avc");
        assert_eq!(d.configured_max_input_size, 4 * 1024 * 1024);
        assert_eq!(d.configured_frame_rate, 60);
        assert_eq!(d.configured_color_range, 2);
        assert_eq!(d.configured_color_transfer, 3);
        assert_eq!(d.configured_color_standard, 1);
        assert_eq!(d.configured_low_latency, 1);
        assert_eq!(d.configured_priority, 0);
        assert_eq!(d.configured_operating_rate, 60);
        assert_eq!(
            d.set_frame_rate_calls.last().copied(),
            Some((60.0, ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE))
        );
    }
    decoder.close();

    // DisplayP3 leaves color-standard unset so bitstream VUI drives P3; LTPO clamps 165 -> 144Hz.
    reset_all_mocks();
    let p3_cfg = DecoderConfig {
        mime: "video/hevc".to_string(),
        width: 2560,
        height: 1600,
        frame_rate: 165.0,
        color_mode: ColorProfileMode::DisplayP3 as i32,
        ..DecoderConfig::default()
    };
    unsafe {
        decoder.open(&p3_cfg, fake_window(0x2002), None).unwrap();
    }
    {
        let d = codec_mock().data.lock().unwrap();
        assert_eq!(d.configured_color_range, 2);
        assert_eq!(d.configured_color_transfer, 3);
        assert_eq!(d.configured_color_standard, -1);
        assert_eq!(
            d.set_frame_rate_calls.last().copied(),
            Some((144.0, ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE))
        );
    }
    decoder.close();

    // HDR10 PQ (10-bit) sets BT.2020 (6) + ST2084 (6) and prefers probed decoder name.
    reset_all_mocks();
    let hdr_cfg = DecoderConfig {
        mime: "video/hevc".to_string(),
        width: 2560,
        height: 1600,
        frame_rate: 119.4,
        color_mode: ColorProfileMode::Auto as i32,
        is_10bit: true,
        dynamic_range_mode: i32::from(DynamicRangeMode::HDR10_PQ.as_u8()),
        preferred_codec_name: "c2.qti.hevc.decoder".to_string(),
        lan_mode: false,
    };
    unsafe {
        decoder.open(&hdr_cfg, fake_window(0x2003), None).unwrap();
    }
    {
        let d = codec_mock().data.lock().unwrap();
        assert_eq!(d.configured_color_range, 2);
        assert_eq!(d.configured_color_standard, 6);
        assert_eq!(d.configured_color_transfer, 6);
        assert_eq!(d.configured_frame_rate, 119);
        assert_eq!(d.configured_operating_rate, 120);
        assert_eq!(d.last_created_by_name, "c2.qti.hevc.decoder");
        assert_eq!(d.create_by_type_calls, 0);
    }
    decoder.close();

    // 10-bit SDR keeps SDR transfer (3) and falls back to createDecoderByType when named fails;
    // also verify low-latency configure failure retries baseline format without hints.
    reset_all_mocks();
    codec_mock()
        .fail_next_create_by_name
        .store(true, Ordering::Release);
    codec_mock()
        .fail_configure_with_low_latency
        .store(true, Ordering::Release);
    let sdr10_cfg = DecoderConfig {
        mime: "video/hevc".to_string(),
        width: 2560,
        height: 1600,
        frame_rate: 60.0,
        color_mode: ColorProfileMode::DisplayP3 as i32,
        is_10bit: true,
        dynamic_range_mode: i32::from(DynamicRangeMode::SDR_10_BIT.as_u8()),
        preferred_codec_name: "c2.missing.hevc".to_string(),
        lan_mode: true,
    };
    unsafe {
        decoder.open(&sdr10_cfg, fake_window(0x2004), None).unwrap();
    }
    {
        let d = codec_mock().data.lock().unwrap();
        assert_eq!(d.configured_formats.len(), 2);
        assert_eq!(d.configured_formats[0].low_latency, 1);
        assert_eq!(d.configured_formats[1].low_latency, -1);
        assert_eq!(d.configured_formats[1].priority, -1);
        assert_eq!(d.configured_formats[1].operating_rate, -1);
        assert_eq!(d.configured_color_range, 2);
        assert_eq!(d.configured_color_transfer, 3);
        assert_eq!(d.configured_color_standard, -1);
        assert_eq!(d.create_by_type_calls, 1);
    }
    decoder.close();
}

#[test]
fn surface_swap_flush_and_external_counters_lifecycle() {
    let _guard = test_lock();
    reset_all_mocks();

    let ext_counters = Arc::new(Counters::default());
    let mut decoder = VideoDecoder::default();
    let cfg = DecoderConfig {
        mime: "video/avc".to_string(),
        width: 1920,
        height: 1080,
        frame_rate: 90.0,
        ..DecoderConfig::default()
    };
    unsafe {
        decoder
            .open(&cfg, fake_window(0x3001), Some(Arc::clone(&ext_counters)))
            .unwrap();
    }
    assert!(decoder.is_open());
    assert!(decoder.push(make_au(0x01), 1000, true));
    assert!(wait_until(
        || ext_counters.rendered.load(Ordering::Relaxed) >= 1,
        1000
    ));
    assert_eq!(ext_counters.keyframes_rendered.load(Ordering::Relaxed), 1);

    // Swap output surface: acquires new window before releasing old window.
    unsafe {
        decoder.set_surface(fake_window(0x3002)).unwrap();
    }
    {
        let d = codec_mock().data.lock().unwrap();
        assert_eq!(d.window_acquire_calls, 2);
        assert_eq!(d.window_release_calls, 1);
        assert_eq!(d.output_surfaces.last().copied(), Some(0x3002));
    }

    // Flush resets codec and puts decoder back into awaiting_keyframe state.
    decoder.flush().unwrap();
    assert_eq!(codec_mock().data.lock().unwrap().flush_calls, 1);
    assert!(!decoder.push(make_au(0x02), 1001, false));
    assert!(decoder.push(make_au(0x03), 1002, true));

    // Null surface cleanly closes decoder and releases final ANativeWindow ref.
    unsafe {
        decoder.set_surface(std::ptr::null_mut()).unwrap();
    }
    assert!(!decoder.is_open());
    {
        let d = codec_mock().data.lock().unwrap();
        assert_eq!(d.window_acquire_calls, 2);
        assert_eq!(d.window_release_calls, 2);
        assert_eq!(d.stop_calls, 1);
        assert_eq!(d.delete_calls, 1);
    }
}

#[test]
fn mic_capturer_delivers_fixed_chunks_mutes_and_reports_disconnect() {
    let _guard = test_lock();
    reset_all_mocks();
    let received = Arc::new(std::sync::Mutex::new(Vec::<Vec<u8>>::new()));
    let received_callback = Arc::clone(&received);
    let callback = Arc::new(move |pcm: &[u8], sample_rate_hz: u32, channels: u8| {
        assert_eq!(sample_rate_hz, 48_000);
        assert_eq!(channels, 1);
        received_callback.lock().unwrap().push(pcm.to_vec());
    });
    let mut capturer = MicCapturer::new();
    assert!(!capturer.open(0, 1, true, callback.clone()));
    assert!(capturer.open(48_000, 1, true, callback));
    assert!(capturer.is_open());
    assert!(capturer.aec_ns_enabled());
    assert_eq!(capturer.chunk_bytes(), 1_920);
    {
        let data = audio_mock().data.lock().unwrap();
        assert_eq!(data.direction, AAUDIO_DIRECTION_INPUT);
        assert_eq!(data.format, AAUDIO_FORMAT_PCM_I16);
        assert_eq!(data.input_preset, AAUDIO_INPUT_PRESET_VOICE_COMMUNICATION);
        assert_eq!(data.sample_rate, 48_000);
        assert_eq!(data.channel_count, 1);
    }

    let mut pcm = vec![0u8; 1_920];
    for (index, sample) in pcm.as_chunks_mut::<2>().0.iter_mut().enumerate() {
        let value = if index % 2 == 0 { 8_000i16 } else { -8_000i16 };
        *sample = value.to_le_bytes();
    }
    assert_eq!(audio_mock().invoke_data_callback(&mut pcm, 960), 0);
    assert_eq!(received.lock().unwrap().len(), 1);
    assert_eq!(received.lock().unwrap()[0], pcm);
    assert!(capturer.rms_level() > 0.0);

    capturer.set_muted(true);
    assert_eq!(capturer.rms_level(), 0.0);
    assert_eq!(audio_mock().invoke_data_callback(&mut pcm, 960), 0);
    assert_eq!(received.lock().unwrap().len(), 1);

    audio_mock().invoke_error_callback(-899);
    assert!(capturer.needs_reopen());
    capturer.close();
    assert!(!capturer.is_open());
    assert!(!capturer.needs_reopen());
    assert_eq!(audio_mock().data.lock().unwrap().close_calls, 1);
}

#[test]
fn lan_frame_pacer_usb_and_wireless_jitter() {
    const MS: i64 = 1_000_000;
    const PERIOD_60: i64 = 16_666_667;

    // 1) USB mode (!lan_mode): 30% anti-collapse spacing, capped at +period/2.
    {
        let mut pacer = LanFramePacer::new();
        let t0 = 1_000 * MS;
        assert_eq!(pacer.next_render_target_ns(t0, 60.0, false, 0), t0);
        let t1 = pacer.next_render_target_ns(t0 + MS, 60.0, false, 0);
        assert_eq!(t1, t0 + (PERIOD_60 * 30) / 100);
        let t2 = pacer.next_render_target_ns(t0 + 20 * MS, 60.0, false, 0);
        assert_eq!(t2, t0 + 20 * MS);
    }
    // 2) LAN mode, steady arrivals: zero added latency.
    {
        let mut pacer = LanFramePacer::new();
        let t0 = 2_000 * MS;
        assert_eq!(pacer.next_render_target_ns(t0, 60.0, true, 0), t0);
        assert_eq!(
            pacer.next_render_target_ns(t0 + PERIOD_60, 60.0, true, 0),
            t0 + PERIOD_60
        );
    }
    // 3) LAN mode, Wi-Fi burst delivery (queued_depth <= 2): 75% smooth step.
    {
        let mut pacer = LanFramePacer::new();
        let t0 = 3_000 * MS;
        assert_eq!(pacer.next_render_target_ns(t0, 60.0, true, 1), t0);
        let t1 = pacer.next_render_target_ns(t0 + 2 * MS, 60.0, true, 1);
        assert_eq!(t1, t0 + (PERIOD_60 * 75) / 100);
    }
    // 4) LAN mode, backlog catch-up (queued_depth >= 3): 45% step.
    {
        let mut pacer = LanFramePacer::new();
        let t0 = 4_000 * MS;
        assert_eq!(pacer.next_render_target_ns(t0, 60.0, true, 3), t0);
        let t1 = pacer.next_render_target_ns(t0 + MS, 60.0, true, 3);
        assert_eq!(t1, t0 + (PERIOD_60 * 45) / 100);
    }
    // 5) LAN mode, stale target (> 4 * period elapsed) resets cleanly to now_ns.
    {
        let mut pacer = LanFramePacer::new();
        let t0 = 5_000 * MS;
        assert_eq!(pacer.next_render_target_ns(t0, 60.0, true, 0), t0);
        let t_late = t0 + 100 * MS;
        assert_eq!(pacer.next_render_target_ns(t_late, 60.0, true, 0), t_late);
    }
}

#[test]
fn p1_03_pframe_input_failure_purges_queued_dependent_pframes_and_recovers() {
    let _guard = test_lock();
    reset_all_mocks();

    let mut decoder = VideoDecoder::default();
    let cfg = DecoderConfig {
        mime: "video/avc".to_string(),
        width: 1920,
        height: 1080,
        frame_rate: 60.0,
        ..DecoderConfig::default()
    };
    unsafe {
        decoder.open(&cfg, fake_window(0x1010), None).unwrap();
    }

    // 1) Initial keyframe succeeds.
    assert!(decoder.push(make_au(0x01), 10, true));
    assert!(wait_until(|| input_count() == 1, 1000));

    // 2) Stall input thread so P1, P2, P3 all sit in the queue together, then
    //    inject a single queueInputBuffer failure on P1.
    codec_mock().dequeue_calls.store(0, Ordering::Release);
    codec_mock().stall_input.store(true, Ordering::Release);
    assert!(decoder.push(make_au(0x02), 20, false));
    assert!(wait_until(
        || codec_mock().dequeue_calls.load(Ordering::Acquire) >= 1,
        1000
    ));
    assert!(decoder.push(make_au(0x03), 30, false));
    assert!(decoder.push(make_au(0x04), 40, false));

    codec_mock().fail_next_queue.store(true, Ordering::Release);
    codec_mock().stall_input.store(false, Ordering::Release);

    assert!(wait_until(|| decoder.stats().errors == 1, 1000));
    // Give input_loop a moment; P2 (pts=30) and P3 (pts=40) MUST have been purged!
    thread::sleep(Duration::from_millis(30));
    assert_eq!(
        input_count(),
        1,
        "already-queued dependent P-frames must not be submitted after input failure"
    );
    assert!(decoder.consume_keyframe_request());

    // 3) Recovery keyframe restores normal submission cleanly.
    assert!(decoder.push(make_au(0xAA), 100, true));
    assert!(decoder.push(make_au(0xAB), 110, false));
    assert!(wait_until(|| input_count() == 3, 1000));
    {
        let d = codec_mock().data.lock().unwrap();
        assert_eq!(d.inputs[0].pts_us, 10);
        assert_eq!(d.inputs[1].pts_us, 100);
        assert_eq!(d.inputs[2].pts_us, 110);
    }

    decoder.close();
}

#[test]
fn p1_02_apply_color_profile_signals_reopen_when_changed() {
    let _guard = test_lock();
    reset_all_mocks();

    let mut decoder = VideoDecoder::default();
    let cfg = DecoderConfig {
        mime: "video/hevc".to_string(),
        width: 1920,
        height: 1080,
        frame_rate: 60.0,
        color_mode: 1,
        is_10bit: true,
        dynamic_range_mode: 1,
        ..DecoderConfig::default()
    };
    unsafe {
        decoder.open(&cfg, fake_window(0x1011), None).unwrap();
    }
    // Identical settings -> no reopen needed.
    assert!(decoder.apply_color_profile(1, 1, true));
    // Live change to Display P3 -> Android requires controlled codec reopen.
    assert!(!decoder.apply_color_profile(2, 1, true));
    // Live change to HDR10 PQ -> requires reopen.
    assert!(!decoder.apply_color_profile(2, 2, true));
    // Same again -> no-op.
    assert!(decoder.apply_color_profile(2, 2, true));

    decoder.close();
    // Closed decoder just caches updated color profile without requesting reopen.
    assert!(decoder.apply_color_profile(1, 0, false));
}

// ---------------------------------------------------------------------------
// AudioPlayer state machine & SPSC callback tests
// ---------------------------------------------------------------------------

#[test]
fn audio_player_rejects_invalid_params_and_opens_exclusive_with_2x_burst() {
    let _guard = test_lock();
    reset_all_mocks();

    let mut player = AudioPlayer::new();
    assert!(!player.is_open());
    assert_eq!(player.diagnostics().mode, "未启用");
    assert!(!player.open(0, 2));
    assert!(!player.open(48_000, 0));

    audio_mock().frames_per_burst.store(240, Ordering::Release);
    audio_mock()
        .buffer_capacity_frames
        .store(1920, Ordering::Release);
    assert!(player.open(48_000, 2));
    assert!(player.is_open());
    assert_eq!(player.sample_rate_hz(), 48_000);
    assert_eq!(player.channels(), 2);

    // Calling open with identical params is idempotent.
    assert!(player.open(48_000, 2));
    {
        let d = audio_mock().data.lock().unwrap();
        assert_eq!(d.open_attempts.len(), 1);
        assert_eq!(
            d.open_attempts[0],
            (
                AAUDIO_SHARING_MODE_EXCLUSIVE,
                AAUDIO_PERFORMANCE_MODE_LOW_LATENCY,
                AAUDIO_USAGE_GAME
            )
        );
        assert_eq!(d.direction, AAUDIO_DIRECTION_OUTPUT);
        assert_eq!(d.format, AAUDIO_FORMAT_PCM_I16);
        assert_eq!(d.requested_buffer_size_frames, vec![480]);
    }

    let diag = player.diagnostics();
    assert!(diag.is_open);
    assert!(diag.is_exclusive);
    assert!(diag.is_low_latency);
    assert_eq!(diag.frames_per_burst, 240);
    assert_eq!(diag.buffer_size_frames, 480);
    assert_eq!(diag.buffer_capacity_frames, 1920);
    assert_eq!(diag.mode, "EXCLUSIVE FAST 2x240f");

    player.close();
    assert!(!player.is_open());
    assert_eq!(player.diagnostics().mode, "未启用");
    assert_eq!(audio_mock().data.lock().unwrap().stop_calls, 1);
    assert_eq!(audio_mock().data.lock().unwrap().close_calls, 1);
}

#[test]
fn audio_player_falls_back_to_shared_and_handles_callback_and_reopen() {
    let _guard = test_lock();
    reset_all_mocks();

    audio_mock()
        .fail_exclusive_open
        .store(true, Ordering::Release);
    audio_mock().frames_per_burst.store(192, Ordering::Release);
    audio_mock()
        .buffer_capacity_frames
        .store(300, Ordering::Release); // Smaller than 2 * 192 -> clamps to 300.

    let mut player = AudioPlayer::new();
    player.set_transport_mode(true);
    assert!(player.open(48_000, 2));
    {
        let d = audio_mock().data.lock().unwrap();
        assert_eq!(d.open_attempts.len(), 2);
        assert_eq!(d.open_attempts[0].0, AAUDIO_SHARING_MODE_EXCLUSIVE);
        assert_eq!(d.open_attempts[1].0, AAUDIO_SHARING_MODE_SHARED);
        assert_eq!(d.requested_buffer_size_frames, vec![300]);
    }
    let diag = player.diagnostics();
    assert!(!diag.is_exclusive);
    assert!(diag.is_low_latency);
    assert!(diag.ring.is_lan);

    // Push enough S16LE stereo frames to exceed LAN prefill (12ms * 48 = 576 frames = 2304 bytes).
    let pcm: Vec<u8> = (0..1024i16)
        .flat_map(|i| {
            let s = i.wrapping_mul(10);
            [s.to_ne_bytes(), s.to_ne_bytes()].concat()
        })
        .collect();
    player.push(&pcm);

    let mut out = vec![0u8; 256 * 2 * 2];
    let rc = audio_mock().invoke_data_callback(&mut out, 256);
    assert_eq!(rc, AAUDIO_CALLBACK_RESULT_CONTINUE);
    assert!(out.iter().any(|&b| b != 0));

    // Reset clears queued audio -> next callback emits silence.
    player.reset_buffer();
    let mut silence = vec![0x7Fu8; 128 * 2 * 2];
    assert_eq!(
        audio_mock().invoke_data_callback(&mut silence, 128),
        AAUDIO_CALLBACK_RESULT_CONTINUE
    );
    assert!(silence.iter().all(|&b| b == 0));

    // Error callback sets needs_reopen; next push transparently reopens the stream.
    audio_mock().invoke_error_callback(-899);
    assert!(player.needs_reopen());
    audio_mock()
        .fail_exclusive_open
        .store(false, Ordering::Release);
    player.push(&pcm);
    assert!(!player.needs_reopen());
    assert!(player.diagnostics().is_exclusive);

    // start failure cleans up stream without leaving player open.
    player.close();
    audio_mock()
        .fail_request_start
        .store(true, Ordering::Release);
    assert!(!player.open(48_000, 2));
    assert!(!player.is_open());
    assert_eq!(audio_mock().data.lock().unwrap().close_calls, 3);
}

// ---------------------------------------------------------------------------
// Unified ABI exports: dm_mobile_core_v1 & dm_android_engine_v1
// ---------------------------------------------------------------------------

fn invoke_core_json(op: &str, req: &str) -> String {
    let api_ptr = deskmate_android_ffi::dm_mobile_core_v1();
    assert!(!api_ptr.is_null());
    let api = unsafe { &*api_ptr };
    let mut out_len = 0usize;
    let out_ptr =
        unsafe { (api.invoke_json)(op.as_ptr(), op.len(), req.as_ptr(), req.len(), &mut out_len) };
    assert!(!out_ptr.is_null());
    assert!(out_len > 0);
    let json = unsafe {
        std::str::from_utf8(std::slice::from_raw_parts(out_ptr, out_len))
            .expect("valid utf-8 response")
            .to_owned()
    };
    unsafe { (api.free_string)(out_ptr, out_len) };
    json
}

#[test]
fn dm_mobile_core_v1_pressure_and_json_roundtrip() {
    let api_ptr = deskmate_android_ffi::dm_mobile_core_v1();
    assert!(!api_ptr.is_null());
    let api = unsafe { &*api_ptr };

    // Linear identity & clamping
    assert_eq!(
        (api.pressure_eval)(1, 1.0, 0.33, 0.33, 0.67, 0.67, 0.5),
        0.5
    );
    assert_eq!(
        (api.pressure_eval)(1, 1.0, 0.33, 0.33, 0.67, 0.67, -1.0),
        0.0
    );
    assert_eq!(
        (api.pressure_eval)(1, 1.0, 0.33, 0.33, 0.67, 0.67, 2.0),
        1.0
    );
    assert_eq!(
        (api.pressure_eval)(1, 1.0, 0.33, 0.33, 0.67, 0.67, f32::NAN),
        0.0
    );
    // Soft lifts mid pressure; Firm lowers mid pressure.
    let soft_mid = (api.pressure_eval)(0, 1.0, 0.0, 0.0, 0.0, 0.0, 0.5);
    let firm_mid = (api.pressure_eval)(2, 1.0, 0.0, 0.0, 0.0, 0.0, 0.5);
    assert!(soft_mid > 0.5, "soft_mid={soft_mid}");
    assert!(firm_mid < 0.5, "firm_mid={firm_mid}");
    // Gamma & custom Bezier
    let custom_gamma = (api.pressure_eval)(3, 2.0, 0.33, 0.33, 0.67, 0.67, 0.5);
    assert!(
        (custom_gamma - 0.25).abs() < 1e-3,
        "custom_gamma={custom_gamma}"
    );

    // Cold-path JSON round-trips
    let valid_prompt = invoke_core_json("vibe_coding.validate_prompt", r#"{"text":"run tests"}"#);
    assert!(valid_prompt.contains(r#""ok":true"#), "{valid_prompt}");
    assert!(
        valid_prompt.contains(r#""result":"valid""#),
        "{valid_prompt}"
    );

    let empty_prompt = invoke_core_json("vibe_coding.validate_prompt", r#"{"text":"   "}"#);
    assert!(
        empty_prompt.contains(r#""result":"empty""#),
        "{empty_prompt}"
    );

    let settings = invoke_core_json("mobile_workspace.search_settings", r#"{"query":"压感"}"#);
    assert!(settings.contains(r#""ok":true"#), "{settings}");
    assert!(
        settings.contains(r#""itemId":"stylus_pressure""#),
        "{settings}"
    );

    let modes = invoke_core_json(
        "mobile_workspace.search_work_modes",
        r#"{"query":"触控板","isPhone":true}"#,
    );
    assert!(modes.contains(r#""ok":true"#), "{modes}");
    assert!(modes.contains(r#""id":"keyboard_trackpad""#), "{modes}");

    let health = invoke_core_json(
        "connection_diagnostics.evaluate_health",
        r#"{"connected":true,"frameReady":true,"channelLabel":"USB","rttMs":5,"lossPct":0,"fps":60,"targetRefreshHz":60}"#,
    );
    assert!(health.contains(r#""ok":true"#), "{health}");
    assert!(health.contains(r#""title":"● 连接非常稳定""#), "{health}");

    let bad_op = invoke_core_json("unknown.op", "{}");
    assert!(bad_op.contains(r#""ok":false"#), "{bad_op}");
}

#[cfg(unix)]
#[test]
fn dm_android_engine_v1_handle_lifecycle_and_roundtrip() {
    let api_ptr = deskmate_android_ffi::backend::dm_android_engine_v1();
    assert!(!api_ptr.is_null());
    let api = unsafe { &*api_ptr };

    // Null handle safety
    unsafe {
        (api.destroy)(std::ptr::null_mut());
        assert!(!(api.set_work_mode)(std::ptr::null_mut(), 1));
        assert!(!(api.set_mic_muted)(std::ptr::null_mut(), true));
        assert_eq!((api.pump)(std::ptr::null_mut()).video_frames, 0);
        let mut buf = [0i8; 16];
        let n = (api.snapshot_json)(std::ptr::null(), buf.as_mut_ptr(), buf.len());
        assert_eq!(n, 2);
        let s = std::ffi::CStr::from_ptr(buf.as_ptr()).to_str().unwrap();
        assert_eq!(s, "{}");
    }

    let wake = WakePipe::new();
    let cfg = deskmate_protocol::session::DeviceSessionConfig::default();
    let handle = deskmate_android_ffi::backend::box_android_engine(wake.read_fd, cfg);
    assert!(!handle.is_null());

    unsafe {
        (api.set_viewport)(handle, 1920, 1080);
        (api.set_touch_enabled)(handle, true);
        (api.set_audio_playback_enabled)(handle, true);
        assert!((api.set_work_mode)(handle, 1));
        assert!((api.set_stream_quality)(handle, 1, 60));
        assert!((api.set_color_profile)(handle, 1));
        assert!((api.set_dynamic_range_mode)(handle, 0));
        let codec = std::ffi::CString::new("video/hevc").unwrap();
        (api.set_preferred_codec)(handle, codec.as_ptr());
        (api.set_preferred_resolution)(handle, 2560, 1600);
        (api.set_preferred_refresh_hz)(handle, 120);
        assert!((api.set_mic_muted)(handle, true));
        assert!(!(api.set_mic_capture_gate)(handle, true, 999, 999));

        (api.start)(handle);
        let _stats = (api.pump)(handle);

        let needed = (api.snapshot_json)(handle, std::ptr::null_mut(), 0);
        assert!(needed > 2, "expected non-empty snapshot json, got {needed}");
        let mut buf = vec![0i8; needed + 1];
        let written = (api.snapshot_json)(handle, buf.as_mut_ptr(), buf.len());
        assert_eq!(written, needed);
        let snap = std::ffi::CStr::from_ptr(buf.as_ptr()).to_str().unwrap();
        assert!(snap.starts_with('{') && snap.ends_with('}'), "{snap}");

        let tb_needed = (api.touchbar_state_json)(handle, std::ptr::null_mut(), 0);
        assert!(tb_needed >= 2);
        // Reserve headroom in case monotonic `now_us` rolls over a decimal digit between calls.
        let mut tb_buf = vec![0i8; tb_needed + 16];
        let tb_written = (api.touchbar_state_json)(handle, tb_buf.as_mut_ptr(), tb_buf.len());
        assert!(
            tb_written >= tb_needed && tb_written <= tb_needed + 4,
            "unexpected touchbar json length: needed={tb_needed}, written={tb_written}"
        );
        let tb_json = std::ffi::CStr::from_ptr(tb_buf.as_ptr()).to_str().unwrap();
        assert!(
            tb_json.starts_with('{') && tb_json.ends_with('}'),
            "{tb_json}"
        );

        let decision = (api.evaluate_reconnect)(handle, false, false, false, true, false, true);
        assert!(!decision.rebuild);

        let _stall = (api.evaluate_render_stall)(handle, 1_000);
        (api.stop)(handle);
        (api.destroy)(handle);
    }
}

#[test]
fn audio_player_reopens_after_transient_failure_and_respects_cooldown() {
    let _guard = test_lock();
    reset_all_mocks();

    let mut player = AudioPlayer::new();
    assert!(player.open(48_000, 2));
    assert!(player.is_open());

    let pcm: Vec<u8> = (0..1024i16)
        .flat_map(|i| {
            let s = i.wrapping_mul(10);
            [s.to_ne_bytes(), s.to_ne_bytes()].concat()
        })
        .collect();

    // Simulate AAudio route transition error + transient open failure.
    audio_mock().fail_all_open.store(true, Ordering::Release);
    audio_mock().invoke_error_callback(-899);
    assert!(player.needs_reopen());

    let attempts_before = audio_mock().data.lock().unwrap().open_attempts.len();
    player.push(&pcm);
    let attempts_after_first = audio_mock().data.lock().unwrap().open_attempts.len();
    assert_eq!(
        attempts_after_first,
        attempts_before + 2,
        "first failed reopen tries EXCLUSIVE + SHARED"
    );
    assert!(!player.is_open());
    // Format and needs_reopen must be preserved so recovery retries later.
    assert_eq!(player.sample_rate_hz(), 48_000);
    assert_eq!(player.channels(), 2);
    assert!(player.needs_reopen());

    // Rapid packets within the 250ms cooldown must NOT hammer openStream.
    for _ in 0..10 {
        player.push(&pcm);
    }
    assert_eq!(
        audio_mock().data.lock().unwrap().open_attempts.len(),
        attempts_after_first
    );

    // Wait past cooldown with the route recovered; next push reopens and outputs audio.
    thread::sleep(Duration::from_millis(270));
    audio_mock().fail_all_open.store(false, Ordering::Release);
    player.push(&pcm);
    assert!(player.is_open());
    assert!(!player.needs_reopen());
    assert!(
        audio_mock().data.lock().unwrap().open_attempts.len() > attempts_after_first,
        "expected reopen retry after cooldown elapsed"
    );

    let mut out = vec![0u8; 256 * 2 * 2];
    assert_eq!(
        audio_mock().invoke_data_callback(&mut out, 256),
        AAUDIO_CALLBACK_RESULT_CONTINUE
    );
    assert!(out.iter().any(|&b| b != 0));

    // Explicit close clears preserved format and needs_reopen.
    audio_mock().invoke_error_callback(-899);
    assert!(player.needs_reopen());
    player.close();
    assert_eq!(player.sample_rate_hz(), 0);
    assert_eq!(player.channels(), 0);
    assert!(!player.needs_reopen());
}

#[test]
fn audio_player_open_then_push_respects_reopen_cooldown() {
    let _guard = test_lock();
    reset_all_mocks();

    let mut player = AudioPlayer::new();
    assert!(player.open(48_000, 2));
    assert!(player.is_open());

    let pcm: Vec<u8> = (0..1024i16)
        .flat_map(|i| {
            let s = i.wrapping_mul(10);
            [s.to_ne_bytes(), s.to_ne_bytes()].concat()
        })
        .collect();

    // Simulate AAudio disconnect with transient open failure.
    audio_mock().fail_all_open.store(true, Ordering::Release);
    audio_mock().invoke_error_callback(-899);
    assert!(player.needs_reopen());

    let attempts_before = audio_mock().data.lock().unwrap().open_attempts.len();
    // Exact production MobileEngine sequence: `if self.audio.open(sr, ch) { self.audio.push(&data); }`.
    for _ in 0..10 {
        if player.open(48_000, 2) {
            player.push(&pcm);
        }
    }
    let attempts_after_burst = audio_mock().data.lock().unwrap().open_attempts.len();
    assert_eq!(
        attempts_after_burst,
        attempts_before + 2,
        "10 open()->push() frames within 250ms must only fire 1 reopen attempt (EXCLUSIVE + SHARED)"
    );
    assert!(!player.is_open());
    assert!(player.needs_reopen());

    // After 250ms cooldown expires and backend recovers, open()->push() reopens and outputs audio.
    thread::sleep(Duration::from_millis(270));
    audio_mock().fail_all_open.store(false, Ordering::Release);
    assert!(player.open(48_000, 2));
    player.push(&pcm);
    assert!(player.is_open());
    assert!(!player.needs_reopen());

    let mut out = vec![0u8; 256 * 2 * 2];
    assert_eq!(
        audio_mock().invoke_data_callback(&mut out, 256),
        AAUDIO_CALLBACK_RESULT_CONTINUE
    );
    assert!(out.iter().any(|&b| b != 0));
}

#[test]
fn flush_leaves_awaiting_keyframe_and_drops_pframes_until_keyframe() {
    let _guard = test_lock();
    reset_all_mocks();

    let mut decoder = VideoDecoder::default();
    let cfg = DecoderConfig {
        mime: "video/avc".to_string(),
        width: 1920,
        height: 1080,
        frame_rate: 60.0,
        ..DecoderConfig::default()
    };
    unsafe {
        decoder.open(&cfg, fake_window(0x3101), None).unwrap();
    }

    assert!(decoder.push(make_au(0x01), 100, true));
    assert!(wait_until(|| input_count() == 1, 1000));

    decoder.flush().unwrap();
    assert_eq!(codec_mock().data.lock().unwrap().flush_calls, 1);

    let dropped_before = decoder.stats().dropped;
    assert!(!decoder.push(make_au(0x02), 101, false));
    assert!(!decoder.push(make_au(0x03), 102, false));
    assert_eq!(decoder.stats().dropped, dropped_before + 2);
    assert_eq!(input_count(), 1);

    assert!(decoder.push(make_au(0x04), 200, true));
    assert!(decoder.push(make_au(0x05), 201, false));
    assert!(wait_until(|| input_count() == 3, 1000));
    {
        let d = codec_mock().data.lock().unwrap();
        assert_eq!(d.inputs[1].pts_us, 200);
        assert_ne!(d.inputs[1].flags & AMEDIACODEC_BUFFER_FLAG_KEY_FRAME, 0);
        assert_eq!(d.inputs[2].pts_us, 201);
        assert_eq!(d.inputs[2].flags, 0);
    }

    decoder.close();
}

#[test]
fn android_handle_slot_snapshot_does_not_block_behind_slow_stop() {
    use deskmate_android_ffi::backend::{create_android_runtime, AndroidHandleSlot};
    use deskmate_mobile_engine::{
        LanConnectOptions, LanRuntimeMedia, LanTransportConnector, LanTransportSession,
    };
    use std::sync::atomic::AtomicBool;

    struct BlockingLanConnector {
        entered: Arc<AtomicBool>,
    }

    impl LanTransportConnector for BlockingLanConnector {
        fn connect(
            &self,
            _options: &LanConnectOptions,
            _cancel: &AtomicBool,
            _media: LanRuntimeMedia,
        ) -> Result<Box<dyn LanTransportSession>, String> {
            self.entered.store(true, Ordering::Release);
            // Ignore cancel briefly so `stop()` blocks for its full 250ms stop timeout.
            thread::sleep(Duration::from_millis(350));
            Err("simulated slow teardown".to_owned())
        }
    }

    let entered = Arc::new(AtomicBool::new(false));
    let rt = create_android_runtime();
    rt.set_lan_connector(Some(Arc::new(BlockingLanConnector {
        entered: Arc::clone(&entered),
    })));
    let slot = Arc::new(AndroidHandleSlot::new(rt));

    slot.with_runtime(|r| {
        r.start_lan(LanConnectOptions::default())
            .expect("start_lan should spawn worker");
    });
    assert!(wait_until(|| entered.load(Ordering::Acquire), 1000));

    let slot_stop = Arc::clone(&slot);
    let stop_started = Arc::new(AtomicBool::new(false));
    let stop_started_t = Arc::clone(&stop_started);
    let stop_thread = thread::spawn(move || {
        stop_started_t.store(true, Ordering::Release);
        let t0 = Instant::now();
        slot_stop.with_runtime(|r| r.stop());
        t0.elapsed()
    });
    assert!(wait_until(|| stop_started.load(Ordering::Acquire), 500));
    thread::sleep(Duration::from_millis(20));

    // UI-thread snapshot MUST return immediately without waiting for the 250ms stop().
    let snap_t0 = Instant::now();
    let snap = slot.with_runtime(|r| r.snapshot_json());
    let snap_elapsed = snap_t0.elapsed();
    assert!(snap.starts_with('{'), "unexpected snapshot: {snap}");
    assert!(
        snap_elapsed < Duration::from_millis(100),
        "snapshot blocked behind stop(): {snap_elapsed:?}"
    );

    let stop_elapsed = stop_thread.join().unwrap();
    assert!(
        stop_elapsed >= Duration::from_millis(150),
        "expected stop() to wait on slow worker, got {stop_elapsed:?}"
    );

    // destroy() detaches the runtime cleanly; subsequent calls return default.
    let detached = slot.take_runtime().expect("runtime present before destroy");
    detached.stop();
    assert!(slot.take_runtime().is_none());
    assert_eq!(slot.with_runtime(|r| r.snapshot_json()), "");
}
