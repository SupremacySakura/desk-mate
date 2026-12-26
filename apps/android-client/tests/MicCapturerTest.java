package dev.deskmate.client;

import android.media.AudioRecord;

import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicLong;

public final class MicCapturerTest {
    private static final MicCapturer.Listener IGNORE_PCM =
        (generation, data, length, rate, channels) -> {};

    private static void expect(boolean condition, String message) {
        if (!condition) {
            throw new AssertionError(message);
        }
    }

    private static void await(CountDownLatch latch) throws InterruptedException {
        expect(latch.await(3, TimeUnit.SECONDS), "recording operation timed out");
    }

    private static void testStopJoinsWithoutHoldingMonitor() throws InterruptedException {
        MicCapturer capturer = new MicCapturer();
        AudioRecord.Recording recording = AudioRecord.planRecording(false);
        AtomicInteger errors = new AtomicInteger();
        expect(capturer.start(IGNORE_PCM, (generation, code, reason) -> errors.incrementAndGet()),
            "capture starts");
        await(recording.reading);

        long startedAt = System.nanoTime();
        capturer.stop();
        long elapsedMs = TimeUnit.NANOSECONDS.toMillis(System.nanoTime() - startedAt);
        expect(elapsedMs < 450 && !recording.captureThread.isAlive(),
            "stop lets the capture thread finish before the 500 ms join timeout");
        expect(errors.get() == 0, "stopping a blocked read does not report a capture error");
    }

    private static void testOldCleanupCannotAffectRestart() throws InterruptedException {
        MicCapturer capturer = new MicCapturer();
        AtomicInteger errors = new AtomicInteger();
        AudioRecord.Recording first = AudioRecord.planRecording(true);
        expect(capturer.start(IGNORE_PCM, (generation, code, reason) -> errors.incrementAndGet()),
            "first capture starts");
        await(first.reading);
        Thread stopping = new Thread(capturer::stop);
        stopping.start();
        try {
            await(first.releasing);
            AudioRecord.Recording second = AudioRecord.planRecording(false);
            expect(capturer.start(IGNORE_PCM), "capture restarts during old thread cleanup");
            await(second.reading);
        } finally {
            first.finishRelease.countDown();
        }
        stopping.join(3_000);
        expect(!stopping.isAlive(), "stop completed");
        expect(capturer.isRunning() && capturer.isAecNsEnabled(),
            "old cleanup preserves the new recording and effects");
        expect(errors.get() == 0, "old stopped capture does not report a new error");
        capturer.stop();
    }

    private static void testQueuedErrorIsInvalidatedByStopAndRestart() throws InterruptedException {
        MicCapturer capturer = new MicCapturer();
        AtomicLong errorGeneration = new AtomicLong();
        CountDownLatch errorQueued = new CountDownLatch(1);
        AudioRecord.Recording first = AudioRecord.planRecording(false);
        expect(capturer.start(IGNORE_PCM, (generation, code, reason) -> {
            errorGeneration.set(generation);
            errorQueued.countDown();
        }), "first capture starts");
        await(first.reading);
        first.finishRead.countDown();
        await(errorQueued);
        expect(capturer.isLatestSession(errorGeneration.get()), "a current capture error is delivered");
        capturer.stop();
        expect(!capturer.isLatestSession(errorGeneration.get()), "stop invalidates the queued error");
        AudioRecord.planRecording(false);
        expect(capturer.start(IGNORE_PCM), "new capture starts");
        expect(!capturer.isLatestSession(errorGeneration.get()), "restart keeps the old error stale");
        capturer.stop();
    }

    public static void main(String[] args) throws InterruptedException {
        testStopJoinsWithoutHoldingMonitor();
        testOldCleanupCannotAffectRestart();
        testQueuedErrorIsInvalidatedByStopAndRestart();
        System.out.println("MicCapturerTest passed");
    }
}
