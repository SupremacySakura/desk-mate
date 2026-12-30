//! Shared mobile session engine composing protocol, transport, and mobile-core crates.

pub mod audio_abi;
pub mod audio_ring_buffer;
pub mod engine;
pub mod engine_abi;
pub mod engine_snapshot;
pub mod engine_state;
#[cfg(unix)]
pub mod fd_abi;
#[cfg(unix)]
pub mod fd_byte_io;
pub mod media;
pub mod mic_abi;
pub mod mic_lifecycle;
pub mod mic_pcm_ring;
pub mod qr_decoder;
pub mod reconnect_policy;
pub mod runtime;
pub mod runtime_abi;
pub mod runtime_diag;
pub mod runtime_lan;
pub mod runtime_touch;
pub mod video_recovery_policy;

pub use audio_ring_buffer::{
    AudioPcmRingBuffer, AudioRingConsumer, AudioRingDiagnostics, AudioRingProducer,
};
pub use engine::{MobileDeviceBoundary, MobileEngine, MobilePumpStats};
pub use engine_abi::{
    write_utf8_to_buf, EngineApi, EngineClipboardCallbackFn, EngineHandle, EnginePumpStatsC,
    EngineReconnectDecisionC, EngineTouchSampleC,
};
pub use engine_snapshot::{escape_json_string, EngineSnapshot, JsonWriter};
pub use engine_state::{
    base64_encode, ClipboardCallback, ClipboardState, MicOrchestrator, MicTelemetry,
    OrderedInputItem, OrderedInputQueue, StreamPreferences, TouchBarCache, TransportKind,
};
#[cfg(unix)]
pub use fd_byte_io::{FdByteIo, FdByteIoStats, PollFd};
pub use media::{AudioOutputBackend, VideoDecoderBackend, VideoDecoderConfig, VideoProgress};
pub use mic_lifecycle::{
    detach_invalid_active_capturer_locked, drain_mic_pcm_queue, enqueue_mic_control_message_locked,
    handle_mic_driver_unavailable_locked, reuse_active_mic_capture_locked,
    start_mic_capture_with_cleanup, stop_and_cleanup_mic_capture, MicCaptureContext,
    MicCaptureHooks, MicCaptureState, MicCapturerBackend, MicDriverStatusFlags, PcmCallback,
};
pub use mic_pcm_ring::{
    MicPcmPacket, MicPcmRing, MicRealtimeState, MIC_PCM_MAX_BYTES, MIC_PCM_RING_CAPACITY,
};
pub use qr_decoder::decode_qr_luma;
pub use reconnect_policy::{
    evaluate_session_rebuild, evaluate_session_rebuild_with_max,
    render_stall_timeout_ms_for_attempt, RenderStallDecision, RenderStallRecoveryPolicy,
    SessionRebuildDecision, MAX_CONSECUTIVE_RENDER_STALL_RECOVERIES, MAX_SESSION_REBUILDS,
    RENDER_STALL_BACKOFF_MS, RENDER_STALL_RECENT_RX_WINDOW_MS,
    RENDER_STALL_RESET_MIN_RENDERED_FRAMES,
};
pub use runtime::{
    ClipboardSendResult, LanConnectOptions, LanLinkStats, LanRuntimeMedia, LanTransportConnector,
    LanTransportSession, MobileSessionRuntime, NativeMicStartOutcome, NoopMicCapturer,
    ReceivedLanVideoFrame, RuntimeStopHandle, SystemMonotonicClock,
};
pub use runtime_abi::{
    apply_update_mirror_prefix, parse_and_verify_update_manifest_json, parse_lan_pairing_uri_json,
    verify_update_artifact_file_msg, MobileRuntimeApi, MobileRuntimeHandle, RuntimeDeviceConfigC,
    RuntimeLanConnectOptionsC, MOBILE_INITIAL_IDR_TIMEOUT_NS, MOBILE_RUNTIME_ABI_VERSION,
    MOBILE_STAGE_TIMEOUT_NS,
};
pub use runtime_diag::{
    serialize_unified_snapshot_json, MobilePerformanceDiagnostics, RuntimeSnapshotFields,
};
pub use runtime_lan::{
    discover_lan_hosts_json, discover_lan_hosts_on_port_json, discover_lan_hosts_with_ifaces_json,
    forget_lan_host, get_lan_trusted_hosts_json, probe_lan_host_json, TransportLanConnector,
    TransportLanSession,
};
pub use runtime_touch::{pack_trackpad_tuning, DisplayTouchController, POST_PEN_TOUCH_SUPPRESS_NS};
pub use video_recovery_policy::{
    apply_video_decoder_push, execute_lan_decoder_rebuild, execute_lan_idr_request,
    execute_lan_idr_request_with_accounting, map_decoder_recovery_reason, DecoderJitterSnapshot,
    DecoderJitterTracker, DisplayRecoveryWatchdog, DisplayWatchdogAction, DisplayWatchdogSample,
    IdrRequestResult, LanDecoderRebuildOutcome, LanFramePacer, LanIdrAccountingOutcome,
    LanIdrRequestOutcome, LanRecoveryAction, LanRecoveryCoordinatorStats, LanStallRecoveryWatchdog,
    LanVideoRecoveryCoordinator, LanWatchdogSample, VideoDecoderPushCounters, VideoPushDecision,
    VideoPushOutcome, VideoQueueRecoveryPolicy, VideoQueueRecoveryStats,
    DEFAULT_DECODER_JITTER_WINDOW_NS, DISPLAY_LOCAL_RECOVERY_GRACE_MS,
    DISPLAY_RENDER_DEAD_TIMEOUT_MS, LAN_IDR_RESPONSE_WINDOW_MS, LAN_KEYFRAME_DECODE_GRACE_MS,
    LAN_RENDER_STALL_TIMEOUT_MS, LAN_WAITING_KEYFRAME_ESCALATION_MS, VIDEO_MAX_QUEUED_FRAMES,
    VIDEO_MIN_IDR_REQUEST_INTERVAL_NS,
};

/// Returns the wire protocol version used by the mobile engine.
pub const fn engine_protocol_version() -> u16 {
    deskmate_transport::transport_protocol_version()
}

/// Delegates to `deskmate_mobile_core::pressure_curve_smoke` to verify crate wiring.
pub fn sample_pressure(raw: f32, gamma: f32) -> f32 {
    deskmate_mobile_core::pressure_curve_smoke(raw, gamma)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn engine_exposes_protocol_and_pressure_curve() {
        assert_eq!(
            engine_protocol_version(),
            deskmate_protocol::PROTOCOL_VERSION
        );
        assert!((sample_pressure(0.25, 0.5) - 0.5).abs() < 1e-6);
    }
}
