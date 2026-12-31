//! Session orchestration state modules for [`crate::MobileEngine`]:
//! ordered input/text/pen queues, TouchBar cache, bidirectional clipboard sync,
//! microphone lifecycle orchestration, hot-switch stream configuration, and
//! transport/recovery tracking.

use std::collections::VecDeque;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::Arc;

use deskmate_protocol::protocol::{
    decode_touch_bar_lyric_state, decode_touch_bar_media_art, decode_touch_bar_media_state,
    decode_touch_bar_spectrum, decode_touch_bar_subscribe, decode_touch_bar_system_state,
    is_coalescable_input_event, is_critical_release_input_event, is_multi_touch_frame_commit,
    is_multi_touch_frame_event, try_coalesce_mouse_input_event, AudioCodec, AudioFrame,
    ColorProfileMessage, ColorProfileMode, ControlOpcode, DynamicRangeMode, InputEvent, InputKind,
    MicControlCommand, MicControlMessage, PenInputEvent, PenPhase, StreamQualityMessage,
    StreamQualityPreset, TouchBarArtFormat, TouchBarLyricStateMessage, TouchBarMediaArtMessage,
    TouchBarMediaStateMessage, TouchBarSpectrumMessage, TouchBarSystemStateMessage, WorkMode,
    K_AUDIO_FLAG_UPLINK_MIC, K_DEFAULT_MIC_CHANNELS, K_DEFAULT_MIC_SAMPLE_RATE_HZ,
    K_MIC_CONTROL_FLAG_ACK, K_MIC_CONTROL_FLAG_DRIVER_UNAVAILABLE, K_TB_SPECTRUM_FLAG_SILENT,
};
use deskmate_protocol::session::ReceivedTouchBarMessage;
use deskmate_transport::clipboard_sync::{ClipboardLoopGuard, ClipboardOutgoingDecision};
use deskmate_transport::input_frames::TouchTracker;

use crate::engine_snapshot::JsonWriter;
use crate::mic_lifecycle::{
    drain_mic_pcm_queue, enqueue_mic_control_message_locked, handle_mic_driver_unavailable_locked,
    start_mic_capture_with_cleanup, stop_and_cleanup_mic_capture, MicCaptureContext,
    MicCaptureHooks, MicDriverStatusFlags,
};

pub const MAX_QUEUED_INPUT: usize = 256;
pub const MAX_QUEUED_TEXT_INPUT: usize = 32;
pub const MAX_QUEUED_PEN_INPUT: usize = 256;
pub const MAX_QUEUED_TOUCHBAR: usize = 32;
pub const MAX_QUEUED_CLIPBOARD: usize = 8;
pub const MAX_QUEUED_MIC_CONTROL: usize = 16;
pub const MAX_QUEUED_MIC_UPLINK: usize = 8;

/// Callback invoked when a deduplicated inbound clipboard UTF-8 string arrives.
pub type ClipboardCallback = Arc<dyn Fn(&str) + Send + Sync + 'static>;

/// Ordered outbound input or text item preserving relative submission sequence.
#[derive(Debug, Clone, PartialEq)]
pub enum OrderedInputItem {
    Input(InputEvent),
    Text(String),
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct InputResyncFlags {
    pub touch: bool,
    pub key: bool,
    pub mouse: bool,
}

impl InputResyncFlags {
    #[must_use]
    pub const fn any(self) -> bool {
        self.touch || self.key || self.mouse
    }

    pub fn note_evicted(&mut self, ev: &InputEvent) {
        match ev.kind {
            InputKind::Key => self.key = true,
            InputKind::Mouse => self.mouse = true,
            InputKind::TouchDown
            | InputKind::TouchMove
            | InputKind::TouchUp
            | InputKind::TouchCancel
            | InputKind::Scroll
            | InputKind::Pen => self.touch = true,
        }
    }
}

/// Queue preserving strict FIFO ordering across pointer/keyboard input and UTF-8 text.
#[derive(Debug)]
pub struct OrderedInputQueue {
    input_queue: VecDeque<(u64, InputEvent)>,
    text_queue: VecDeque<(u64, String)>,
    pen_queue: VecDeque<PenInputEvent>,
    next_seq: u64,
    input_rejected: u64,
    input_resync: InputResyncFlags,
    touch_enabled: bool,
    touches: TouchTracker,
}

impl Default for OrderedInputQueue {
    fn default() -> Self {
        Self::new()
    }
}

pub(crate) const fn is_terminal_input_event(ev: &InputEvent) -> bool {
    is_critical_release_input_event(ev)
}

pub(crate) const fn is_coalescable_input(ev: &InputEvent) -> bool {
    is_coalescable_input_event(ev)
}

pub(crate) const fn is_critical_pen_phase(phase: PenPhase) -> bool {
    matches!(phase, PenPhase::Down | PenPhase::Up | PenPhase::Cancel)
}

pub(crate) const fn is_terminal_pen_phase(phase: PenPhase) -> bool {
    matches!(phase, PenPhase::Up | PenPhase::Cancel)
}

fn find_input_frame_end(queue: &VecDeque<(u64, InputEvent)>, start: usize) -> usize {
    if start >= queue.len() {
        return queue.len();
    }
    if !is_multi_touch_frame_event(&queue[start].1) {
        return start + 1;
    }
    let mut idx = start;
    while idx < queue.len() {
        if !is_multi_touch_frame_event(&queue[idx].1) {
            return idx;
        }
        if is_multi_touch_frame_commit(&queue[idx].1) {
            return idx + 1;
        }
        idx += 1;
    }
    queue.len()
}

fn frame_is_coalescable(queue: &VecDeque<(u64, InputEvent)>, start: usize, end: usize) -> bool {
    start < end && end <= queue.len() && (start..end).all(|i| is_coalescable_input(&queue[i].1))
}

fn frame_has_terminal_input(queue: &VecDeque<(u64, InputEvent)>, start: usize, end: usize) -> bool {
    (start..end.min(queue.len())).any(|i| is_terminal_input_event(&queue[i].1))
}

impl OrderedInputQueue {
    #[must_use]
    pub fn new() -> Self {
        Self {
            input_queue: VecDeque::new(),
            text_queue: VecDeque::new(),
            pen_queue: VecDeque::new(),
            next_seq: 0,
            input_rejected: 0,
            input_resync: InputResyncFlags::default(),
            touch_enabled: false,
            touches: TouchTracker::new(10),
        }
    }

    pub fn set_viewport(&mut self, width: u32, height: u32) {
        self.touches.set_viewport(width, height);
    }

    pub fn set_touch_enabled(&mut self, enabled: bool) {
        self.touch_enabled = enabled;
        if !enabled {
            self.touches.reset();
        }
    }

    #[must_use]
    pub const fn touch_enabled(&self) -> bool {
        self.touch_enabled
    }

    #[must_use]
    pub const fn input_rejected(&self) -> u64 {
        self.input_rejected
    }

    pub fn record_rejected(&mut self) {
        self.input_rejected = self.input_rejected.saturating_add(1);
    }

    pub fn take_input_resync_flags(&mut self) -> InputResyncFlags {
        std::mem::take(&mut self.input_resync)
    }

    pub fn take_input_resync_pending(&mut self) -> bool {
        self.take_input_resync_flags().any()
    }

    fn evict_input_range(&mut self, start: usize, end: usize, non_coalescable: bool) {
        let count = end.saturating_sub(start);
        for (_, ev) in self.input_queue.drain(start..end) {
            if non_coalescable {
                self.input_resync.note_evicted(&ev);
            }
        }
        self.input_rejected = self.input_rejected.saturating_add(count as u64);
    }

    pub fn push_input(&mut self, event: InputEvent) -> bool {
        self.push_input_frame(std::slice::from_ref(&event)) == 1
    }

    /// Atomically enqueues a whole input frame (e.g. multi-touch contact group).
    /// Either every event in `frame` is enqueued together (evicting whole older
    /// frames if needed for non-coalescable input), or the entire frame is
    /// rejected without splitting. Returns `frame.len()` on accept or `0` on drop.
    pub fn push_input_frame(&mut self, frame: &[InputEvent]) -> usize {
        if frame.is_empty() {
            return 0;
        }
        if frame.len() > MAX_QUEUED_INPUT {
            self.input_rejected = self.input_rejected.saturating_add(frame.len() as u64);
            return 0;
        }
        if frame.len() == 1 {
            if let Some((seq, last)) = self.input_queue.back_mut() {
                if seq.wrapping_add(1) == self.next_seq
                    && try_coalesce_mouse_input_event(last, &frame[0])
                {
                    return 1;
                }
            }
        }
        let incoming_coalescable = frame.iter().all(is_coalescable_input);
        let incoming_terminal = frame.iter().any(is_terminal_input_event);

        if incoming_coalescable && self.input_queue.len() + frame.len() > MAX_QUEUED_INPUT {
            self.input_rejected = self.input_rejected.saturating_add(frame.len() as u64);
            return 0;
        }

        while self.input_queue.len() + frame.len() > MAX_QUEUED_INPUT {
            // Pass 1: evict the oldest complete coalescable move/scroll frame without splitting.
            let mut evicted = false;
            let mut pos = 0;
            while pos < self.input_queue.len() {
                let end = find_input_frame_end(&self.input_queue, pos);
                if frame_is_coalescable(&self.input_queue, pos, end) {
                    self.evict_input_range(pos, end, false);
                    evicted = true;
                    break;
                }
                pos = end;
            }
            if evicted {
                continue;
            }
            // Pass 2: for critical/terminal events, evict oldest complete non-terminal frame.
            pos = 0;
            while pos < self.input_queue.len() {
                let end = find_input_frame_end(&self.input_queue, pos);
                if !frame_has_terminal_input(&self.input_queue, pos, end) {
                    self.evict_input_range(pos, end, true);
                    evicted = true;
                    break;
                }
                pos = end;
            }
            if evicted {
                continue;
            }
            // All queued frames contain releases. Only a new release can
            // displace one, with a host reset covering any lost release.
            if !incoming_terminal || self.input_queue.is_empty() {
                self.input_rejected = self.input_rejected.saturating_add(frame.len() as u64);
                return 0;
            }
            let first_end = find_input_frame_end(&self.input_queue, 0);
            self.evict_input_range(0, first_end, true);
        }

        for event in frame {
            let seq = self.next_seq;
            self.next_seq = self.next_seq.wrapping_add(1);
            self.input_queue.push_back((seq, *event));
        }
        frame.len()
    }

    pub fn push_text(&mut self, utf8: String) -> bool {
        if utf8.is_empty() || self.text_queue.len() >= MAX_QUEUED_TEXT_INPUT {
            self.input_rejected = self.input_rejected.saturating_add(1);
            return false;
        }
        let seq = self.next_seq;
        self.next_seq = self.next_seq.wrapping_add(1);
        self.text_queue.push_back((seq, utf8));
        true
    }

    pub fn push_pen(&mut self, event: PenInputEvent) -> bool {
        if self.pen_queue.len() >= MAX_QUEUED_PEN_INPUT {
            if !is_critical_pen_phase(event.phase) {
                self.input_rejected = self.input_rejected.saturating_add(1);
                return false;
            }
            if let Some(pos) = self
                .pen_queue
                .iter()
                .position(|e| !is_critical_pen_phase(e.phase))
            {
                let _ = self.pen_queue.remove(pos);
                self.input_rejected = self.input_rejected.saturating_add(1);
            } else if !is_terminal_pen_phase(event.phase) {
                self.input_rejected = self.input_rejected.saturating_add(1);
                return false;
            }
        }
        self.pen_queue.push_back(event);
        true
    }

    pub fn push_touch_snapshot(
        &mut self,
        samples: &[deskmate_transport::input_frames::TouchSample],
        cancel: bool,
        canvas_touch: bool,
        timestamp_us: u64,
    ) -> usize {
        if !self.touch_enabled && !cancel {
            return 0;
        }
        let mut events = self.touches.update(samples, cancel);
        for event in &mut events {
            if canvas_touch {
                event.flags |= deskmate_protocol::protocol::K_INPUT_FLAG_CANVAS_TOUCH;
            }
            event.timestamp_us = timestamp_us;
        }
        self.push_input_frame(&events)
    }

    /// Drains input and text items merged in strict submission sequence order.
    pub fn drain_ordered(&mut self) -> Vec<OrderedInputItem> {
        let mut out = Vec::with_capacity(self.input_queue.len() + self.text_queue.len());
        loop {
            match (self.input_queue.front(), self.text_queue.front()) {
                (Some((iseq, _)), Some((tseq, _))) => {
                    if *iseq <= *tseq {
                        let (_, ev) = self.input_queue.pop_front().unwrap();
                        out.push(OrderedInputItem::Input(ev));
                    } else {
                        let (_, text) = self.text_queue.pop_front().unwrap();
                        out.push(OrderedInputItem::Text(text));
                    }
                }
                (Some(_), None) => {
                    let (_, ev) = self.input_queue.pop_front().unwrap();
                    out.push(OrderedInputItem::Input(ev));
                }
                (None, Some(_)) => {
                    let (_, text) = self.text_queue.pop_front().unwrap();
                    out.push(OrderedInputItem::Text(text));
                }
                (None, None) => break,
            }
        }
        out
    }

    pub fn drain_pen(&mut self) -> Vec<PenInputEvent> {
        self.pen_queue.drain(..).collect()
    }

    pub fn clear(&mut self) {
        self.input_queue.clear();
        self.text_queue.clear();
        self.pen_queue.clear();
        self.touches.reset();
        self.next_seq = 0;
        self.input_resync = InputResyncFlags::default();
    }

    #[must_use]
    pub fn has_pending(&self) -> bool {
        !self.input_queue.is_empty() || !self.text_queue.is_empty()
    }

    #[must_use]
    pub fn has_pending_pen(&self) -> bool {
        !self.pen_queue.is_empty()
    }

    #[must_use]
    pub fn input_queue_len(&self) -> usize {
        self.input_queue.len()
    }

    #[must_use]
    pub fn text_queue_len(&self) -> usize {
        self.text_queue.len()
    }

    #[must_use]
    pub fn pen_queue_len(&self) -> usize {
        self.pen_queue.len()
    }
}

/// Zero-dependency RFC 4648 base64 encoder used for TouchBar cover art data URIs.
#[must_use]
pub fn base64_encode(bytes: &[u8]) -> String {
    const TABLE: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut out = String::with_capacity(bytes.len().div_ceil(3) * 4);
    for chunk in bytes.chunks(3) {
        let b0 = u32::from(chunk[0]);
        let b1 = if chunk.len() > 1 {
            u32::from(chunk[1])
        } else {
            0
        };
        let b2 = if chunk.len() > 2 {
            u32::from(chunk[2])
        } else {
            0
        };
        let n = (b0 << 16) | (b1 << 8) | b2;
        out.push(TABLE[((n >> 18) & 0x3f) as usize] as char);
        out.push(TABLE[((n >> 12) & 0x3f) as usize] as char);
        if chunk.len() > 1 {
            out.push(TABLE[((n >> 6) & 0x3f) as usize] as char);
        } else {
            out.push('=');
        }
        if chunk.len() > 2 {
            out.push(TABLE[(n & 0x3f) as usize] as char);
        } else {
            out.push('=');
        }
    }
    out
}

/// Cached TouchBar state and outbound command queue.
#[derive(Debug, Default)]
pub struct TouchBarCache {
    outbound: VecDeque<ReceivedTouchBarMessage>,
    version: u64,
    media_version: u64,
    art_version: u64,
    spectrum_version: u64,
    granted_mask: u16,
    system: Option<TouchBarSystemStateMessage>,
    media: Option<TouchBarMediaStateMessage>,
    media_rx_us: u64,
    lyric: Option<TouchBarLyricStateMessage>,
    art: Option<TouchBarMediaArtMessage>,
    art_base64: String,
    spectrum: Option<TouchBarSpectrumMessage>,
}

impl TouchBarCache {
    #[must_use]
    pub fn new() -> Self {
        Self::default()
    }

    pub fn enqueue_outbound(&mut self, opcode: ControlOpcode, body: Vec<u8>) -> bool {
        if self.outbound.len() >= MAX_QUEUED_TOUCHBAR {
            return false;
        }
        self.outbound
            .push_back(ReceivedTouchBarMessage { opcode, body });
        true
    }

    pub fn drain_outbound(&mut self) -> Vec<ReceivedTouchBarMessage> {
        self.outbound.drain(..).collect()
    }

    #[must_use]
    pub fn has_pending_outbound(&self) -> bool {
        !self.outbound.is_empty()
    }

    pub fn apply_inbound(&mut self, msg: &ReceivedTouchBarMessage, now_us: u64) {
        match msg.opcode {
            ControlOpcode::TouchBarSubscribe => {
                if let Ok(sub) = decode_touch_bar_subscribe(&msg.body) {
                    self.granted_mask = sub.feature_mask;
                    self.version = self.version.saturating_add(1);
                }
            }
            ControlOpcode::TouchBarSystemState => {
                if let Ok(sys) = decode_touch_bar_system_state(&msg.body) {
                    self.system = Some(sys);
                    self.version = self.version.saturating_add(1);
                }
            }
            ControlOpcode::TouchBarMediaState => {
                if let Ok(media) = decode_touch_bar_media_state(&msg.body) {
                    if self
                        .media
                        .as_ref()
                        .is_some_and(|prev| prev.track_id != media.track_id)
                    {
                        self.lyric = None;
                        self.art = None;
                        self.art_base64.clear();
                        self.art_version = self.art_version.saturating_add(1);
                    }
                    self.media = Some(media);
                    self.media_rx_us = now_us;
                    self.media_version = self.media_version.saturating_add(1);
                    self.version = self.version.saturating_add(1);
                }
            }
            ControlOpcode::TouchBarLyricState => {
                if let Ok(lyric) = decode_touch_bar_lyric_state(&msg.body) {
                    self.lyric = Some(lyric);
                    self.version = self.version.saturating_add(1);
                }
            }
            ControlOpcode::TouchBarMediaArt => {
                if let Ok(art) = decode_touch_bar_media_art(&msg.body) {
                    let matches_track = self
                        .media
                        .as_ref()
                        .is_none_or(|m| m.track_id == 0 || m.track_id == art.track_id);
                    if matches_track {
                        if art.image_bytes.is_empty() {
                            self.art = None;
                            self.art_base64.clear();
                        } else {
                            self.art_base64 = base64_encode(&art.image_bytes);
                            self.art = Some(art);
                        }
                        self.art_version = self.art_version.saturating_add(1);
                        self.version = self.version.saturating_add(1);
                    }
                }
            }
            ControlOpcode::TouchBarSpectrum => {
                if let Ok(sp) = decode_touch_bar_spectrum(&msg.body) {
                    self.spectrum = Some(sp);
                    self.spectrum_version = self.spectrum_version.saturating_add(1);
                    self.version = self.version.saturating_add(1);
                }
            }
            _ => {}
        }
    }

    pub fn clear(&mut self) {
        self.outbound.clear();
        self.granted_mask = 0;
        self.system = None;
        self.media = None;
        self.media_rx_us = 0;
        self.lyric = None;
        self.art = None;
        self.art_base64.clear();
        self.spectrum = None;
        self.version = 0;
        self.media_version = 0;
        self.art_version = 0;
        self.spectrum_version = 0;
    }

    #[must_use]
    pub const fn version(&self) -> u64 {
        self.version
    }

    #[must_use]
    pub const fn granted_mask(&self) -> u16 {
        self.granted_mask
    }

    #[must_use]
    pub fn to_json(&self, supported: bool, device_now_us: u64, clock_offset_us: i64) -> String {
        let mut w = JsonWriter::with_capacity(512);
        w.begin_object();
        w.u64("version", self.version);
        w.u64("mediaVersion", self.media_version);
        w.u64("artVersion", self.art_version);
        w.u64("spectrumVersion", self.spectrum_version);
        w.bool("supported", supported);
        w.u64("grantedMask", u64::from(self.granted_mask));
        w.u64("deviceNowUs", device_now_us);
        w.i64("clockOffsetUs", clock_offset_us);

        if let Some(sys) = &self.system {
            w.key("system");
            w.begin_object();
            w.u64("appCategory", u64::from(sys.app_category as u8));
            w.u64("stateFlags", u64::from(sys.state_flags));
            w.u64("volumePct", u64::from(sys.volume_pct));
            w.u64("brightnessPct", u64::from(sys.brightness_pct));
            w.u64("cpuPct", u64::from(sys.cpu_pct));
            w.u64("memPct", u64::from(sys.mem_pct));
            w.u64("batteryPct", u64::from(sys.battery_pct));
            w.u64("imeMode", u64::from(sys.ime_mode as u8));
            w.u64("hostEpochMs", sys.host_epoch_ms);
            w.str("appId", &sys.app_id);
            w.str("appName", &sys.app_name);
            w.str("imeLabel", &sys.ime_label);
            w.end_object();
        } else {
            w.null("system");
        }

        if let Some(media) = &self.media {
            w.key("media");
            w.begin_object();
            w.u64("version", self.media_version);
            w.u64("playbackState", u64::from(media.playback_state as u8));
            w.u64("mediaFlags", u64::from(media.media_flags));
            w.u64("trackId", u64::from(media.track_id));
            w.u64("durationMs", u64::from(media.duration_ms));
            w.u64("positionMs", u64::from(media.position_ms));
            w.u64("playbackRateX1000", u64::from(media.playback_rate_x1000));
            w.u64("anchorHostUs", media.anchor_host_us);
            w.u64("rxDeviceUs", self.media_rx_us);
            w.str("title", &media.title);
            w.str("artist", &media.artist);
            w.str("album", &media.album);
            w.str("sourceApp", &media.source_app);
            w.end_object();
        } else {
            w.null("media");
        }

        if let Some(lyric) = &self.lyric {
            w.key("lyric");
            w.begin_object();
            w.u64("flags", u64::from(lyric.lyric_flags));
            w.u64("trackId", u64::from(lyric.track_id));
            w.u64("lineIndex", u64::from(lyric.line_index));
            w.u64("startMs", u64::from(lyric.line_start_ms));
            w.u64("endMs", u64::from(lyric.line_end_ms));
            w.str("text", &lyric.text);
            w.str("sub", &lyric.sub_text);
            w.str("next", &lyric.next_text);
            w.key("words");
            w.begin_array();
            for span in &lyric.word_spans {
                w.begin_array();
                w.raw_u64(u64::from(span.offset_ms));
                w.raw_u64(u64::from(span.duration_x10_ms));
                w.raw_u64(u64::from(span.utf8_byte_len));
                w.end_array();
            }
            w.end_array();
            w.end_object();
        } else {
            w.null("lyric");
        }

        if let Some(art) = &self.art {
            let mime = match art.image_format {
                TouchBarArtFormat::WebP => "image/webp",
                TouchBarArtFormat::Png => "image/png",
                TouchBarArtFormat::Jpeg => "image/jpeg",
            };
            w.key("art");
            w.begin_object();
            w.u64("version", self.art_version);
            w.u64("trackId", u64::from(art.track_id));
            w.u64("r", u64::from(art.accent_r));
            w.u64("g", u64::from(art.accent_g));
            w.u64("b", u64::from(art.accent_b));
            let data_uri = format!("data:{mime};base64,{}", self.art_base64);
            w.str("dataUri", &data_uri);
            w.end_object();
        } else {
            w.null("art");
        }

        if let Some(sp) = &self.spectrum {
            w.key("spectrum");
            w.begin_object();
            w.u64("version", self.spectrum_version);
            w.u64("seq", u64::from(sp.frame_seq));
            w.u64("peak", u64::from(sp.peak_level));
            w.bool("silent", (sp.flags & K_TB_SPECTRUM_FLAG_SILENT) != 0);
            w.key("bands");
            w.begin_array();
            for band in &sp.bands {
                w.raw_u64(u64::from(*band));
            }
            w.end_array();
            w.end_object();
        } else {
            w.null("spectrum");
        }

        w.end_object();
        w.finish()
    }
}

/// Outbound clipboard queue with anti-loop suppression and inbound deduplication.
pub struct ClipboardState {
    outbound: VecDeque<String>,
    guard: ClipboardLoopGuard,
    last_inbound_hash: Option<u32>,
    callback: Option<ClipboardCallback>,
}

impl Default for ClipboardState {
    fn default() -> Self {
        Self::new()
    }
}

impl ClipboardState {
    #[must_use]
    pub fn new() -> Self {
        Self {
            outbound: VecDeque::new(),
            guard: ClipboardLoopGuard::default(),
            last_inbound_hash: None,
            callback: None,
        }
    }

    pub fn set_callback(&mut self, callback: Option<ClipboardCallback>) {
        self.callback = callback;
    }

    pub fn enqueue_outbound(&mut self, utf8: &str, now_ms: u64) -> ClipboardOutgoingDecision {
        let check = self.guard.evaluate_local_change(utf8.as_bytes(), now_ms);
        if check.decision == ClipboardOutgoingDecision::Send {
            // Invalidate inbound dedup once the local device overwrites the clipboard
            // so the previous remote value can be delivered again later.
            self.last_inbound_hash = None;
            if self.outbound.len() >= MAX_QUEUED_CLIPBOARD {
                let _ = self.outbound.pop_front();
            }
            self.outbound.push_back(utf8.to_owned());
        }
        check.decision
    }

    pub fn drain_outbound(&mut self) -> Vec<String> {
        self.outbound.drain(..).collect()
    }

    #[must_use]
    pub fn has_pending_outbound(&self) -> bool {
        !self.outbound.is_empty()
    }

    /// Records an inbound clipboard payload, suppressing duplicate hashes, and
    /// invokes the registered callback if this payload is new.
    pub fn handle_inbound(&mut self, text: &str, content_hash32: u32, now_ms: u64) -> bool {
        if text.is_empty() {
            return false;
        }
        let hash = if content_hash32 != 0 {
            content_hash32
        } else {
            deskmate_protocol::protocol::fnv1a_32(text.as_bytes())
        };
        if self.last_inbound_hash == Some(hash) {
            return false;
        }
        self.last_inbound_hash = Some(hash);
        self.guard.record_remote_write_hash(hash, now_ms);
        if let Some(cb) = self.callback.as_ref() {
            cb(text);
        }
        true
    }

    pub fn clear(&mut self) {
        self.outbound.clear();
        self.guard.reset();
        self.last_inbound_hash = None;
    }
}

/// Snapshot of microphone lifecycle and uplink telemetry.
#[derive(Debug, Clone, Copy, Default, PartialEq)]
pub struct MicTelemetry {
    pub requested: bool,
    pub remote_muted: bool,
    pub driver_unavailable: bool,
    pub host_ack: bool,
    pub hot_standby: bool,
    pub muted: bool,
    pub capture_active: bool,
    pub aec_ns_enabled: bool,
    pub control_seq: u64,
    pub session_gen: u64,
    pub request_gen: u64,
    pub rms_level: f32,
}

/// Orchestrates microphone hot-standby, capture gating, mute state, RMS telemetry,
/// and the lock-free `mic_pcm_ring` + `mic_lifecycle` helpers.
pub struct MicOrchestrator {
    ctx: Arc<MicCaptureContext>,
    driver_flags: MicDriverStatusFlags,
    hooks: Option<MicCaptureHooks>,
    remote_muted: bool,
    hot_standby: bool,
    capture_active: bool,
    active_session_gen: u64,
    active_request_gen: u64,
    stop_epoch: AtomicU64,
}

impl Default for MicOrchestrator {
    fn default() -> Self {
        Self::new()
    }
}

impl MicOrchestrator {
    #[must_use]
    pub fn new() -> Self {
        Self {
            ctx: MicCaptureContext::new(),
            driver_flags: MicDriverStatusFlags::new(),
            hooks: None,
            remote_muted: false,
            hot_standby: false,
            capture_active: false,
            active_session_gen: 0,
            active_request_gen: 0,
            stop_epoch: AtomicU64::new(0),
        }
    }

    #[must_use]
    pub fn stop_epoch(&self) -> u64 {
        self.stop_epoch.load(Ordering::Acquire)
    }

    pub fn attach_hooks(&mut self, hooks: MicCaptureHooks) {
        self.hooks = Some(hooks);
    }

    #[must_use]
    pub fn context(&self) -> &Arc<MicCaptureContext> {
        &self.ctx
    }

    pub fn set_session_gen(&mut self, session_gen: u64) {
        let mut state = self.ctx.state.lock().unwrap_or_else(|e| e.into_inner());
        state.session_gen = session_gen;
    }

    pub fn set_capture_gate(
        &mut self,
        active: bool,
        expected_session_gen: u64,
        expected_request_gen: u64,
        is_streaming: bool,
    ) -> bool {
        if !active {
            let mut state = self.ctx.state.lock().unwrap_or_else(|e| e.into_inner());
            self.capture_active = false;
            self.active_session_gen = 0;
            self.active_request_gen = 0;
            state.uplink_queue.clear();
            self.ctx.has_pending_uplink.store(false, Ordering::Release);
            return true;
        }
        let mut state = self.ctx.state.lock().unwrap_or_else(|e| e.into_inner());
        if !is_streaming
            || !state.requested
            || state.session_gen == 0
            || expected_session_gen != state.session_gen
            || expected_request_gen != state.request_gen
        {
            self.capture_active = false;
            self.active_session_gen = 0;
            self.active_request_gen = 0;
            state.uplink_queue.clear();
            self.ctx.has_pending_uplink.store(false, Ordering::Release);
            return false;
        }
        self.capture_active = true;
        self.active_session_gen = expected_session_gen;
        self.active_request_gen = expected_request_gen;
        true
    }

    pub fn request_hot_standby(&mut self, enabled: bool, is_streaming: bool) -> bool {
        if enabled {
            if !is_streaming {
                return false;
            }
            let mut state = self.ctx.state.lock().unwrap_or_else(|e| e.into_inner());
            self.driver_flags
                .driver_unavailable
                .store(false, Ordering::Release);
            self.driver_flags.host_ack.store(false, Ordering::Release);
            self.driver_flags
                .vibe_standby
                .store(true, Ordering::Release);
            self.hot_standby = true;
            state.muted = true;
            state.rt.muted.store(true, Ordering::Release);
            state.uplink_queue.clear();
            self.ctx.has_pending_uplink.store(false, Ordering::Release);
            state.control_seq = state.control_seq.wrapping_add(1);
            enqueue_mic_control_message_locked(
                &mut state,
                &self.ctx.has_pending_control,
                MicControlMessage {
                    command: MicControlCommand::Start,
                    flags: 0,
                    sample_rate_hz: K_DEFAULT_MIC_SAMPLE_RATE_HZ,
                    channels: K_DEFAULT_MIC_CHANNELS,
                },
            );
            enqueue_mic_control_message_locked(
                &mut state,
                &self.ctx.has_pending_control,
                MicControlMessage {
                    command: MicControlCommand::Mute,
                    flags: 0,
                    sample_rate_hz: K_DEFAULT_MIC_SAMPLE_RATE_HZ,
                    channels: K_DEFAULT_MIC_CHANNELS,
                },
            );
            return true;
        }

        let mut state = self.ctx.state.lock().unwrap_or_else(|e| e.into_inner());
        let was_standby = self.hot_standby;
        self.hot_standby = false;
        self.driver_flags
            .vibe_standby
            .store(false, Ordering::Release);
        state.muted = true;
        state.rt.muted.store(true, Ordering::Release);
        state.rt.ring.clear();
        state.uplink_queue.clear();
        self.ctx.has_pending_uplink.store(false, Ordering::Release);
        if was_standby && !state.requested {
            self.stop_epoch.fetch_add(1, Ordering::AcqRel);
        }
        if was_standby && is_streaming {
            enqueue_mic_control_message_locked(
                &mut state,
                &self.ctx.has_pending_control,
                MicControlMessage {
                    command: MicControlCommand::Stop,
                    flags: 0,
                    sample_rate_hz: K_DEFAULT_MIC_SAMPLE_RATE_HZ,
                    channels: K_DEFAULT_MIC_CHANNELS,
                },
            );
        }
        state.control_seq = state.control_seq.wrapping_add(1);
        true
    }

    pub fn set_muted(&mut self, muted: bool, is_streaming: bool) {
        let mut state = self.ctx.state.lock().unwrap_or_else(|e| e.into_inner());
        state.muted = muted;
        state.rt.muted.store(muted, Ordering::Release);
        if let Some(ref mut capturer) = state.capturer {
            capturer.set_muted(muted);
        }
        if muted {
            state.rt.ring.clear();
            state.uplink_queue.clear();
            self.ctx.has_pending_uplink.store(false, Ordering::Release);
            self.driver_flags.set_rms_level(0.0);
        }
        if is_streaming && (self.hot_standby || state.requested || self.capture_active) {
            enqueue_mic_control_message_locked(
                &mut state,
                &self.ctx.has_pending_control,
                MicControlMessage {
                    command: if muted {
                        MicControlCommand::Mute
                    } else {
                        MicControlCommand::Unmute
                    },
                    flags: 0,
                    sample_rate_hz: K_DEFAULT_MIC_SAMPLE_RATE_HZ,
                    channels: K_DEFAULT_MIC_CHANNELS,
                },
            );
        }
        state.control_seq = state.control_seq.wrapping_add(1);
    }

    pub fn set_rms_level(&self, level: f32) {
        let clamped = if level.is_finite() {
            level.clamp(0.0, 1.0)
        } else {
            0.0
        };
        self.driver_flags.set_rms_level(clamped);
    }

    #[must_use]
    pub fn rms_level(&self) -> f32 {
        let state = self.ctx.state.lock().unwrap_or_else(|e| e.into_inner());
        if state.muted || self.remote_muted {
            0.0
        } else {
            self.driver_flags.rms_level()
        }
    }

    pub fn start_backend_capture(
        &mut self,
        expected_session_gen: u64,
        expected_request_gen: u64,
    ) -> bool {
        let Some(hooks) = self.hooks.as_ref() else {
            return false;
        };
        let ok = start_mic_capture_with_cleanup(
            &self.ctx,
            hooks,
            expected_session_gen,
            expected_request_gen,
        );
        if ok {
            let state = self.ctx.state.lock().unwrap_or_else(|e| e.into_inner());
            self.capture_active = state.active;
            self.active_session_gen = state.active_session_gen;
            self.active_request_gen = state.active_request_gen;
        }
        ok
    }

    pub fn stop_backend_capture(&mut self, clear_requested_and_notify: bool) {
        let wake = self.hooks.as_ref().map(|h| h.wake_worker.as_ref());
        stop_and_cleanup_mic_capture(&self.ctx, wake, clear_requested_and_notify);
        self.capture_active = false;
        self.active_session_gen = 0;
        self.active_request_gen = 0;
    }

    pub fn enqueue_control(&mut self, msg: MicControlMessage) {
        let _ = self.enqueue_control_for_request(msg, 0, 0);
    }

    /// Enqueues an outbound `MicControlMessage`, optionally gated to an expected
    /// `(session_gen, request_gen)` pair. When either expected generation is non-zero,
    /// stale reports whose request was already stopped or superseded by a newer Start
    /// are rejected without mutating state or sending a control frame.
    pub fn enqueue_control_for_request(
        &mut self,
        msg: MicControlMessage,
        expected_session_gen: u64,
        expected_request_gen: u64,
    ) -> bool {
        let mut state = self.ctx.state.lock().unwrap_or_else(|e| e.into_inner());
        if (expected_session_gen != 0 || expected_request_gen != 0)
            && (!state.requested
                || state.session_gen != expected_session_gen
                || state.request_gen != expected_request_gen)
        {
            return false;
        }
        if msg.command == MicControlCommand::StatusReport
            && (msg.flags & K_MIC_CONTROL_FLAG_ACK) == 0
        {
            state.requested = false;
            self.remote_muted = false;
            self.capture_active = false;
            self.active_session_gen = 0;
            self.active_request_gen = 0;
            state.rt.ring.clear();
            state.uplink_queue.clear();
            self.ctx.has_pending_uplink.store(false, Ordering::Release);
            state.request_gen = state.request_gen.wrapping_add(1);
            state.control_seq = state.control_seq.wrapping_add(1);
            self.stop_epoch.fetch_add(1, Ordering::AcqRel);
        }
        enqueue_mic_control_message_locked(&mut state, &self.ctx.has_pending_control, msg);
        true
    }

    pub fn enqueue_uplink_pcm(
        &mut self,
        pcm: &[u8],
        sample_rate_hz: u32,
        channels: u8,
        flags: u16,
    ) -> bool {
        if pcm.is_empty() {
            return false;
        }
        let mut state = self.ctx.state.lock().unwrap_or_else(|e| e.into_inner());
        if !self.is_uplink_allowed_locked(&state) {
            return false;
        }
        if state.uplink_queue.len() >= MAX_QUEUED_MIC_UPLINK {
            let _ = state.uplink_queue.pop_front();
        }
        state.uplink_queue.push_back(AudioFrame {
            codec: AudioCodec::PcmS16Le,
            channels: if channels > 0 {
                channels
            } else {
                K_DEFAULT_MIC_CHANNELS
            },
            flags: flags | K_AUDIO_FLAG_UPLINK_MIC,
            sample_rate_hz: if sample_rate_hz > 0 {
                sample_rate_hz
            } else {
                K_DEFAULT_MIC_SAMPLE_RATE_HZ
            },
            data: pcm.to_vec(),
        });
        self.ctx.has_pending_uplink.store(true, Ordering::Release);
        true
    }

    fn is_uplink_allowed_locked(&self, state: &crate::mic_lifecycle::MicCaptureState) -> bool {
        let driver_unavailable = self.driver_flags.driver_unavailable.load(Ordering::Acquire);
        let host_gate_ok = self.capture_active
            && state.requested
            && !self.remote_muted
            && !state.muted
            && state.session_gen != 0
            && self.active_session_gen == state.session_gen
            && self.active_request_gen == state.request_gen;
        let standby_gate_ok = self.hot_standby
            && !driver_unavailable
            && !self.remote_muted
            && !state.muted
            && state.session_gen != 0;
        host_gate_ok || standby_gate_ok
    }

    pub fn handle_inbound_control(&mut self, msg: MicControlMessage) {
        let mut needs_cleanup = false;
        {
            let mut state = self.ctx.state.lock().unwrap_or_else(|e| e.into_inner());
            match msg.command {
                MicControlCommand::Start => {
                    state.requested = true;
                    self.remote_muted = false;
                    self.driver_flags
                        .driver_unavailable
                        .store(false, Ordering::Release);
                    if !self.hot_standby {
                        state.muted = false;
                        state.rt.muted.store(false, Ordering::Release);
                    }
                    state.request_gen = state.request_gen.wrapping_add(1);
                    state.control_seq = state.control_seq.wrapping_add(1);
                }
                MicControlCommand::Stop => {
                    state.requested = false;
                    self.hot_standby = false;
                    self.remote_muted = false;
                    self.capture_active = false;
                    self.active_session_gen = 0;
                    self.active_request_gen = 0;
                    self.driver_flags
                        .vibe_standby
                        .store(false, Ordering::Release);
                    self.driver_flags.host_ack.store(false, Ordering::Release);
                    self.driver_flags.set_rms_level(0.0);
                    state.muted = true;
                    state.rt.muted.store(true, Ordering::Release);
                    state.rt.ring.clear();
                    state.uplink_queue.clear();
                    self.ctx.has_pending_uplink.store(false, Ordering::Release);
                    state.request_gen = state.request_gen.wrapping_add(1);
                    state.control_seq = state.control_seq.wrapping_add(1);
                    self.stop_epoch.fetch_add(1, Ordering::AcqRel);
                    needs_cleanup = state.active || state.capturer.is_some();
                }
                MicControlCommand::Mute => {
                    self.remote_muted = true;
                    state.uplink_queue.clear();
                    self.ctx.has_pending_uplink.store(false, Ordering::Release);
                    state.control_seq = state.control_seq.wrapping_add(1);
                }
                MicControlCommand::Unmute => {
                    self.remote_muted = false;
                    state.control_seq = state.control_seq.wrapping_add(1);
                }
                MicControlCommand::StatusReport => {
                    if (msg.flags & K_MIC_CONTROL_FLAG_DRIVER_UNAVAILABLE) != 0 {
                        handle_mic_driver_unavailable_locked(
                            &mut state,
                            &self.ctx.has_pending_uplink,
                            &self.driver_flags,
                        );
                        self.hot_standby = false;
                        self.capture_active = false;
                        self.active_session_gen = 0;
                        self.active_request_gen = 0;
                        self.stop_epoch.fetch_add(1, Ordering::AcqRel);
                        needs_cleanup = state.active || state.capturer.is_some();
                    } else if (msg.flags & K_MIC_CONTROL_FLAG_ACK) != 0 {
                        self.driver_flags.host_ack.store(true, Ordering::Release);
                        self.driver_flags
                            .driver_unavailable
                            .store(false, Ordering::Release);
                        state.control_seq = state.control_seq.wrapping_add(1);
                    }
                }
            }
        }
        if needs_cleanup {
            self.stop_backend_capture(false);
        }
    }

    pub fn drain_outbound_control(&mut self) -> Vec<MicControlMessage> {
        let mut state = self.ctx.state.lock().unwrap_or_else(|e| e.into_inner());
        self.ctx.has_pending_control.store(false, Ordering::Release);
        state.control_outbound_queue.drain(..).collect()
    }

    pub fn drain_outbound_uplink(&mut self, background: bool) -> Vec<AudioFrame> {
        let mut state = self.ctx.state.lock().unwrap_or_else(|e| e.into_inner());
        if background {
            state.uplink_queue.clear();
            state.rt.ring.clear();
            self.ctx.has_pending_uplink.store(false, Ordering::Release);
            return Vec::new();
        }
        if !state.rt.ring.is_empty() {
            let _ = drain_mic_pcm_queue(&mut state, &self.ctx.has_pending_uplink, false);
        }
        let allowed = self.is_uplink_allowed_locked(&state);
        if !allowed {
            state.uplink_queue.clear();
            self.ctx.has_pending_uplink.store(false, Ordering::Release);
            return Vec::new();
        }
        self.ctx.has_pending_uplink.store(false, Ordering::Release);
        state.uplink_queue.drain(..).collect()
    }

    #[must_use]
    pub fn telemetry(&self) -> MicTelemetry {
        let state = self.ctx.state.lock().unwrap_or_else(|e| e.into_inner());
        MicTelemetry {
            requested: state.requested,
            remote_muted: self.remote_muted,
            driver_unavailable: self.driver_flags.driver_unavailable.load(Ordering::Acquire),
            host_ack: self.driver_flags.host_ack.load(Ordering::Acquire),
            hot_standby: self.hot_standby,
            muted: state.muted,
            capture_active: self.capture_active,
            aec_ns_enabled: state.aec_ns_enabled,
            control_seq: state.control_seq,
            session_gen: state.session_gen,
            request_gen: state.request_gen,
            rms_level: if state.muted || self.remote_muted {
                0.0
            } else {
                self.driver_flags.rms_level()
            },
        }
    }

    pub fn reset_for_teardown(&mut self) {
        self.stop_backend_capture(false);
        let mut state = self.ctx.state.lock().unwrap_or_else(|e| e.into_inner());
        state.control_outbound_queue.clear();
        state.uplink_queue.clear();
        state.requested = false;
        state.muted = true;
        state.rt.muted.store(true, Ordering::Release);
        state.request_gen = state.request_gen.wrapping_add(1);
        state.control_seq = state.control_seq.wrapping_add(1);
        self.remote_muted = false;
        self.hot_standby = false;
        self.driver_flags
            .driver_unavailable
            .store(false, Ordering::Release);
        self.driver_flags.host_ack.store(false, Ordering::Release);
        self.driver_flags
            .vibe_standby
            .store(false, Ordering::Release);
        self.driver_flags.set_rms_level(0.0);
        self.stop_epoch.fetch_add(1, Ordering::AcqRel);
        self.ctx.has_pending_control.store(false, Ordering::Release);
        self.ctx.has_pending_uplink.store(false, Ordering::Release);
    }
}

/// Hot-switch stream, color, HDR, and codec preferences.
#[derive(Debug, Clone)]
pub struct StreamPreferences {
    pub work_mode: WorkMode,
    pub pending_work_mode: Option<WorkMode>,
    pub stream_quality_preset: StreamQualityPreset,
    pub max_bitrate_mbps: u16,
    pub pending_stream_quality: bool,
    pub color_profile_mode: ColorProfileMode,
    pub active_color_profile: ColorProfileMode,
    pub dynamic_range_mode: DynamicRangeMode,
    pub active_dynamic_range: DynamicRangeMode,
    pub pending_color_profile: bool,
    pub preferred_codec: String,
    pub preferred_width: u32,
    pub preferred_height: u32,
    pub preferred_refresh_hz: u32,
    pub client_supports_hevc_main10: bool,
    pub client_supports_hdr10_display: bool,
    pub client_supports_hevc_444: bool,
    pub hevc_hw_codec_name: String,
    pub hdr_fallback_8bit: bool,
    pub runtime_main10_fallback: bool,
}

impl Default for StreamPreferences {
    fn default() -> Self {
        Self {
            work_mode: WorkMode::ExtendedDisplay,
            pending_work_mode: None,
            stream_quality_preset: StreamQualityPreset::Standard,
            max_bitrate_mbps: 0,
            pending_stream_quality: false,
            color_profile_mode: ColorProfileMode::Auto,
            active_color_profile: ColorProfileMode::Auto,
            dynamic_range_mode: DynamicRangeMode::SDR_8_BIT,
            active_dynamic_range: DynamicRangeMode::SDR_8_BIT,
            pending_color_profile: false,
            preferred_codec: "auto".to_owned(),
            preferred_width: 0,
            preferred_height: 0,
            preferred_refresh_hz: 0,
            client_supports_hevc_main10: false,
            client_supports_hdr10_display: false,
            client_supports_hevc_444: false,
            hevc_hw_codec_name: String::new(),
            hdr_fallback_8bit: false,
            runtime_main10_fallback: false,
        }
    }
}

impl StreamPreferences {
    #[must_use]
    pub const fn can_use_hardware_main10(&self) -> bool {
        self.client_supports_hevc_main10 && !self.runtime_main10_fallback
    }

    pub fn trigger_runtime_main10_fallback(&mut self) {
        self.runtime_main10_fallback = true;
        self.hdr_fallback_8bit = true;
        self.active_dynamic_range = DynamicRangeMode::SDR_8_BIT;
    }

    #[must_use]
    pub fn pending_quality_message(&self) -> StreamQualityMessage {
        StreamQualityMessage {
            preset: self.stream_quality_preset,
            chroma_hint: deskmate_protocol::protocol::StreamChromaHint::Auto420,
            max_bitrate_mbps: self.max_bitrate_mbps,
            flags: 0,
        }
    }

    #[must_use]
    pub fn pending_color_message(&self) -> ColorProfileMessage {
        self.pending_color_message_for_host(true)
    }

    #[must_use]
    pub fn pending_color_message_for_host(&self, host_supports_hdr10: bool) -> ColorProfileMessage {
        let effective_dr = if !host_supports_hdr10 || !self.can_use_hardware_main10() {
            DynamicRangeMode::SDR_8_BIT
        } else if self.dynamic_range_mode == DynamicRangeMode::HDR10_PQ
            && !self.client_supports_hdr10_display
        {
            DynamicRangeMode::SDR_10_BIT
        } else {
            self.dynamic_range_mode
        };
        let msg = ColorProfileMessage {
            flags: 0,
            color_mode: self.color_profile_mode,
            dynamic_range_mode: effective_dr,
        };
        deskmate_protocol::protocol::sanitize_outgoing_color_profile(msg, host_supports_hdr10)
    }

    #[must_use]
    pub fn preferred_resolution_label(&self) -> String {
        if self.preferred_width == 0 || self.preferred_height == 0 {
            "auto".to_owned()
        } else {
            format!("{}x{}", self.preferred_width, self.preferred_height)
        }
    }

    #[must_use]
    pub fn preferred_refresh_label(&self) -> String {
        if self.preferred_refresh_hz == 0 {
            "自动".to_owned()
        } else {
            format!("{} Hz", self.preferred_refresh_hz)
        }
    }
}

/// Active transport link kind.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum TransportKind {
    #[default]
    None,
    Usb,
    Lan,
    LanUsbIp,
}

impl TransportKind {
    #[must_use]
    pub const fn as_str(self) -> &'static str {
        match self {
            Self::None => "none",
            Self::Usb => "usb",
            Self::Lan => "lan",
            Self::LanUsbIp => "usb_ip",
        }
    }

    #[must_use]
    pub const fn is_lan(self) -> bool {
        matches!(self, Self::Lan | Self::LanUsbIp)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use deskmate_protocol::protocol::PenPhase;

    #[test]
    fn pen_queue_overflow_counts_rejected_without_dropping_queued_pen() {
        let mut q = OrderedInputQueue::new();
        for i in 0..260 {
            let coord = i as f32 / 260.0;
            assert_eq!(
                q.push_pen(PenInputEvent {
                    phase: PenPhase::Move,
                    flags: 3,
                    x: coord,
                    y: coord,
                    pressure: 0.5,
                    tilt_x: 5.0,
                    tilt_y: -5.0,
                    twist: 0.0,
                    timestamp_us: 0,
                }),
                i < MAX_QUEUED_PEN_INPUT
            );
        }
        assert_eq!(q.input_rejected(), 4);
        assert_eq!(q.input_queue.len(), 0);
        assert_eq!(q.pen_queue.len(), MAX_QUEUED_PEN_INPUT);
    }

    #[test]
    fn mic_orchestrator_bumps_stop_epoch_and_clears_standby_on_stop_and_driver_unavailable() {
        let mut mic = MicOrchestrator::new();
        mic.set_session_gen(7);
        assert_eq!(mic.stop_epoch(), 0);

        // Enter Vibe hot standby and receive host ACK.
        assert!(mic.request_hot_standby(true, true));
        mic.handle_inbound_control(MicControlMessage {
            command: MicControlCommand::StatusReport,
            flags: K_MIC_CONTROL_FLAG_ACK,
            sample_rate_hz: K_DEFAULT_MIC_SAMPLE_RATE_HZ,
            channels: K_DEFAULT_MIC_CHANNELS,
        });
        let tel = mic.telemetry();
        assert!(tel.hot_standby);
        assert!(tel.host_ack);
        assert!(tel.muted);
        assert!(!tel.requested);
        assert_eq!(mic.stop_epoch(), 0);

        // Host Stop clears standby/ack/rms and advances stop_epoch.
        mic.set_rms_level(0.75);
        mic.handle_inbound_control(MicControlMessage {
            command: MicControlCommand::Stop,
            flags: 0,
            sample_rate_hz: 0,
            channels: 0,
        });
        let tel = mic.telemetry();
        assert!(!tel.hot_standby);
        assert!(!tel.host_ack);
        assert!(!tel.requested);
        assert!(tel.muted);
        assert_eq!(tel.rms_level, 0.0);
        assert_eq!(mic.stop_epoch(), 1);

        // Re-entering standby and exiting bumps stop_epoch again.
        assert!(mic.request_hot_standby(true, true));
        assert!(mic.request_hot_standby(false, true));
        assert!(!mic.telemetry().hot_standby);
        assert_eq!(mic.stop_epoch(), 2);

        // DriverUnavailable clears standby and bumps stop_epoch.
        assert!(mic.request_hot_standby(true, true));
        mic.handle_inbound_control(MicControlMessage {
            command: MicControlCommand::StatusReport,
            flags: K_MIC_CONTROL_FLAG_DRIVER_UNAVAILABLE,
            sample_rate_hz: 0,
            channels: 0,
        });
        let tel = mic.telemetry();
        assert!(tel.driver_unavailable);
        assert!(!tel.hot_standby);
        assert!(!tel.requested);
        assert_eq!(mic.stop_epoch(), 3);

        // Teardown bumps stop_epoch as well.
        mic.reset_for_teardown();
        assert_eq!(mic.stop_epoch(), 4);
    }

    #[test]
    fn mic_orchestrator_stop_then_start_allows_fresh_gate_and_uplink() {
        let mut mic = MicOrchestrator::new();
        mic.set_session_gen(3);

        // First Start -> gate -> uplink allowed.
        mic.handle_inbound_control(MicControlMessage {
            command: MicControlCommand::Start,
            flags: 0,
            sample_rate_hz: K_DEFAULT_MIC_SAMPLE_RATE_HZ,
            channels: K_DEFAULT_MIC_CHANNELS,
        });
        let req1 = mic.telemetry().request_gen;
        assert!(mic.set_capture_gate(true, 3, req1, true));
        assert!(mic.enqueue_uplink_pcm(&[1, 2, 3, 4], K_DEFAULT_MIC_SAMPLE_RATE_HZ, 1, 0));

        // Stop clears requested/gate and bumps stop_epoch + request_gen.
        mic.handle_inbound_control(MicControlMessage {
            command: MicControlCommand::Stop,
            flags: 0,
            sample_rate_hz: 0,
            channels: 0,
        });
        assert!(!mic.telemetry().requested);
        assert!(!mic.telemetry().capture_active);
        assert!(!mic.enqueue_uplink_pcm(&[5, 6, 7, 8], K_DEFAULT_MIC_SAMPLE_RATE_HZ, 1, 0));
        assert_eq!(mic.stop_epoch(), 1);

        // Second Start gets a fresh request_gen and works again cleanly.
        mic.handle_inbound_control(MicControlMessage {
            command: MicControlCommand::Start,
            flags: 0,
            sample_rate_hz: K_DEFAULT_MIC_SAMPLE_RATE_HZ,
            channels: K_DEFAULT_MIC_CHANNELS,
        });
        let req2 = mic.telemetry().request_gen;
        assert!(req2 > req1);
        assert!(mic.set_capture_gate(true, 3, req2, true));
        assert!(mic.enqueue_uplink_pcm(&[9, 10, 11, 12], K_DEFAULT_MIC_SAMPLE_RATE_HZ, 1, 0));
        assert_eq!(mic.drain_outbound_uplink(false).len(), 1);
    }

    #[test]
    fn mic_orchestrator_start_clears_driver_unavailable_in_same_session() {
        let mut mic = MicOrchestrator::new();
        mic.set_session_gen(9);

        // Initial Start -> DriverUnavailable latches flag and clears gate/requested.
        mic.handle_inbound_control(MicControlMessage {
            command: MicControlCommand::Start,
            flags: 0,
            sample_rate_hz: K_DEFAULT_MIC_SAMPLE_RATE_HZ,
            channels: K_DEFAULT_MIC_CHANNELS,
        });
        let req1 = mic.telemetry().request_gen;
        assert!(mic.set_capture_gate(true, 9, req1, true));

        mic.handle_inbound_control(MicControlMessage {
            command: MicControlCommand::StatusReport,
            flags: K_MIC_CONTROL_FLAG_DRIVER_UNAVAILABLE,
            sample_rate_hz: 0,
            channels: 0,
        });
        let tel_unavail = mic.telemetry();
        assert!(tel_unavail.driver_unavailable);
        assert!(!tel_unavail.requested);
        assert!(!tel_unavail.capture_active);

        // After driver recovery, a fresh Start in the same session clears driver_unavailable.
        mic.handle_inbound_control(MicControlMessage {
            command: MicControlCommand::Start,
            flags: 0,
            sample_rate_hz: K_DEFAULT_MIC_SAMPLE_RATE_HZ,
            channels: K_DEFAULT_MIC_CHANNELS,
        });
        let tel_restarted = mic.telemetry();
        assert!(!tel_restarted.driver_unavailable);
        assert!(tel_restarted.requested);
        assert!(!tel_restarted.muted);
        assert!(tel_restarted.request_gen > req1);

        // Capture gate binds to the new generation and uplink PCM passes.
        assert!(mic.set_capture_gate(true, 9, tel_restarted.request_gen, true));
        assert!(mic.enqueue_uplink_pcm(&[21, 22, 23, 24], K_DEFAULT_MIC_SAMPLE_RATE_HZ, 1, 0));
        assert_eq!(mic.drain_outbound_uplink(false).len(), 1);
    }

    #[test]
    fn ordered_input_queue_does_not_treat_key_repeat_or_consumer_flags_as_multitouch() {
        use deskmate_protocol::protocol::{
            K_INPUT_FLAG_FRAME_COMMIT, K_INPUT_FLAG_MULTI_TOUCH_FRAME, K_KEY_FLAG_CONSUMER_PAGE,
            K_KEY_FLAG_DOWN, K_KEY_FLAG_REPEAT,
        };

        let mut q = OrderedInputQueue::new();
        // Fill queue with 256 keyboard repeat / consumer-page events sharing bits 0x0002 / 0x0004.
        for i in 0..MAX_QUEUED_INPUT {
            let flags = if i % 2 == 0 {
                K_KEY_FLAG_DOWN | K_KEY_FLAG_REPEAT
            } else {
                K_KEY_FLAG_DOWN | K_KEY_FLAG_CONSUMER_PAGE
            };
            assert!(q.push_input(InputEvent {
                kind: InputKind::Key,
                flags,
                keycode: 0x04 + (i as u32 % 20),
                timestamp_us: 100 + i as u64,
                ..InputEvent::default()
            }));
        }
        // Push a 2-finger MT frame: must evict exactly 2 single key events (not wipe all 256 as one MT frame).
        let mt_frame = [
            InputEvent {
                kind: InputKind::TouchDown,
                pointer_id: 0,
                flags: K_INPUT_FLAG_MULTI_TOUCH_FRAME,
                timestamp_us: 5_000,
                ..InputEvent::default()
            },
            InputEvent {
                kind: InputKind::TouchMove,
                pointer_id: 1,
                flags: K_INPUT_FLAG_MULTI_TOUCH_FRAME | K_INPUT_FLAG_FRAME_COMMIT,
                timestamp_us: 5_000,
                ..InputEvent::default()
            },
        ];
        assert_eq!(q.push_input_frame(&mt_frame), 2);
        assert_eq!(
            q.input_rejected(),
            2,
            "keyboard events with Repeat/Consumer flags must be evicted individually, not grouped as one MT frame"
        );
        let items = q.drain_ordered();
        assert_eq!(items.len(), MAX_QUEUED_INPUT);
        let key_count = items
            .iter()
            .filter(|item| matches!(item, OrderedInputItem::Input(ev) if ev.kind == InputKind::Key))
            .count();
        assert_eq!(key_count, MAX_QUEUED_INPUT - 2);
    }
}
