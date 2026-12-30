//! Shared wire protocol primitives for DeskMate mobile & cross-platform Rust crates.
//!
//! Zero external crate dependencies (pure Rust `std`).

/// Current DeskMate wire protocol version.
pub const PROTOCOL_VERSION: u16 = 1;

pub mod device_session;
pub mod host_session;
pub mod io;
pub mod lan_crypto;
pub mod lan_fec;
pub mod lan_policy;
pub mod lan_transport;
pub mod lan_video;
pub mod lifecycle;
pub mod message_stream;
pub mod protocol;
pub mod recovery;
pub mod scheduler;
pub mod session;
mod session_shared_methods;
pub mod wire_abi;

pub use device_session::DeviceSession;
pub use host_session::HostSession;
pub use io::{
    ByteIo, IoResult, IoStatus, ManualClock, MonotonicClock, SteadyClock, WriteCompletion,
};
pub use lifecycle::{
    decode_clock_message, encode_clock_message, BorrowedAccessoryFd, ClockEstimate, ClockMessage,
    ClockMessageKind, ClockSample, ClockSyncEstimator, SurfaceLease, SurfaceOwner,
    SurfaceReferenceOps,
};
pub use message_stream::{MessageStreamDecoder, StreamDecoderConfig, StreamEvent, StreamEventKind};
pub use protocol::{is_multi_touch_frame_commit, is_multi_touch_frame_event, is_touch_input_kind};
pub use recovery::{
    decode_recovery_id, encode_recovery_id, DeviceRecoveryConfig, DeviceRecoveryGate,
    RecoveryFrameAction, K_RECOVERY_RETRY_NS,
};
pub use scheduler::{
    HostSendScheduler, IdrRequestReason, ScheduledVideoFrame, SchedulerIdrRequest,
    SchedulerOutputStats, SchedulerQueueStatus, SchedulerRecoveryCompletion,
    SchedulerRecoveryRecord, SchedulerRecoveryStats, SendSchedulerConfig,
};
pub use session::{
    session_failure_name, session_state_name, should_restart_session_on_same_link, AudioSendStatus,
    BoundaryResult, ClipboardSendStatus, DeviceBoundary, DeviceSessionConfig, EndpointCore,
    HostBoundary, HostEvent, HostInputState, HostSessionConfig, HostVideoState, NegotiatedStream,
    NoopDeviceBoundary, NoopHostBoundary, OrderedHostInputItem, ReceivedAudioFrame,
    ReceivedClipboardText, ReceivedTouchBarMessage, ReceivedVideoFrame, ReconfigurationPhase,
    ReconfigurationStatus, SessionCommandStatus, SessionFailure, SessionLimits, SessionState,
    VideoSendStatus,
};

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn protocol_version_is_positive() {
        assert_eq!(PROTOCOL_VERSION, 1);
    }
}
