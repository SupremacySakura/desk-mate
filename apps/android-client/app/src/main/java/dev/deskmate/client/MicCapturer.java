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
        void onPcmChunk(long generation, byte[] data, int length, int sampleRateHz, int channels);
    }

    interface ErrorListener {
        void onCaptureError(long generation, int errorCode, String reason);
    }

    private final AtomicBoolean running = new AtomicBoolean(false);
    private final AtomicBoolean muted = new AtomicBoolean(false);
    private volatile boolean noiseSuppressionEnabled = true;
    private volatile boolean aecNsEnabled;
    private volatile float rmsLevel;

    private long sessionGen;
    private long activeGen;
    private AudioRecord audioRecord;
    private AcousticEchoCanceler aec;
    private NoiseSuppressor ns;
    private Thread captureThread;

    @SuppressLint("MissingPermission")
    synchronized boolean start(Listener listener) {
        return start(listener, null);
    }

    @SuppressLint("MissingPermission")
    synchronized boolean start(Listener listener, ErrorListener errorListener) {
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

        final long myGen = ++sessionGen;
        activeGen = myGen;
        audioRecord = record;
        running.set(true);
        final AudioRecord activeRecord = record;
        captureThread = new Thread(
            () -> captureLoop(myGen, activeRecord, listener, errorListener),
            "dm-mic-capture");
        captureThread.setPriority(Thread.NORM_PRIORITY + 1);
        captureThread.start();
        return true;
    }

    void stop() {
        final Thread thread;
        synchronized (this) {
            sessionGen++;
            thread = captureThread;
            clearActiveSession();
        }
        // The capture thread takes this monitor again to finish its cleanup.
        if (thread != null && thread != Thread.currentThread()) {
            try {
                thread.join(500L);
            } catch (InterruptedException ignored) {
                Thread.currentThread().interrupt();
            }
        }
    }

    float getRmsLevel() {
        if (!running.get() || muted.get()) {
            return 0.0f;
        }
        return rmsLevel;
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

    synchronized void setMuted(boolean value) {
        muted.set(value);
        if (value) {
            rmsLevel = 0.0f;
        }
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

    private synchronized boolean isSessionActive(long gen) {
        return running.get() && activeGen == gen;
    }

    synchronized boolean isLatestSession(long gen) {
        return sessionGen == gen;
    }

    // Caller holds this monitor. The capture thread owns AudioRecord.release().
    private void clearActiveSession() {
        activeGen = 0L;
        running.set(false);
        if (audioRecord != null) {
            try {
                audioRecord.stop();
            } catch (Throwable ignored) {
            }
            audioRecord = null;
        }
        captureThread = null;
        releaseEffects();
        aecNsEnabled = false;
        rmsLevel = 0.0f;
    }

    private void captureLoop(long myGen,
                             AudioRecord record,
                             Listener listener,
                             ErrorListener errorListener) {
        VibeCodingModel.MicReadLoopRunner.Result result =
            new VibeCodingModel.MicReadLoopRunner.Result(
                VibeCodingModel.MicReadLoopRunner.ExitReason.STOPPED, 0);
        try {
            result = VibeCodingModel.MicReadLoopRunner.run(
                CHUNK_BYTES,
                () -> isSessionActive(myGen),
                (buf, offset, length) -> record.read(buf, offset, length),
                (buf, length) -> {
                    synchronized (this) {
                        if (activeGen != myGen || muted.get()) {
                            return;
                        }
                        rmsLevel = computeNormalizedRms(buf, length);
                    }
                    listener.onPcmChunk(myGen, buf, length, SAMPLE_RATE_HZ, CHANNELS);
                },
                ms -> {
                    try {
                        Thread.sleep(ms);
                        return true;
                    } catch (InterruptedException ignored) {
                        Thread.currentThread().interrupt();
                        return false;
                    }
                });
        } finally {
            final boolean stillCurrent;
            synchronized (this) {
                stillCurrent = (activeGen == myGen);
                if (stillCurrent) {
                    clearActiveSession();
                }
            }
            try {
                record.release();
            } catch (Throwable ignored) {
            }
            if (stillCurrent && errorListener != null && isLatestSession(myGen)
                    && result.reason != VibeCodingModel.MicReadLoopRunner.ExitReason.STOPPED) {
                final String msg = result.reason == VibeCodingModel.MicReadLoopRunner.ExitReason.READ_ERROR
                    ? ("AudioRecord.read error " + result.errorCode)
                    : "AudioRecord.read repeated zero-byte reads";
                errorListener.onCaptureError(myGen, result.errorCode, msg);
            }
        }
    }

    private static float computeNormalizedRms(byte[] pcmLe16, int length) {
        final int sampleCount = length / 2;
        if (sampleCount <= 0) {
            return 0.0f;
        }
        double sumSq = 0.0;
        for (int i = 0; i + 1 < length; i += 2) {
            final short s = (short) ((pcmLe16[i] & 0xFF) | (pcmLe16[i + 1] << 8));
            final double norm = s / 32768.0;
            sumSq += norm * norm;
        }
        final double rms = Math.sqrt(sumSq / sampleCount);
        // Gentle speech-oriented boost so typical conversational speech fills the waveform clearly.
        final double boosted = Math.min(1.0, rms * 3.8);
        return (float) boosted;
    }
}
