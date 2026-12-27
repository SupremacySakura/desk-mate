package dev.deskmate.client;

import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;
import java.util.PriorityQueue;

/**
 * Pure-Java unit tests for VibeCodingModel and VibePttController.
 * Compiled and executed on the host JVM without Android SDK dependencies.
 */
public final class VibeCodingLogicTest {
    private static void expect(boolean cond, String msg) {
        if (!cond) {
            throw new AssertionError("FAIL: " + msg);
        }
    }

    private static final class FakeScheduler implements VibePttController.TimerScheduler {
        static final class ScheduledTask implements VibePttController.Cancellable {
            final long runAtMs;
            final long seq;
            final Runnable task;
            boolean cancelled;

            ScheduledTask(long runAtMs, long seq, Runnable task) {
                this.runAtMs = runAtMs;
                this.seq = seq;
                this.task = task;
            }

            @Override
            public void cancel() {
                cancelled = true;
            }
        }

        long nowMs;
        private long nextSeq;
        private final PriorityQueue<ScheduledTask> queue = new PriorityQueue<>(
            Comparator.comparingLong((ScheduledTask t) -> t.runAtMs).thenComparingLong(t -> t.seq));

        @Override
        public VibePttController.Cancellable schedule(long delayMs, Runnable task) {
            final ScheduledTask st = new ScheduledTask(nowMs + Math.max(0L, delayMs), ++nextSeq, task);
            queue.add(st);
            return st;
        }

        void advanceBy(long deltaMs) {
            final long target = nowMs + deltaMs;
            while (!queue.isEmpty() && queue.peek().runAtMs <= target) {
                final ScheduledTask st = queue.poll();
                nowMs = st.runAtMs;
                if (!st.cancelled) {
                    st.task.run();
                }
            }
            nowMs = target;
        }

        boolean hasPending() {
            for (final ScheduledTask st : queue) {
                if (!st.cancelled) return true;
            }
            return false;
        }
    }

    private static final class Recorder implements VibePttController.Callback {
        final List<String> events = new ArrayList<>();
        final FakeScheduler scheduler;
        VibePttController.State lastState = VibePttController.State.IDLE;
        VibePttController.SwipeZone lastZone = VibePttController.SwipeZone.NORMAL;

        Recorder(FakeScheduler scheduler) {
            this.scheduler = scheduler;
        }

        @Override
        public void onStateChanged(VibePttController.State state, VibePttController.SwipeZone zone) {
            lastState = state;
            lastZone = zone;
            events.add(scheduler.nowMs + ":state:" + state.name() + ":" + zone.name());
        }

        @Override
        public void onSetMicMuted(boolean muted) {
            events.add(scheduler.nowMs + ":mic:" + (muted ? "mute" : "unmute"));
        }

        @Override
        public void onKeyDown(int hidUsage, int modifiers) {
            events.add(String.format("%d:kd:0x%02X:0x%02X", scheduler.nowMs, hidUsage, modifiers));
        }

        @Override
        public void onKeyUp(int hidUsage, int modifiers) {
            events.add(String.format("%d:ku:0x%02X:0x%02X", scheduler.nowMs, hidUsage, modifiers));
        }

        @Override
        public void onReleaseAllKeys() {
            events.add(scheduler.nowMs + ":releaseAll");
        }

        boolean contains(String needle) {
            for (final String e : events) {
                if (e.contains(needle)) return true;
            }
            return false;
        }
    }

    private static void testDictationPresets() {
        final VibeCodingModel.HotkeyConfig custom = new VibeCodingModel.HotkeyConfig(
            VibeCodingModel.HID_F13,
            VibeCodingModel.MOD_CTRL | VibeCodingModel.MOD_SHIFT,
            VibeCodingModel.DictationTriggerMode.TAP_TOGGLE);

        final VibeCodingModel.HotkeyConfig doubaoMac =
            VibeCodingModel.resolveEffectiveHotkey(VibeCodingModel.PRESET_DOUBAO, custom, false);
        expect(doubaoMac.hidUsage == VibeCodingModel.HID_RALT, "doubao macOS key is RAlt/ROpt");
        expect(doubaoMac.modifiers == 0, "doubao macOS has no extra modifiers");
        expect(doubaoMac.triggerMode == VibeCodingModel.DictationTriggerMode.HOLD, "doubao macOS HOLD");

        final VibeCodingModel.HotkeyConfig doubaoWin =
            VibeCodingModel.resolveEffectiveHotkey(VibeCodingModel.PRESET_DOUBAO, custom, true);
        expect(doubaoWin.hidUsage == VibeCodingModel.HID_RALT, "doubao Windows key is RAlt");
        expect(doubaoWin.triggerMode == VibeCodingModel.DictationTriggerMode.HOLD, "doubao Windows HOLD");

        final VibeCodingModel.HotkeyConfig typelessMac =
            VibeCodingModel.resolveEffectiveHotkey(VibeCodingModel.PRESET_TYPELESS, custom, false);
        expect(typelessMac.hidUsage == VibeCodingModel.HID_FN, "typeless macOS key is Fn");
        expect(typelessMac.triggerMode == VibeCodingModel.DictationTriggerMode.HOLD, "typeless macOS HOLD");

        final VibeCodingModel.HotkeyConfig typelessWin =
            VibeCodingModel.resolveEffectiveHotkey(VibeCodingModel.PRESET_TYPELESS, custom, true);
        expect(typelessWin.hidUsage == VibeCodingModel.HID_RALT, "typeless Windows key is RAlt");

        final VibeCodingModel.HotkeyConfig macDict =
            VibeCodingModel.resolveEffectiveHotkey(VibeCodingModel.PRESET_MACOS_DICTATION, custom, false);
        expect(macDict.hidUsage == VibeCodingModel.HID_FN, "macOS dictation key is Fn");
        expect(macDict.triggerMode == VibeCodingModel.DictationTriggerMode.DOUBLE_TAP_TOGGLE, "macOS dictation double tap");

        final VibeCodingModel.HotkeyConfig winVoice =
            VibeCodingModel.resolveEffectiveHotkey(VibeCodingModel.PRESET_WIN_VOICE, custom, true);
        expect(winVoice.hidUsage == VibeCodingModel.HID_H, "win_voice key is H");
        expect(winVoice.modifiers == VibeCodingModel.MOD_META, "win_voice modifier is wire Meta (0x0080)");
        expect(winVoice.triggerMode == VibeCodingModel.DictationTriggerMode.TAP_TOGGLE, "win_voice TAP_TOGGLE");

        final VibeCodingModel.HotkeyConfig claudeVoice =
            VibeCodingModel.resolveEffectiveHotkey(VibeCodingModel.PRESET_CLAUDE_VOICE, custom, false);
        expect(claudeVoice.hidUsage == VibeCodingModel.HID_SPACE, "claude_voice key is Space");
        expect(claudeVoice.triggerMode == VibeCodingModel.DictationTriggerMode.HOLD, "claude_voice HOLD");

        final VibeCodingModel.HotkeyConfig resolvedCustom =
            VibeCodingModel.resolveEffectiveHotkey(VibeCodingModel.PRESET_CUSTOM, custom, false);
        expect(resolvedCustom.hidUsage == VibeCodingModel.HID_F13, "custom F13 preserved");
        expect(resolvedCustom.modifiers == (VibeCodingModel.MOD_CTRL | VibeCodingModel.MOD_SHIFT), "custom mods preserved");
        expect(resolvedCustom.triggerMode == VibeCodingModel.DictationTriggerMode.TAP_TOGGLE, "custom mode preserved");

        // Ensure F13..F20, Fn, RAlt, RCtrl, RMeta are all in CUSTOM_KEY_OPTIONS.
        int fCount = 0;
        for (final VibeCodingModel.KeyOption opt : VibeCodingModel.CUSTOM_KEY_OPTIONS) {
            if (opt.hidUsage >= VibeCodingModel.HID_F13 && opt.hidUsage <= VibeCodingModel.HID_F20) {
                fCount++;
            }
        }
        expect(fCount == 8, "F13..F20 all selectable");
    }

    private static void testProfilesEditingResetAndJsonRoundTrip() {
        final VibeCodingModel.Settings s = VibeCodingModel.Settings.defaults();
        expect(s.profiles.size() == 3, "3 built-in profiles");
        for (final VibeCodingModel.ActionProfile p : s.profiles) {
            expect(p.slots.size() == 8, "profile " + p.id + " has 8 slots");
        }

        // Cross-OS primary modifier adaptation on IDE Agent slot 0 (Cmd/Ctrl+K).
        final VibeCodingModel.ActionProfile ide = s.findProfile(VibeCodingModel.PROFILE_IDE);
        expect(ide.slots.get(0).resolveModifiers(false) == VibeCodingModel.MOD_META, "IDE slot 0 Cmd on macOS");
        expect(ide.slots.get(0).resolveModifiers(true) == VibeCodingModel.MOD_CTRL, "IDE slot 0 Ctrl on Windows");

        // Mutate settings and slots, including Unicode & escaped characters.
        s.phoneMicEnabled = false;
        s.activePresetId = VibeCodingModel.PRESET_CUSTOM;
        s.customHotkey = new VibeCodingModel.HotkeyConfig(
            0x6D, // F18
            VibeCodingModel.MOD_ALT | VibeCodingModel.MOD_META,
            VibeCodingModel.DictationTriggerMode.DOUBLE_TAP_TOGGLE);
        s.activeProfileId = VibeCodingModel.PROFILE_IDE;
        s.profileLocked = true;
        s.autoSwitchProfile = false;
        s.autoSendDelayMs = 625;
        s.cancelSendsEsc = false;

        final VibeCodingModel.ActionSlot edited = ide.slots.get(2);
        edited.label = "审查 \"Diff\"";
        edited.type = VibeCodingModel.ActionType.PROMPT_MACRO;
        edited.promptText = "请审查改动\n重点关注边界条件 \\ 并发";
        edited.autoEnter = true;

        final String json = VibeCodingModel.serializeSettings(s);
        final VibeCodingModel.Settings loaded = VibeCodingModel.parseSettings(json);

        expect(!loaded.phoneMicEnabled, "phoneMicEnabled round-trip");
        expect(VibeCodingModel.PRESET_CUSTOM.equals(loaded.activePresetId), "activePresetId round-trip");
        expect(loaded.customHotkey.hidUsage == 0x6D, "custom key round-trip");
        expect(loaded.customHotkey.modifiers == (VibeCodingModel.MOD_ALT | VibeCodingModel.MOD_META), "custom mods round-trip");
        expect(loaded.customHotkey.triggerMode == VibeCodingModel.DictationTriggerMode.DOUBLE_TAP_TOGGLE, "custom trigger round-trip");
        expect(VibeCodingModel.PROFILE_IDE.equals(loaded.activeProfileId), "activeProfileId round-trip");
        expect(loaded.profileLocked, "profileLocked round-trip");
        expect(!loaded.autoSwitchProfile, "autoSwitchProfile round-trip");
        expect(loaded.autoSendDelayMs == 625, "autoSendDelayMs round-trip");
        expect(!loaded.cancelSendsEsc, "cancelSendsEsc round-trip");

        final VibeCodingModel.ActionSlot loadedSlot =
            loaded.findProfile(VibeCodingModel.PROFILE_IDE).slots.get(2);
        expect("审查 \"Diff\"".equals(loadedSlot.label), "escaped label round-trip");
        expect(loadedSlot.type == VibeCodingModel.ActionType.PROMPT_MACRO, "slot type round-trip");
        expect("请审查改动\n重点关注边界条件 \\ 并发".equals(loadedSlot.promptText), "multiline prompt round-trip");
        expect(loadedSlot.autoEnter, "autoEnter round-trip");

        // Clamping checks.
        loaded.autoSendDelayMs = 20;
        loaded.normalize();
        expect(loaded.autoSendDelayMs == VibeCodingModel.MIN_AUTO_SEND_DELAY_MS, "delay clamped min");
        loaded.autoSendDelayMs = 5000;
        loaded.normalize();
        expect(loaded.autoSendDelayMs == VibeCodingModel.MAX_AUTO_SEND_DELAY_MS, "delay clamped max");

        // Reset restores defaults.
        loaded.resetProfileToDefault(VibeCodingModel.PROFILE_IDE);
        expect("Agent".equals(loaded.findProfile(VibeCodingModel.PROFILE_IDE).slots.get(2).label),
            "reset restored default slot");

        // Corrupt JSON gracefully falls back to defaults.
        final VibeCodingModel.Settings bad = VibeCodingModel.parseSettings("{not valid json");
        expect(bad.profiles.size() == 3, "corrupt JSON falls back to defaults");
    }

    private static void testForegroundAutoSwitchAndDebounce() {
        expect(VibeCodingModel.PROFILE_CLI.equals(
            VibeCodingModel.mapForegroundAppToProfileId("com.apple.Terminal")), "Terminal -> cli");
        expect(VibeCodingModel.PROFILE_CLI.equals(
            VibeCodingModel.mapForegroundAppToProfileId("com.googlecode.iterm2")), "iTerm2 -> cli");
        expect(VibeCodingModel.PROFILE_CLI.equals(
            VibeCodingModel.mapForegroundAppToProfileId("WindowsTerminal.exe")), "WT -> cli");
        expect(VibeCodingModel.PROFILE_CLI.equals(
            VibeCodingModel.mapForegroundAppToProfileId("powershell")), "PowerShell -> cli");
        expect(VibeCodingModel.PROFILE_IDE.equals(
            VibeCodingModel.mapForegroundAppToProfileId("com.todesktop.230313mzl4w4u92.Cursor")), "Cursor -> ide");
        expect(VibeCodingModel.PROFILE_IDE.equals(
            VibeCodingModel.mapForegroundAppToProfileId("com.microsoft.VSCode")), "VSCode -> ide");
        expect(VibeCodingModel.PROFILE_IDE.equals(
            VibeCodingModel.mapForegroundAppToProfileId("dev.zed.Zed")), "Zed -> ide");
        expect(VibeCodingModel.PROFILE_IDE.equals(
            VibeCodingModel.mapForegroundAppToProfileId("Antigravity")), "Antigravity -> ide");
        expect(VibeCodingModel.mapForegroundAppToProfileId("com.apple.Safari") == null, "Safari keeps current");

        final VibeCodingModel.Settings s = VibeCodingModel.Settings.defaults();
        final VibeCodingModel.ProfileAutoSwitcher sw = new VibeCodingModel.ProfileAutoSwitcher();

        // Must debounce 350 ms.
        expect(sw.update("Cursor", s, 1000L) == null, "t=1000 starts debounce");
        expect(sw.update("Cursor", s, 1200L) == null, "t=1200 still debouncing");
        expect(VibeCodingModel.PROFILE_IDE.equals(sw.update("Cursor", s, 1350L)), "t=1350 fires ide_agent");

        // Manual lock suppresses switch.
        s.profileLocked = true;
        expect(sw.update("iTerm2", s, 2000L) == null, "locked t=2000 ignored");
        expect(sw.update("iTerm2", s, 3000L) == null, "locked t=3000 ignored");

        // Unlocked transient flicker resets timer.
        s.profileLocked = false;
        s.activeProfileId = VibeCodingModel.PROFILE_IDE;
        expect(sw.update("iTerm2", s, 4000L) == null, "iTerm2 start");
        expect(sw.update("Safari", s, 4200L) == null, "unknown resets debounce");
        expect(sw.update("iTerm2", s, 4300L) == null, "iTerm2 restarts at 4300");
        expect(sw.update("iTerm2", s, 4600L) == null, "only 300ms elapsed");
        expect(VibeCodingModel.PROFILE_CLI.equals(sw.update("iTerm2", s, 4650L)), "fires at 4650");
    }

    private static void testPttNormalHoldAndRelease() {
        final FakeScheduler sched = new FakeScheduler();
        final Recorder rec = new Recorder(sched);
        final VibePttController ptt = new VibePttController(rec, sched);
        final VibeCodingModel.HotkeyConfig hk = new VibeCodingModel.HotkeyConfig(
            VibeCodingModel.HID_RALT, 0, VibeCodingModel.DictationTriggerMode.HOLD);

        ptt.startPress(hk, true, 350, true);
        expect(ptt.getState() == VibePttController.State.HOLDING, "state HOLDING");
        expect(rec.events.contains("0:mic:unmute"), "mic unmuted immediately at t=0");
        expect(!rec.contains(":kd:"), "hotkey NOT fired before 40 ms");

        sched.advanceBy(39L);
        expect(!rec.contains(":kd:"), "hotkey NOT fired at 39 ms");
        sched.advanceBy(1L);
        expect(rec.events.contains("40:kd:0xE6:0x00"), "hotkey down at 40 ms");

        ptt.releasePress();
        expect(ptt.getState() == VibePttController.State.TAIL_HOLD, "state TAIL_HOLD");
        sched.advanceBy(199L);
        expect(!rec.contains(":ku:"), "keyUp waits full 200 ms tail");
        sched.advanceBy(1L);
        expect(rec.events.contains("240:ku:0xE6:0x00"), "keyUp at 240 ms");
        expect(rec.events.contains("240:mic:mute"), "mic muted at 240 ms");
        expect(!rec.contains(":kd:0x28"), "normal release MUST NOT send Enter");
        expect(ptt.getState() == VibePttController.State.IDLE, "back to IDLE");
    }

    private static void testPttCancelAndAutoSend() {
        // Left-swipe CANCEL with cancelSendsEsc = true.
        final FakeScheduler s1 = new FakeScheduler();
        final Recorder r1 = new Recorder(s1);
        final VibePttController p1 = new VibePttController(r1, s1);
        final VibeCodingModel.HotkeyConfig hk = new VibeCodingModel.HotkeyConfig(
            VibeCodingModel.HID_RALT, 0, VibeCodingModel.DictationTriggerMode.HOLD);

        p1.startPress(hk, true, 350, true);
        s1.advanceBy(50L);
        p1.updateSwipeZone(VibePttController.SwipeZone.CANCEL);
        p1.releasePress();
        expect(p1.getState() == VibePttController.State.IDLE, "cancel goes IDLE immediately");
        expect(r1.events.contains("50:ku:0xE6:0x00"), "cancel stops key immediately");
        expect(r1.events.contains("50:mic:mute"), "cancel mutes immediately");
        expect(r1.events.contains("50:kd:0x29:0x00"), "cancel sends Esc when enabled");

        // Left-swipe CANCEL with cancelSendsEsc = false.
        final FakeScheduler s2 = new FakeScheduler();
        final Recorder r2 = new Recorder(s2);
        final VibePttController p2 = new VibePttController(r2, s2);
        p2.startPress(hk, true, 350, false);
        s2.advanceBy(50L);
        p2.updateSwipeZone(VibePttController.SwipeZone.CANCEL);
        p2.releasePress();
        expect(!r2.contains(":kd:0x29"), "cancel skips Esc when disabled");

        // Right-swipe AUTO_SEND: 200 ms tail + 350 ms delay + Enter.
        final FakeScheduler s3 = new FakeScheduler();
        final Recorder r3 = new Recorder(s3);
        final VibePttController p3 = new VibePttController(r3, s3);
        p3.startPress(hk, true, 350, true);
        s3.advanceBy(60L);
        p3.updateSwipeZone(VibePttController.SwipeZone.AUTO_SEND);
        p3.releasePress();
        expect(p3.getState() == VibePttController.State.TAIL_HOLD, "auto-send enters TAIL_HOLD");
        s3.advanceBy(200L);
        expect(p3.getState() == VibePttController.State.AUTO_SENDING, "enters AUTO_SENDING at 260");
        expect(r3.events.contains("260:ku:0xE6:0x00"), "keyUp at 260");
        expect(r3.events.contains("260:mic:mute"), "mic mute at 260");
        s3.advanceBy(349L);
        expect(!r3.contains(":kd:0x28"), "Enter waits full 350 ms delay");
        s3.advanceBy(1L);
        expect(r3.events.contains("610:kd:0x28:0x00"), "Enter sent at 610 ms");
        expect(p3.getState() == VibePttController.State.IDLE, "IDLE after Enter");
    }

    private static void testPttLockFlows() {
        final VibeCodingModel.HotkeyConfig hk = new VibeCodingModel.HotkeyConfig(
            VibeCodingModel.HID_FN, 0, VibeCodingModel.DictationTriggerMode.HOLD);

        // Lock -> cancelLocked
        final FakeScheduler s1 = new FakeScheduler();
        final Recorder r1 = new Recorder(s1);
        final VibePttController p1 = new VibePttController(r1, s1);
        p1.startPress(hk, true, 300, true);
        s1.advanceBy(40L);
        p1.updateSwipeZone(VibePttController.SwipeZone.LOCK);
        p1.releasePress();
        expect(p1.getState() == VibePttController.State.LOCKED, "LOCKED state");
        p1.cancelLocked();
        expect(p1.getState() == VibePttController.State.IDLE, "cancelLocked -> IDLE");
        expect(r1.contains(":ku:0xFF:0x00") && r1.contains(":kd:0x29:0x00"), "cancelLocked stopped + Esc");

        // Lock -> finishLocked(false)
        final FakeScheduler s2 = new FakeScheduler();
        final Recorder r2 = new Recorder(s2);
        final VibePttController p2 = new VibePttController(r2, s2);
        p2.startPress(hk, true, 300, true);
        s2.advanceBy(40L);
        p2.updateSwipeZone(VibePttController.SwipeZone.LOCK);
        p2.releasePress();
        p2.finishLocked(false);
        s2.advanceBy(200L);
        expect(r2.contains(":ku:0xFF:0x00") && !r2.contains(":kd:0x28"), "finishLocked(false) no Enter");

        // Lock -> finishLocked(true)
        final FakeScheduler s3 = new FakeScheduler();
        final Recorder r3 = new Recorder(s3);
        final VibePttController p3 = new VibePttController(r3, s3);
        p3.startPress(hk, true, 300, true);
        s3.advanceBy(40L);
        p3.updateSwipeZone(VibePttController.SwipeZone.LOCK);
        p3.releasePress();
        p3.finishLocked(true);
        s3.advanceBy(500L);
        expect(r3.contains("240:ku:0xFF:0x00"), "finishLocked(true) tail hold");
        expect(r3.contains("540:kd:0x28:0x00"), "finishLocked(true) sends Enter after delay");
    }

    private static void testToggleModesDriverlessFallbackAndAbort() {
        // TAP_TOGGLE in driverless pure remote-hotkey mode (0 ms delay, no mic unmute).
        final FakeScheduler s1 = new FakeScheduler();
        final Recorder r1 = new Recorder(s1);
        final VibePttController p1 = new VibePttController(r1, s1);
        final VibeCodingModel.HotkeyConfig winHk = VibeCodingModel.resolveEffectiveHotkey(
            VibeCodingModel.PRESET_WIN_VOICE, null, true);

        p1.startPress(winHk, false, 350, true);
        expect(!r1.contains(":mic:"), "driverless mode never unmutes/mutes mic");
        expect(r1.events.contains("0:kd:0x0B:0x80"), "Win+H keyDown immediately at 0 ms");
        expect(r1.events.contains("0:ku:0x0B:0x80"), "Win+H keyUp immediately at 0 ms");
        p1.releasePress();
        s1.advanceBy(200L);
        expect(r1.events.contains("200:kd:0x0B:0x80"), "TAP_TOGGLE stop sends tap down");
        expect(r1.events.contains("200:ku:0x0B:0x80"), "TAP_TOGGLE stop sends tap up");

        // DOUBLE_TAP_TOGGLE (macOS dictation).
        final FakeScheduler s2 = new FakeScheduler();
        final Recorder r2 = new Recorder(s2);
        final VibePttController p2 = new VibePttController(r2, s2);
        final VibeCodingModel.HotkeyConfig macDict = VibeCodingModel.resolveEffectiveHotkey(
            VibeCodingModel.PRESET_MACOS_DICTATION, null, false);
        p2.startPress(macDict, false, 350, true);
        s2.advanceBy(VibePttController.DOUBLE_TAP_GAP_MS);
        int startDowns = 0;
        for (final String ev : r2.events) {
            if (ev.contains(":kd:0xFF:0x00")) startDowns++;
        }
        expect(startDowns == 2, "DOUBLE_TAP_TOGGLE sends 2 taps on start");

        // abortSafety() cancels timers, releases keys, mutes mic, and resets to IDLE.
        final FakeScheduler s3 = new FakeScheduler();
        final Recorder r3 = new Recorder(s3);
        final VibePttController p3 = new VibePttController(r3, s3);
        p3.startPress(new VibeCodingModel.HotkeyConfig(
            VibeCodingModel.HID_RALT, 0, VibeCodingModel.DictationTriggerMode.HOLD), true, 350, true);
        s3.advanceBy(50L);
        p3.updateSwipeZone(VibePttController.SwipeZone.AUTO_SEND);
        p3.releasePress();
        p3.abortSafety();
        expect(p3.getState() == VibePttController.State.IDLE, "abortSafety resets IDLE");
        expect(!s3.hasPending(), "abortSafety cancels all pending timers");
        expect(r3.contains(":releaseAll"), "abortSafety invokes releaseAllKeys");
        expect(r3.contains(":mic:mute"), "abortSafety mutes mic");

        // Very short tap released before 40 ms pre-key fires no phantom stop.
        final FakeScheduler s4 = new FakeScheduler();
        final Recorder r4 = new Recorder(s4);
        final VibePttController p4 = new VibePttController(r4, s4);
        p4.startPress(new VibeCodingModel.HotkeyConfig(
            VibeCodingModel.HID_RALT, 0, VibeCodingModel.DictationTriggerMode.HOLD), true, 350, true);
        s4.advanceBy(15L);
        p4.releasePress();
        s4.advanceBy(300L);
        expect(!r4.contains(":kd:") && !r4.contains(":ku:"), "early release before 40ms fires no stray hotkey");
        expect(r4.contains("15:mic:mute"), "early release mutes immediately");
    }

    private static void testPromptValidationAndUtf8Limit() {
        expect(VibeCodingModel.MAX_PROMPT_UTF8_BYTES == 4000, "MAX_PROMPT_UTF8_BYTES matches kMaxTextInputBytes");
        expect(VibeCodingModel.utf8ByteLength(null) == 0, "null utf8 length is 0");
        expect(VibeCodingModel.utf8ByteLength("") == 0, "empty utf8 length is 0");
        expect(VibeCodingModel.utf8ByteLength("abc") == 3, "ASCII utf8 length");
        expect(VibeCodingModel.utf8ByteLength("你好") == 6, "Chinese utf8 length (3 bytes each)");
        expect(VibeCodingModel.utf8ByteLength("🚀") == 4, "emoji surrogate pair utf8 length (4 bytes)");

        // Empty / whitespace rejection.
        expect(VibeCodingModel.validatePromptText(null) == VibeCodingModel.PromptValidationResult.EMPTY, "null is EMPTY");
        expect(VibeCodingModel.validatePromptText("") == VibeCodingModel.PromptValidationResult.EMPTY, "empty is EMPTY");
        expect(VibeCodingModel.validatePromptText("   \t\n  ") == VibeCodingModel.PromptValidationResult.EMPTY, "whitespace is EMPTY");
        expect(VibeCodingModel.promptValidationError("  ") != null, "whitespace error message present");

        // Exact ASCII boundary: 3999 / 4000 / 4001 bytes.
        final String ascii3999 = "a".repeat(3999);
        final String ascii4000 = "a".repeat(4000);
        final String ascii4001 = "a".repeat(4001);
        expect(VibeCodingModel.validatePromptText(ascii3999) == VibeCodingModel.PromptValidationResult.VALID, "ascii 3999 valid");
        expect(VibeCodingModel.validatePromptText(ascii4000) == VibeCodingModel.PromptValidationResult.VALID, "ascii 4000 valid");
        expect(VibeCodingModel.promptValidationError(ascii4000) == null, "ascii 4000 no error");
        expect(VibeCodingModel.validatePromptText(ascii4001) == VibeCodingModel.PromptValidationResult.TOO_LONG, "ascii 4001 too long");
        expect(VibeCodingModel.promptValidationError(ascii4001).contains("4000"), "too long error mentions 4000");

        // Exact multi-byte Chinese UTF-8 boundary: 1333 * 3 = 3999, + 'a' = 4000, + 'aa' = 4001.
        final String cjk3999 = "你".repeat(1333);
        final String cjk4000 = cjk3999 + "a";
        final String cjk4001 = cjk3999 + "aa";
        final String cjk4002 = "你".repeat(1334);
        expect(VibeCodingModel.utf8ByteLength(cjk3999) == 3999, "1333 Chinese chars == 3999 bytes");
        expect(VibeCodingModel.validatePromptText(cjk3999) == VibeCodingModel.PromptValidationResult.VALID, "cjk 3999 valid");
        expect(VibeCodingModel.validatePromptText(cjk4000) == VibeCodingModel.PromptValidationResult.VALID, "cjk 4000 valid");
        expect(VibeCodingModel.validatePromptText(cjk4001) == VibeCodingModel.PromptValidationResult.TOO_LONG, "cjk 4001 too long");
        expect(VibeCodingModel.validatePromptText(cjk4002) == VibeCodingModel.PromptValidationResult.TOO_LONG, "cjk 4002 too long");

        // 4-byte emoji boundary: 1000 * 4 = 4000.
        final String emoji4000 = "🚀".repeat(1000);
        final String emoji4001 = emoji4000 + "a";
        expect(VibeCodingModel.utf8ByteLength(emoji4000) == 4000, "1000 emoji == 4000 bytes");
        expect(VibeCodingModel.validatePromptText(emoji4000) == VibeCodingModel.PromptValidationResult.VALID, "emoji 4000 valid");
        expect(VibeCodingModel.validatePromptText(emoji4001) == VibeCodingModel.PromptValidationResult.TOO_LONG, "emoji 4001 too long");

        // Safe deserialization of null / non-string promptText.
        final String nullPromptJson = "{\"profiles\":[{\"id\":\"cli_agent\",\"name\":\"CLI\",\"slots\":[{\"label\":\"空宏\",\"type\":\"PROMPT_MACRO\",\"promptText\":null,\"autoEnter\":true}]}]}";
        final VibeCodingModel.Settings parsed = VibeCodingModel.parseSettings(nullPromptJson);
        final VibeCodingModel.ActionSlot nullSlot = parsed.findProfile(VibeCodingModel.PROFILE_CLI).slots.get(0);
        expect("".equals(nullSlot.promptText), "null promptText deserializes to empty string safely");
        expect(VibeCodingModel.validatePromptText(nullSlot.promptText) == VibeCodingModel.PromptValidationResult.EMPTY,
            "deserialized null promptText flagged EMPTY");
    }

    private static void testPhoneMicStandbyEligibilityAndFallback() {
        // shouldUsePhoneMic must require actual active standby.
        expect(VibeCodingModel.shouldUsePhoneMic(true, true, false, true),
            "shouldUsePhoneMic true only when enabled, permitted, driver ok, standby active");
        expect(!VibeCodingModel.shouldUsePhoneMic(true, true, false, false),
            "shouldUsePhoneMic false when standby dropped (e.g. after onPause)");
        expect(!VibeCodingModel.shouldUsePhoneMic(false, true, false, true),
            "shouldUsePhoneMic false when disabled in settings");
        expect(!VibeCodingModel.shouldUsePhoneMic(true, false, false, true),
            "shouldUsePhoneMic false when mic permission missing");
        expect(!VibeCodingModel.shouldUsePhoneMic(true, true, true, true),
            "shouldUsePhoneMic false when driver unavailable");

        // shouldRestoreVibeMicStandby: onPause -> onResume -> streaming lifecycle.
        expect(VibeCodingModel.shouldRestoreVibeMicStandby(
            true, true, true, true, true, true, false, false, false),
            "restores standby when resumed, keyboard vibe active, streaming, driver ok");
        expect(!VibeCodingModel.shouldRestoreVibeMicStandby(
            false, true, true, true, true, true, false, false, false),
            "does not restore while paused");
        expect(!VibeCodingModel.shouldRestoreVibeMicStandby(
            true, false, true, true, true, true, false, false, false),
            "does not restore outside keyboard page");
        expect(!VibeCodingModel.shouldRestoreVibeMicStandby(
            true, true, false, true, true, true, false, false, false),
            "does not restore outside vibe mode");
        expect(!VibeCodingModel.shouldRestoreVibeMicStandby(
            true, true, true, false, true, true, false, false, false),
            "does not restore when phoneMicEnabled=false");
        expect(!VibeCodingModel.shouldRestoreVibeMicStandby(
            true, true, true, true, false, true, false, false, false),
            "does not restore when transport disconnected");
        expect(!VibeCodingModel.shouldRestoreVibeMicStandby(
            true, true, true, true, true, false, false, false, false),
            "does not restore before session enters streaming");
        expect(!VibeCodingModel.shouldRestoreVibeMicStandby(
            true, true, true, true, true, true, true, false, false),
            "does not restore when driver unavailable");
        expect(!VibeCodingModel.shouldRestoreVibeMicStandby(
            true, true, true, true, true, true, false, true, false),
            "does not re-start when already in standby");
        expect(!VibeCodingModel.shouldRestoreVibeMicStandby(
            true, true, true, true, true, true, false, false, true),
            "does not retry-storm when previous start failed");

        // VibePttController handles usingPhoneMic=false cleanly when standby drops.
        final boolean usingMicAfterPause = VibeCodingModel.shouldUsePhoneMic(true, true, false, false);
        expect(!usingMicAfterPause, "standby dropped yields usingPhoneMic=false");
        final FakeScheduler sched = new FakeScheduler();
        final Recorder rec = new Recorder(sched);
        final VibePttController ptt = new VibePttController(rec, sched);
        ptt.startPress(new VibeCodingModel.HotkeyConfig(
            VibeCodingModel.HID_RALT, 0, VibeCodingModel.DictationTriggerMode.HOLD),
            usingMicAfterPause, 350, true);
        expect(!rec.contains(":mic:"), "no mic unmute when standby dropped");
        expect(rec.events.contains("0:kd:0xE6:0x00"), "hotkey still fires immediately");
        ptt.releasePress();
        sched.advanceBy(200L);
        expect(!rec.contains(":mic:"), "no mic mute when standby dropped");
        expect(rec.events.contains("200:ku:0xE6:0x00"), "hotkey released after tail");
    }

    private static void testExplicitModifierKeyComboEmitter() {
        final List<String> sent = new ArrayList<>();
        final VibeCodingModel.KeyComboEmitter emitter = new VibeCodingModel.KeyComboEmitter(
            (hidUsage, flags) -> sent.add(String.format("0x%02X:0x%04X", hidUsage, flags)));

        // Ctrl+C: 0xE0 down -> 0x06 down -> 0x06 up -> 0xE0 up.
        emitter.emitTap(VibeCodingModel.HID_C, VibeCodingModel.MOD_CTRL, 0);
        expect(sent.equals(List.of(
            "0xE0:0x0021", "0x06:0x0021", "0x06:0x0020", "0xE0:0x0000")),
            "Ctrl+C exact HID sequence, got " + sent);

        // Win+H: 0xE3 down -> 0x0B down -> 0x0B up -> 0xE3 up.
        sent.clear();
        emitter.emitTap(VibeCodingModel.HID_H, VibeCodingModel.MOD_META, 0);
        expect(sent.equals(List.of(
            "0xE3:0x0081", "0x0B:0x0081", "0x0B:0x0080", "0xE3:0x0000")),
            "Win+H exact HID sequence, got " + sent);

        // Cmd+Shift+P: press Shift then Meta, press/release P, release Meta then Shift.
        sent.clear();
        emitter.emitTap(VibeCodingModel.HID_P,
            VibeCodingModel.MOD_META | VibeCodingModel.MOD_SHIFT, 0);
        expect(sent.equals(List.of(
            "0xE1:0x0011", "0xE3:0x0091",
            "0x13:0x0091", "0x13:0x0090",
            "0xE3:0x0010", "0xE1:0x0000")),
            "Cmd+Shift+P exact HID sequence, got " + sent);

        // Preserves externally-held modifier (Alt already held).
        sent.clear();
        emitter.emitTap(VibeCodingModel.HID_C, VibeCodingModel.MOD_CTRL, VibeCodingModel.MOD_ALT);
        expect(sent.equals(List.of(
            "0xE0:0x0061", "0x06:0x0061", "0x06:0x0060", "0xE0:0x0040")),
            "externally held Alt preserved across Ctrl+C, got " + sent);

        // Single-modifier primary key (Right Option 0xE6) must NOT double-press Left Alt (0xE2).
        sent.clear();
        emitter.emitKeyDown(VibeCodingModel.HID_RALT, VibeCodingModel.MOD_ALT, 0);
        emitter.emitKeyUp(VibeCodingModel.HID_RALT, VibeCodingModel.MOD_ALT, 0);
        expect(sent.equals(List.of("0xE6:0x0001", "0xE6:0x0000")),
            "Right Option must not double-press Left Alt, got " + sent);

        // Right Option + extra distinct modifier Ctrl presses Left Ctrl only.
        sent.clear();
        emitter.emitKeyDown(VibeCodingModel.HID_RALT,
            VibeCodingModel.MOD_CTRL | VibeCodingModel.MOD_ALT, 0);
        emitter.emitKeyUp(VibeCodingModel.HID_RALT,
            VibeCodingModel.MOD_CTRL | VibeCodingModel.MOD_ALT, 0);
        expect(sent.equals(List.of(
            "0xE0:0x0021", "0xE6:0x0021", "0xE6:0x0020", "0xE0:0x0000")),
            "Right Option + Ctrl presses only Left Ctrl, got " + sent);

        // Hold-mode PTT Ctrl+F13 + emitReleaseAll clears tracked modifiers.
        sent.clear();
        emitter.emitKeyDown(VibeCodingModel.HID_F13, VibeCodingModel.MOD_CTRL, 0);
        expect(emitter.getActiveModifierMask() == VibeCodingModel.MOD_CTRL,
            "activeModifierMask tracks held Ctrl");
        emitter.emitReleaseAll();
        expect(emitter.getActiveModifierMask() == 0,
            "emitReleaseAll clears tracked modifiers");
        expect(sent.equals(List.of("0xE0:0x0021", "0x68:0x0021", "0x00:0x0008")),
            "emitReleaseAll emits RELEASE_ALL, got " + sent);
    }

    private static void testDoubleTapTruncationAbortAndQuickRepress() {
        final VibeCodingModel.HotkeyConfig macDict = VibeCodingModel.resolveEffectiveHotkey(
            VibeCodingModel.PRESET_MACOS_DICTATION, null, false);

        // 1) Release 50 ms after press with phone mic ON must NOT truncate 1st double-tap.
        final FakeScheduler s1 = new FakeScheduler();
        final Recorder r1 = new Recorder(s1);
        final VibePttController p1 = new VibePttController(r1, s1);
        p1.startPress(macDict, true, 350, true);
        s1.advanceBy(50L);
        p1.releasePress();
        s1.advanceBy(500L);
        final List<String> fnDowns = new ArrayList<>();
        for (final String ev : r1.events) {
            if (ev.contains(":kd:0xFF:0x00")) fnDowns.add(ev);
        }
        expect(fnDowns.size() == 4, "4 balanced Fn taps (2 start + 2 stop), got " + fnDowns);
        expect(fnDowns.get(0).startsWith("40:"), "1st start tap at 40 ms");
        expect(fnDowns.get(1).startsWith("95:"), "2nd start tap at 95 ms");
        expect(fnDowns.get(2).startsWith("295:"), "1st stop tap at 295 ms");
        expect(fnDowns.get(3).startsWith("350:"), "2nd stop tap at 350 ms");
        expect(r1.events.contains("350:mic:mute"), "mic muted after stop double-tap completes");
        expect(p1.getState() == VibePttController.State.IDLE, "state returns to IDLE");

        // 2) abortSafety() at 160 ms (during TAIL_HOLD) emits zero keys afterwards.
        final FakeScheduler s2 = new FakeScheduler();
        final Recorder r2 = new Recorder(s2);
        final VibePttController p2 = new VibePttController(r2, s2);
        p2.startPress(macDict, true, 350, true);
        s2.advanceBy(160L);
        p2.releasePress();
        p2.abortSafety();
        final int countAfterAbort = r2.events.size();
        expect(!s2.hasPending(), "abortSafety cancels all timers");
        s2.advanceBy(1000L);
        expect(r2.events.size() == countAfterAbort, "zero events emitted after abortSafety");

        // 3) abortSafety() at 60 ms while 2nd start tap is pending cancels 2nd tap timer.
        final FakeScheduler s3 = new FakeScheduler();
        final Recorder r3 = new Recorder(s3);
        final VibePttController p3 = new VibePttController(r3, s3);
        p3.startPress(macDict, true, 350, true);
        s3.advanceBy(60L);
        p3.abortSafety();
        final int countAt60 = r3.events.size();
        expect(!s3.hasPending(), "no dangling 2nd-tap timer after abortSafety at 60 ms");
        s3.advanceBy(500L);
        expect(r3.events.size() == countAt60, "zero post-abort Fn leakage after 60 ms abort");

        // 4) abortSafety(false) (disconnect) emits zero keys and zero timers afterwards.
        final FakeScheduler s4 = new FakeScheduler();
        final Recorder r4 = new Recorder(s4);
        final VibePttController p4 = new VibePttController(r4, s4);
        p4.startPress(macDict, true, 350, true);
        s4.advanceBy(120L);
        final int preAbortSize = r4.events.size();
        p4.abortSafety(false);
        expect(!s4.hasPending(), "disconnect abort cancels all timers");
        for (int i = preAbortSize; i < r4.events.size(); i++) {
            final String ev = r4.events.get(i);
            expect(!ev.contains(":kd:") && !ev.contains(":ku:") && !ev.contains(":releaseAll"),
                "disconnect abort must not emit key event: " + ev);
        }
        final int afterDisconnectSize = r4.events.size();
        s4.advanceBy(1000L);
        expect(r4.events.size() == afterDisconnectSize, "zero events after disconnect abort");

        // 5) Quick re-press during stop double-tap completes 2nd stop tap before starting new session.
        final FakeScheduler s5 = new FakeScheduler();
        final Recorder r5 = new Recorder(s5);
        final VibePttController p5 = new VibePttController(r5, s5);
        p5.startPress(macDict, false, 350, true);
        s5.advanceBy(100L);
        p5.releasePress();
        s5.advanceBy(210L); // t=310: 1st stop tap sent at 300, 2nd stop tap due at 355.
        p5.startPress(macDict, false, 350, true); // quick re-press mid stop double-tap
        s5.advanceBy(150L); // t=460: stop 2nd tap at 355, new start 1st tap at 355, 2nd tap at 410.
        int totalDowns = 0;
        for (final String ev : r5.events) {
            if (ev.contains(":kd:0xFF:0x00")) totalDowns++;
        }
        expect(totalDowns == 6, "stop double-tap completed (2+2+2=6 Fn downs), got " + totalDowns);
    }

    private static void testScrollRailThresholdAndCancel() {
        final List<String> events = new ArrayList<>();
        final VibeCodingModel.ScrollRailTracker tracker =
            new VibeCodingModel.ScrollRailTracker(6f, 120f,
                (kind, pointerId, flags, x, y, scrollWire) ->
                    events.add(kind + ":" + pointerId + ":" + String.format("0x%04X", flags)));

        // Short tap below threshold -> 0 events.
        tracker.onDown(100f);
        tracker.onMove(103f, 100);
        tracker.onUp(100);
        expect(events.isEmpty(), "short tap emits zero events, got " + events);

        // Cancel below threshold -> 0 events.
        tracker.onDown(100f);
        tracker.onMove(105f, 100);
        tracker.onCancel(100);
        expect(events.isEmpty(), "sub-threshold cancel emits zero events, got " + events);

        // Drag >= threshold -> Down + Move + Up.
        tracker.onDown(100f);
        tracker.onMove(112f, 100);
        tracker.onUp(100);
        expect(events.size() == 6, "engaged drag emits 2-finger Down+Move+Up (6 events), got " + events);
        expect(events.get(0).startsWith("1:90:") && events.get(1).startsWith("1:91:"), "Down pair");
        expect(events.get(2).startsWith("2:90:") && events.get(3).startsWith("2:91:"), "Move pair");
        expect(events.get(4).startsWith("3:90:") && events.get(5).startsWith("3:91:"), "Up pair");

        // Drag >= threshold + Cancel -> emits CANCEL (kind 4), never UP (kind 3).
        events.clear();
        tracker.onDown(100f);
        tracker.onMove(115f, 100);
        tracker.onCancel(100);
        expect(events.size() == 6, "engaged cancel emits 2-finger Down+Move+Cancel");
        expect(events.get(4).startsWith("4:90:") && events.get(5).startsWith("4:91:"),
            "cancel emits TP_KIND_CANCEL (4), got " + events);
    }

    private static void testMicReadLoopPolicy() {
        // Persistent negative error (-6 ERROR_DEAD_OBJECT) exits on the 1st read.
        final int[] errCalls = {0};
        final int[] chunkCalls = {0};
        final VibeCodingModel.MicReadLoopRunner.Result errRes =
            VibeCodingModel.MicReadLoopRunner.run(
                1920,
                () -> true,
                (buf, off, len) -> {
                    errCalls[0]++;
                    return -6;
                },
                (buf, len) -> chunkCalls[0]++,
                ms -> true);
        expect(errRes.reason == VibeCodingModel.MicReadLoopRunner.ExitReason.READ_ERROR,
            "negative read exits with READ_ERROR");
        expect(errRes.errorCode == -6, "preserves error code -6");
        expect(errCalls[0] == 1, "does not spin after -6 error");
        expect(chunkCalls[0] == 0, "no chunk emitted on -6 error");

        // Repeated zero-byte reads back off and exit cleanly at cap.
        final int[] zeroCalls = {0};
        final int[] sleeps = {0};
        final VibeCodingModel.MicReadLoopRunner.Result zeroRes =
            VibeCodingModel.MicReadLoopRunner.run(
                1920,
                () -> true,
                (buf, off, len) -> {
                    zeroCalls[0]++;
                    return 0;
                },
                (buf, len) -> chunkCalls[0]++,
                ms -> {
                    expect(ms == VibeCodingModel.MicReadLoopRunner.ZERO_READ_BACKOFF_MS,
                        "sleeps configured backoff ms");
                    sleeps[0]++;
                    return true;
                });
        expect(zeroRes.reason == VibeCodingModel.MicReadLoopRunner.ExitReason.ZERO_READ_TIMEOUT,
            "zero reads exit with ZERO_READ_TIMEOUT");
        expect(zeroCalls[0] == VibeCodingModel.MicReadLoopRunner.MAX_CONSECUTIVE_ZERO_READS,
            "stops exactly at MAX_CONSECUTIVE_ZERO_READS");
        expect(sleeps[0] == VibeCodingModel.MicReadLoopRunner.MAX_CONSECUTIVE_ZERO_READS - 1,
            "sleeps between zero reads");
    }

    private static void testNsdDiscoveryEpochAndLossFiltering() {
        final LanClientPolicy.NsdDiscoveryTracker tracker =
            new LanClientPolicy.NsdDiscoveryTracker();

        expect(tracker.beginStart().isEmpty(), "start publishes empty snapshot");
        final LanClientPolicy.NsdDiscoveryTracker.ResolveTicket t1 =
            tracker.onServiceFound("MacBook");
        expect(t1 != null, "ticket created for MacBook");

        final LanClientPolicy.NsdDiscoveryTracker.LostResult lost =
            tracker.onServiceLost("MacBook");
        expect(lost != null && lost.snapshot.isEmpty(), "onServiceLost empties snapshot");

        final LanClientPolicy.LanHostEntry hostEntry = new LanClientPolicy.LanHostEntry(
            "192.168.1.20", 19820, "MacBook", "macos", "fp1", true, false, 100L);
        expect(tracker.onServiceResolved(t1, hostEntry) == null,
            "late resolve after onServiceLost must be discarded");
        expect(tracker.currentHosts().isEmpty(), "lost host is NOT resurrected");

        // Re-discovered instance t2 supersedes stale t1.
        final LanClientPolicy.NsdDiscoveryTracker.ResolveTicket t2 =
            tracker.onServiceFound("MacBook");
        expect(tracker.onServiceResolved(t1, hostEntry) == null,
            "stale ticket t1 discarded after re-found t2");
        final List<LanClientPolicy.LanHostEntry> afterT2 =
            tracker.onServiceResolved(t2, hostEntry);
        expect(afterT2 != null && afterT2.size() == 1, "current ticket t2 accepted");

        // stop() and start() both publish empty snapshot and reject prior-epoch callbacks.
        expect(tracker.beginStop().isEmpty(), "stop publishes empty snapshot");
        expect(tracker.onServiceResolved(t2, hostEntry) == null,
            "stopped epoch callback discarded");
        expect(tracker.beginStart().isEmpty(), "restart publishes empty snapshot");
        expect(tracker.onServiceResolved(t2, hostEntry) == null,
            "previous-run callback discarded in new epoch");
    }

    private static void testTrackpadInterlockAndPhoneDrawerState() {
        // Trackpad interlock locks ONLY during HOLDING; LOCKED (hands-free) and IDLE stay usable.
        expect(VibeCodingModel.shouldLockVibeTrackpad(VibePttController.State.HOLDING),
            "trackpad MUST lock during HOLDING");
        expect(!VibeCodingModel.shouldLockVibeTrackpad(VibePttController.State.LOCKED),
            "trackpad MUST stay unlocked during LOCKED hands-free dictation");
        expect(!VibeCodingModel.shouldLockVibeTrackpad(VibePttController.State.IDLE),
            "trackpad MUST stay unlocked during IDLE");
        expect(!VibeCodingModel.shouldLockVibeTrackpad(VibePttController.State.TAIL_HOLD),
            "trackpad MUST stay unlocked during TAIL_HOLD");
        expect(!VibeCodingModel.shouldLockVibeTrackpad(VibePttController.State.AUTO_SENDING),
            "trackpad MUST stay unlocked during AUTO_SENDING");
        expect(!VibeCodingModel.shouldLockVibeTrackpad(null),
            "null state must not lock trackpad");

        // Phone portrait action drawer state: default collapsed, toggle, auto-collapse, reset.
        final VibeCodingModel.PhoneActionDrawerState drawer =
            new VibeCodingModel.PhoneActionDrawerState();
        expect(!drawer.isExpanded(), "drawer defaults to collapsed on entry");
        expect(!drawer.onActionTriggered(), "action click when collapsed returns false (no-op)");
        expect(!drawer.isExpanded(), "drawer remains collapsed after strip action");
        expect(!drawer.reset(), "reset when already collapsed returns false");

        expect(drawer.toggle(), "toggle expands drawer");
        expect(drawer.isExpanded(), "drawer is expanded after toggle");
        expect(!drawer.toggle(), "second toggle collapses drawer");
        expect(!drawer.isExpanded(), "drawer is collapsed after second toggle");

        expect(drawer.setExpanded(true), "setExpanded(true) expands drawer");
        expect(drawer.onActionTriggered(), "action click auto-collapses expanded drawer");
        expect(!drawer.isExpanded(), "drawer is collapsed after action click");

        drawer.setExpanded(true);
        expect(drawer.reset(), "reset collapses expanded drawer on disconnect");
        expect(!drawer.isExpanded(), "drawer is collapsed after reset");
    }

    public static void main(String[] args) {
        testDictationPresets();
        testProfilesEditingResetAndJsonRoundTrip();
        testForegroundAutoSwitchAndDebounce();
        testPromptValidationAndUtf8Limit();
        testPhoneMicStandbyEligibilityAndFallback();
        testExplicitModifierKeyComboEmitter();
        testPttNormalHoldAndRelease();
        testPttCancelAndAutoSend();
        testPttLockFlows();
        testToggleModesDriverlessFallbackAndAbort();
        testDoubleTapTruncationAbortAndQuickRepress();
        testScrollRailThresholdAndCancel();
        testMicReadLoopPolicy();
        testNsdDiscoveryEpochAndLossFiltering();
        testTrackpadInterlockAndPhoneDrawerState();
        System.out.println("VibeCodingLogicTest passed");
    }
}
