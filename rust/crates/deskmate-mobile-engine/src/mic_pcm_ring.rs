use std::cell::UnsafeCell;
use std::sync::atomic::{AtomicBool, AtomicU64, AtomicUsize, Ordering};

pub const MIC_PCM_MAX_BYTES: usize = 3_840;
pub const MIC_PCM_RING_CAPACITY: usize = 8;

#[derive(Clone, Copy)]
pub struct MicPcmPacket {
    pub data: [u8; MIC_PCM_MAX_BYTES],
    pub len: usize,
    pub sample_rate_hz: u32,
    pub channels: u8,
    pub callback_token: u64,
}

impl Default for MicPcmPacket {
    fn default() -> Self {
        Self {
            data: [0; MIC_PCM_MAX_BYTES],
            len: 0,
            sample_rate_hz: 0,
            channels: 0,
            callback_token: 0,
        }
    }
}

pub struct MicPcmRing {
    slots: UnsafeCell<[MicPcmPacket; MIC_PCM_RING_CAPACITY]>,
    read_pos: AtomicUsize,
    write_pos: AtomicUsize,
    dropped_bytes: AtomicU64,
}

unsafe impl Send for MicPcmRing {}
unsafe impl Sync for MicPcmRing {}

impl Default for MicPcmRing {
    fn default() -> Self {
        Self::new()
    }
}

impl MicPcmRing {
    #[must_use]
    pub fn new() -> Self {
        Self {
            slots: UnsafeCell::new(std::array::from_fn(|_| MicPcmPacket::default())),
            read_pos: AtomicUsize::new(0),
            write_pos: AtomicUsize::new(0),
            dropped_bytes: AtomicU64::new(0),
        }
    }

    pub fn push(
        &self,
        mut pcm: &[u8],
        sample_rate_hz: u32,
        channels: u8,
        callback_token: u64,
    ) -> usize {
        let mut pushed = 0;
        while !pcm.is_empty() {
            let read = self.read_pos.load(Ordering::Acquire);
            let write = self.write_pos.load(Ordering::Relaxed);
            if write.wrapping_sub(read) >= MIC_PCM_RING_CAPACITY {
                self.dropped_bytes
                    .fetch_add(pcm.len() as u64, Ordering::Relaxed);
                break;
            }
            let amount = pcm.len().min(MIC_PCM_MAX_BYTES);
            let slot = unsafe {
                &mut *self
                    .slots
                    .get()
                    .cast::<MicPcmPacket>()
                    .add(write % MIC_PCM_RING_CAPACITY)
            };
            slot.data[..amount].copy_from_slice(&pcm[..amount]);
            slot.len = amount;
            slot.sample_rate_hz = sample_rate_hz;
            slot.channels = channels;
            slot.callback_token = callback_token;
            self.write_pos
                .store(write.wrapping_add(1), Ordering::Release);
            pushed += amount;
            pcm = &pcm[amount..];
        }
        pushed
    }

    #[must_use]
    pub fn pop(&self) -> Option<MicPcmPacket> {
        let read = self.read_pos.load(Ordering::Relaxed);
        let write = self.write_pos.load(Ordering::Acquire);
        if read == write {
            return None;
        }
        let slot = unsafe {
            &*self
                .slots
                .get()
                .cast::<MicPcmPacket>()
                .add(read % MIC_PCM_RING_CAPACITY)
        };
        let packet = *slot;
        self.read_pos.store(read.wrapping_add(1), Ordering::Release);
        Some(packet)
    }

    pub fn clear(&self) {
        while self.pop().is_some() {}
    }

    #[must_use]
    pub fn is_empty(&self) -> bool {
        self.read_pos.load(Ordering::Acquire) == self.write_pos.load(Ordering::Acquire)
    }

    #[must_use]
    pub fn dropped_bytes(&self) -> u64 {
        self.dropped_bytes.load(Ordering::Relaxed)
    }
}

#[derive(Default)]
pub struct MicRealtimeState {
    pub ring: MicPcmRing,
    pub active: AtomicBool,
    pub muted: AtomicBool,
    pub callback_token: AtomicU64,
}

impl MicRealtimeState {
    pub fn deactivate(&self) {
        self.active.store(false, Ordering::Release);
        self.callback_token.store(0, Ordering::Release);
    }

    pub fn activate(&self, callback_token: u64, muted: bool) {
        self.callback_token.store(callback_token, Ordering::Release);
        self.muted.store(muted, Ordering::Release);
        self.active.store(true, Ordering::Release);
    }
}
