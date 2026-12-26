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

    public static void main(String[] args) {
        testDictationPresets();
        testProfilesEditingResetAndJsonRoundTrip();
        testForegroundAutoSwitchAndDebounce();
        testPromptValidationAndUtf8Limit();
        testPhoneMicStandbyEligibilityAndFallback();
        testPttNormalHoldAndRelease();
        testPttCancelAndAutoSend();
        testPttLockFlows();
        testToggleModesDriverlessFallbackAndAbort();
        System.out.println("VibeCodingLogicTest passed");
    }
}
