package dev.deskmate.client;

/**
 * Pure-Java Push-To-Talk state machine for Vibe Coding mode.
 *
 * Zero android.* dependencies so host JVM tests run deterministically with an
 * injectable {@link TimerScheduler}.
 */
final class VibePttController {
    static final long PRE_KEY_DELAY_MS = 40L;
    static final long TAIL_HOLD_DELAY_MS = 200L;
    static final long DOUBLE_TAP_GAP_MS = 55L;

    enum State {
        IDLE,
        HOLDING,
        LOCKED,
        TAIL_HOLD,
        AUTO_SENDING
    }

    enum SwipeZone {
        NORMAL,
        CANCEL,
        LOCK,
        AUTO_SEND
    }

    interface Cancellable {
        void cancel();
    }

    interface TimerScheduler {
        Cancellable schedule(long delayMs, Runnable task);
    }

    interface Callback {
        void onStateChanged(State state, SwipeZone zone);
        void onSetMicMuted(boolean muted);
        void onKeyDown(int hidUsage, int modifiers);
        void onKeyUp(int hidUsage, int modifiers);
        void onReleaseAllKeys();
    }

    private final Callback callback;
    private final TimerScheduler scheduler;

    private State state = State.IDLE;
    private SwipeZone zone = SwipeZone.NORMAL;
    private long sessionGen;

    private VibeCodingModel.HotkeyConfig activeHotkey;
    private boolean activeUsingPhoneMic;
    private int activeAutoSendDelayMs = VibeCodingModel.DEFAULT_AUTO_SEND_DELAY_MS;
    private boolean activeCancelSendsEsc = true;
    private boolean dictationStarted;
    private boolean holdKeyDownSent;
    private boolean pendingAutoSend;
    private boolean startDoubleTapPending;
    private boolean stopRequestedAfterStartTap;
    private boolean pendingCancelAfterStartTap;
    private boolean stopDoubleTapPending;
    private PendingStart pendingStart;

    private Cancellable preKeyTimer;
    private Cancellable startDoubleTapTimer;
    private Cancellable tailTimer;
    private Cancellable stopDoubleTapTimer;
    private Cancellable autoSendTimer;

    private static final class PendingStart {
        final VibeCodingModel.HotkeyConfig hotkey;
        final boolean usingPhoneMic;
        final int autoSendDelayMs;
        final boolean cancelSendsEsc;

        PendingStart(VibeCodingModel.HotkeyConfig hotkey,
                     boolean usingPhoneMic,
                     int autoSendDelayMs,
                     boolean cancelSendsEsc) {
            this.hotkey = hotkey;
            this.usingPhoneMic = usingPhoneMic;
            this.autoSendDelayMs = autoSendDelayMs;
            this.cancelSendsEsc = cancelSendsEsc;
        }
    }

    VibePttController(Callback callback, TimerScheduler scheduler) {
        this.callback = callback;
        this.scheduler = scheduler;
    }

    State getState() {
        return state;
    }

    SwipeZone getSwipeZone() {
        return zone;
    }

    boolean isDictationStarted() {
        return dictationStarted;
    }

    void startPress(VibeCodingModel.HotkeyConfig hotkey,
                    boolean usingPhoneMic,
                    int autoSendDelayMs,
                    boolean cancelSendsEsc) {
        if (hotkey == null) {
            return;
        }
        // Never cut off an in-flight stop double-tap: queue the new press until it finishes.
        if (stopDoubleTapPending) {
            pendingStart = new PendingStart(
                hotkey.copy(), usingPhoneMic, autoSendDelayMs, cancelSendsEsc);
            return;
        }
        // If user re-presses while the start double-tap is still pending, keep it intact.
        if (startDoubleTapPending && state == State.TAIL_HOLD) {
            cancelTimer(tailTimer);
            tailTimer = null;
            stopRequestedAfterStartTap = false;
            pendingCancelAfterStartTap = false;
            pendingAutoSend = false;
            zone = SwipeZone.NORMAL;
            setState(State.HOLDING);
            return;
        }
        // Cleanly abort any lingering tail/auto-send timer if user starts a fresh utterance quickly.
        if (state == State.TAIL_HOLD || state == State.AUTO_SENDING) {
            cancelTimers();
            sessionGen++;
            if (dictationStarted) {
                stopDictationKey(false);
            }
            if (activeUsingPhoneMic) {
                callback.onSetMicMuted(true);
            }
        } else if (state != State.IDLE) {
            return;
        }

        beginNewSession(hotkey, usingPhoneMic, autoSendDelayMs, cancelSendsEsc);
    }

    private void beginNewSession(VibeCodingModel.HotkeyConfig hotkey,
                                 boolean usingPhoneMic,
                                 int autoSendDelayMs,
                                 boolean cancelSendsEsc) {
        final long gen = ++sessionGen;
        activeHotkey = hotkey.copy();
        activeUsingPhoneMic = usingPhoneMic;
        activeAutoSendDelayMs = VibeCodingModel.clampAutoSendDelay(autoSendDelayMs);
        activeCancelSendsEsc = cancelSendsEsc;
        dictationStarted = false;
        holdKeyDownSent = false;
        pendingAutoSend = false;
        startDoubleTapPending = false;
        stopRequestedAfterStartTap = false;
        pendingCancelAfterStartTap = false;
        stopDoubleTapPending = false;
        pendingStart = null;
        zone = SwipeZone.NORMAL;
        setState(State.HOLDING);

        if (activeUsingPhoneMic) {
            callback.onSetMicMuted(false);
            preKeyTimer = scheduler.schedule(PRE_KEY_DELAY_MS, () -> {
                if (gen != sessionGen) return;
                preKeyTimer = null;
                if (state == State.HOLDING || state == State.LOCKED) {
                    fireDictationStart(gen);
                }
            });
        } else {
            fireDictationStart(gen);
        }
    }

    void updateSwipeZone(SwipeZone nextZone) {
        if (state != State.HOLDING || nextZone == null || nextZone == zone) {
            return;
        }
        zone = nextZone;
        callback.onStateChanged(state, zone);
    }

    void releasePress() {
        if (pendingStart != null) {
            pendingStart = null;
            return;
        }
        if (state != State.HOLDING) {
            return;
        }
        final SwipeZone releasedZone = zone;
        if (releasedZone == SwipeZone.CANCEL) {
            cancelActiveUtterance();
            return;
        }
        if (releasedZone == SwipeZone.LOCK) {
            zone = SwipeZone.NORMAL;
            setState(State.LOCKED);
            return;
        }
        final boolean autoSend = (releasedZone == SwipeZone.AUTO_SEND);
        beginTailHold(autoSend);
    }

    void cancelLocked() {
        if (state != State.LOCKED) {
            return;
        }
        cancelActiveUtterance();
    }

    void finishLocked(boolean autoSendEnter) {
        if (state != State.LOCKED) {
            return;
        }
        beginTailHold(autoSendEnter);
    }

    void abortSafety() {
        abortSafety(true);
    }

    void abortSafety(boolean emitToggleStop) {
        final boolean wasUsingMic = activeUsingPhoneMic;
        final boolean wasHoldingKey = holdKeyDownSent;
        final boolean wasDictating = dictationStarted;
        final boolean wasStartDoubleTapPending = startDoubleTapPending;
        final boolean wasStopDoubleTapPending = stopDoubleTapPending;
        final VibeCodingModel.HotkeyConfig hk = activeHotkey;

        sessionGen++;
        cancelTimers();
        dictationStarted = false;
        holdKeyDownSent = false;
        pendingAutoSend = false;
        startDoubleTapPending = false;
        stopRequestedAfterStartTap = false;
        pendingCancelAfterStartTap = false;
        stopDoubleTapPending = false;
        pendingStart = null;
        zone = SwipeZone.NORMAL;
        activeHotkey = null;
        activeUsingPhoneMic = false;
        setState(State.IDLE);

        if (emitToggleStop) {
            if (wasHoldingKey && hk != null) {
                callback.onKeyUp(hk.hidUsage, hk.modifiers);
            } else if (wasStopDoubleTapPending && hk != null) {
                // First stop tap already went out; complete the second synchronously (no timers).
                emitSingleTap(hk);
            } else if (wasDictating && hk != null
                    && hk.triggerMode != VibeCodingModel.DictationTriggerMode.HOLD) {
                if (hk.triggerMode == VibeCodingModel.DictationTriggerMode.DOUBLE_TAP_TOGGLE) {
                    if (!wasStartDoubleTapPending) {
                        // Start double-tap already completed; emit synchronous pair (no timers).
                        emitSingleTap(hk);
                        emitSingleTap(hk);
                    }
                } else {
                    emitSingleTap(hk);
                }
            }
            callback.onReleaseAllKeys();
        }
        if (wasUsingMic) {
            callback.onSetMicMuted(true);
        }
    }

    private void cancelActiveUtterance() {
        if (startDoubleTapPending) {
            // Finish the pending 2nd start tap before stopping so tap count stays balanced.
            stopRequestedAfterStartTap = true;
            pendingCancelAfterStartTap = true;
            pendingAutoSend = false;
            zone = SwipeZone.NORMAL;
            setState(State.TAIL_HOLD);
            return;
        }
        final boolean sendEsc = activeCancelSendsEsc;
        final boolean wasUsingMic = activeUsingPhoneMic;
        cancelTimer(preKeyTimer);
        preKeyTimer = null;
        cancelTimer(tailTimer);
        tailTimer = null;
        cancelTimer(autoSendTimer);
        autoSendTimer = null;
        pendingAutoSend = false;
        zone = SwipeZone.NORMAL;

        if (dictationStarted) {
            final boolean asyncStop = stopDictationKey(true);
            if (asyncStop) {
                // Wait for the 2nd stop tap to finish; emit mute + optional Esc on completion.
                pendingCancelAfterStartTap = sendEsc;
                setState(State.TAIL_HOLD);
                return;
            }
        }
        sessionGen++;
        if (wasUsingMic) {
            callback.onSetMicMuted(true);
        }
        setState(State.IDLE);
        if (sendEsc) {
            callback.onKeyDown(VibeCodingModel.HID_ESC, 0);
            callback.onKeyUp(VibeCodingModel.HID_ESC, 0);
        }
        activeHotkey = null;
        activeUsingPhoneMic = false;
    }

    private void beginTailHold(boolean autoSendEnter) {
        // If user released before the 40 ms pre-key fired, cancel cleanly without sending a phantom stop.
        if (!dictationStarted) {
            sessionGen++;
            cancelTimers();
            if (activeUsingPhoneMic) {
                callback.onSetMicMuted(true);
            }
            zone = SwipeZone.NORMAL;
            pendingAutoSend = false;
            setState(State.IDLE);
            activeHotkey = null;
            activeUsingPhoneMic = false;
            return;
        }
        if (startDoubleTapPending) {
            // Keep startDoubleTapTimer alive so dictation receives both start taps cleanly.
            stopRequestedAfterStartTap = true;
            pendingCancelAfterStartTap = false;
            pendingAutoSend = autoSendEnter;
            zone = SwipeZone.NORMAL;
            setState(State.TAIL_HOLD);
            return;
        }
        cancelTimer(preKeyTimer);
        preKeyTimer = null;
        cancelTimer(tailTimer);
        tailTimer = null;
        cancelTimer(autoSendTimer);
        autoSendTimer = null;
        pendingAutoSend = autoSendEnter;
        zone = SwipeZone.NORMAL;
        setState(State.TAIL_HOLD);
        scheduleTailHold(sessionGen);
    }

    private void scheduleTailHold(long gen) {
        cancelTimer(tailTimer);
        tailTimer = scheduler.schedule(TAIL_HOLD_DELAY_MS, () -> {
            if (gen != sessionGen) return;
            tailTimer = null;
            if (state != State.TAIL_HOLD) {
                return;
            }
            final boolean asyncStop = stopDictationKey(true);
            if (!asyncStop) {
                finishAfterStop(gen, false);
            }
        });
    }

    private void finishAfterStop(long gen, boolean sendCancelEsc) {
        if (gen != sessionGen) {
            return;
        }
        if (activeUsingPhoneMic) {
            callback.onSetMicMuted(true);
        }
        if (sendCancelEsc) {
            pendingCancelAfterStartTap = false;
            pendingAutoSend = false;
            final PendingStart queued = pendingStart;
            pendingStart = null;
            setState(State.IDLE);
            activeHotkey = null;
            activeUsingPhoneMic = false;
            callback.onKeyDown(VibeCodingModel.HID_ESC, 0);
            callback.onKeyUp(VibeCodingModel.HID_ESC, 0);
            if (queued != null) {
                beginNewSession(queued.hotkey, queued.usingPhoneMic,
                    queued.autoSendDelayMs, queued.cancelSendsEsc);
            }
            return;
        }
        final PendingStart queued = pendingStart;
        pendingStart = null;
        if (queued != null) {
            pendingAutoSend = false;
            activeHotkey = null;
            activeUsingPhoneMic = false;
            beginNewSession(queued.hotkey, queued.usingPhoneMic,
                queued.autoSendDelayMs, queued.cancelSendsEsc);
            return;
        }
        if (pendingAutoSend) {
            pendingAutoSend = false;
            setState(State.AUTO_SENDING);
            autoSendTimer = scheduler.schedule(activeAutoSendDelayMs, () -> {
                if (gen != sessionGen) return;
                autoSendTimer = null;
                if (state != State.AUTO_SENDING) {
                    return;
                }
                callback.onKeyDown(VibeCodingModel.HID_ENTER, 0);
                callback.onKeyUp(VibeCodingModel.HID_ENTER, 0);
                setState(State.IDLE);
                activeHotkey = null;
                activeUsingPhoneMic = false;
            });
        } else {
            setState(State.IDLE);
            activeHotkey = null;
            activeUsingPhoneMic = false;
        }
    }

    private void fireDictationStart(long gen) {
        if (gen != sessionGen || activeHotkey == null || dictationStarted) {
            return;
        }
        dictationStarted = true;
        final VibeCodingModel.HotkeyConfig hk = activeHotkey;
        switch (hk.triggerMode) {
            case HOLD:
                holdKeyDownSent = true;
                callback.onKeyDown(hk.hidUsage, hk.modifiers);
                break;
            case TAP_TOGGLE:
                emitSingleTap(hk);
                break;
            case DOUBLE_TAP_TOGGLE:
                emitSingleTap(hk);
                startDoubleTapPending = true;
                cancelTimer(startDoubleTapTimer);
                final int usage = hk.hidUsage;
                final int mods = hk.modifiers;
                startDoubleTapTimer = scheduler.schedule(DOUBLE_TAP_GAP_MS, () -> {
                    if (gen != sessionGen) return;
                    startDoubleTapTimer = null;
                    startDoubleTapPending = false;
                    callback.onKeyDown(usage, mods);
                    callback.onKeyUp(usage, mods);
                    if (!stopRequestedAfterStartTap) {
                        return;
                    }
                    stopRequestedAfterStartTap = false;
                    if (pendingCancelAfterStartTap) {
                        final boolean sendEsc = activeCancelSendsEsc;
                        pendingCancelAfterStartTap = false;
                        final boolean asyncStop = stopDictationKey(true);
                        if (asyncStop) {
                            pendingCancelAfterStartTap = sendEsc;
                        } else {
                            finishAfterStop(gen, sendEsc);
                        }
                    } else if (state == State.TAIL_HOLD) {
                        scheduleTailHold(gen);
                    }
                });
                break;
        }
    }

    /**
     * Stops dictation; returns true if an async 2nd stop double-tap timer is pending.
     */
    private boolean stopDictationKey(boolean allowAsyncDoubleTap) {
        if (!dictationStarted || activeHotkey == null) {
            return false;
        }
        final VibeCodingModel.HotkeyConfig hk = activeHotkey;
        dictationStarted = false;
        if (hk.triggerMode == VibeCodingModel.DictationTriggerMode.HOLD) {
            if (holdKeyDownSent) {
                holdKeyDownSent = false;
                callback.onKeyUp(hk.hidUsage, hk.modifiers);
            }
            return false;
        }
        if (hk.triggerMode == VibeCodingModel.DictationTriggerMode.DOUBLE_TAP_TOGGLE) {
            emitSingleTap(hk);
            if (!allowAsyncDoubleTap) {
                emitSingleTap(hk);
                return false;
            }
            final long gen = sessionGen;
            stopDoubleTapPending = true;
            cancelTimer(stopDoubleTapTimer);
            final int usage = hk.hidUsage;
            final int mods = hk.modifiers;
            stopDoubleTapTimer = scheduler.schedule(DOUBLE_TAP_GAP_MS, () -> {
                if (gen != sessionGen) return;
                stopDoubleTapTimer = null;
                stopDoubleTapPending = false;
                callback.onKeyDown(usage, mods);
                callback.onKeyUp(usage, mods);
                final boolean sendEsc = pendingCancelAfterStartTap;
                pendingCancelAfterStartTap = false;
                finishAfterStop(gen, sendEsc);
            });
            return true;
        }
        emitSingleTap(hk);
        return false;
    }

    private void emitSingleTap(VibeCodingModel.HotkeyConfig hk) {
        callback.onKeyDown(hk.hidUsage, hk.modifiers);
        callback.onKeyUp(hk.hidUsage, hk.modifiers);
    }

    private static void cancelTimer(Cancellable c) {
        if (c != null) {
            c.cancel();
        }
    }

    private void cancelTimers() {
        cancelTimer(preKeyTimer);
        preKeyTimer = null;
        cancelTimer(startDoubleTapTimer);
        startDoubleTapTimer = null;
        cancelTimer(tailTimer);
        tailTimer = null;
        cancelTimer(stopDoubleTapTimer);
        stopDoubleTapTimer = null;
        cancelTimer(autoSendTimer);
        autoSendTimer = null;
    }

    private void setState(State next) {
        state = next;
        callback.onStateChanged(state, zone);
    }
}
