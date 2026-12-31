use std::sync::atomic::{AtomicU32, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

use deskmate_ohos_ffi::audio_player::AudioPlayer;
use deskmate_ohos_ffi::mic_capturer::MicCapturer;
use deskmate_ohos_ffi::sys::{
    self, mock, OH_AVCodecBufferAttr, OH_AVCodecCallback, OH_AudioCapturer_Callbacks,
    OH_AudioRenderer_Callbacks, OH_NativeXComponent, OH_NativeXComponent_Callback,
    OH_NativeXComponent_ExpectedRateRange, OH_NativeXComponent_TouchEvent,
    OH_NativeXComponent_TouchPoint, AUDIOSTREAM_INTERRUPT_FORCE, AUDIOSTREAM_INTERRUPT_HINT_PAUSE,
    AUDIOSTREAM_INTERRUPT_HINT_RESUME, AUDIOSTREAM_INTERRUPT_HINT_STOP,
    AUDIOSTREAM_LATENCY_MODE_FAST, AUDIOSTREAM_SOURCE_TYPE_MIC,
    AUDIOSTREAM_SOURCE_TYPE_VOICE_COMMUNICATION, AUDIOSTREAM_USAGE_GAME,
    OH_COLORSPACE_BT2020_PQ_LIMIT, OH_COLORSPACE_BT709_LIMIT, OH_COLORSPACE_P3_LIMIT,
    OH_NATIVEXCOMPONENT_RESULT_SUCCESS, OH_NATIVE_XCOMPONENT_MAX_TOUCH_POINTS_NUMBER,
};
use deskmate_ohos_ffi::video_decoder::{DecoderConfig, VideoDecoder};

fn wait_until(timeout: Duration, mut cond: impl FnMut() -> bool) -> bool {
    let deadline = Instant::now() + timeout;
    while Instant::now() < deadline {
        if cond() {
            return true;
        }
        thread::sleep(Duration::from_millis(2));
    }
    cond()
}

#[test]
fn ffi_struct_layouts_match_ohos_headers() {
    let ptr_sz = std::mem::size_of::<usize>();
    assert_eq!(
        std::mem::size_of::<OH_AudioRenderer_Callbacks>(),
        4 * ptr_sz
    );
    assert_eq!(
        std::mem::size_of::<OH_AudioCapturer_Callbacks>(),
        4 * ptr_sz
    );
    assert_eq!(std::mem::size_of::<OH_AVCodecCallback>(), 4 * ptr_sz);
    assert_eq!(
        std::mem::size_of::<OH_NativeXComponent_Callback>(),
        4 * ptr_sz
    );
    assert_eq!(std::mem::size_of::<OH_AVCodecBufferAttr>(), 24);
    assert_eq!(std::mem::offset_of!(OH_AVCodecBufferAttr, pts), 0);
    assert_eq!(std::mem::offset_of!(OH_AVCodecBufferAttr, size), 8);
    assert_eq!(std::mem::offset_of!(OH_AVCodecBufferAttr, offset), 12);
    assert_eq!(std::mem::offset_of!(OH_AVCodecBufferAttr, flags), 16);
    assert_eq!(
        std::mem::size_of::<OH_NativeXComponent_ExpectedRateRange>(),
        12
    );
    assert_eq!(OH_NATIVE_XCOMPONENT_MAX_TOUCH_POINTS_NUMBER, 10);
    assert_eq!(std::mem::size_of::<OH_NativeXComponent_TouchPoint>(), 64);
    assert_eq!(
        std::mem::offset_of!(OH_NativeXComponent_TouchPoint, deviceId),
        40
    );
    assert_eq!(
        std::mem::offset_of!(OH_NativeXComponent_TouchPoint, timeStamp),
        48
    );
    assert_eq!(
        std::mem::offset_of!(OH_NativeXComponent_TouchPoint, isPressed),
        56
    );
    assert_eq!(
        std::mem::offset_of!(OH_NativeXComponent_TouchEvent, touchPoints),
        56
    );
    assert_eq!(
        std::mem::offset_of!(OH_NativeXComponent_TouchEvent, numPoints),
        696
    );
    assert_eq!(std::mem::size_of::<OH_NativeXComponent_TouchEvent>(), 704);
}

#[test]
fn audio_player_uses_fast_game_240f_and_ring_buffer() {
    let mut player = AudioPlayer::new();
    assert!(!player.is_open());
    assert!(player.open(48_000, 2));
    assert!(player.is_open());
    assert_eq!(player.sample_rate_hz(), 48_000);
    assert_eq!(player.channels(), 2);

    let renderer = mock::last_renderer_handle().expect("renderer created");
    let snap = mock::renderer_snapshot(renderer).expect("renderer snapshot");
    assert_eq!(snap.usage, AUDIOSTREAM_USAGE_GAME);
    assert_eq!(snap.latency_mode, AUDIOSTREAM_LATENCY_MODE_FAST);
    assert_eq!(snap.callback_frame_size, 240);
    assert!(snap.started);

    let diag = player.diagnostics();
    assert!(diag.is_open);
    assert!(diag.latency_mode_fast);
    assert_eq!(diag.callback_frames, 240);
    assert_eq!(diag.mode, "FAST 240f");

    // Push 20ms of stereo S16LE (48000 * 0.02 * 4 = 3840 bytes) so prefill (8ms USB) is met.
    let mut pcm = vec![0u8; 3840];
    for (i, chunk) in pcm.as_chunks_mut::<2>().0.iter_mut().enumerate() {
        let sample = ((i as i32 % 100) * 100) as i16;
        chunk.copy_from_slice(&sample.to_le_bytes());
    }
    player.push(&pcm);

    let mut out = vec![0xAAu8; 960]; // 240 stereo frames
    assert_eq!(mock::invoke_renderer_write(renderer, &mut out), 0);
    assert_ne!(out, vec![0u8; 960]);

    // Pause interrupt requests reset; Resume interrupt marks restart.
    assert_eq!(
        mock::invoke_renderer_interrupt(
            renderer,
            AUDIOSTREAM_INTERRUPT_FORCE,
            AUDIOSTREAM_INTERRUPT_HINT_PAUSE
        ),
        0
    );
    assert_eq!(
        mock::invoke_renderer_interrupt(
            renderer,
            AUDIOSTREAM_INTERRUPT_FORCE,
            AUDIOSTREAM_INTERRUPT_HINT_RESUME
        ),
        0
    );
    assert!(player.needs_restart());

    player.set_transport_mode(true);
    assert!(player.diagnostics().ring.is_lan);

    player.close();
    assert!(!player.is_open());
    assert_eq!(player.diagnostics().mode, "未启用");
}

#[test]
fn mic_capturer_chunks_20ms_computes_rms_and_mutes() {
    let received: Arc<Mutex<Vec<Vec<u8>>>> = Arc::new(Mutex::new(Vec::new()));
    let received_cb = Arc::clone(&received);
    let rms_sink = Arc::new(AtomicU32::new(0));

    let mut mic = MicCapturer::new();
    mic.set_rms_sink(Some(Arc::clone(&rms_sink)));
    assert!(mic.open(
        48_000,
        1,
        true,
        Box::new(move |pcm, rate, ch| {
            assert_eq!(rate, 48_000);
            assert_eq!(ch, 1);
            received_cb.lock().unwrap().push(pcm.to_vec());
        }),
    ));
    assert_eq!(mic.chunk_bytes(), 1920);
    assert!(mic.aec_ns_enabled());

    let capturer = mock::last_capturer_handle().expect("capturer created");
    let snap = mock::capturer_snapshot(capturer).expect("capturer snapshot");
    assert_eq!(
        snap.source_type,
        AUDIOSTREAM_SOURCE_TYPE_VOICE_COMMUNICATION
    );
    assert_eq!(snap.latency_mode, AUDIOSTREAM_LATENCY_MODE_FAST);

    // Feed 1000 bytes then 1500 bytes -> emits 1 full 1920B chunk, keeps 580B remainder.
    let mut loud = vec![0u8; 2500];
    for chunk in loud.as_chunks_mut::<2>().0 {
        chunk.copy_from_slice(&8000i16.to_le_bytes());
    }
    assert_eq!(mock::invoke_capturer_read(capturer, &loud[..1000]), 0);
    assert_eq!(received.lock().unwrap().len(), 0);
    assert_eq!(mock::invoke_capturer_read(capturer, &loud[1000..]), 0);
    assert_eq!(received.lock().unwrap().len(), 1);
    assert_eq!(received.lock().unwrap()[0].len(), 1920);

    let rms = f32::from_bits(rms_sink.load(Ordering::Acquire));
    assert!(
        rms > 0.5 && rms <= 1.0,
        "expected speech RMS > 0.5, got {rms}"
    );

    // Stop interrupt clears accumulated remainder and requests reopen.
    assert_eq!(
        mock::invoke_capturer_interrupt(
            capturer,
            AUDIOSTREAM_INTERRUPT_FORCE,
            AUDIOSTREAM_INTERRUPT_HINT_STOP
        ),
        0
    );
    assert!(mic.needs_reopen());
    assert_eq!(mock::invoke_capturer_read(capturer, &loud[..1000]), 0);
    assert_eq!(received.lock().unwrap().len(), 1);

    // Mute drops data and clears RMS.
    mic.set_muted(true);
    assert_eq!(mock::invoke_capturer_read(capturer, &loud), 0);
    assert_eq!(received.lock().unwrap().len(), 1);
    assert_eq!(mic.rms_level(), 0.0);

    mic.close();
    assert!(!mic.is_open());
    assert!(!mic.needs_reopen());

    // Without AEC/NS, uses raw MIC source.
    assert!(mic.open(48_000, 1, false, Box::new(|_, _, _| {})));
    let cap2 = mock::last_capturer_handle().expect("capturer 2 created");
    assert_eq!(
        mock::capturer_snapshot(cap2).unwrap().source_type,
        AUDIOSTREAM_SOURCE_TYPE_MIC
    );
    assert!(!mic.needs_reopen());
    assert_eq!(
        mock::invoke_capturer_interrupt(
            cap2,
            AUDIOSTREAM_INTERRUPT_FORCE,
            AUDIOSTREAM_INTERRUPT_HINT_PAUSE
        ),
        0
    );
    assert!(mic.needs_reopen());
    mic.close();
}

#[test]
fn video_decoder_surface_lease_hdr10_fallback_and_first_frame_pump() {
    let caps = VideoDecoder::probe_hardware_capabilities();
    assert!(caps.supports_hevc_main10);
    assert!(caps.supports_hdr10);
    assert!(!caps.supports_hevc_444);
    assert_eq!(caps.hevc_hw_codec_name, "OMX.ohos.hevc.decoder.mock");

    let window = mock::create_window(true);
    let mut decoder = VideoDecoder::new(-1);
    let cfg = DecoderConfig {
        mime: "video/hevc".to_string(),
        width: 1920,
        height: 1080,
        frame_rate: 60.0,
        is_10bit: true,
        dynamic_range_mode: 2, // HDR10 PQ
        ..DecoderConfig::default()
    };
    assert!(unsafe { decoder.open(&cfg, window, false) });
    assert!(decoder.is_open());
    assert!(decoder.surface_attached());
    assert_eq!(decoder.attached_window(), window);
    let unknown_window = std::ptr::dangling_mut();
    assert!(!unsafe { decoder.set_surface(unknown_window) });
    assert_eq!(decoder.attached_window(), window);

    // Surface was leased (+1 ref count) and HDR10 PQ was tried then fell back to BT709_LIMIT.
    let ws = mock::window_snapshot(window).unwrap();
    assert_eq!(ws.ref_count, 2);
    assert_eq!(ws.width, 1920);
    assert_eq!(ws.height, 1080);
    assert_eq!(
        ws.color_space_history,
        vec![OH_COLORSPACE_BT2020_PQ_LIMIT, OH_COLORSPACE_BT709_LIMIT]
    );
    assert_eq!(ws.color_space, OH_COLORSPACE_BT709_LIMIT);

    // Switching color mode to P3 updates the leased window.
    decoder.set_color_profile_state(2, 0, false);
    assert_eq!(
        mock::window_snapshot(window).unwrap().color_space,
        OH_COLORSPACE_P3_LIMIT
    );

    // First-frame deadlock scenario: OnNeedInputBuffer arrives BEFORE push().
    let codec = decoder.codec_handle_for_test();
    let in_buf = mock::create_av_buffer(64 * 1024);
    mock::invoke_decoder_input_ready(codec, 7, in_buf);
    assert!(wait_until(Duration::from_millis(500), || {
        decoder.stats().input_callbacks == 1
    }));

    assert!(decoder.push(vec![0, 0, 0, 1, 0x26, 0x01], 1000, true));
    assert!(wait_until(Duration::from_millis(500), || {
        decoder.stats().input_buffers == 1
    }));

    // Simulate decoded output buffer ready & verify rendering stats.
    let out_buf = mock::create_av_buffer(16);
    mock::set_av_buffer_attr(
        out_buf,
        OH_AVCodecBufferAttr {
            pts: 1000,
            size: 16,
            offset: 0,
            flags: 0,
        },
    );
    mock::invoke_decoder_output_ready(codec, 3, out_buf);
    assert!(wait_until(Duration::from_millis(500), || {
        decoder.stats().frames_rendered == 1 && decoder.stats().keyframes_rendered == 1
    }));

    // Serialized Flush / Reset run cleanly on control thread.
    decoder.flush();
    assert!(wait_until(Duration::from_millis(500), || {
        mock::decoder_snapshot(codec).is_some_and(|d| d.flushes == 1)
    }));
    decoder.reset();
    assert!(wait_until(Duration::from_millis(500), || {
        mock::decoder_snapshot(codec).is_some_and(|d| d.resets == 1)
    }));

    assert!(decoder.reconfigure(&cfg));
    assert_eq!(decoder.attached_window(), window);
    assert_eq!(mock::window_snapshot(window).unwrap().ref_count, 2);

    // Close unreferences the leased window strictly after Stop/Destroy.
    decoder.close();
    assert!(!decoder.is_open());
    assert_eq!(mock::window_snapshot(window).unwrap().ref_count, 1);

    mock::destroy_av_buffer(in_buf);
    mock::destroy_av_buffer(out_buf);
}

#[test]
fn video_decoder_error_requests_recovery_and_xcomponent_rate_range() {
    let window = mock::create_window(false);
    let mut decoder = VideoDecoder::new(-1);
    let cfg = DecoderConfig {
        mime: "video/avc".to_string(),
        width: 1280,
        height: 720,
        frame_rate: 120.0,
        is_10bit: false,
        dynamic_range_mode: 0,
        ..DecoderConfig::default()
    };
    assert!(unsafe { decoder.open(&cfg, window, true) });

    let codec = decoder.codec_handle_for_test();
    mock::invoke_decoder_error(codec, 7);
    assert!(wait_until(Duration::from_millis(500), || {
        decoder.consume_recovery_request()
    }));
    decoder.close();

    let fake_xc = 0x1234_usize as *mut OH_NativeXComponent;
    let range = OH_NativeXComponent_ExpectedRateRange {
        min: 60,
        max: 120,
        expected: 120,
    };
    assert_eq!(
        unsafe { sys::set_expected_frame_rate_range(fake_xc, range) },
        Some(OH_NATIVEXCOMPONENT_RESULT_SUCCESS)
    );
    let mut result = -1;
    assert!(unsafe {
        deskmate_ohos_ffi::dm_ohos_rs_set_expected_frame_rate(fake_xc, 90, &mut result)
    });
    assert_eq!(result, OH_NATIVEXCOMPONENT_RESULT_SUCCESS);
    let ranges = mock::registry()
        .lock()
        .unwrap()
        .expected_rate_ranges
        .clone();
    assert!(ranges.contains(&range));
    assert!(ranges.contains(&OH_NativeXComponent_ExpectedRateRange {
        min: 90,
        max: 90,
        expected: 90,
    }));
}

#[test]
fn mobile_core_v1_pressure_and_json_round_trip() {
    let api = deskmate_ohos_ffi::dm_mobile_core_v1();
    assert!(!api.is_null());
    let api = unsafe { &*api };
    assert_eq!(api.abi_version, 1);
    assert_eq!(
        api.struct_size as usize,
        std::mem::size_of::<deskmate_mobile_core::cabi::MobileCoreApi>()
    );

    // Linear mode = 1, gamma = 1.0 -> identity.
    let linear = (api.pressure_eval)(1, 1.0, 0.33, 0.33, 0.67, 0.67, 0.42);
    assert!((linear - 0.42).abs() < 1e-5, "linear got {linear}");

    // Soft mode = 0 -> boosts light touch pressure.
    let soft = (api.pressure_eval)(0, 1.0, 0.0, 0.0, 0.0, 0.0, 0.25);
    assert!(soft > 0.25 && soft <= 1.0, "soft got {soft}");

    // Invoke JSON command and release Rust-allocated string through free_string.
    let op = b"vibe_coding.validate_prompt";
    let req = br#"{"text":"hello deskmate"}"#;
    let mut out_len: usize = 0;
    let json = unsafe {
        let out_ptr =
            (api.invoke_json)(op.as_ptr(), op.len(), req.as_ptr(), req.len(), &mut out_len);
        assert!(!out_ptr.is_null());
        assert!(out_len > 0);
        let slice = std::slice::from_raw_parts(out_ptr, out_len);
        let text = std::str::from_utf8(slice).expect("utf8 json").to_owned();
        (api.free_string)(out_ptr, out_len);
        text
    };
    assert!(json.contains("\"ok\":true"), "unexpected json: {json}");
    assert!(
        json.contains("\"result\":\"valid\""),
        "unexpected json: {json}"
    );
}

#[cfg(unix)]
#[test]
fn ohos_engine_v1_handle_lifecycle_and_round_trip() {
    use deskmate_ohos_ffi::backend::{create_ohos_engine, dm_ohos_engine_v1};
    use deskmate_protocol::session::DeviceSessionConfig;
    use std::ffi::CString;

    let api_ptr = dm_ohos_engine_v1();
    assert!(!api_ptr.is_null());
    let api = unsafe { &*api_ptr };

    let handle = create_ohos_engine(-1, -1, DeviceSessionConfig::default());
    assert!(!handle.is_null());

    unsafe {
        (api.start)(handle);
        (api.set_viewport)(handle, 2560, 1600);
        (api.set_touch_enabled)(handle, true);
        (api.set_audio_playback_enabled)(handle, true);
        let codec = CString::new("hevc").expect("cstring");
        (api.set_preferred_codec)(handle, codec.as_ptr());
        (api.set_preferred_resolution)(handle, 2560, 1600);
        (api.set_preferred_refresh_hz)(handle, 120);
        let _ = (api.set_mic_muted)(handle, true);
        let _ = (api.pump)(handle);

        let mut buf = vec![0i8; 4096];
        let written = (api.snapshot_json)(handle, buf.as_mut_ptr(), buf.len());
        assert!(written > 0);
        let len = written.min(buf.len() - 1);
        let snap_bytes: Vec<u8> = buf[..len].iter().map(|&b| b as u8).collect();
        let snap = std::str::from_utf8(&snap_bytes).expect("utf8 snapshot");
        assert!(snap.starts_with('{') && snap.ends_with('}'), "snap={snap}");

        let tb_written = (api.touchbar_state_json)(handle, buf.as_mut_ptr(), buf.len());
        assert!(tb_written > 0);

        (api.stop)(handle);
        (api.destroy)(handle);
    }
}

#[test]
fn ohos_decoder_progress_and_audio_backend_parity() {
    use deskmate_mobile_engine::{AudioOutputBackend, VideoDecoderBackend, VideoDecoderConfig};
    use deskmate_ohos_ffi::audio_player::AudioPlayer;
    use deskmate_ohos_ffi::video_decoder::VideoDecoder;

    let mut decoder = VideoDecoder::new(-1);
    let window = mock::create_window(false);
    let cfg = VideoDecoderConfig {
        mime: "video/avc".to_string(),
        width: 1280,
        height: 720,
        frame_rate: 60.0,
        color_mode: 0,
        is_10bit: false,
        dynamic_range_mode: 0,
        preferred_codec_name: String::new(),
        lan_mode: true,
    };
    unsafe {
        VideoDecoderBackend::open(&mut decoder, &cfg, window.cast())
            .expect("open mock ohos decoder");
    }
    // Non-keyframe dropped while waiting for initial keyframe must return false from push().
    assert!(!VideoDecoderBackend::push(
        &mut decoder,
        &[0, 0, 0, 1, 0x41],
        16_667,
        false
    ));
    let progress = VideoDecoderBackend::progress(&decoder).expect("OHOS progress() must be Some");
    assert!(progress.waiting_for_keyframe);
    assert_eq!(progress.waiting_keyframe_drops, 1);
    assert_eq!(progress.dropped, 1);
    assert_eq!(progress.submitted, 0);
    assert_eq!(progress.decode_avg_ms, -1.0);
    VideoDecoderBackend::close(&mut decoder);

    let mut audio = AudioPlayer::new();
    AudioOutputBackend::set_lan_mode(&mut audio, true);
    assert!(AudioOutputBackend::diagnostics(&audio).is_some());
}

#[test]
fn p0_01_render_timestamp_uses_system_monotonic_clock() {
    let window = mock::create_window(false);
    let mut decoder = VideoDecoder::new(-1);
    let cfg = DecoderConfig {
        mime: "video/avc".to_string(),
        width: 1920,
        height: 1080,
        frame_rate: 120.0,
        is_10bit: false,
        dynamic_range_mode: 0,
        ..DecoderConfig::default()
    };
    assert!(unsafe { decoder.open(&cfg, window, true) });
    let codec = decoder.codec_handle_for_test();

    let in_buf = mock::create_av_buffer(64 * 1024);
    let out_buf = mock::create_av_buffer(16);
    mock::invoke_decoder_input_ready(codec, 0, in_buf);
    assert!(decoder.push(vec![0, 0, 0, 1, 0x65, 0x01], 1000, true));
    assert!(wait_until(Duration::from_millis(500), || {
        decoder.stats().input_buffers == 1
    }));

    let before_mono_ns = sys::monotonic_now_ns();
    mock::set_av_buffer_attr(
        out_buf,
        OH_AVCodecBufferAttr {
            pts: 1000,
            size: 16,
            offset: 0,
            flags: 0,
        },
    );
    mock::invoke_decoder_output_ready(codec, 1, out_buf);
    assert!(wait_until(Duration::from_millis(500), || {
        decoder.stats().frames_rendered == 1
    }));
    let after_mono_ns = sys::monotonic_now_ns();

    let snap = mock::decoder_snapshot(codec).expect("decoder snapshot");
    assert_eq!(snap.rendered_outputs.len(), 1);
    let render_ts_ns = snap.rendered_outputs[0].1;
    assert!(
        render_ts_ns >= before_mono_ns - 5_000_000 && render_ts_ns <= after_mono_ns + 250_000_000,
        "render timestamp {render_ts_ns} must be anchored to CLOCK_MONOTONIC [{before_mono_ns}, {after_mono_ns}]"
    );

    decoder.close();
    mock::destroy_av_buffer(in_buf);
    mock::destroy_av_buffer(out_buf);
}

#[test]
fn p1_02_live_color_profile_hot_switch_updates_surface_without_detach() {
    use deskmate_mobile_engine::{VideoDecoderBackend, VideoDecoderConfig};

    let window = mock::create_window(false);
    let mut decoder = VideoDecoder::new(-1);
    let cfg = VideoDecoderConfig {
        mime: "video/hevc".to_string(),
        width: 1920,
        height: 1080,
        frame_rate: 60.0,
        color_mode: 1, // StandardSrgb
        is_10bit: true,
        dynamic_range_mode: 1, // SDR 10-bit
        preferred_codec_name: String::new(),
        lan_mode: false,
    };
    unsafe {
        VideoDecoderBackend::open(&mut decoder, &cfg, window.cast()).expect("open decoder");
    }
    assert_eq!(
        mock::window_snapshot(window).unwrap().color_space,
        OH_COLORSPACE_BT709_LIMIT
    );

    // Live hot-switch sRGB -> Display P3 without detaching surface.
    assert!(VideoDecoderBackend::apply_color_profile(
        &mut decoder,
        2,
        1,
        true
    ));
    assert_eq!(
        mock::window_snapshot(window).unwrap().color_space,
        OH_COLORSPACE_P3_LIMIT
    );

    // Live hot-switch 10-bit SDR -> HDR10 PQ without detaching surface.
    assert!(VideoDecoderBackend::apply_color_profile(
        &mut decoder,
        2,
        2,
        true
    ));
    assert_eq!(
        mock::window_snapshot(window).unwrap().color_space,
        OH_COLORSPACE_BT2020_PQ_LIMIT
    );

    // Live downgrade back to 8-bit sRGB.
    assert!(VideoDecoderBackend::apply_color_profile(
        &mut decoder,
        1,
        0,
        false
    ));
    assert_eq!(
        mock::window_snapshot(window).unwrap().color_space,
        OH_COLORSPACE_BT709_LIMIT
    );

    VideoDecoderBackend::close(&mut decoder);
}

#[test]
fn p1_03_pframe_input_failure_purges_queued_dependent_pframes() {
    let window = mock::create_window(false);
    let mut decoder = VideoDecoder::new(-1);
    let cfg = DecoderConfig {
        mime: "video/avc".to_string(),
        width: 1280,
        height: 720,
        frame_rate: 60.0,
        is_10bit: false,
        dynamic_range_mode: 0,
        ..DecoderConfig::default()
    };
    assert!(unsafe { decoder.open(&cfg, window, false) });
    let codec = decoder.codec_handle_for_test();

    // 1) Initial keyframe succeeds with a large buffer.
    let big_buf = mock::create_av_buffer(64 * 1024);
    mock::invoke_decoder_input_ready(codec, 0, big_buf);
    assert!(decoder.push(vec![0, 0, 0, 1, 0x65, 0x01], 1000, true));
    assert!(wait_until(Duration::from_millis(500), || {
        decoder.stats().input_buffers == 1
    }));

    // 2) Queue 3 dependent P-frames BEFORE the next input buffer arrives:
    //    P1 is oversized for the 8-byte buffer (triggers capacity failure),
    //    P2 and P3 depend on P1 and MUST be purged without reaching the codec!
    assert!(decoder.push(vec![0xAA; 32], 2000, false));
    assert!(decoder.push(vec![0xBB; 4], 3000, false));
    assert!(decoder.push(vec![0xCC; 4], 4000, false));

    let tiny_buf = mock::create_av_buffer(8);
    mock::invoke_decoder_input_ready(codec, 1, tiny_buf);
    assert!(wait_until(Duration::from_millis(500), || {
        decoder.stats().output_errors == 1 && decoder.stats().waiting_for_keyframe
    }));

    // Provide another big input buffer: P2 and P3 MUST NOT be submitted!
    mock::invoke_decoder_input_ready(codec, 2, big_buf);
    thread::sleep(Duration::from_millis(30));
    assert_eq!(
        decoder.stats().input_buffers,
        1,
        "dependent P-frames after failed P-frame must be purged and never submitted"
    );
    assert!(decoder.consume_keyframe_request());

    // Subsequent P-frame while waiting is rejected; fresh keyframe resumes decoding.
    assert!(!decoder.push(vec![0xDD; 4], 5000, false));
    assert!(decoder.push(vec![0, 0, 0, 1, 0x65, 0x02], 6000, true));
    assert!(wait_until(Duration::from_millis(500), || {
        decoder.stats().input_buffers == 2
    }));

    decoder.close();
    mock::destroy_av_buffer(big_buf);
    mock::destroy_av_buffer(tiny_buf);
}
