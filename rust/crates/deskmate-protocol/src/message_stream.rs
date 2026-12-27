//! Byte-stream framing decoder and video fragment reassembler.
//!
//! Byte-for-byte equivalent to `core/src/message_stream.cpp`.

use crate::protocol::{
    decode_header, is_supported_message_type, ErrorAction, ErrorCode, Header, MessageType,
    ProtocolError, K_FLAG_RECOVERY_IDR, K_MAX_VIDEO_FRAGMENTS, K_MAX_VIDEO_FRAME_PAYLOAD,
    K_WIRE_HEADER_SIZE,
};

const K_FEED_CHUNK_SIZE: usize = 16 * 1024;

fn load_u32_le(bytes: &[u8], offset: usize) -> u32 {
    u32::from_le_bytes([
        bytes[offset],
        bytes[offset + 1],
        bytes[offset + 2],
        bytes[offset + 3],
    ])
}

fn sequence_is_newer(candidate: u32, reference: u32) -> bool {
    let delta = candidate.wrapping_sub(reference);
    delta != 0 && delta < 0x8000_0000
}

fn same_frame_identity(left: &Header, right: &Header) -> bool {
    left.session_nonce == right.session_nonce
        && left.video_stream_id == right.video_stream_id
        && left.seq == right.seq
        && left.flags == right.flags
        && left.fragment_total == right.fragment_total
        && left.timestamp_us == right.timestamp_us
}

/// Filter configuration for [`MessageStreamDecoder`].
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct StreamDecoderConfig {
    pub expected_session_nonce: u32,
    pub expected_video_stream_id: u32,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum StreamEventKind {
    #[default]
    Message,
    VideoFrame,
    RejectedMessage,
    StreamError,
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct StreamEvent {
    pub kind: StreamEventKind,
    pub header: Header,
    pub payload: Vec<u8>,
    pub recovery_id: Option<u32>,
    pub error: ProtocolError,
}

/// Incremental wire-frame decoder with 255-fragment video reassembly and
/// stream-generation resynchronization.
pub struct MessageStreamDecoder {
    config: StreamDecoderConfig,
    pending: Vec<u8>,
    read_offset: usize,
    failed: bool,
    active_header: Option<Header>,
    discard_remaining: u32,
    resyncing: bool,

    video_header: Option<Header>,
    video_fragments: Box<[Option<Vec<u8>>]>,
    video_fragments_received: usize,
    video_payload_bytes: usize,
    last_completed_video_seq: Option<u32>,
    ignored_video_seq: Option<u32>,
}

impl Default for MessageStreamDecoder {
    fn default() -> Self {
        Self::new(StreamDecoderConfig::default())
    }
}

impl MessageStreamDecoder {
    #[must_use]
    pub fn new(config: StreamDecoderConfig) -> Self {
        Self {
            config,
            pending: Vec::new(),
            read_offset: 0,
            failed: false,
            active_header: None,
            discard_remaining: 0,
            resyncing: false,
            video_header: None,
            video_fragments: vec![None; K_MAX_VIDEO_FRAGMENTS as usize].into_boxed_slice(),
            video_fragments_received: 0,
            video_payload_bytes: 0,
            last_completed_video_seq: None,
            ignored_video_seq: None,
        }
    }

    pub fn feed(&mut self, bytes: &[u8]) -> Vec<StreamEvent> {
        let mut events = Vec::new();
        if self.failed || bytes.is_empty() {
            return events;
        }

        let mut offset = 0usize;
        while offset < bytes.len() && !self.failed {
            let amount = K_FEED_CHUNK_SIZE.min(bytes.len() - offset);
            self.pending
                .extend_from_slice(&bytes[offset..offset + amount]);
            offset += amount;
            self.drain(&mut events);
            self.compact_pending();
        }
        events
    }

    pub fn reset(&mut self, config: StreamDecoderConfig) {
        self.config = config;
        self.pending.clear();
        self.read_offset = 0;
        self.failed = false;
        self.active_header = None;
        self.discard_remaining = 0;
        self.resyncing = false;
        self.reset_video_reassembly();
    }

    pub fn update_stream_filter(&mut self, session_nonce: u32, video_stream_id: u32) {
        self.config.expected_session_nonce = session_nonce;
        self.config.expected_video_stream_id = video_stream_id;
        self.discard_active_header_if_stream_mismatch(session_nonce, video_stream_id);
        self.reset_video_reassembly();
    }

    pub fn retarget_video_stream(&mut self, video_stream_id: u32) {
        self.config.expected_video_stream_id = video_stream_id;
        if self.active_header.is_some() {
            // Preserve pipelined Control/Clock/Audio headers; only drop an in-flight
            // Video/Input message belonging to a different stream or session.
            self.discard_active_header_if_stream_mismatch(
                self.config.expected_session_nonce,
                video_stream_id,
            );
        } else if self.discard_remaining == 0 && self.pending.len() - self.read_offset > 0 {
            // Only a partial header (1..31 bytes) of the abandoned stream arrived. Its
            // payload length is unknown, so resynchronize on the next structurally
            // valid header instead of splicing leftover bytes onto the next header.
            self.resyncing = true;
        }
        self.reset_video_reassembly();
    }

    #[must_use]
    pub const fn failed(&self) -> bool {
        self.failed
    }

    #[must_use]
    pub const fn config(&self) -> &StreamDecoderConfig {
        &self.config
    }

    #[must_use]
    pub const fn active_video_header(&self) -> Option<&Header> {
        self.video_header.as_ref()
    }

    fn clear_video_fragments(&mut self) {
        for slot in self.video_fragments.iter_mut() {
            *slot = None;
        }
        self.video_fragments_received = 0;
        self.video_payload_bytes = 0;
    }

    fn reset_video_reassembly(&mut self) {
        self.video_header = None;
        self.clear_video_fragments();
        self.last_completed_video_seq = None;
        self.ignored_video_seq = None;
    }

    fn discard_active_header_if_stream_mismatch(
        &mut self,
        session_nonce: u32,
        video_stream_id: u32,
    ) {
        let Some(active) = self.active_header else {
            return;
        };
        let carries_stream = active.msg_type == MessageType::Video as u8
            || active.msg_type == MessageType::Input as u8;
        if !carries_stream {
            return;
        }
        let nonce_mismatch = session_nonce != 0 && active.session_nonce != session_nonce;
        let stream_mismatch = video_stream_id != 0 && active.video_stream_id != video_stream_id;
        if stream_mismatch || nonce_mismatch {
            self.discard_remaining = active.payload_len;
            self.active_header = None;
        }
    }

    fn drain(&mut self, events: &mut Vec<StreamEvent>) {
        while !self.failed {
            let available = self.pending.len() - self.read_offset;

            if self.resyncing {
                if !self.resynchronize() {
                    return;
                }
                continue;
            }

            if self.discard_remaining != 0 {
                if available == 0 {
                    return;
                }
                let amount = available.min(self.discard_remaining as usize);
                self.read_offset += amount;
                self.discard_remaining -= amount as u32;
                continue;
            }

            if let Some(header) = self.active_header {
                let payload_len = header.payload_len as usize;
                if available < payload_len {
                    return;
                }
                let payload =
                    self.pending[self.read_offset..self.read_offset + payload_len].to_vec();
                self.read_offset += payload_len;
                self.active_header = None;
                self.handle_payload(header, payload, events);
                continue;
            }

            if available < K_WIRE_HEADER_SIZE {
                return;
            }

            let header_bytes =
                &self.pending[self.read_offset..self.read_offset + K_WIRE_HEADER_SIZE];
            let header = match decode_header(header_bytes) {
                Ok(h) => h,
                Err(err) => {
                    self.fail(err, events);
                    return;
                }
            };
            self.read_offset += K_WIRE_HEADER_SIZE;

            if !is_supported_message_type(header.msg_type) {
                self.reject(
                    header,
                    ProtocolError {
                        code: ErrorCode::UnsupportedMessageType,
                        action: ErrorAction::DiscardMessage,
                        detail: "message type is not supported by protocol revision 1",
                    },
                    events,
                );
                self.discard_remaining = header.payload_len;
                continue;
            }
            if self.config.expected_session_nonce != 0
                && header.session_nonce != self.config.expected_session_nonce
            {
                self.reject(
                    header,
                    ProtocolError {
                        code: ErrorCode::SessionMismatch,
                        action: ErrorAction::DiscardMessage,
                        detail: "packet belongs to a different session",
                    },
                    events,
                );
                self.discard_remaining = header.payload_len;
                continue;
            }
            let carries_stream = header.msg_type == MessageType::Video as u8
                || header.msg_type == MessageType::Input as u8;
            if carries_stream
                && self.config.expected_video_stream_id != 0
                && header.video_stream_id != self.config.expected_video_stream_id
            {
                self.reject(
                    header,
                    ProtocolError {
                        code: ErrorCode::VideoStreamMismatch,
                        action: ErrorAction::DiscardMessage,
                        detail: "packet belongs to a different video stream generation",
                    },
                    events,
                );
                self.discard_remaining = header.payload_len;
                continue;
            }

            self.active_header = Some(header);
        }
    }

    fn resynchronize(&mut self) -> bool {
        let available = self.pending.len() - self.read_offset;
        let mut offset = 0usize;
        while offset + K_WIRE_HEADER_SIZE <= available {
            let start = self.read_offset + offset;
            let candidate = &self.pending[start..start + K_WIRE_HEADER_SIZE];
            if let Ok(header) = decode_header(candidate) {
                if is_supported_message_type(header.msg_type)
                    && (self.config.expected_session_nonce == 0
                        || header.session_nonce == self.config.expected_session_nonce)
                {
                    let carries_stream = header.msg_type == MessageType::Video as u8
                        || header.msg_type == MessageType::Input as u8;
                    if !carries_stream
                        || self.config.expected_video_stream_id == 0
                        || header.video_stream_id == self.config.expected_video_stream_id
                    {
                        self.read_offset += offset;
                        self.resyncing = false;
                        return true;
                    }
                }
            }
            offset += 1;
        }
        // No header start found yet. Keep a tail that could be a partial header.
        let keep = available.min(K_WIRE_HEADER_SIZE - 1);
        self.read_offset = self.pending.len() - keep;
        false
    }

    fn compact_pending(&mut self) {
        if self.read_offset == 0 {
            return;
        }
        self.pending.drain(0..self.read_offset);
        self.read_offset = 0;
    }

    fn reject(&self, header: Header, error: ProtocolError, events: &mut Vec<StreamEvent>) {
        events.push(StreamEvent {
            kind: StreamEventKind::RejectedMessage,
            header,
            payload: Vec::new(),
            recovery_id: None,
            error,
        });
    }

    fn fail(&mut self, error: ProtocolError, events: &mut Vec<StreamEvent>) {
        self.failed = true;
        events.push(StreamEvent {
            kind: StreamEventKind::StreamError,
            header: Header::default(),
            payload: Vec::new(),
            recovery_id: None,
            error,
        });
        self.pending.clear();
        self.read_offset = 0;
        self.active_header = None;
        self.discard_remaining = 0;
        self.reset_video_reassembly();
    }

    fn handle_payload(&mut self, header: Header, payload: Vec<u8>, events: &mut Vec<StreamEvent>) {
        if header.msg_type == MessageType::Video as u8 {
            self.handle_video_fragment(header, payload, events);
            return;
        }
        events.push(StreamEvent {
            kind: StreamEventKind::Message,
            header,
            payload,
            recovery_id: None,
            error: ProtocolError::default(),
        });
    }

    fn handle_video_fragment(
        &mut self,
        header: Header,
        payload: Vec<u8>,
        events: &mut Vec<StreamEvent>,
    ) {
        if let Some(ignored) = self.ignored_video_seq {
            if ignored == header.seq {
                return;
            }
            self.ignored_video_seq = None;
        }

        match self.video_header {
            None => {
                if let Some(last_seq) = self.last_completed_video_seq {
                    if header.seq == last_seq || sequence_is_newer(last_seq, header.seq) {
                        self.ignored_video_seq = Some(header.seq);
                        self.emit_video_error(
                            header,
                            ErrorCode::OutOfOrderFrame,
                            "video frame arrived after a newer frame",
                            false,
                            events,
                        );
                        return;
                    }
                    if header.seq != last_seq.wrapping_add(1) {
                        self.emit_video_error(
                            header,
                            ErrorCode::SequenceDiscontinuity,
                            "video frame sequence has a gap",
                            false,
                            events,
                        );
                    }
                }
                self.start_video_frame(header);
            }
            Some(current) if header.seq != current.seq => {
                if sequence_is_newer(header.seq, current.seq) {
                    self.emit_video_error(
                        current,
                        ErrorCode::InterleavedFrame,
                        "a new video frame started before the previous frame completed",
                        true,
                        events,
                    );
                    self.start_video_frame(header);
                } else {
                    self.ignored_video_seq = Some(header.seq);
                    self.emit_video_error(
                        header,
                        ErrorCode::OutOfOrderFrame,
                        "video frame arrived after a newer frame",
                        false,
                        events,
                    );
                    return;
                }
            }
            Some(_) => {}
        }

        if let Some(current) = self.video_header {
            if !same_frame_identity(&header, &current) {
                self.emit_video_error(
                    header,
                    ErrorCode::FragmentMetadataMismatch,
                    "video fragment metadata does not match its frame",
                    true,
                    events,
                );
                return;
            }
        }

        let fragment_index = header.fragment_index as usize;
        if self.video_fragments[fragment_index].is_some() {
            self.emit_video_error(
                header,
                ErrorCode::DuplicateFragment,
                "video frame contains a duplicate fragment",
                true,
                events,
            );
            return;
        }

        self.video_payload_bytes += payload.len();
        if self.video_payload_bytes > K_MAX_VIDEO_FRAME_PAYLOAD {
            self.emit_video_error(
                header,
                ErrorCode::PayloadTooLarge,
                "reassembled video frame exceeds maximum frame size",
                true,
                events,
            );
            return;
        }
        self.video_fragments[fragment_index] = Some(payload);
        self.video_fragments_received += 1;

        if let Some(current) = self.video_header {
            if self.video_fragments_received == current.fragment_total as usize {
                self.complete_video_frame(events);
            }
        }
    }

    fn start_video_frame(&mut self, header: Header) {
        self.video_header = Some(header);
        self.clear_video_fragments();
    }

    fn emit_video_error(
        &mut self,
        header: Header,
        code: ErrorCode,
        detail: &'static str,
        retire_frame: bool,
        events: &mut Vec<StreamEvent>,
    ) {
        events.push(StreamEvent {
            kind: StreamEventKind::RejectedMessage,
            header,
            payload: Vec::new(),
            recovery_id: None,
            error: ProtocolError {
                code,
                action: ErrorAction::RequestRecovery,
                detail,
            },
        });

        if retire_frame {
            if let Some(active) = self.video_header.take() {
                self.ignored_video_seq = Some(active.seq);
                self.clear_video_fragments();
            }
        }
    }

    fn complete_video_frame(&mut self, events: &mut Vec<StreamEvent>) {
        let Some(frame_header) = self.video_header else {
            return;
        };
        let mut payload = Vec::with_capacity(self.video_payload_bytes);
        for index in 0..(frame_header.fragment_total as usize) {
            let Some(ref fragment) = self.video_fragments[index] else {
                self.emit_video_error(
                    frame_header,
                    ErrorCode::FragmentMetadataMismatch,
                    "video frame is missing a required fragment",
                    true,
                    events,
                );
                return;
            };
            payload.extend_from_slice(fragment);
        }

        let recovery_id = if (frame_header.flags & K_FLAG_RECOVERY_IDR) != 0 {
            if payload.len() < 4 {
                self.emit_video_error(
                    frame_header,
                    ErrorCode::RecoveryIdMissing,
                    "recovery IDR is missing its four-byte recovery_id prefix",
                    true,
                    events,
                );
                return;
            }
            let rid = load_u32_le(&payload, 0);
            payload.drain(0..4);
            Some(rid)
        } else {
            None
        };

        self.video_header = None;
        self.clear_video_fragments();
        self.last_completed_video_seq = Some(frame_header.seq);

        let mut header = frame_header;
        header.fragment_index = 0;
        header.payload_len = payload.len() as u32;
        events.push(StreamEvent {
            kind: StreamEventKind::VideoFrame,
            header,
            payload,
            recovery_id,
            error: ProtocolError::default(),
        });
    }
}
