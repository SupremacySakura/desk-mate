//! Priority-aware host send scheduler with congestion recovery and diagnostics.
//!
//! 1:1 port of `core/include/deskmate/scheduler.hpp` and `core/src/scheduler.cpp`.

use std::collections::VecDeque;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};

use crate::io::{ByteIo, IoStatus, MonotonicClock, WriteCompletion};
use crate::protocol::{
    decode_header, encode_header, encode_video_fragments, MessageType, VideoFrameToSend,
    K_FLAG_KEY_FRAME, K_FLAG_RECOVERY_IDR, K_MAX_PACKET_PAYLOAD, K_WIRE_HEADER_SIZE,
};

pub const K_DEFAULT_MAX_VIDEO_URBS: usize = 2;
pub const K_DEFAULT_MAX_PENDING_VIDEO_BYTES: usize = 512 * 1024;
pub const K_DEFAULT_MAX_PENDING_AUDIO_PACKETS: usize = 6;
pub const K_DEFAULT_MAX_PENDING_LOW_PRIORITY_PACKETS: usize = 36;
pub const K_MAX_PENDING_PRIORITY_PACKETS: usize = 256;
pub const K_DEFAULT_MAX_UNSENT_FRAME_AGE_NS: u64 = 18_000_000;
pub const K_DEFAULT_RECOVERY_RETRY_NS: u64 = 150_000_000;

const K_LOCAL_MODE_RECOVERY_BIT: u32 = 0x8000_0000;
const K_MAX_ACTIVE_RECOVERY_RECORDS: usize = 64;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SendSchedulerConfig {
    pub max_video_urbs: usize,
    pub max_pending_video_bytes: usize,
    pub max_pending_audio_packets: usize,
    pub max_oldest_unsent_frame_age_ns: u64,
    pub recovery_retry_ns: u64,
    pub max_pending_low_priority_packets: usize,
}

impl Default for SendSchedulerConfig {
    fn default() -> Self {
        Self {
            max_video_urbs: K_DEFAULT_MAX_VIDEO_URBS,
            max_pending_video_bytes: K_DEFAULT_MAX_PENDING_VIDEO_BYTES,
            max_pending_audio_packets: K_DEFAULT_MAX_PENDING_AUDIO_PACKETS,
            max_oldest_unsent_frame_age_ns: K_DEFAULT_MAX_UNSENT_FRAME_AGE_NS,
            recovery_retry_ns: K_DEFAULT_RECOVERY_RETRY_NS,
            max_pending_low_priority_packets: K_DEFAULT_MAX_PENDING_LOW_PRIORITY_PACKETS,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum SchedulerQueueStatus {
    Queued,
    IdrRequired,
    InvalidArgument,
    Stopped,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum IdrRequestReason {
    #[default]
    Congestion,
    PeerRequest,
    LocalModeRecovery,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct SchedulerIdrRequest {
    pub recovery_id: u32,
    pub reason: IdrRequestReason,
    pub requested_at_ns: u64,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SchedulerRecoveryCompletion {
    pub recovery_id: u32,
    pub reason: IdrRequestReason,
    pub requested_at_ns: u64,
    pub first_write_at_ns: u64,
    pub completed_at_ns: u64,
    pub generation: u64,
    pub sequence_id: u64,
    pub has_first_write: bool,
    pub has_completed: bool,
}

impl Default for SchedulerRecoveryCompletion {
    fn default() -> Self {
        Self {
            recovery_id: 0,
            reason: IdrRequestReason::Congestion,
            requested_at_ns: 0,
            first_write_at_ns: 0,
            completed_at_ns: 0,
            generation: 1,
            sequence_id: 0,
            has_first_write: false,
            has_completed: false,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SchedulerRecoveryRecord {
    pub recovery_id: u32,
    pub reason: IdrRequestReason,
    pub requested_at_ns: u64,
    pub first_write_at_ns: u64,
    pub in_flight: bool,
    pub generation: u64,
    pub sequence_id: u64,
    pub has_first_write: bool,
}

impl Default for SchedulerRecoveryRecord {
    fn default() -> Self {
        Self {
            recovery_id: 0,
            reason: IdrRequestReason::Congestion,
            requested_at_ns: 0,
            first_write_at_ns: 0,
            in_flight: false,
            generation: 1,
            sequence_id: 0,
            has_first_write: false,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SchedulerRecoveryStats {
    pub generation: u64,
    pub requests: u64,
    pub peer_requests: u64,
    pub congestion_requests: u64,
    pub local_mode_requests: u64,
    pub first_writes: u64,
    pub completed: u64,
    pub active_records: u64,
    pub has_last_wait: bool,
    pub last_wait_ns: u64,
    pub max_wait_ns: u64,
    pub last_wait_source: IdrRequestReason,
    pub last_wait_recovery_id: u32,
    pub last_wait_sequence_id: u64,
    pub has_last_completion: bool,
    pub last_completed_wait_ns: u64,
    pub last_completed_at_ns: u64,
    pub last_completed_source: IdrRequestReason,
    pub last_completed_recovery_id: u32,
    pub last_completed_sequence_id: u64,
    pub has_last_request: bool,
    pub last_request_source: IdrRequestReason,
    pub last_request_recovery_id: u32,
    pub last_request_sequence_id: u64,
}

impl Default for SchedulerRecoveryStats {
    fn default() -> Self {
        Self {
            generation: 1,
            requests: 0,
            peer_requests: 0,
            congestion_requests: 0,
            local_mode_requests: 0,
            first_writes: 0,
            completed: 0,
            active_records: 0,
            has_last_wait: false,
            last_wait_ns: 0,
            max_wait_ns: 0,
            last_wait_source: IdrRequestReason::Congestion,
            last_wait_recovery_id: 0,
            last_wait_sequence_id: 0,
            has_last_completion: false,
            last_completed_wait_ns: 0,
            last_completed_at_ns: 0,
            last_completed_source: IdrRequestReason::Congestion,
            last_completed_recovery_id: 0,
            last_completed_sequence_id: 0,
            has_last_request: false,
            last_request_source: IdrRequestReason::Congestion,
            last_request_recovery_id: 0,
            last_request_sequence_id: 0,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct SchedulerOutputStats {
    pub video_frames_enqueued: u64,
    pub video_frames_submitted: u64,
    pub video_frames_completed: u64,
    pub video_frames_failed: u64,
    pub video_frames_dropped: u64,
    pub video_bytes_enqueued: u64,
    pub video_bytes_submitted: u64,
    pub video_bytes_completed: u64,
    pub video_bytes_partial: u64,
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct ScheduledVideoFrame {
    pub fragments: Vec<Vec<u8>>,
    pub keyframe: bool,
    pub recovery_id: Option<u32>,
    pub video_stream_id: u32,
}

fn fragment_bytes(fragments: &[Vec<u8>], start: usize) -> usize {
    fragments[start..].iter().map(Vec::len).sum()
}

fn encoded_video_bytes(payload_bytes: usize, fragment_payload: usize) -> usize {
    let fragment_count = payload_bytes.div_ceil(fragment_payload);
    payload_bytes.saturating_add(fragment_count.saturating_mul(K_WIRE_HEADER_SIZE))
}

fn mark_recovery_fragments(frame: &mut ScheduledVideoFrame, recovery_id: u32) -> bool {
    if frame.fragments.is_empty() {
        return false;
    }

    let total = frame.fragments.len();
    let mut prefix_already_present = false;
    for (index, fragment) in frame.fragments.iter_mut().enumerate() {
        let Ok(mut header) = decode_header(fragment) else {
            return false;
        };
        if header.msg_type != MessageType::Video as u8
            || header.fragment_index as usize != index
            || header.fragment_total as usize != total
            || fragment.len() != K_WIRE_HEADER_SIZE + header.payload_len as usize
        {
            return false;
        }
        if index == 0 {
            if (header.flags & K_FLAG_RECOVERY_IDR) != 0 {
                if header.payload_len < 4 {
                    return false;
                }
                let encoded_id = u32::from_le_bytes([
                    fragment[K_WIRE_HEADER_SIZE],
                    fragment[K_WIRE_HEADER_SIZE + 1],
                    fragment[K_WIRE_HEADER_SIZE + 2],
                    fragment[K_WIRE_HEADER_SIZE + 3],
                ]);
                if encoded_id != recovery_id {
                    return false;
                }
                prefix_already_present = true;
            }
            if !prefix_already_present {
                if header.payload_len as usize > K_MAX_PACKET_PAYLOAD - 4 {
                    return false;
                }
                header.payload_len += 4;
            }
        } else if (header.flags & K_FLAG_RECOVERY_IDR) == 0 {
            if prefix_already_present {
                return false;
            }
        } else if !prefix_already_present {
            return false;
        }
        header.flags |= K_FLAG_RECOVERY_IDR;
        let encoded_header = encode_header(&header);
        fragment[..K_WIRE_HEADER_SIZE].copy_from_slice(&encoded_header);
    }

    if !prefix_already_present {
        let prefix = recovery_id.to_le_bytes();
        let first = &mut frame.fragments[0];
        first.splice(K_WIRE_HEADER_SIZE..K_WIRE_HEADER_SIZE, prefix);
    }
    true
}

struct ObservationState {
    video_frames_enqueued: AtomicU64,
    video_frames_submitted: AtomicU64,
    video_frames_completed: AtomicU64,
    video_frames_failed: AtomicU64,
    video_frames_dropped: AtomicU64,
    video_bytes_enqueued: AtomicU64,
    video_bytes_submitted: AtomicU64,
    video_bytes_completed: AtomicU64,
    video_bytes_partial: AtomicU64,
}

impl ObservationState {
    fn new() -> Self {
        Self {
            video_frames_enqueued: AtomicU64::new(0),
            video_frames_submitted: AtomicU64::new(0),
            video_frames_completed: AtomicU64::new(0),
            video_frames_failed: AtomicU64::new(0),
            video_frames_dropped: AtomicU64::new(0),
            video_bytes_enqueued: AtomicU64::new(0),
            video_bytes_submitted: AtomicU64::new(0),
            video_bytes_completed: AtomicU64::new(0),
            video_bytes_partial: AtomicU64::new(0),
        }
    }
}

struct RecoveryRecord {
    generation: u64,
    invalidation_epoch: u64,
    sequence_id: u64,
    recovery_id: u32,
    reason: IdrRequestReason,
    requested_at_ns: u64,
    first_write_at_ns: u64,
    completed_at_ns: u64,
    frame_refs: u32,
    has_first_write: bool,
    has_completed: bool,
    in_flight: bool,
    invalidated: bool,
    counted_active: bool,
}

struct RecoveryDiagInner {
    generation: u64,
    invalidation_epoch: u64,
    next_sequence_id: u64,
    pending_request_active: bool,
    pending_recovery_id: u32,
    live_active_records: usize,
    current_record: Option<Arc<Mutex<RecoveryRecord>>>,
    active_records: Vec<Arc<Mutex<RecoveryRecord>>>,
    last_completion: Option<SchedulerRecoveryCompletion>,
    stats: SchedulerRecoveryStats,
}

impl RecoveryDiagInner {
    fn new() -> Self {
        Self {
            generation: 1,
            invalidation_epoch: 1,
            next_sequence_id: 1,
            pending_request_active: false,
            pending_recovery_id: 0,
            live_active_records: 0,
            current_record: None,
            active_records: Vec::new(),
            last_completion: None,
            stats: SchedulerRecoveryStats::default(),
        }
    }

    fn is_record_valid(&self, rec: &RecoveryRecord) -> bool {
        !rec.invalidated
            && rec.generation == self.generation
            && rec.invalidation_epoch == self.invalidation_epoch
    }

    fn update_record_active(&mut self, record_arc: &Arc<Mutex<RecoveryRecord>>) {
        let is_pending_ptr = self
            .current_record
            .as_ref()
            .is_some_and(|cur| Arc::ptr_eq(cur, record_arc));
        let mut rec = record_arc.lock().unwrap_or_else(|e| e.into_inner());
        if rec.generation != self.generation || rec.invalidation_epoch != self.invalidation_epoch {
            rec.counted_active = false;
            return;
        }
        let is_pending_current = self.pending_request_active
            && is_pending_ptr
            && rec.recovery_id == self.pending_recovery_id;
        let should_be_active =
            !rec.invalidated && !rec.has_completed && (is_pending_current || rec.frame_refs != 0);
        if rec.counted_active && !should_be_active {
            rec.counted_active = false;
            self.live_active_records = self.live_active_records.saturating_sub(1);
        } else if !rec.counted_active && should_be_active {
            rec.counted_active = true;
            self.live_active_records += 1;
        }
    }

    fn find_attachable_record(&self, recovery_id: u32) -> Option<Arc<Mutex<RecoveryRecord>>> {
        if let Some(ref cur) = self.current_record {
            let rec = cur.lock().unwrap_or_else(|e| e.into_inner());
            if rec.recovery_id == recovery_id && self.is_record_valid(&rec) && !rec.has_completed {
                return Some(Arc::clone(cur));
            }
        }
        for arc in self.active_records.iter().rev() {
            let rec = arc.lock().unwrap_or_else(|e| e.into_inner());
            if rec.recovery_id == recovery_id && self.is_record_valid(&rec) && !rec.has_completed {
                return Some(Arc::clone(arc));
            }
        }
        None
    }

    fn record_first_write(&mut self, record_arc: &Arc<Mutex<RecoveryRecord>>, now_ns: u64) {
        let mut rec = record_arc.lock().unwrap_or_else(|e| e.into_inner());
        if !self.is_record_valid(&rec) || rec.has_first_write {
            return;
        }
        rec.has_first_write = true;
        rec.first_write_at_ns = now_ns;
        let wait_ns = now_ns.saturating_sub(rec.requested_at_ns);
        self.stats.first_writes += 1;
        self.stats.has_last_wait = true;
        self.stats.last_wait_ns = wait_ns;
        if wait_ns > self.stats.max_wait_ns {
            self.stats.max_wait_ns = wait_ns;
        }
        self.stats.last_wait_source = rec.reason;
        self.stats.last_wait_recovery_id = rec.recovery_id;
        self.stats.last_wait_sequence_id = rec.sequence_id;
    }

    fn prune(&mut self) {
        let mut i = 0;
        while i < self.active_records.len() {
            let arc = Arc::clone(&self.active_records[i]);
            self.update_record_active(&arc);
            if arc.lock().unwrap_or_else(|e| e.into_inner()).counted_active {
                i += 1;
            } else {
                self.active_records.remove(i);
            }
        }
        while self.active_records.len() > K_MAX_ACTIVE_RECOVERY_RECORDS {
            let mut victim = 0usize;
            if self.pending_request_active
                && self.active_records.len() > 1
                && self
                    .current_record
                    .as_ref()
                    .is_some_and(|cur| Arc::ptr_eq(cur, &self.active_records[0]))
            {
                victim = 1;
            }
            self.active_records.remove(victim);
        }
        if let Some(cur) = self.current_record.clone() {
            let drop_cur = {
                let rec = cur.lock().unwrap_or_else(|e| e.into_inner());
                (!self.pending_request_active || !self.is_record_valid(&rec) || rec.has_completed)
                    && rec.frame_refs == 0
            };
            if drop_cur {
                self.update_record_active(&cur);
                self.current_record = None;
            }
        }
        self.stats.active_records = self.live_active_records as u64;
    }
}

struct RecoveryDiagState {
    inner: Mutex<RecoveryDiagInner>,
}

impl RecoveryDiagState {
    fn new() -> Self {
        Self {
            inner: Mutex::new(RecoveryDiagInner::new()),
        }
    }

    fn record_request(
        &self,
        recovery_id: u32,
        reason: IdrRequestReason,
        requested_at_ns: u64,
    ) -> Arc<Mutex<RecoveryRecord>> {
        let mut inner = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        let seq_id = inner.next_sequence_id;
        inner.next_sequence_id += 1;
        let rec = Arc::new(Mutex::new(RecoveryRecord {
            generation: inner.generation,
            invalidation_epoch: inner.invalidation_epoch,
            sequence_id: seq_id,
            recovery_id,
            reason,
            requested_at_ns,
            first_write_at_ns: 0,
            completed_at_ns: 0,
            frame_refs: 0,
            has_first_write: false,
            has_completed: false,
            in_flight: false,
            invalidated: false,
            counted_active: false,
        }));
        inner.stats.generation = inner.generation;
        inner.stats.requests += 1;
        match reason {
            IdrRequestReason::PeerRequest => inner.stats.peer_requests += 1,
            IdrRequestReason::Congestion => inner.stats.congestion_requests += 1,
            IdrRequestReason::LocalModeRecovery => inner.stats.local_mode_requests += 1,
        }
        inner.stats.has_last_request = true;
        inner.stats.last_request_source = reason;
        inner.stats.last_request_recovery_id = recovery_id;
        inner.stats.last_request_sequence_id = seq_id;

        let previous = inner.current_record.replace(Arc::clone(&rec));
        inner.pending_request_active = true;
        inner.pending_recovery_id = recovery_id;
        inner.update_record_active(&rec);
        if let Some(prev) = previous {
            inner.update_record_active(&prev);
        }
        inner.active_records.push(Arc::clone(&rec));
        inner.prune();
        rec
    }

    fn attach_record(&self, recovery_id: Option<u32>) -> Option<Arc<Mutex<RecoveryRecord>>> {
        let rid = recovery_id?;
        let mut inner = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        let selected = inner.find_attachable_record(rid)?;
        selected
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .frame_refs += 1;
        inner.update_record_active(&selected);
        inner.stats.active_records = inner.live_active_records as u64;
        Some(selected)
    }

    fn rebind_record(
        &self,
        bound: &mut Option<Arc<Mutex<RecoveryRecord>>>,
        recovery_id: Option<u32>,
    ) {
        let Some(rid) = recovery_id else {
            return;
        };
        let mut inner = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        let Some(selected) = inner.find_attachable_record(rid) else {
            return;
        };
        if bound.as_ref().is_some_and(|b| Arc::ptr_eq(b, &selected)) {
            return;
        }
        if let Some(prev) = bound.take() {
            {
                let mut r = prev.lock().unwrap_or_else(|e| e.into_inner());
                r.frame_refs = r.frame_refs.saturating_sub(1);
            }
            inner.update_record_active(&prev);
        }
        selected
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .frame_refs += 1;
        inner.update_record_active(&selected);
        *bound = Some(selected);
        inner.prune();
    }

    fn on_frame_started(&self, record: &Arc<Mutex<RecoveryRecord>>) {
        let inner = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        let mut rec = record.lock().unwrap_or_else(|e| e.into_inner());
        if inner.is_record_valid(&rec) {
            rec.in_flight = true;
        }
    }

    fn on_first_write(&self, record: &Arc<Mutex<RecoveryRecord>>, now_ns: u64) {
        let mut inner = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        inner.record_first_write(record, now_ns);
    }

    fn on_frame_completed_and_release(
        &self,
        record: &Arc<Mutex<RecoveryRecord>>,
        completed_at_ns: u64,
        has_frame_first_write: bool,
        frame_first_write_at_ns: u64,
    ) {
        let mut inner = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        let (is_valid, has_fw, has_done) = {
            let rec = record.lock().unwrap_or_else(|e| e.into_inner());
            (
                inner.is_record_valid(&rec),
                rec.has_first_write,
                rec.has_completed,
            )
        };
        if is_valid {
            if !has_fw && has_frame_first_write {
                inner.record_first_write(record, frame_first_write_at_ns);
            }
            if !has_done {
                let completion = {
                    let mut rec = record.lock().unwrap_or_else(|e| e.into_inner());
                    rec.has_completed = true;
                    rec.completed_at_ns = completed_at_ns;
                    let wait_ns = if rec.has_first_write {
                        rec.first_write_at_ns.saturating_sub(rec.requested_at_ns)
                    } else {
                        0
                    };
                    (
                        wait_ns,
                        SchedulerRecoveryCompletion {
                            recovery_id: rec.recovery_id,
                            reason: rec.reason,
                            requested_at_ns: rec.requested_at_ns,
                            first_write_at_ns: rec.first_write_at_ns,
                            completed_at_ns,
                            generation: rec.generation,
                            sequence_id: rec.sequence_id,
                            has_first_write: rec.has_first_write,
                            has_completed: true,
                        },
                    )
                };
                inner.stats.completed += 1;
                inner.stats.has_last_completion = true;
                inner.stats.last_completed_wait_ns = completion.0;
                inner.stats.last_completed_at_ns = completed_at_ns;
                inner.stats.last_completed_source = completion.1.reason;
                inner.stats.last_completed_recovery_id = completion.1.recovery_id;
                inner.stats.last_completed_sequence_id = completion.1.sequence_id;
                inner.last_completion = Some(completion.1);
            }
        }
        {
            let mut rec = record.lock().unwrap_or_else(|e| e.into_inner());
            rec.frame_refs = rec.frame_refs.saturating_sub(1);
        }
        inner.update_record_active(record);
        inner.prune();
    }

    fn release_frame_ref(&self, record: &Arc<Mutex<RecoveryRecord>>) {
        let mut inner = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        {
            let mut rec = record.lock().unwrap_or_else(|e| e.into_inner());
            rec.frame_refs = rec.frame_refs.saturating_sub(1);
        }
        inner.update_record_active(record);
        inner.prune();
    }

    fn complete_external(&self, recovery_id: u32, completed_at_ns: u64) {
        let mut inner = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        if let Some(cur) = inner.current_record.clone() {
            let (matches, has_fw, has_done) = {
                let rec = cur.lock().unwrap_or_else(|e| e.into_inner());
                (
                    rec.recovery_id == recovery_id && inner.is_record_valid(&rec),
                    rec.has_first_write,
                    rec.has_completed,
                )
            };
            if matches {
                if !has_fw {
                    inner.record_first_write(&cur, completed_at_ns);
                }
                if !has_done {
                    let (wait_ns, completion) = {
                        let mut rec = cur.lock().unwrap_or_else(|e| e.into_inner());
                        rec.has_completed = true;
                        rec.completed_at_ns = completed_at_ns;
                        let wait_ns = if rec.has_first_write {
                            rec.first_write_at_ns.saturating_sub(rec.requested_at_ns)
                        } else {
                            0
                        };
                        (
                            wait_ns,
                            SchedulerRecoveryCompletion {
                                recovery_id: rec.recovery_id,
                                reason: rec.reason,
                                requested_at_ns: rec.requested_at_ns,
                                first_write_at_ns: rec.first_write_at_ns,
                                completed_at_ns,
                                generation: rec.generation,
                                sequence_id: rec.sequence_id,
                                has_first_write: rec.has_first_write,
                                has_completed: true,
                            },
                        )
                    };
                    inner.stats.completed += 1;
                    inner.stats.has_last_completion = true;
                    inner.stats.last_completed_wait_ns = wait_ns;
                    inner.stats.last_completed_at_ns = completed_at_ns;
                    inner.stats.last_completed_source = completion.reason;
                    inner.stats.last_completed_recovery_id = completion.recovery_id;
                    inner.stats.last_completed_sequence_id = completion.sequence_id;
                    inner.last_completion = Some(completion);
                }
            }
        }
        inner.pending_request_active = false;
        inner.pending_recovery_id = 0;
        if let Some(cur) = inner.current_record.clone() {
            inner.update_record_active(&cur);
        }
        inner.prune();
    }

    fn sync_pending(&self, has_pending: bool, pending_id: u32) {
        let mut inner = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        inner.pending_request_active = has_pending;
        inner.pending_recovery_id = pending_id;
        if let Some(cur) = inner.current_record.clone() {
            inner.update_record_active(&cur);
        }
        inner.prune();
    }

    fn invalidate(&self, advance_generation: bool, clear_last_completion: bool) {
        let mut inner = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        inner.invalidation_epoch += 1;
        for arc in &inner.active_records {
            let mut rec = arc.lock().unwrap_or_else(|e| e.into_inner());
            rec.invalidated = true;
            rec.counted_active = false;
        }
        if let Some(ref cur) = inner.current_record {
            let mut rec = cur.lock().unwrap_or_else(|e| e.into_inner());
            rec.invalidated = true;
            rec.counted_active = false;
        }
        inner.active_records.clear();
        inner.current_record = None;
        inner.pending_request_active = false;
        inner.pending_recovery_id = 0;
        inner.live_active_records = 0;
        if clear_last_completion {
            inner.last_completion = None;
        }
        if advance_generation {
            inner.generation += 1;
            inner.stats = SchedulerRecoveryStats {
                generation: inner.generation,
                ..Default::default()
            };
        } else {
            inner.stats.active_records = 0;
        }
    }

    fn snapshot_stats(&self) -> SchedulerRecoveryStats {
        self.inner.lock().unwrap_or_else(|e| e.into_inner()).stats
    }

    fn snapshot_last_completion(&self) -> Option<SchedulerRecoveryCompletion> {
        self.inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .last_completion
    }

    fn active_record_count(&self) -> usize {
        self.inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .live_active_records
    }

    fn snapshot_records(&self) -> Vec<SchedulerRecoveryRecord> {
        let inner = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        inner
            .active_records
            .iter()
            .map(|arc| {
                let rec = arc.lock().unwrap_or_else(|e| e.into_inner());
                SchedulerRecoveryRecord {
                    recovery_id: rec.recovery_id,
                    reason: rec.reason,
                    requested_at_ns: rec.requested_at_ns,
                    first_write_at_ns: rec.first_write_at_ns,
                    in_flight: rec.in_flight,
                    generation: rec.generation,
                    sequence_id: rec.sequence_id,
                    has_first_write: rec.has_first_write,
                }
            })
            .collect()
    }
}

struct FrameWriteState {
    observation: Arc<ObservationState>,
    diag: Arc<RecoveryDiagState>,
    recovery: Mutex<Option<Arc<Mutex<RecoveryRecord>>>>,
    total_bytes: AtomicU64,
    submitted_bytes: AtomicU64,
    completed_bytes: AtomicU64,
    first_write_at_ns: AtomicU64,
    has_first_write: AtomicBool,
    last_completion_at_ns: AtomicU64,
    has_last_completion: AtomicBool,
    started: AtomicBool,
    submission_finished: AtomicBool,
    failed: AtomicBool,
    settled: AtomicBool,
    recovery_ref_released: AtomicBool,
}

impl FrameWriteState {
    fn new(
        observation: Arc<ObservationState>,
        diag: Arc<RecoveryDiagState>,
        total_bytes: u64,
    ) -> Self {
        Self {
            observation,
            diag,
            recovery: Mutex::new(None),
            total_bytes: AtomicU64::new(total_bytes),
            submitted_bytes: AtomicU64::new(0),
            completed_bytes: AtomicU64::new(0),
            first_write_at_ns: AtomicU64::new(0),
            has_first_write: AtomicBool::new(false),
            last_completion_at_ns: AtomicU64::new(0),
            has_last_completion: AtomicBool::new(false),
            started: AtomicBool::new(false),
            submission_finished: AtomicBool::new(false),
            failed: AtomicBool::new(false),
            settled: AtomicBool::new(false),
            recovery_ref_released: AtomicBool::new(false),
        }
    }

    fn release_recovery_ref(&self) {
        if !self.recovery_ref_released.swap(true, Ordering::AcqRel) {
            if let Some(rec) = self
                .recovery
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .as_ref()
                .cloned()
            {
                self.diag.release_frame_ref(&rec);
            }
        }
    }

    fn complete_recovery_ref(&self, completed_at_ns: u64) {
        if !self.recovery_ref_released.swap(true, Ordering::AcqRel) {
            if let Some(rec) = self
                .recovery
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .as_ref()
                .cloned()
            {
                self.diag.on_frame_completed_and_release(
                    &rec,
                    completed_at_ns,
                    self.has_first_write.load(Ordering::Acquire),
                    self.first_write_at_ns.load(Ordering::Acquire),
                );
            }
        }
    }

    fn settle_failed(&self) {
        self.failed.store(true, Ordering::Release);
        if !self.settled.swap(true, Ordering::AcqRel) {
            self.observation
                .video_frames_failed
                .fetch_add(1, Ordering::Relaxed);
        }
        self.release_recovery_ref();
    }

    fn settle_dropped(&self) {
        if !self.settled.swap(true, Ordering::AcqRel) {
            self.observation
                .video_frames_dropped
                .fetch_add(1, Ordering::Relaxed);
        }
        self.release_recovery_ref();
    }

    fn maybe_complete(&self, now_ns: u64) {
        let total = self.total_bytes.load(Ordering::Acquire);
        if total == 0
            || !self.submission_finished.load(Ordering::Acquire)
            || self.failed.load(Ordering::Acquire)
            || self.completed_bytes.load(Ordering::Acquire) != total
        {
            return;
        }
        if self.settled.swap(true, Ordering::AcqRel) {
            return;
        }
        self.observation
            .video_frames_completed
            .fetch_add(1, Ordering::Relaxed);
        self.observation
            .video_bytes_completed
            .fetch_add(total, Ordering::Relaxed);
        let completed_at = if self.has_last_completion.load(Ordering::Acquire) {
            self.last_completion_at_ns.load(Ordering::Acquire)
        } else {
            now_ns
        };
        self.complete_recovery_ref(completed_at);
    }

    fn on_submitted(&self, bytes: usize, now_ns: u64) {
        if bytes == 0 {
            return;
        }
        let bytes_u64 = bytes as u64;
        self.observation
            .video_bytes_submitted
            .fetch_add(bytes_u64, Ordering::Relaxed);
        let previous = self.submitted_bytes.fetch_add(bytes_u64, Ordering::AcqRel);
        if !self.started.swap(true, Ordering::AcqRel) {
            self.observation
                .video_frames_submitted
                .fetch_add(1, Ordering::Relaxed);
            if let Some(rec) = self
                .recovery
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .as_ref()
                .cloned()
            {
                self.diag.on_frame_started(&rec);
            }
        }
        let total = self.total_bytes.load(Ordering::Acquire);
        if previous.saturating_add(bytes_u64) >= total {
            self.submission_finished.store(true, Ordering::Release);
            self.maybe_complete(now_ns);
        }
    }

    fn on_completion(&self, completion: WriteCompletion, now_ns: u64) {
        let total = self.total_bytes.load(Ordering::Acquire);
        let cur_completed = self.completed_bytes.load(Ordering::Acquire);
        let remaining = total.saturating_sub(cur_completed);
        let bytes = (completion.completed_bytes as u64).min(remaining);
        if bytes != 0 {
            let mut current = cur_completed;
            loop {
                let avail = total.saturating_sub(current);
                let add = bytes.min(avail);
                if add == 0 {
                    break;
                }
                match self.completed_bytes.compare_exchange_weak(
                    current,
                    current + add,
                    Ordering::AcqRel,
                    Ordering::Acquire,
                ) {
                    Ok(_) => break,
                    Err(actual) => current = actual,
                }
            }
        }
        let complete_write = completion.status == IoStatus::Ok
            && completion.requested_bytes == completion.completed_bytes;
        if complete_write && bytes != 0 {
            if !self.has_first_write.swap(true, Ordering::AcqRel) {
                self.first_write_at_ns.store(now_ns, Ordering::Release);
            }
            if let Some(rec) = self
                .recovery
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .as_ref()
                .cloned()
            {
                self.diag.on_first_write(&rec, now_ns);
            }
            if !self.has_last_completion.swap(true, Ordering::AcqRel) {
                self.last_completion_at_ns.store(now_ns, Ordering::Release);
            } else {
                let mut previous = self.last_completion_at_ns.load(Ordering::Acquire);
                while now_ns > previous {
                    match self.last_completion_at_ns.compare_exchange_weak(
                        previous,
                        now_ns,
                        Ordering::AcqRel,
                        Ordering::Acquire,
                    ) {
                        Ok(_) => break,
                        Err(actual) => previous = actual,
                    }
                }
            }
        }
        if !complete_write {
            if bytes != 0 {
                self.observation
                    .video_bytes_partial
                    .fetch_add(bytes, Ordering::Relaxed);
            }
            self.settle_failed();
            return;
        }
        self.maybe_complete(now_ns);
    }

    fn adjust_total_bytes(&self, new_total: u64) {
        let prev = self.total_bytes.load(Ordering::Acquire);
        if new_total <= prev {
            return;
        }
        let delta = new_total - prev;
        self.total_bytes.store(new_total, Ordering::Release);
        self.observation
            .video_bytes_enqueued
            .fetch_add(delta, Ordering::Relaxed);
    }
}

impl Drop for FrameWriteState {
    fn drop(&mut self) {
        self.release_recovery_ref();
    }
}

struct QueuedVideoFrame {
    fragments: Vec<Vec<u8>>,
    next_fragment: usize,
    enqueue_ns: u64,
    keyframe: bool,
    recovery_id: Option<u32>,
    video_stream_id: u32,
    observation: Arc<FrameWriteState>,
}

/// Priority-aware outbound packet scheduler matching C++ `HostSendScheduler`.
///
/// Dequeue order: `priority` > `audio` > `video` (up to `max_video_urbs`
/// fragments per pump) > `low_priority` (one packet only when idle).
pub struct HostSendScheduler<C: MonotonicClock> {
    clock: C,
    config: SendSchedulerConfig,
    priority: VecDeque<Vec<u8>>,
    audio: VecDeque<Vec<u8>>,
    video: VecDeque<QueuedVideoFrame>,
    low_priority: VecDeque<Vec<u8>>,
    active: Option<Vec<u8>>,
    active_is_video: bool,
    active_recovery_id: Option<u32>,
    active_observation: Option<Arc<FrameWriteState>>,
    active_offset: usize,
    idr_request: Option<SchedulerIdrRequest>,
    observation_state: Arc<ObservationState>,
    recovery_diag: Arc<RecoveryDiagState>,
    last_recovery_id: u32,
    last_local_mode_recovery_id: u32,
    started_video_streams: Vec<u32>,
    stopping: bool,
}

impl<C: MonotonicClock> HostSendScheduler<C> {
    #[must_use]
    pub fn new(clock: C, config: SendSchedulerConfig) -> Self {
        Self {
            clock,
            config,
            priority: VecDeque::new(),
            audio: VecDeque::new(),
            video: VecDeque::new(),
            low_priority: VecDeque::new(),
            active: None,
            active_is_video: false,
            active_recovery_id: None,
            active_observation: None,
            active_offset: 0,
            idr_request: None,
            observation_state: Arc::new(ObservationState::new()),
            recovery_diag: Arc::new(RecoveryDiagState::new()),
            last_recovery_id: 0,
            last_local_mode_recovery_id: 0,
            started_video_streams: Vec::new(),
            stopping: false,
        }
    }

    pub fn enqueue_priority(&mut self, packet: Vec<u8>) {
        if self.stopping || packet.is_empty() {
            return;
        }
        while self.priority.len() >= K_MAX_PENDING_PRIORITY_PACKETS {
            self.priority.pop_front();
        }
        self.priority.push_back(packet);
    }

    pub fn enqueue_audio_packet(&mut self, packet: Vec<u8>) {
        if self.stopping || packet.is_empty() {
            return;
        }
        let max_packets = self.config.max_pending_audio_packets.max(1);
        while self.audio.len() >= max_packets {
            self.audio.pop_front();
        }
        self.audio.push_back(packet);
    }

    pub fn enqueue_low_priority(&mut self, packet: Vec<u8>) {
        if self.stopping || packet.is_empty() {
            return;
        }
        let max_packets = self.config.max_pending_low_priority_packets.max(1);
        while self.low_priority.len() >= max_packets {
            self.low_priority.pop_front();
        }
        self.low_priority.push_back(packet);
    }

    pub fn enqueue_video_fragments(&mut self, fragments: Vec<Vec<u8>>) -> SchedulerQueueStatus {
        self.enqueue_video_frame(ScheduledVideoFrame {
            fragments,
            ..Default::default()
        })
    }

    pub fn enqueue_video_frame(&mut self, mut frame: ScheduledVideoFrame) -> SchedulerQueueStatus {
        if self.stopping {
            return SchedulerQueueStatus::Stopped;
        }
        if frame.fragments.is_empty() {
            return SchedulerQueueStatus::InvalidArgument;
        }
        if frame.keyframe {
            if let (Some(req), Some(rid)) = (self.idr_request, frame.recovery_id) {
                if rid != req.recovery_id {
                    return SchedulerQueueStatus::InvalidArgument;
                }
            }
        }
        let incoming_bytes = fragment_bytes(&frame.fragments, 0);
        let admitted = self.admit_video_frame(frame.keyframe, incoming_bytes);
        if admitted != SchedulerQueueStatus::Queued {
            return admitted;
        }
        if frame.keyframe {
            if let Some(req) = self.idr_request {
                if frame.recovery_id.is_some_and(|rid| rid != req.recovery_id) {
                    return SchedulerQueueStatus::InvalidArgument;
                }
                frame.recovery_id = Some(req.recovery_id);
                if !mark_recovery_fragments(&mut frame, req.recovery_id) {
                    return SchedulerQueueStatus::InvalidArgument;
                }
            }
        }
        self.queue_video_frame(frame);
        SchedulerQueueStatus::Queued
    }

    pub fn enqueue_raw_video_frame(
        &mut self,
        mut frame: VideoFrameToSend,
        fragment_payload: usize,
    ) -> SchedulerQueueStatus {
        if self.stopping {
            return SchedulerQueueStatus::Stopped;
        }
        if frame.payload.is_empty() || fragment_payload == 0 {
            return SchedulerQueueStatus::InvalidArgument;
        }
        let keyframe = (frame.flags & K_FLAG_KEY_FRAME) != 0;
        if keyframe {
            if let (Some(req), Some(rid)) = (self.idr_request, frame.recovery_id) {
                if rid != req.recovery_id {
                    return SchedulerQueueStatus::InvalidArgument;
                }
            }
        }
        let carries_recovery =
            keyframe && (self.idr_request.is_some() || frame.recovery_id.is_some());
        let recovery_prefix = if carries_recovery { 4 } else { 0 };
        let incoming_bytes =
            encoded_video_bytes(frame.payload.len() + recovery_prefix, fragment_payload);
        let admitted = self.admit_video_frame(keyframe, incoming_bytes);
        if admitted != SchedulerQueueStatus::Queued {
            return admitted;
        }
        if keyframe {
            if let Some(req) = self.idr_request {
                if frame.recovery_id.is_some_and(|rid| rid != req.recovery_id) {
                    return SchedulerQueueStatus::InvalidArgument;
                }
                frame.flags |= K_FLAG_RECOVERY_IDR;
                frame.recovery_id = Some(req.recovery_id);
            }
        }
        let Ok(fragments) = encode_video_fragments(&frame, fragment_payload) else {
            return SchedulerQueueStatus::InvalidArgument;
        };
        self.queue_video_frame(ScheduledVideoFrame {
            fragments,
            keyframe,
            recovery_id: frame.recovery_id,
            video_stream_id: frame.video_stream_id,
        });
        SchedulerQueueStatus::Queued
    }

    pub fn request_idr_from_peer(&mut self, recovery_id: u32) {
        self.request_idr_with_id(recovery_id, IdrRequestReason::PeerRequest);
    }

    pub fn request_idr_local_mode_recovery(&mut self) {
        if self.stopping {
            return;
        }
        let mut next_low = (self.last_local_mode_recovery_id & 0x7FFF_FFFF).wrapping_add(1);
        if next_low == 0 || (next_low & K_LOCAL_MODE_RECOVERY_BIT) != 0 {
            next_low = 1;
        }
        self.last_local_mode_recovery_id = next_low;
        self.request_idr_with_id(
            K_LOCAL_MODE_RECOVERY_BIT | next_low,
            IdrRequestReason::LocalModeRecovery,
        );
    }

    pub fn request_idr_local_mode_recovery_with_id(&mut self, recovery_id: u32) {
        self.request_idr_with_id(recovery_id, IdrRequestReason::LocalModeRecovery);
    }

    pub fn acknowledge_external_idr(&mut self, recovery_id: u32) -> bool {
        if self.stopping || recovery_id == 0 {
            return false;
        }
        if self
            .idr_request
            .is_none_or(|r| r.recovery_id != recovery_id)
        {
            return false;
        }
        let now = self.clock.now_ns();
        self.idr_request = None;
        self.recovery_diag.complete_external(recovery_id, now);
        true
    }

    pub fn pump(&mut self, io: &mut dyn ByteIo) {
        self.pump_priority(io);
        if self.stopping || self.active.is_some() {
            return;
        }

        while let Some(pkt) = self.audio.pop_front() {
            self.active = Some(pkt);
            self.active_is_video = false;
            self.active_offset = 0;
            self.write_active(io);
            if self.stopping || self.active.is_some() {
                return;
            }
        }

        self.check_oldest_unsent_frame_age();
        let mut submitted = 0usize;
        while submitted < self.config.max_video_urbs {
            let Some((fragment, observation)) = self.next_video_fragment() else {
                break;
            };
            self.active = Some(fragment);
            self.active_is_video = true;
            self.active_observation = Some(observation);
            self.active_offset = 0;
            submitted += 1;
            self.write_active(io);
            if self.active.is_some() {
                return;
            }
        }

        if !self.stopping
            && self.active.is_none()
            && self.idr_request.is_none()
            && self.priority.is_empty()
            && self.audio.is_empty()
            && self.video.is_empty()
        {
            if let Some(pkt) = self.low_priority.pop_front() {
                self.active = Some(pkt);
                self.active_is_video = false;
                self.active_offset = 0;
                self.write_active(io);
            }
        }
    }

    pub fn pump_priority(&mut self, io: &mut dyn ByteIo) {
        if self.stopping {
            for frame in &self.video {
                Self::settle_queued_frame(&frame.observation, frame.next_fragment > 0);
            }
            self.priority.clear();
            self.audio.clear();
            self.video.clear();
            self.low_priority.clear();
            if self.active_is_video {
                if let Some(ref obs) = self.active_observation {
                    Self::settle_queued_frame(obs, true);
                }
            }
            self.active = None;
            self.active_is_video = false;
            self.active_observation = None;
            self.active_offset = 0;
            self.recovery_diag.invalidate(false, false);
            return;
        }

        if self.active.is_some() {
            self.write_active(io);
            if self.active.is_some() {
                return;
            }
        }

        while let Some(pkt) = self.priority.pop_front() {
            self.active = Some(pkt);
            self.active_is_video = false;
            self.active_offset = 0;
            self.write_active(io);
            if self.active.is_some() {
                return;
            }
        }
    }

    pub fn discard_pending_video_frames(&mut self) {
        for frame in &self.video {
            Self::settle_queued_frame(&frame.observation, frame.next_fragment > 0);
        }
        self.video.clear();
        self.recovery_diag.invalidate(false, false);
    }

    pub fn discard_pending_audio_packets(&mut self) {
        self.audio.clear();
    }

    pub fn discard_pending_low_priority_packets(&mut self) {
        self.low_priority.clear();
    }

    pub fn discard_unstarted_video_frames(&mut self) {
        let mut i = 0;
        while i < self.video.len() {
            if self.video[i].next_fragment == 0 {
                let removed = self.video.remove(i).unwrap();
                Self::settle_queued_frame(&removed.observation, false);
            } else {
                i += 1;
            }
        }
        self.sync_pending_request_state();
    }

    pub fn clear_started_video_streams(&mut self) {
        self.started_video_streams.clear();
        self.recovery_diag.invalidate(true, true);
    }

    pub fn begin_stopping(&mut self) {
        self.stopping = true;
        for frame in &self.video {
            Self::settle_queued_frame(&frame.observation, frame.next_fragment > 0);
        }
        if self.active_is_video {
            if let Some(ref obs) = self.active_observation {
                Self::settle_queued_frame(obs, true);
            }
        }
        self.priority.clear();
        self.audio.clear();
        self.video.clear();
        self.low_priority.clear();
        self.active = None;
        self.active_is_video = false;
        self.active_recovery_id = None;
        self.active_observation = None;
        self.active_offset = 0;
        self.idr_request = None;
        self.recovery_diag.invalidate(false, false);
        self.started_video_streams.clear();
    }

    #[must_use]
    pub const fn stopping(&self) -> bool {
        self.stopping
    }

    #[must_use]
    pub fn has_started_video_stream(&self, video_stream_id: u32) -> bool {
        self.started_video_streams.contains(&video_stream_id)
    }

    #[must_use]
    pub fn idle(&self) -> bool {
        self.priority.is_empty()
            && self.audio.is_empty()
            && self.video.is_empty()
            && self.low_priority.is_empty()
            && self.active.is_none()
    }

    #[must_use]
    pub fn pending_video_bytes(&self) -> usize {
        let mut bytes: usize = self
            .video
            .iter()
            .map(|f| fragment_bytes(&f.fragments, f.next_fragment))
            .sum();
        if self.active_is_video {
            if let Some(ref active) = self.active {
                bytes += active.len().saturating_sub(self.active_offset);
            }
        }
        bytes
    }

    #[must_use]
    pub fn pending_audio_packets(&self) -> usize {
        self.audio.len()
    }

    #[must_use]
    pub fn pending_low_priority_packets(&self) -> usize {
        self.low_priority.len()
    }

    #[must_use]
    pub const fn idr_request(&self) -> Option<SchedulerIdrRequest> {
        self.idr_request
    }

    #[must_use]
    pub fn last_recovery_completion(&self) -> Option<SchedulerRecoveryCompletion> {
        self.recovery_diag.snapshot_last_completion()
    }

    #[must_use]
    pub fn recovery_stats(&self) -> SchedulerRecoveryStats {
        self.recovery_diag.snapshot_stats()
    }

    #[must_use]
    pub fn output_stats(&self) -> SchedulerOutputStats {
        SchedulerOutputStats {
            video_frames_enqueued: self
                .observation_state
                .video_frames_enqueued
                .load(Ordering::Relaxed),
            video_frames_submitted: self
                .observation_state
                .video_frames_submitted
                .load(Ordering::Relaxed),
            video_frames_completed: self
                .observation_state
                .video_frames_completed
                .load(Ordering::Relaxed),
            video_frames_failed: self
                .observation_state
                .video_frames_failed
                .load(Ordering::Relaxed),
            video_frames_dropped: self
                .observation_state
                .video_frames_dropped
                .load(Ordering::Relaxed),
            video_bytes_enqueued: self
                .observation_state
                .video_bytes_enqueued
                .load(Ordering::Relaxed),
            video_bytes_submitted: self
                .observation_state
                .video_bytes_submitted
                .load(Ordering::Relaxed),
            video_bytes_completed: self
                .observation_state
                .video_bytes_completed
                .load(Ordering::Relaxed),
            video_bytes_partial: self
                .observation_state
                .video_bytes_partial
                .load(Ordering::Relaxed),
        }
    }

    #[must_use]
    pub fn pending_recovery_count(&self) -> usize {
        self.recovery_diag.active_record_count()
    }

    #[must_use]
    pub fn recovery_records(&self) -> Vec<SchedulerRecoveryRecord> {
        self.recovery_diag.snapshot_records()
    }

    fn admit_video_frame(&mut self, keyframe: bool, incoming_bytes: usize) -> SchedulerQueueStatus {
        if self.idr_request.is_some() && !keyframe {
            return SchedulerQueueStatus::IdrRequired;
        }
        let pending_bytes = self.pending_video_bytes();
        if pending_bytes.saturating_add(incoming_bytes) > self.config.max_pending_video_bytes {
            self.drop_unstarted_video_frames();
            self.request_recovery(IdrRequestReason::Congestion);
            if !keyframe {
                return SchedulerQueueStatus::IdrRequired;
            }
        }
        SchedulerQueueStatus::Queued
    }

    fn queue_video_frame(&mut self, frame: ScheduledVideoFrame) {
        let total_bytes = fragment_bytes(&frame.fragments, 0) as u64;
        let state = Arc::new(FrameWriteState::new(
            Arc::clone(&self.observation_state),
            Arc::clone(&self.recovery_diag),
            total_bytes,
        ));
        self.observation_state
            .video_frames_enqueued
            .fetch_add(1, Ordering::Relaxed);
        self.observation_state
            .video_bytes_enqueued
            .fetch_add(total_bytes, Ordering::Relaxed);
        self.attach_recovery_record(&state, frame.recovery_id);

        self.video.push_back(QueuedVideoFrame {
            fragments: frame.fragments,
            next_fragment: 0,
            enqueue_ns: self.clock.now_ns(),
            keyframe: frame.keyframe,
            recovery_id: frame.recovery_id,
            video_stream_id: frame.video_stream_id,
            observation: state,
        });
    }

    fn request_idr_with_id(&mut self, recovery_id: u32, reason: IdrRequestReason) {
        if self.stopping || recovery_id == 0 {
            return;
        }
        let pending_is_explicit = self.idr_request.is_some_and(|r| {
            r.reason == IdrRequestReason::PeerRequest
                || r.reason == IdrRequestReason::LocalModeRecovery
        });
        let duplicate_pending = pending_is_explicit
            && self
                .idr_request
                .is_some_and(|r| r.recovery_id == recovery_id);
        let in_active = self.active_recovery_id == Some(recovery_id);
        let in_flight = self.video.iter().any(|f| {
            f.next_fragment > 0
                && f.next_fragment < f.fragments.len()
                && f.recovery_id == Some(recovery_id)
        });
        if duplicate_pending || in_active || in_flight {
            return;
        }
        let now = self.clock.now_ns();
        if (recovery_id & K_LOCAL_MODE_RECOVERY_BIT) != 0 {
            let low = recovery_id & 0x7FFF_FFFF;
            if low != 0 {
                self.last_local_mode_recovery_id = self.last_local_mode_recovery_id.max(low);
            }
        } else {
            self.last_recovery_id = self.last_recovery_id.max(recovery_id);
        }
        self.idr_request = Some(SchedulerIdrRequest {
            recovery_id,
            reason,
            requested_at_ns: now,
        });
        let _ = self.recovery_diag.record_request(recovery_id, reason, now);
        self.drop_unstarted_video_frames();
        self.mark_queued_recovery_keyframe();
        self.sync_pending_request_state();
    }

    fn drop_unstarted_video_frames(&mut self) {
        let mut keep_index = None;
        for index in (0..self.video.len()).rev() {
            let f = &self.video[index];
            if f.next_fragment == 0 && f.keyframe {
                keep_index = Some(index);
                break;
            }
        }

        let mut i = 0;
        while i < self.video.len() {
            let keep = self.video[i].next_fragment != 0 || keep_index == Some(i);
            if keep {
                i += 1;
                continue;
            }
            let removed = self.video.remove(i).unwrap();
            Self::settle_queued_frame(&removed.observation, removed.next_fragment > 0);
            if let Some(ref mut k) = keep_index {
                if i < *k {
                    *k -= 1;
                }
            }
        }
        self.sync_pending_request_state();
    }

    fn mark_queued_recovery_keyframe(&mut self) {
        let Some(req) = self.idr_request else {
            return;
        };
        let mut kf_idx = None;
        for (i, frame) in self.video.iter().enumerate() {
            if frame.next_fragment == 0 && frame.keyframe {
                kf_idx = Some(i);
            }
        }
        let Some(idx) = kf_idx else {
            return;
        };
        let recovery_id = req.recovery_id;
        if self.video[idx]
            .recovery_id
            .is_some_and(|rid| rid != recovery_id)
        {
            let removed = self.video.remove(idx).unwrap();
            Self::settle_queued_frame(&removed.observation, false);
            self.sync_pending_request_state();
            return;
        }
        let prev_bytes = self.video[idx]
            .observation
            .total_bytes
            .load(Ordering::Acquire);
        let mut marked = ScheduledVideoFrame {
            fragments: self.video[idx].fragments.clone(),
            keyframe: true,
            recovery_id: Some(recovery_id),
            video_stream_id: self.video[idx].video_stream_id,
        };
        if !mark_recovery_fragments(&mut marked, recovery_id) {
            let removed = self.video.remove(idx).unwrap();
            Self::settle_queued_frame(&removed.observation, false);
            self.sync_pending_request_state();
            return;
        }
        let new_bytes = fragment_bytes(&marked.fragments, 0) as u64;
        let frame = &mut self.video[idx];
        frame.fragments = marked.fragments;
        frame.recovery_id = marked.recovery_id;
        if new_bytes > prev_bytes {
            frame.observation.adjust_total_bytes(new_bytes);
        }
        if !frame.observation.started.load(Ordering::Acquire)
            && !frame
                .observation
                .recovery_ref_released
                .load(Ordering::Acquire)
        {
            let mut bound = frame
                .observation
                .recovery
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            self.recovery_diag
                .rebind_record(&mut bound, Some(recovery_id));
        }
    }

    fn check_oldest_unsent_frame_age(&mut self) {
        let now = self.clock.now_ns();
        let Some(oldest) = self.video.iter().find(|f| f.next_fragment == 0) else {
            return;
        };
        if now < oldest.enqueue_ns
            || now - oldest.enqueue_ns < self.config.max_oldest_unsent_frame_age_ns
        {
            return;
        }
        self.drop_unstarted_video_frames();
        self.request_recovery(IdrRequestReason::Congestion);
    }

    fn request_recovery(&mut self, reason: IdrRequestReason) {
        if self.idr_request.is_some() {
            return;
        }
        let mut next = (self.last_recovery_id & 0x7FFF_FFFF).wrapping_add(1);
        if next == 0 || (next & K_LOCAL_MODE_RECOVERY_BIT) != 0 {
            next = 1;
        }
        self.last_recovery_id = next;
        let now = self.clock.now_ns();
        let rid = next;
        self.idr_request = Some(SchedulerIdrRequest {
            recovery_id: rid,
            reason,
            requested_at_ns: now,
        });
        let _ = self.recovery_diag.record_request(rid, reason, now);
        self.drop_unstarted_video_frames();
        self.mark_queued_recovery_keyframe();
        self.sync_pending_request_state();
    }

    fn next_video_fragment(&mut self) -> Option<(Vec<u8>, Arc<FrameWriteState>)> {
        while let Some(frame) = self.video.front_mut() {
            if frame.next_fragment < frame.fragments.len() {
                if frame.next_fragment == 0
                    && !self.started_video_streams.contains(&frame.video_stream_id)
                {
                    self.started_video_streams.push(frame.video_stream_id);
                }
                if frame.next_fragment == 0 && frame.keyframe {
                    if let (Some(rid), Some(req)) = (frame.recovery_id, self.idr_request) {
                        if rid == req.recovery_id {
                            self.idr_request = None;
                        }
                    }
                }
                self.active_recovery_id = frame.recovery_id;
                let obs = Arc::clone(&frame.observation);
                let idx = frame.next_fragment;
                frame.next_fragment += 1;
                let fragment = std::mem::take(&mut frame.fragments[idx]);
                if frame.next_fragment >= frame.fragments.len() {
                    self.video.pop_front();
                }
                self.sync_pending_request_state();
                return Some((fragment, obs));
            }
            self.video.pop_front();
        }
        None
    }

    fn attach_recovery_record(&self, frame: &Arc<FrameWriteState>, recovery_id: Option<u32>) {
        if recovery_id.is_none() {
            return;
        }
        let mut bound = frame.recovery.lock().unwrap_or_else(|e| e.into_inner());
        if bound.is_some() {
            return;
        }
        *bound = self.recovery_diag.attach_record(recovery_id);
    }

    fn sync_pending_request_state(&self) {
        let has_pending = self.idr_request.is_some() && !self.stopping;
        let pending_id = self
            .idr_request
            .filter(|_| has_pending)
            .map_or(0, |r| r.recovery_id);
        self.recovery_diag.sync_pending(has_pending, pending_id);
    }

    fn settle_queued_frame(frame: &Arc<FrameWriteState>, started: bool) {
        if started {
            frame.settle_failed();
        } else {
            frame.settle_dropped();
        }
    }

    fn write_active(&mut self, io: &mut dyn ByteIo) {
        while let Some(active) = self.active.as_ref() {
            let remaining = &active[self.active_offset..];
            let result = if self.active_is_video {
                if let Some(obs) = self.active_observation.clone() {
                    let clock = &self.clock;
                    let mut on_complete = |completion: WriteCompletion| {
                        obs.on_completion(completion, clock.now_ns());
                    };
                    io.write_with_completion(remaining, &mut on_complete)
                } else {
                    io.write(remaining)
                }
            } else {
                io.write(remaining)
            };
            if result.status == IoStatus::WouldBlock {
                return;
            }
            if result.status != IoStatus::Ok || result.bytes == 0 || result.bytes > remaining.len()
            {
                if self.active_is_video {
                    if let Some(ref obs) = self.active_observation {
                        obs.settle_failed();
                    }
                }
                self.begin_stopping();
                return;
            }
            if self.active_is_video {
                if let Some(ref obs) = self.active_observation {
                    obs.on_submitted(result.bytes, self.clock.now_ns());
                }
            }
            self.active_offset += result.bytes;
            if self.active_offset == active.len() {
                self.active = None;
                self.active_is_video = false;
                self.active_recovery_id = None;
                self.active_observation = None;
                self.active_offset = 0;
                return;
            }
        }
    }
}

impl<C: MonotonicClock> Drop for HostSendScheduler<C> {
    fn drop(&mut self) {
        self.recovery_diag.invalidate(false, false);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::io::SteadyClock;

    #[test]
    fn priority_queue_is_bounded_under_flood() {
        let mut scheduler =
            HostSendScheduler::new(SteadyClock::new(), SendSchedulerConfig::default());
        let total = K_MAX_PENDING_PRIORITY_PACKETS + 100;
        for i in 0..total {
            scheduler.enqueue_priority(i.to_le_bytes().to_vec());
        }
        assert_eq!(scheduler.priority.len(), K_MAX_PENDING_PRIORITY_PACKETS);
        assert_eq!(
            scheduler.priority.front().unwrap(),
            &(total - K_MAX_PENDING_PRIORITY_PACKETS).to_le_bytes()
        );
        assert_eq!(
            scheduler.priority.back().unwrap(),
            &(total - 1).to_le_bytes()
        );
    }

    #[test]
    fn congestion_recovery_does_not_inherit_local_mode_recovery_bit() {
        let mut scheduler =
            HostSendScheduler::new(SteadyClock::new(), SendSchedulerConfig::default());

        scheduler.request_idr_local_mode_recovery();
        let local_req = scheduler.idr_request().expect("local mode request");
        assert_ne!(local_req.recovery_id & K_LOCAL_MODE_RECOVERY_BIT, 0);
        assert!(scheduler.acknowledge_external_idr(local_req.recovery_id));
        assert!(scheduler.idr_request().is_none());

        scheduler.request_recovery(IdrRequestReason::Congestion);
        let cong_req = scheduler.idr_request().expect("congestion request");
        assert_eq!(cong_req.recovery_id & K_LOCAL_MODE_RECOVERY_BIT, 0);
        assert_eq!(cong_req.recovery_id, 1);

        // A subsequent local-mode recovery continues monotonically inside its own namespace.
        assert!(scheduler.acknowledge_external_idr(cong_req.recovery_id));
        scheduler.request_idr_local_mode_recovery();
        let local_req2 = scheduler.idr_request().expect("second local mode request");
        assert_eq!(local_req2.recovery_id, K_LOCAL_MODE_RECOVERY_BIT | 2);
    }
}
