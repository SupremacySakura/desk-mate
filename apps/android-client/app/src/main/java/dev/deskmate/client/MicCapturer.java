package dev.deskmate.client;

import android.annotation.SuppressLint;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.MediaRecorder;
import android.media.audiofx.AcousticEchoCanceler;
import android.media.audiofx.NoiseSuppressor;

import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Captures 48 kHz mono 16-bit PCM from the device microphone using
 * VOICE_COMMUNICATION (requests communication capture mode; actual AEC/NS
 * depends on device and system support) and emits 20 ms chunks (1920 bytes)
 * to the USB uplink callback.
 */
final class MicCapturer {
    static final int SAMPLE_RATE_HZ = 48000;
    static final int CHANNELS = 1;
    static final int CHUNK_BYTES = (SAMPLE_RATE_HZ / 50) * CHANNELS * 2; // 20 ms = 1920 bytes

    interface Listener {
        void onPcmChunk(byte[] data, int length, int sampleRateHz, int channels);
    }

    private final AtomicBoolean running = new AtomicBoolean(false);
    private final AtomicBoolean muted = new AtomicBoolean(false);
    private volatile boolean noiseSuppressionEnabled = true;
    private volatile boolean aecNsEnabled;

    private AudioRecord audioRecord;
    private AcousticEchoCanceler aec;
    private NoiseSuppressor ns;
    private Thread captureThread;

    @SuppressLint("MissingPermission")
    synchronized boolean start(Listener listener) {
        if (running.get()) {
            return true;
        }
        if (listener == null) {
            return false;
        }
        final int minBuf = AudioRecord.getMinBufferSize(
            SAMPLE_RATE_HZ,
            AudioFormat.CHANNEL_IN_MONO,
            AudioFormat.ENCODING_PCM_16BIT);
        if (minBuf <= 0) {
            return false;
        }
        final int bufferBytes = Math.max(minBuf * 2, CHUNK_BYTES * 4);
        AudioRecord record = null;
        try {
            record = new AudioRecord(
                MediaRecorder.AudioSource.VOICE_COMMUNICATION,
                SAMPLE_RATE_HZ,
                AudioFormat.CHANNEL_IN_MONO,
                AudioFormat.ENCODING_PCM_16BIT,
                bufferBytes);
            if (record.getState() != AudioRecord.STATE_INITIALIZED) {
                record.release();
                return false;
            }
            attachAudioEffects(record.getAudioSessionId());
            record.startRecording();
            if (record.getRecordingState() != AudioRecord.RECORDSTATE_RECORDING) {
                releaseEffects();
                record.release();
                return false;
            }
        } catch (Throwable ignored) {
            releaseEffects();
            if (record != null) {
                try {
                    record.release();
                } catch (Throwable ignored2) {
                }
            }
            return false;
        }

        audioRecord = record;
        running.set(true);
        final AudioRecord activeRecord = record;
        captureThread = new Thread(() -> captureLoop(activeRecord, listener), "dm-mic-capture");
        captureThread.setPriority(Thread.NORM_PRIORITY + 1);
        captureThread.start();
        return true;
    }

    synchronized void stop() {
        running.set(false);
        final AudioRecord rec = audioRecord;
        audioRecord = null;
        if (rec != null) {
            try {
                rec.stop();
            } catch (Throwable ignored) {
            }
        }
        final Thread t = captureThread;
        captureThread = null;
        if (t != null && t != Thread.currentThread()) {
            try {
                t.join(500L);
            } catch (InterruptedException ignored) {
                Thread.currentThread().interrupt();
            }
        }
        releaseEffects();
        aecNsEnabled = false;
    }

    boolean isRunning() {
        return running.get();
    }

    boolean isAecNsEnabled() {
        return aecNsEnabled;
    }

    boolean isNoiseSuppressionEnabled() {
        return noiseSuppressionEnabled;
    }

    synchronized void setNoiseSuppressionEnabled(boolean enabled) {
        noiseSuppressionEnabled = enabled;
        if (!running.get() || audioRecord == null) {
            if (!enabled) {
                aecNsEnabled = false;
            }
            return;
        }
        if (enabled) {
            attachAudioEffects(audioRecord.getAudioSessionId());
        } else {
            releaseEffects();
            aecNsEnabled = false;
        }
    }

    void setMuted(boolean value) {
        muted.set(value);
    }

    boolean isMuted() {
        return muted.get();
    }

    private void attachAudioEffects(int sessionId) {
        releaseEffects();
        if (!noiseSuppressionEnabled) {
            aecNsEnabled = false;
            return;
        }
        boolean aecEnabled = false;
        boolean nsEnabled = false;
        try {
            if (AcousticEchoCanceler.isAvailable()) {
                aec = AcousticEchoCanceler.create(sessionId);
                if (aec != null) {
                    aec.setEnabled(true);
                    aecEnabled = aec.getEnabled();
                }
            }
        } catch (Throwable ignored) {
            aec = null;
        }
        try {
            if (NoiseSuppressor.isAvailable()) {
                ns = NoiseSuppressor.create(sessionId);
                if (ns != null) {
                    ns.setEnabled(true);
                    nsEnabled = ns.getEnabled();
                }
            }
        } catch (Throwable ignored) {
            ns = null;
        }
        // Only assert AEC+NS when both platform effects are actually enabled.
        aecNsEnabled = aecEnabled && nsEnabled;
    }

    private void releaseEffects() {
        if (aec != null) {
            try {
                aec.release();
            } catch (Throwable ignored) {
            }
            aec = null;
        }
        if (ns != null) {
            try {
                ns.release();
            } catch (Throwable ignored) {
            }
            ns = null;
        }
    }

    private void captureLoop(AudioRecord record, Listener listener) {
        final byte[] buf = new byte[CHUNK_BYTES];
        try {
            while (running.get()) {
                int offset = 0;
                while (running.get() && offset < CHUNK_BYTES) {
                    final int read = record.read(buf, offset, CHUNK_BYTES - offset);
                    if (read <= 0) {
                        break;
                    }
                    offset += read;
                }
                if (!running.get()) {
                    break;
                }
                if (offset > 0 && !muted.get()) {
                    listener.onPcmChunk(buf, offset, SAMPLE_RATE_HZ, CHANNELS);
                }
            }
        } finally {
            try {
                record.release();
            } catch (Throwable ignored) {
            }
        }
    }
}
