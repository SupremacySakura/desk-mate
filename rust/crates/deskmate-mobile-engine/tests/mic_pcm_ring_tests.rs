use std::sync::atomic::Ordering;
use std::sync::Arc;
use std::thread;

use deskmate_mobile_engine::mic_lifecycle::MAX_UPLINK_PCM_QUEUE;
use deskmate_mobile_engine::{
    drain_mic_pcm_queue, MicCaptureState, MicPcmRing, MIC_PCM_MAX_BYTES, MIC_PCM_RING_CAPACITY,
};
use std::sync::atomic::AtomicBool;

#[test]
fn ring_splits_large_chunks_and_reports_overflow() {
    let ring = MicPcmRing::new();
    let input = vec![0x5a; MIC_PCM_MAX_BYTES + 1_160];
    assert_eq!(ring.push(&input, 48_000, 1, 7), input.len());
    let first = ring.pop().unwrap();
    let second = ring.pop().unwrap();
    assert_eq!(first.len, MIC_PCM_MAX_BYTES);
    assert_eq!(second.len, 1_160);
    assert_eq!(first.callback_token, 7);
    assert!(first.data.iter().all(|byte| *byte == 0x5a));
    assert!(second.data[..second.len].iter().all(|byte| *byte == 0x5a));
    assert!(ring.pop().is_none());

    for index in 0..MIC_PCM_RING_CAPACITY {
        assert_eq!(ring.push(&[index as u8], 48_000, 1, 8), 1);
    }
    assert_eq!(ring.push(&[9, 9], 48_000, 1, 8), 0);
    assert_eq!(ring.dropped_bytes(), 2);
    ring.clear();
    assert!(ring.is_empty());
}

#[test]
fn lifecycle_drain_discards_stale_packets_and_keeps_latest_eight() {
    let mut state = MicCaptureState::new();
    let pending = AtomicBool::new(false);
    state.rt.activate(11, false);
    state.active_callback_token = 11;
    for index in 0..12 {
        let value = index as u8;
        state.rt.ring.push(&[value], 48_000, 1, 11);
        if state.rt.ring.is_empty() {
            panic!("packet ring must not be empty after push");
        }
        if index == 7 {
            assert_eq!(
                drain_mic_pcm_queue(&mut state, &pending, false),
                MIC_PCM_RING_CAPACITY
            );
        }
    }
    drain_mic_pcm_queue(&mut state, &pending, false);
    assert_eq!(state.uplink_queue.len(), MAX_UPLINK_PCM_QUEUE);
    assert_eq!(state.uplink_queue.front().unwrap().data, [4]);
    assert_eq!(state.uplink_queue.back().unwrap().data, [11]);

    state.rt.ring.push(&[99], 48_000, 1, 10);
    assert_eq!(drain_mic_pcm_queue(&mut state, &pending, false), 0);
    assert_eq!(state.uplink_queue.len(), MAX_UPLINK_PCM_QUEUE);

    state.rt.muted.store(true, Ordering::Release);
    state.rt.ring.push(&[100], 48_000, 1, 11);
    drain_mic_pcm_queue(&mut state, &pending, false);
    assert!(state.uplink_queue.is_empty());
    assert!(state.rt.ring.is_empty());
}

#[test]
fn spsc_concurrent_producer_consumer_preserves_packet_integrity() {
    const PACKETS: usize = 10_000;
    let ring = Arc::new(MicPcmRing::new());
    let producer_ring = Arc::clone(&ring);
    let producer = thread::spawn(move || {
        for sequence in 0..PACKETS {
            let bytes = (sequence as u32).to_le_bytes();
            while producer_ring.push(&bytes, 48_000, 1, 1) == 0 {
                thread::yield_now();
            }
        }
    });
    let consumer = thread::spawn(move || {
        let mut received = 0;
        let mut previous = None;
        while received < PACKETS {
            if let Some(packet) = ring.pop() {
                let sequence = u32::from_le_bytes(packet.data[..4].try_into().unwrap()) as usize;
                if let Some(previous) = previous {
                    assert!(sequence > previous);
                }
                previous = Some(sequence);
                received += 1;
            } else {
                thread::yield_now();
            }
        }
        assert_eq!(previous, Some(PACKETS - 1));
    });
    producer.join().unwrap();
    consumer.join().unwrap();
}

#[test]
fn clear_epoch_rejects_pre_clear_stale_packet_even_after_unmute() {
    let ring = MicPcmRing::new();
    let epoch0 = ring.epoch();
    assert_eq!(ring.push_with_epoch(&[1, 2, 3, 4], 48_000, 1, 7, epoch0), 4);
    ring.clear();
    assert_eq!(ring.epoch(), epoch0 + 1);
    assert!(ring.is_empty());

    // Preempted producer from before clear() must be rejected.
    assert_eq!(ring.push_with_epoch(&[9, 9, 9, 9], 48_000, 1, 7, epoch0), 0);
    assert!(ring.is_empty());
    assert!(ring.pop().is_none());

    // Fresh producer using the current epoch succeeds.
    let epoch1 = ring.epoch();
    assert_eq!(ring.push_with_epoch(&[5, 6, 7, 8], 48_000, 1, 7, epoch1), 4);
    let pkt = ring.pop().expect("fresh post-clear packet");
    assert_eq!(&pkt.data[..pkt.len], &[5, 6, 7, 8]);
    assert_eq!(pkt.epoch, epoch1);
}

#[test]
fn concurrent_pop_and_clear_stress_has_zero_races_or_corrupt_packets() {
    use std::sync::atomic::AtomicUsize;

    let ring = Arc::new(MicPcmRing::new());
    let done = Arc::new(AtomicBool::new(false));
    let popped_total = Arc::new(AtomicUsize::new(0));
    let clears_total = Arc::new(AtomicUsize::new(0));

    let prod_ring = Arc::clone(&ring);
    let prod_done = Arc::clone(&done);
    let producer = thread::spawn(move || {
        let mut seq: u32 = 1;
        for _ in 0..20_000 {
            let tag = (seq & 0x7f) as u8 | 0x80;
            let mut payload = [tag; 16];
            payload[0..4].copy_from_slice(&seq.to_le_bytes());
            let ep = prod_ring.epoch();
            let _ = prod_ring.push_with_epoch(&payload, 48_000, 1, 42, ep);
            seq = seq.wrapping_add(1);
        }
        prod_done.store(true, Ordering::Release);
    });

    // Two concurrent consumers + one control thread calling clear() simultaneously.
    let mut workers = Vec::new();
    for _ in 0..2 {
        let c_ring = Arc::clone(&ring);
        let c_done = Arc::clone(&done);
        let c_count = Arc::clone(&popped_total);
        workers.push(thread::spawn(move || {
            let mut last_seq: Option<u32> = None;
            while !c_done.load(Ordering::Acquire) || !c_ring.is_empty() {
                if let Some(pkt) = c_ring.pop() {
                    assert_eq!(pkt.len, 16);
                    assert_eq!(pkt.callback_token, 42);
                    let seq = u32::from_le_bytes(pkt.data[0..4].try_into().unwrap());
                    let expected_tag = (seq & 0x7f) as u8 | 0x80;
                    assert!(
                        pkt.data[4..16].iter().all(|&b| b == expected_tag),
                        "corrupt packet payload detected for seq={seq}"
                    );
                    if let Some(prev) = last_seq {
                        assert!(
                            seq > prev,
                            "read-index rollback detected: prev={prev} seq={seq}"
                        );
                    }
                    last_seq = Some(seq);
                    c_count.fetch_add(1, Ordering::Relaxed);
                } else {
                    thread::yield_now();
                }
            }
        }));
    }

    let clr_ring = Arc::clone(&ring);
    let clr_done = Arc::clone(&done);
    let clr_count = Arc::clone(&clears_total);
    let clearer = thread::spawn(move || {
        while !clr_done.load(Ordering::Acquire) {
            clr_ring.clear();
            clr_count.fetch_add(1, Ordering::Relaxed);
            thread::yield_now();
        }
    });

    producer.join().unwrap();
    clearer.join().unwrap();
    for w in workers {
        w.join().unwrap();
    }
    assert!(clears_total.load(Ordering::Acquire) > 0);
    // Final clear leaves ring empty and no stale packets reappear.
    ring.clear();
    assert!(ring.is_empty());
    assert!(ring.pop().is_none());
}

#[test]
fn concurrent_multi_producer_drop_on_contention_preserves_packet_integrity() {
    let ring = Arc::new(MicPcmRing::new());
    let done = Arc::new(AtomicBool::new(false));
    let mut producers = Vec::new();
    for pid in 1u8..=4u8 {
        let p_ring = Arc::clone(&ring);
        producers.push(thread::spawn(move || {
            let payload = [pid; 64];
            for _ in 0..5_000 {
                let _ = p_ring.push(&payload, 48_000, 1, u64::from(pid));
            }
        }));
    }
    let c_ring = Arc::clone(&ring);
    let c_done = Arc::clone(&done);
    let consumer = thread::spawn(move || {
        while !c_done.load(Ordering::Acquire) || !c_ring.is_empty() {
            if let Some(pkt) = c_ring.pop() {
                assert_eq!(pkt.len, 64);
                let pid = pkt.callback_token as u8;
                assert!((1..=4).contains(&pid));
                assert!(pkt.data[..pkt.len].iter().all(|&b| b == pid));
            } else {
                thread::yield_now();
            }
        }
    });
    for p in producers {
        p.join().unwrap();
    }
    done.store(true, Ordering::Release);
    consumer.join().unwrap();
}
