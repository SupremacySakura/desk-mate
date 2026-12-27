//! Lock-free single-producer single-consumer (SPSC) adaptive low-latency PCM ring buffer.
//!
//! 1:1 Rust port of `apps/common/include/deskmate/platform/audio_ring_buffer.hpp`.
//!
//! Features:
//! - Transport-aware baseline target fill: 12 ms USB / 18 ms LAN.
//! - Adaptive target recovery: bumps +4 ms per underrun (capped at 40 ms), then
//!   smoothly decays -2 ms every 2 s after 6 s of continuous underrun-free audio.
//! - PI micro-resampling (+/-1.0% max, +/-2 ms deadband) with linear interpolation.
//! - Hard high-water backlog trim (target + 22 ms) with a 2.5 ms linear crossfade.
//! - Click-free underrun fade-out (~1.3-1.5 ms, up to 64 frames) and fast resume prefill.
//! - Zero heap allocations and lock-free in both `push` and `pop_or_silence`.

use std::ptr::{self, NonNull};
use std::sync::atomic::{AtomicBool, AtomicI64, AtomicU64, AtomicUsize, Ordering};

pub const DEFAULT_SAMPLE_RATE_HZ: u32 = 48_000;
pub const DEFAULT_CHANNELS: u8 = 2;
pub const MAX_CHANNELS: usize = 8;
pub const DEFAULT_CAPACITY_BYTES: usize = 24_576;

pub const USB_BASE_TARGET_MS: f64 = 12.0;
pub const USB_INITIAL_PREFILL_MS: f64 = 8.0;
pub const USB_RESUME_PREFILL_MS: f64 = 6.0;

pub const LAN_BASE_TARGET_MS: f64 = 18.0;
pub const LAN_INITIAL_PREFILL_MS: f64 = 12.0;
pub const LAN_RESUME_PREFILL_MS: f64 = 8.0;

pub const MAX_ADAPTIVE_TARGET_MS: f64 = 40.0;
pub const UNDERRUN_TARGET_BUMP_MS: f64 = 4.0;
pub const DECAY_HOLD_SECONDS: f64 = 6.0;
pub const DECAY_INTERVAL_SECONDS: f64 = 2.0;
pub const DECAY_STEP_MS: f64 = 2.0;

pub const DEADBAND_MS: f64 = 2.0;
pub const MAX_RATE_ADJUST: f64 = 0.010;
pub const HIGH_WATER_OFFSET_MS: f64 = 22.0;
pub const TRIM_GOAL_OFFSET_MS: f64 = 4.0;
pub const MIN_HEADROOM_MS: f64 = 4.0;
pub const CROSSFADE_MS: f64 = 2.5;
pub const UNDERRUN_FADE_FRAMES: usize = 64;

const KP: f64 = 0.0008;
const KI: f64 = 0.0002;
const MAX_INTEGRAL: f64 = 0.008;
const INTEGRAL_HOLD_THRESHOLD: f64 = 0.0001;

/// Telemetry snapshot returned by [`AudioPcmRingBuffer::diagnostics`].
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct AudioRingDiagnostics {
    pub fill_ms: f64,
    pub target_ms: f64,
    pub rate_ppm: f64,
    pub underrun_count: u64,
    pub trim_count: u64,
    /// Total bytes dropped by `push()` when incoming audio exceeded free capacity.
    pub overflow_drop_count: u64,
    pub is_lan: bool,
}

#[repr(align(64))]
struct CachePaddedAtomicUsize(AtomicUsize);

impl CachePaddedAtomicUsize {
    const fn new(val: usize) -> Self {
        Self(AtomicUsize::new(val))
    }

    #[inline]
    fn load(&self, order: Ordering) -> usize {
        self.0.load(order)
    }

    #[inline]
    fn store(&self, val: usize, order: Ordering) {
        self.0.store(val, order);
    }
}

struct SharedRing {
    capacity: usize,
    sample_rate_hz: u32,
    channels: u8,
    frame_bytes: usize,
    frames_per_ms: f64,
    max_xfade_frames: usize,
    fade_total_frames: usize,
    custom_prefill_frames: usize,
    custom_prefill_ms: f64,
    /// Backing storage of length `ring_size = capacity + 1`. Producer only writes to
    /// the free region `[write_pos .. read_pos)`; consumer only reads from
    /// `[read_pos .. write_pos)`. Stored as raw pointer to satisfy strict aliasing
    /// rules (Tree/Stacked Borrows) with zero implicit `&[u8]`/`&mut [u8]` creation.
    buf_ptr: NonNull<u8>,
    ring_len: usize,
    read_pos: CachePaddedAtomicUsize,
    write_pos: CachePaddedAtomicUsize,
    reset_requested: AtomicBool,
    mode_reset_pending: AtomicBool,
    is_lan: AtomicBool,
    has_custom_prefill: AtomicBool,
    extra_target_us: AtomicI64,
    last_rate_ppm_milli: AtomicI64,
    underrun_count: AtomicU64,
    trim_count: AtomicU64,
    overflow_drop_count: AtomicU64,
}

// SAFETY: Concurrent access to `buf_ptr[..ring_len]` is strictly partitioned by
// the SPSC indices `read_pos` / `write_pos` using Acquire/Release memory ordering,
// and only exposed concurrently through `AudioRingProducer` (single writer) and
// `AudioRingConsumer` (single reader).
unsafe impl Sync for SharedRing {}
unsafe impl Send for SharedRing {}

impl Drop for SharedRing {
    fn drop(&mut self) {
        // SAFETY: `buf_ptr` and `ring_len` were allocated via `Box<[u8]>::into_raw`
        // in `AudioPcmRingBuffer::new`.
        unsafe {
            let _ = Box::from_raw(ptr::slice_from_raw_parts_mut(
                self.buf_ptr.as_ptr(),
                self.ring_len,
            ));
        }
    }
}

impl SharedRing {
    #[inline]
    fn ring_size(&self) -> usize {
        self.ring_len
    }

    #[inline]
    fn advance_ring(&self, mut pos: usize, delta: usize) -> usize {
        pos += delta;
        let sz = self.ring_size();
        while pos >= sz {
            pos -= sz;
        }
        pos
    }

    #[inline]
    fn available_bytes(&self) -> usize {
        let r = self.read_pos.load(Ordering::Acquire);
        let w = self.write_pos.load(Ordering::Acquire);
        if w >= r {
            w - r
        } else {
            self.ring_size() - r + w
        }
    }

    #[inline]
    fn current_base_target_ms(&self, is_lan: bool) -> f64 {
        if self.has_custom_prefill.load(Ordering::Acquire) {
            self.custom_prefill_ms
        } else if is_lan {
            LAN_BASE_TARGET_MS
        } else {
            USB_BASE_TARGET_MS
        }
    }

    #[inline]
    fn max_target_ms_for(&self, base_target_ms: f64) -> f64 {
        let capacity_ms = (self.capacity / self.frame_bytes) as f64 / self.frames_per_ms;
        MAX_ADAPTIVE_TARGET_MS.min(base_target_ms.max(capacity_ms - MIN_HEADROOM_MS))
    }

    #[inline]
    fn compute_prefill_frames(
        &self,
        is_lan: bool,
        use_custom: bool,
        is_resume: bool,
        target_frames: usize,
    ) -> usize {
        let max_prefill_frames = (self.capacity / 2) / self.frame_bytes;
        if use_custom {
            return self.custom_prefill_frames.min(max_prefill_frames).max(1);
        }
        let prefill_ms = if is_resume {
            if is_lan {
                LAN_RESUME_PREFILL_MS
            } else {
                USB_RESUME_PREFILL_MS
            }
        } else if is_lan {
            LAN_INITIAL_PREFILL_MS
        } else {
            USB_INITIAL_PREFILL_MS
        };
        let frames = ((prefill_ms * self.frames_per_ms).round() as usize).max(1);
        frames.min(target_frames).min(max_prefill_frames)
    }

    #[inline]
    fn read_frame_from_ring(&self, pos: usize, dst: &mut [i16]) {
        let sz = self.ring_size();
        let fb = self.frame_bytes;
        let first = fb.min(sz - pos);
        let mut tmp = [0u8; MAX_CHANNELS * 2];
        // SAFETY: Consumer exclusively reads `[read_pos .. write_pos)`.
        unsafe {
            let base = self.buf_ptr.as_ptr().cast_const();
            ptr::copy_nonoverlapping(base.add(pos), tmp.as_mut_ptr(), first);
            if fb > first {
                ptr::copy_nonoverlapping(base, tmp.as_mut_ptr().add(first), fb - first);
            }
        }
        for (i, sample) in dst.iter_mut().take(self.channels as usize).enumerate() {
            *sample = i16::from_ne_bytes([tmp[i * 2], tmp[i * 2 + 1]]);
        }
    }

    #[inline]
    fn push_internal(&self, data: &[u8]) -> usize {
        if data.is_empty() {
            return 0;
        }
        let r = self.read_pos.load(Ordering::Acquire);
        let w = self.write_pos.load(Ordering::Relaxed);
        let sz = self.ring_size();
        let used = if w >= r { w - r } else { sz - r + w };
        let free_space = self.capacity - used;
        let to_write = data.len().min(free_space);
        if data.len() > to_write {
            self.overflow_drop_count
                .fetch_add((data.len() - to_write) as u64, Ordering::Relaxed);
        }
        if to_write == 0 {
            return 0;
        }
        let first = to_write.min(sz - w);
        // SAFETY: `to_write <= free_space`, so `[w .. w + to_write)` (mod `sz`)
        // is strictly disjoint from the consumer's `[r .. w)` region.
        unsafe {
            let base = self.buf_ptr.as_ptr();
            ptr::copy_nonoverlapping(data.as_ptr(), base.add(w), first);
            if to_write > first {
                ptr::copy_nonoverlapping(data.as_ptr().add(first), base, to_write - first);
            }
        }
        let next_w = (w + to_write) % sz;
        self.write_pos.store(next_w, Ordering::Release);
        to_write
    }

    fn diagnostics(&self) -> AudioRingDiagnostics {
        let is_lan = self.is_lan.load(Ordering::Acquire);
        let base_target_ms = self.current_base_target_ms(is_lan);
        let max_target_ms = self.max_target_ms_for(base_target_ms);
        let extra_ms = self.extra_target_us.load(Ordering::Relaxed) as f64 / 1000.0;
        let avail_frames = self.available_bytes() / self.frame_bytes;

        AudioRingDiagnostics {
            fill_ms: avail_frames as f64 / self.frames_per_ms,
            target_ms: (base_target_ms + extra_ms).clamp(base_target_ms, max_target_ms),
            rate_ppm: self.last_rate_ppm_milli.load(Ordering::Relaxed) as f64 / 1000.0,
            underrun_count: self.underrun_count.load(Ordering::Relaxed),
            trim_count: self.trim_count.load(Ordering::Relaxed),
            overflow_drop_count: self.overflow_drop_count.load(Ordering::Relaxed),
            is_lan,
        }
    }
}

struct ConsumerState {
    xfade_buf: Box<[i16]>,
    primed: bool,
    has_underrun_once: bool,
    smoothed_fill_frames: f64,
    smoothed_fill_initialized: bool,
    rate_integral: f64,
    frac_phase: f64,
    xfade_pos: usize,
    xfade_len: usize,
    fade_remaining_frames: usize,
    clean_playback_frames: u64,
    last_emitted_sample: [i16; MAX_CHANNELS],
    fade_start_sample: [i16; MAX_CHANNELS],
}

impl ConsumerState {
    fn new(xfade_len: usize) -> Self {
        Self {
            xfade_buf: vec![0i16; xfade_len].into_boxed_slice(),
            primed: false,
            has_underrun_once: false,
            smoothed_fill_frames: 0.0,
            smoothed_fill_initialized: false,
            rate_integral: 0.0,
            frac_phase: 0.0,
            xfade_pos: 0,
            xfade_len: 0,
            fade_remaining_frames: 0,
            clean_playback_frames: 0,
            last_emitted_sample: [0i16; MAX_CHANNELS],
            fade_start_sample: [0i16; MAX_CHANNELS],
        }
    }

    fn reset(&mut self) {
        self.primed = false;
        self.smoothed_fill_frames = 0.0;
        self.smoothed_fill_initialized = false;
        self.rate_integral = 0.0;
        self.frac_phase = 0.0;
        self.xfade_pos = 0;
        self.xfade_len = 0;
        self.fade_remaining_frames = 0;
        self.clean_playback_frames = 0;
        self.last_emitted_sample = [0i16; MAX_CHANNELS];
        self.fade_start_sample = [0i16; MAX_CHANNELS];
    }

    fn on_underrun(&mut self, shared: &SharedRing, base_target_ms: f64, max_target_ms: f64) {
        self.primed = false;
        self.has_underrun_once = true;
        self.frac_phase = 0.0;
        self.rate_integral = 0.0;
        self.xfade_pos = 0;
        self.xfade_len = 0;
        self.clean_playback_frames = 0;
        shared.last_rate_ppm_milli.store(0, Ordering::Relaxed);
        shared.underrun_count.fetch_add(1, Ordering::Relaxed);

        let max_extra_us = ((max_target_ms - base_target_ms).max(0.0) * 1000.0).round() as i64;
        let cur_extra_us = shared.extra_target_us.load(Ordering::Relaxed);
        let bump_us = (UNDERRUN_TARGET_BUMP_MS * 1000.0).round() as i64;
        shared.extra_target_us.store(
            (cur_extra_us + bump_us).min(max_extra_us),
            Ordering::Relaxed,
        );

        self.fade_start_sample = self.last_emitted_sample;
        self.fade_remaining_frames = shared.fade_total_frames;
        self.last_emitted_sample = [0i16; MAX_CHANNELS];
    }

    fn on_clean_playback(&mut self, shared: &SharedRing, frames_played: usize, extra_ms: f64) {
        if extra_ms <= 0.0 {
            self.clean_playback_frames = 0;
            return;
        }
        self.clean_playback_frames = self
            .clean_playback_frames
            .saturating_add(frames_played as u64);
        let hold_frames = (DECAY_HOLD_SECONDS * shared.sample_rate_hz as f64).round() as u64;
        if self.clean_playback_frames < hold_frames {
            return;
        }
        let interval_frames =
            (DECAY_INTERVAL_SECONDS * shared.sample_rate_hz as f64).round() as u64;
        self.clean_playback_frames = hold_frames.saturating_sub(interval_frames);

        let cur_extra_us = shared.extra_target_us.load(Ordering::Relaxed);
        let step_us = (DECAY_STEP_MS * 1000.0).round() as i64;
        shared
            .extra_target_us
            .store((cur_extra_us - step_us).max(0), Ordering::Relaxed);
    }

    fn emit_fade_or_silence(
        &mut self,
        shared: &SharedRing,
        out: &mut [u8],
        frames: usize,
        trailing_bytes: usize,
    ) {
        let fb = shared.frame_bytes;
        let ch = shared.channels as usize;
        let mut idx = 0usize;
        if self.fade_remaining_frames > 0 && shared.fade_total_frames > 0 {
            let mut sample = [0i16; MAX_CHANNELS];
            while idx < frames && self.fade_remaining_frames > 0 {
                let gain =
                    (self.fade_remaining_frames - 1) as f64 / shared.fade_total_frames as f64;
                for c in 0..ch {
                    sample[c] = clamp_s16(self.fade_start_sample[c] as f64 * gain);
                    let bytes = sample[c].to_ne_bytes();
                    let off = idx * fb + c * 2;
                    out[off] = bytes[0];
                    out[off + 1] = bytes[1];
                }
                self.fade_remaining_frames -= 1;
                idx += 1;
            }
            if self.fade_remaining_frames == 0 {
                self.fade_start_sample = [0i16; MAX_CHANNELS];
            }
        }
        if idx < frames {
            out[idx * fb..frames * fb].fill(0);
        }
        if trailing_bytes > 0 {
            out[frames * fb..frames * fb + trailing_bytes].fill(0);
        }
    }

    fn save_crossfade_head(&mut self, shared: &SharedRing, mut r: usize, xfade_frames: usize) {
        let ch = shared.channels as usize;
        for i in 0..xfade_frames {
            shared.read_frame_from_ring(r, &mut self.xfade_buf[i * ch..(i + 1) * ch]);
            r = shared.advance_ring(r, shared.frame_bytes);
        }
    }

    fn pop_or_silence(&mut self, shared: &SharedRing, out: &mut [u8]) -> usize {
        if out.is_empty() {
            return 0;
        }
        let len = out.len();
        if shared.reset_requested.swap(false, Ordering::AcqRel) {
            let w = shared.write_pos.load(Ordering::Acquire);
            shared.read_pos.store(w, Ordering::Release);
            self.reset();
            self.has_underrun_once = false;
            out.fill(0);
            return 0;
        }
        if shared.mode_reset_pending.swap(false, Ordering::AcqRel) {
            self.smoothed_fill_initialized = false;
            self.rate_integral = 0.0;
            shared.last_rate_ppm_milli.store(0, Ordering::Relaxed);
            self.clean_playback_frames = 0;
        }

        let mut r = shared.read_pos.load(Ordering::Relaxed);
        let w = shared.write_pos.load(Ordering::Acquire);
        let sz = shared.ring_size();
        let avail_bytes = if w >= r { w - r } else { sz - r + w };
        let fb = shared.frame_bytes;
        let ch = shared.channels as usize;
        let mut avail_frames = avail_bytes / fb;
        let out_frames = len / fb;
        let trailing_bytes = len - out_frames * fb;

        let is_lan = shared.is_lan.load(Ordering::Acquire);
        let use_custom = shared.has_custom_prefill.load(Ordering::Acquire);
        let base_target_ms = shared.current_base_target_ms(is_lan);
        let max_target_ms = shared.max_target_ms_for(base_target_ms);
        let extra_ms = shared.extra_target_us.load(Ordering::Relaxed) as f64 / 1000.0;
        let target_ms = (base_target_ms + extra_ms).clamp(base_target_ms, max_target_ms);
        let target_frames = ((target_ms * shared.frames_per_ms).round() as usize).max(1);

        if !self.primed {
            let prefill_frames = shared.compute_prefill_frames(
                is_lan,
                use_custom,
                self.has_underrun_once,
                target_frames,
            );
            if avail_frames < prefill_frames {
                self.emit_fade_or_silence(shared, out, out_frames, trailing_bytes);
                return 0;
            }
            self.primed = true;
            self.smoothed_fill_frames = avail_frames as f64;
            self.smoothed_fill_initialized = true;
            self.frac_phase = 0.0;
            self.xfade_pos = 0;
            self.xfade_len = 0;
            self.fade_remaining_frames = 0;
            self.rate_integral = 0.0;
        }

        if out_frames == 0 {
            out.fill(0);
            return 0;
        }

        if avail_frames == 0 {
            self.on_underrun(shared, base_target_ms, max_target_ms);
            self.emit_fade_or_silence(shared, out, out_frames, trailing_bytes);
            return 0;
        }

        // Hard high-water backlog trim with short linear crossfade.
        let capacity_frames = shared.capacity / fb;
        let headroom_frames = ((MIN_HEADROOM_MS * shared.frames_per_ms).round() as usize).max(1);
        let cap_limit_frames = if capacity_frames > headroom_frames {
            capacity_frames - headroom_frames
        } else {
            capacity_frames
        };
        let target_high_water =
            target_frames + (HIGH_WATER_OFFSET_MS * shared.frames_per_ms).round() as usize;
        let hard_high_water_frames = cap_limit_frames.min(target_high_water);

        if avail_frames > hard_high_water_frames {
            let goal_offset_frames = (TRIM_GOAL_OFFSET_MS * shared.frames_per_ms).round() as usize;
            let trim_goal_frames = hard_high_water_frames
                .saturating_sub(1)
                .max(1)
                .min(target_frames + goal_offset_frames);
            let skip_frames = avail_frames.saturating_sub(trim_goal_frames);
            if skip_frames > 0 {
                let xfade_len = shared
                    .max_xfade_frames
                    .min(avail_frames)
                    .min(trim_goal_frames);
                self.save_crossfade_head(shared, r, xfade_len);
                r = shared.advance_ring(r, skip_frames * fb);
                avail_frames -= skip_frames;
                self.xfade_pos = 0;
                self.xfade_len = xfade_len;
                self.frac_phase = 0.0;
                self.smoothed_fill_frames = avail_frames as f64;
                self.smoothed_fill_initialized = true;
                self.rate_integral = 0.0;
                shared.last_rate_ppm_milli.store(0, Ordering::Relaxed);
                shared.trim_count.fetch_add(1, Ordering::Relaxed);
            }
        }

        // Update exponentially smoothed fill level (tau ~ 50 ms).
        let dt_sec = out_frames as f64 / shared.sample_rate_hz as f64;
        if !self.smoothed_fill_initialized {
            self.smoothed_fill_frames = avail_frames as f64;
            self.smoothed_fill_initialized = true;
        } else {
            let alpha = dt_sec / (0.050 + dt_sec);
            self.smoothed_fill_frames += alpha * (avail_frames as f64 - self.smoothed_fill_frames);
        }

        // PI micro-resampling rate adjustment with +/-2 ms deadband.
        let error_ms = (self.smoothed_fill_frames - target_frames as f64) / shared.frames_per_ms;
        let mut rate_adjust = 0.0;
        if error_ms > DEADBAND_MS {
            let excess_ms = error_ms - DEADBAND_MS;
            if self.rate_integral < 0.0 {
                self.rate_integral *= 0.85;
            }
            self.rate_integral =
                (self.rate_integral + KI * excess_ms * dt_sec).clamp(-MAX_INTEGRAL, MAX_INTEGRAL);
            rate_adjust =
                (KP * excess_ms + self.rate_integral).clamp(-MAX_RATE_ADJUST, MAX_RATE_ADJUST);
        } else if error_ms < -DEADBAND_MS {
            let excess_ms = error_ms + DEADBAND_MS;
            if self.rate_integral > 0.0 {
                self.rate_integral *= 0.85;
            }
            self.rate_integral =
                (self.rate_integral + KI * excess_ms * dt_sec).clamp(-MAX_INTEGRAL, MAX_INTEGRAL);
            rate_adjust =
                (KP * excess_ms + self.rate_integral).clamp(-MAX_RATE_ADJUST, MAX_RATE_ADJUST);
        } else if self.rate_integral.abs() >= INTEGRAL_HOLD_THRESHOLD {
            rate_adjust = self.rate_integral.clamp(-MAX_RATE_ADJUST, MAX_RATE_ADJUST);
        }

        let step = 1.0 + rate_adjust;
        shared.last_rate_ppm_milli.store(
            (rate_adjust * 1_000_000_000.0).round() as i64,
            Ordering::Relaxed,
        );

        // Fast path: exact 1.0x with no active crossfade or fractional phase.
        if rate_adjust == 0.0 && self.frac_phase == 0.0 && self.xfade_pos >= self.xfade_len {
            let frames_to_copy = out_frames.min(avail_frames);
            let bytes_to_copy = frames_to_copy * fb;
            let first = bytes_to_copy.min(sz - r);
            // SAFETY: Consumer exclusively reads `[read_pos .. write_pos)`.
            unsafe {
                let base = shared.buf_ptr.as_ptr().cast_const();
                ptr::copy_nonoverlapping(base.add(r), out.as_mut_ptr(), first);
                if bytes_to_copy > first {
                    ptr::copy_nonoverlapping(
                        base,
                        out.as_mut_ptr().add(first),
                        bytes_to_copy - first,
                    );
                }
            }
            if frames_to_copy > 0 {
                let last_off = (frames_to_copy - 1) * fb;
                for c in 0..ch {
                    self.last_emitted_sample[c] =
                        i16::from_ne_bytes([out[last_off + c * 2], out[last_off + c * 2 + 1]]);
                }
            }
            r = shared.advance_ring(r, bytes_to_copy);
            shared.read_pos.store(r, Ordering::Release);

            if frames_to_copy < out_frames {
                self.on_underrun(shared, base_target_ms, max_target_ms);
                self.emit_fade_or_silence(
                    shared,
                    &mut out[bytes_to_copy..],
                    out_frames - frames_to_copy,
                    trailing_bytes,
                );
            } else {
                if trailing_bytes > 0 {
                    out[bytes_to_copy..bytes_to_copy + trailing_bytes].fill(0);
                }
                self.on_clean_playback(shared, frames_to_copy, extra_ms);
            }
            return bytes_to_copy;
        }

        // Resampling / crossfade path (strictly allocation-free).
        let mut s0 = [0i16; MAX_CHANNELS];
        let mut s1 = [0i16; MAX_CHANNELS];
        let mut produced_frames = 0usize;

        while produced_frames < out_frames {
            if avail_frames == 0 {
                break;
            }
            shared.read_frame_from_ring(r, &mut s0[..ch]);
            let interpolate = self.frac_phase > 0.0 && avail_frames >= 2;
            if interpolate {
                let next_r = shared.advance_ring(r, fb);
                shared.read_frame_from_ring(next_r, &mut s1[..ch]);
            }

            let do_xfade = self.xfade_pos < self.xfade_len;
            let xfade_alpha = if do_xfade {
                (self.xfade_pos + 1) as f64 / (self.xfade_len + 1) as f64
            } else {
                1.0
            };

            let out_base = produced_frames * fb;
            for c in 0..ch {
                let mut v = s0[c] as f64;
                if interpolate {
                    v = v * (1.0 - self.frac_phase) + s1[c] as f64 * self.frac_phase;
                }
                if do_xfade {
                    let old_v = self.xfade_buf[self.xfade_pos * ch + c] as f64;
                    v = old_v * (1.0 - xfade_alpha) + v * xfade_alpha;
                }
                let clamped = clamp_s16(v);
                self.last_emitted_sample[c] = clamped;
                let bytes = clamped.to_ne_bytes();
                out[out_base + c * 2] = bytes[0];
                out[out_base + c * 2 + 1] = bytes[1];
            }

            if do_xfade {
                self.xfade_pos += 1;
            }

            self.frac_phase += step;
            let advance = self.frac_phase as usize;
            self.frac_phase -= advance as f64;
            if advance > 0 {
                if advance >= avail_frames {
                    r = shared.advance_ring(r, avail_frames * fb);
                    avail_frames = 0;
                } else {
                    r = shared.advance_ring(r, advance * fb);
                    avail_frames -= advance;
                }
            }
            produced_frames += 1;
        }

        shared.read_pos.store(r, Ordering::Release);
        let produced_bytes = produced_frames * fb;

        if produced_frames < out_frames {
            self.on_underrun(shared, base_target_ms, max_target_ms);
            self.emit_fade_or_silence(
                shared,
                &mut out[produced_bytes..],
                out_frames - produced_frames,
                trailing_bytes,
            );
        } else {
            if trailing_bytes > 0 {
                out[produced_bytes..produced_bytes + trailing_bytes].fill(0);
            }
            self.on_clean_playback(shared, produced_frames, extra_ms);
        }
        produced_bytes
    }
}

#[inline]
fn clamp_s16(value: f64) -> i16 {
    value.round().clamp(-32768.0, 32767.0) as i16
}

fn compute_format(sample_rate_hz: u32, channels: u8) -> (u32, u8, usize, f64, usize, usize) {
    let rate = if sample_rate_hz == 0 {
        DEFAULT_SAMPLE_RATE_HZ
    } else {
        sample_rate_hz.clamp(8_000, 192_000)
    };
    let ch = if channels == 0 {
        DEFAULT_CHANNELS
    } else {
        channels.clamp(1, MAX_CHANNELS as u8)
    };
    let frame_bytes = ch as usize * 2;
    let frames_per_ms = rate as f64 / 1000.0;
    let max_xfade_frames = ((CROSSFADE_MS * frames_per_ms).round() as usize).max(16);
    let fade_total_frames =
        ((1.5 * frames_per_ms).round() as usize).clamp(16, UNDERRUN_FADE_FRAMES);
    (
        rate,
        ch,
        frame_bytes,
        frames_per_ms,
        max_xfade_frames,
        fade_total_frames,
    )
}

/// Adaptive SPSC PCM ring buffer matching C++ `deskmate::platform::AudioPcmRingBuffer`.
pub struct AudioPcmRingBuffer {
    shared: SharedRing,
    consumer: ConsumerState,
}

/// Single-producer handle borrowing [`AudioPcmRingBuffer`].
pub struct AudioRingProducer<'a> {
    shared: &'a SharedRing,
}

/// Single-consumer handle borrowing [`AudioPcmRingBuffer`] for real-time audio callbacks.
pub struct AudioRingConsumer<'a> {
    shared: &'a SharedRing,
    consumer: &'a mut ConsumerState,
}

// SAFETY: `AudioRingProducer` only accesses the write side and atomics.
unsafe impl Send for AudioRingProducer<'_> {}
// SAFETY: `AudioRingConsumer` only accesses the read side, consumer-only state, and atomics.
unsafe impl Send for AudioRingConsumer<'_> {}
// SAFETY: `AudioPcmRingBuffer` can be moved between threads cleanly.
unsafe impl Send for AudioPcmRingBuffer {}

impl Default for AudioPcmRingBuffer {
    fn default() -> Self {
        Self::new(DEFAULT_CAPACITY_BYTES, 0)
    }
}

impl AudioPcmRingBuffer {
    /// Creates a new ring buffer. Passing `prefill_bytes == 0` uses transport-mode
    /// defaults (8 ms USB / 12 ms LAN).
    #[must_use]
    pub fn new(capacity_bytes: usize, prefill_bytes: usize) -> Self {
        let capacity = capacity_bytes.max(4096);
        let (rate, ch, frame_bytes, frames_per_ms, max_xfade_frames, fade_total_frames) =
            compute_format(DEFAULT_SAMPLE_RATE_HZ, DEFAULT_CHANNELS);
        let mut custom_prefill_frames = 0usize;
        let mut custom_prefill_ms = 0.0f64;
        let mut has_custom = false;
        if prefill_bytes > 0 {
            let max_prefill = capacity / 2;
            let clamped = prefill_bytes.min(max_prefill).max(frame_bytes);
            custom_prefill_frames = clamped / frame_bytes;
            custom_prefill_ms = custom_prefill_frames as f64 / frames_per_ms;
            has_custom = true;
        }
        let ring_len = capacity + 1;
        let raw_slice = Box::into_raw(vec![0u8; ring_len].into_boxed_slice());
        // SAFETY: `Box::into_raw` always returns a non-null pointer.
        let buf_ptr = unsafe { NonNull::new_unchecked(raw_slice.cast::<u8>()) };
        Self {
            shared: SharedRing {
                capacity,
                sample_rate_hz: rate,
                channels: ch,
                frame_bytes,
                frames_per_ms,
                max_xfade_frames,
                fade_total_frames,
                custom_prefill_frames,
                custom_prefill_ms,
                buf_ptr,
                ring_len,
                read_pos: CachePaddedAtomicUsize::new(0),
                write_pos: CachePaddedAtomicUsize::new(0),
                reset_requested: AtomicBool::new(false),
                mode_reset_pending: AtomicBool::new(false),
                is_lan: AtomicBool::new(false),
                has_custom_prefill: AtomicBool::new(has_custom),
                extra_target_us: AtomicI64::new(0),
                last_rate_ppm_milli: AtomicI64::new(0),
                underrun_count: AtomicU64::new(0),
                trim_count: AtomicU64::new(0),
                overflow_drop_count: AtomicU64::new(0),
            },
            consumer: ConsumerState::new(max_xfade_frames * ch as usize),
        }
    }

    /// Splits into lock-free `Send` producer and consumer halves sharing the same storage.
    pub fn split(&mut self) -> (AudioRingProducer<'_>, AudioRingConsumer<'_>) {
        (
            AudioRingProducer {
                shared: &self.shared,
            },
            AudioRingConsumer {
                shared: &self.shared,
                consumer: &mut self.consumer,
            },
        )
    }

    /// Reconfigures format when the consumer callback is stopped or reopening.
    pub fn configure_format(&mut self, sample_rate_hz: u32, channels: u8) {
        let (rate, ch, frame_bytes, frames_per_ms, max_xfade_frames, fade_total_frames) =
            compute_format(sample_rate_hz, channels);
        self.shared.sample_rate_hz = rate;
        self.shared.channels = ch;
        self.shared.frame_bytes = frame_bytes;
        self.shared.frames_per_ms = frames_per_ms;
        self.shared.max_xfade_frames = max_xfade_frames;
        self.shared.fade_total_frames = fade_total_frames;
        self.consumer.xfade_buf = vec![0i16; max_xfade_frames * ch as usize].into_boxed_slice();
        if self.shared.has_custom_prefill.load(Ordering::Acquire) {
            let max_prefill_frames = (self.shared.capacity / 2) / frame_bytes;
            self.shared.custom_prefill_frames = self
                .shared
                .custom_prefill_frames
                .min(max_prefill_frames)
                .max(1);
            self.shared.custom_prefill_ms =
                self.shared.custom_prefill_frames as f64 / frames_per_ms;
        }
        self.reset();
    }

    /// Wait-free transport mode switch safe to call from any thread.
    pub fn set_transport_mode(&self, is_lan: bool) {
        self.shared
            .has_custom_prefill
            .store(false, Ordering::Release);
        let prev = self.shared.is_lan.swap(is_lan, Ordering::AcqRel);
        if prev != is_lan {
            self.shared.extra_target_us.store(0, Ordering::Release);
            self.shared
                .mode_reset_pending
                .store(true, Ordering::Release);
        }
    }

    /// Full reset when the consumer audio callback is stopped.
    pub fn reset(&mut self) {
        self.shared.reset_requested.store(false, Ordering::Release);
        self.shared
            .mode_reset_pending
            .store(false, Ordering::Release);
        self.shared.read_pos.store(0, Ordering::Release);
        self.shared.write_pos.store(0, Ordering::Release);
        self.shared.extra_target_us.store(0, Ordering::Release);
        self.shared.last_rate_ppm_milli.store(0, Ordering::Release);
        self.shared.underrun_count.store(0, Ordering::Release);
        self.shared.trim_count.store(0, Ordering::Release);
        self.shared.overflow_drop_count.store(0, Ordering::Release);
        self.consumer.reset();
        self.consumer.has_underrun_once = false;
    }

    /// Wait-free reset request safe to call while the consumer callback is active.
    pub fn request_reset(&self) {
        self.shared.reset_requested.store(true, Ordering::Release);
    }

    #[must_use]
    pub fn available_bytes(&self) -> usize {
        self.shared.available_bytes()
    }

    #[must_use]
    pub const fn capacity_bytes(&self) -> usize {
        self.shared.capacity
    }

    #[must_use]
    pub const fn sample_rate_hz(&self) -> u32 {
        self.shared.sample_rate_hz
    }

    #[must_use]
    pub const fn channels(&self) -> u8 {
        self.shared.channels
    }

    #[must_use]
    pub fn diagnostics(&self) -> AudioRingDiagnostics {
        self.shared.diagnostics()
    }

    /// Single-threaded / exclusive push of S16LE PCM bytes. Zero allocation, lock-free.
    pub fn push(&mut self, data: &[u8]) -> usize {
        self.shared.push_internal(data)
    }

    /// Single-threaded / exclusive pull of S16LE PCM bytes (or fade-out/silence).
    /// Zero allocation, lock-free.
    pub fn pop_or_silence(&mut self, out: &mut [u8]) -> usize {
        self.consumer.pop_or_silence(&self.shared, out)
    }
}

impl AudioRingProducer<'_> {
    /// Pushes S16LE PCM bytes into the ring. Drops excess on overflow.
    /// Zero allocation, lock-free.
    pub fn push(&self, data: &[u8]) -> usize {
        self.shared.push_internal(data)
    }

    pub fn set_transport_mode(&self, is_lan: bool) {
        self.shared
            .has_custom_prefill
            .store(false, Ordering::Release);
        let prev = self.shared.is_lan.swap(is_lan, Ordering::AcqRel);
        if prev != is_lan {
            self.shared.extra_target_us.store(0, Ordering::Release);
            self.shared
                .mode_reset_pending
                .store(true, Ordering::Release);
        }
    }

    pub fn request_reset(&self) {
        self.shared.reset_requested.store(true, Ordering::Release);
    }

    #[must_use]
    pub fn available_bytes(&self) -> usize {
        self.shared.available_bytes()
    }

    #[must_use]
    pub fn diagnostics(&self) -> AudioRingDiagnostics {
        self.shared.diagnostics()
    }
}

impl AudioRingConsumer<'_> {
    /// Pulls S16LE PCM bytes for the real-time audio callback, always filling `out`.
    /// Strictly zero allocation and lock-free.
    pub fn pop_or_silence(&mut self, out: &mut [u8]) -> usize {
        self.consumer.pop_or_silence(self.shared, out)
    }

    #[must_use]
    pub fn available_bytes(&self) -> usize {
        self.shared.available_bytes()
    }

    #[must_use]
    pub fn diagnostics(&self) -> AudioRingDiagnostics {
        self.shared.diagnostics()
    }
}
