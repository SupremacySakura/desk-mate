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
