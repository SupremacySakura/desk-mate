package android.media;

import java.util.concurrent.BlockingQueue;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/** Controllable blocking read and release for host-side microphone lifecycle tests. */
public final class AudioRecord {
    public static final int STATE_INITIALIZED = 1;
    public static final int RECORDSTATE_RECORDING = 3;

    public static final class Recording {
        public final CountDownLatch reading = new CountDownLatch(1);
        public final CountDownLatch finishRead = new CountDownLatch(1);
        public final CountDownLatch releasing = new CountDownLatch(1);
        public final CountDownLatch finishRelease;
        public volatile Thread captureThread;

        private Recording(boolean blockRelease) {
            finishRelease = new CountDownLatch(blockRelease ? 1 : 0);
        }
    }

    private static final BlockingQueue<Recording> planned = new LinkedBlockingQueue<>();
    private final Recording recording;

    public static Recording planRecording(boolean blockRelease) {
        Recording next = new Recording(blockRelease);
        planned.add(next);
        return next;
    }

    public AudioRecord(int source, int rate, int channel, int encoding, int bufferBytes) {
        recording = planned.remove();
    }

    public static int getMinBufferSize(int rate, int channel, int encoding) { return 1024; }
    public int getState() { return STATE_INITIALIZED; }
    public int getAudioSessionId() { return 1; }
    public void startRecording() {}
    public int getRecordingState() { return RECORDSTATE_RECORDING; }

    public int read(byte[] buffer, int offset, int length) {
        recording.captureThread = Thread.currentThread();
        recording.reading.countDown();
        await(recording.finishRead);
        return -3;
    }

    public void stop() {
        recording.finishRead.countDown();
    }

    public void release() {
        recording.releasing.countDown();
        await(recording.finishRelease);
    }

    private static void await(CountDownLatch latch) {
        try {
            if (!latch.await(5, TimeUnit.SECONDS)) {
                throw new AssertionError("recording operation timed out");
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            throw new AssertionError(e);
        }
    }
}
