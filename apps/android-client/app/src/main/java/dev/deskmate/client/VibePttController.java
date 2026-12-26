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

    private VibeCodingModel.HotkeyConfig activeHotkey;
    private boolean activeUsingPhoneMic;
    private int activeAutoSendDelayMs = VibeCodingModel.DEFAULT_AUTO_SEND_DELAY_MS;
    private boolean activeCancelSendsEsc = true;
    private boolean dictationStarted;
    private boolean holdKeyDownSent;
    private boolean pendingAutoSend;

    private Cancellable preKeyTimer;
    private Cancellable doubleTapTimer;
    private Cancellable tailTimer;
    private Cancellable autoSendTimer;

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
        // Cleanly abort any lingering tail/auto-send timer if user starts a fresh utterance quickly.
        if (state == State.TAIL_HOLD || state == State.AUTO_SENDING) {
            cancelTimers();
            if (dictationStarted) {
                stopDictationKey();
            }
            if (activeUsingPhoneMic) {
                callback.onSetMicMuted(true);
            }
        } else if (state != State.IDLE) {
            return;
        }

        activeHotkey = hotkey.copy();
        activeUsingPhoneMic = usingPhoneMic;
        activeAutoSendDelayMs = VibeCodingModel.clampAutoSendDelay(autoSendDelayMs);
        activeCancelSendsEsc = cancelSendsEsc;
        dictationStarted = false;
        holdKeyDownSent = false;
        pendingAutoSend = false;
        zone = SwipeZone.NORMAL;
        setState(State.HOLDING);

        if (activeUsingPhoneMic) {
            callback.onSetMicMuted(false);
            preKeyTimer = scheduler.schedule(PRE_KEY_DELAY_MS, () -> {
                preKeyTimer = null;
                if (state == State.HOLDING || state == State.LOCKED) {
                    fireDictationStart();
                }
            });
        } else {
            fireDictationStart();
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
        final boolean wasUsingMic = activeUsingPhoneMic;
        final boolean wasHoldingKey = holdKeyDownSent;
        final boolean wasDictating = dictationStarted;
        final VibeCodingModel.HotkeyConfig hk = activeHotkey;
        cancelTimers();
        dictationStarted = false;
        holdKeyDownSent = false;
        pendingAutoSend = false;
        zone = SwipeZone.NORMAL;
        setState(State.IDLE);
        if (wasHoldingKey && hk != null) {
            callback.onKeyUp(hk.hidUsage, hk.modifiers);
        } else if (wasDictating && hk != null
                && hk.triggerMode != VibeCodingModel.DictationTriggerMode.HOLD) {
            fireStopToggle(hk);
        }
        callback.onReleaseAllKeys();
        if (wasUsingMic) {
            callback.onSetMicMuted(true);
        }
        activeHotkey = null;
        activeUsingPhoneMic = false;
    }

    private void cancelActiveUtterance() {
        final boolean sendEsc = activeCancelSendsEsc;
        final boolean wasUsingMic = activeUsingPhoneMic;
        cancelTimers();
        if (dictationStarted) {
            stopDictationKey();
        }
        if (wasUsingMic) {
            callback.onSetMicMuted(true);
        }
        zone = SwipeZone.NORMAL;
        pendingAutoSend = false;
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
        cancelTimers();
        pendingAutoSend = autoSendEnter;
        zone = SwipeZone.NORMAL;
        setState(State.TAIL_HOLD);
        tailTimer = scheduler.schedule(TAIL_HOLD_DELAY_MS, () -> {
            tailTimer = null;
            if (state != State.TAIL_HOLD) {
                return;
            }
            stopDictationKey();
            if (activeUsingPhoneMic) {
                callback.onSetMicMuted(true);
            }
            if (pendingAutoSend) {
                pendingAutoSend = false;
                setState(State.AUTO_SENDING);
                autoSendTimer = scheduler.schedule(activeAutoSendDelayMs, () -> {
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
        });
    }

    private void fireDictationStart() {
        if (activeHotkey == null || dictationStarted) {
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
                callback.onKeyDown(hk.hidUsage, hk.modifiers);
                callback.onKeyUp(hk.hidUsage, hk.modifiers);
                break;
            case DOUBLE_TAP_TOGGLE:
                fireDoubleTap(hk);
                break;
        }
    }

    private void stopDictationKey() {
        if (!dictationStarted || activeHotkey == null) {
            return;
        }
        final VibeCodingModel.HotkeyConfig hk = activeHotkey;
        dictationStarted = false;
        if (hk.triggerMode == VibeCodingModel.DictationTriggerMode.HOLD) {
            if (holdKeyDownSent) {
                holdKeyDownSent = false;
                callback.onKeyUp(hk.hidUsage, hk.modifiers);
            }
        } else {
            fireStopToggle(hk);
        }
    }

    private void fireStopToggle(VibeCodingModel.HotkeyConfig hk) {
        if (hk.triggerMode == VibeCodingModel.DictationTriggerMode.DOUBLE_TAP_TOGGLE) {
            fireDoubleTap(hk);
        } else {
            callback.onKeyDown(hk.hidUsage, hk.modifiers);
            callback.onKeyUp(hk.hidUsage, hk.modifiers);
        }
    }

    private void fireDoubleTap(VibeCodingModel.HotkeyConfig hk) {
        callback.onKeyDown(hk.hidUsage, hk.modifiers);
        callback.onKeyUp(hk.hidUsage, hk.modifiers);
        if (doubleTapTimer != null) {
            doubleTapTimer.cancel();
            doubleTapTimer = null;
        }
        final int usage = hk.hidUsage;
        final int mods = hk.modifiers;
        doubleTapTimer = scheduler.schedule(DOUBLE_TAP_GAP_MS, () -> {
            doubleTapTimer = null;
            callback.onKeyDown(usage, mods);
            callback.onKeyUp(usage, mods);
        });
    }

    private void cancelTimers() {
        if (preKeyTimer != null) {
            preKeyTimer.cancel();
            preKeyTimer = null;
        }
        if (doubleTapTimer != null) {
            doubleTapTimer.cancel();
            doubleTapTimer = null;
        }
        if (tailTimer != null) {
            tailTimer.cancel();
            tailTimer = null;
        }
        if (autoSendTimer != null) {
            autoSendTimer.cancel();
            autoSendTimer = null;
        }
    }

    private void setState(State next) {
        state = next;
        callback.onStateChanged(state, zone);
    }
}
