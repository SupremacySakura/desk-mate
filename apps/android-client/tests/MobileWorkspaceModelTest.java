package dev.deskmate.client;

import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/**
 * Pure Java unit tests for DeskMate v2.5.0 MobileWorkspaceModel (T16, T17, T21, T22, T30, T31, T33/T34).
 */
public final class MobileWorkspaceModelTest {
    private static int passed;

    private static void assertTrue(boolean cond, String msg) {
        if (!cond) {
            throw new AssertionError("FAIL: " + msg);
        }
        passed++;
    }

    private static void assertFalse(boolean cond, String msg) {
        assertTrue(!cond, msg);
    }

    private static void assertEquals(Object expected, Object actual, String msg) {
        if (expected == null ? actual != null : !expected.equals(actual)) {
            throw new AssertionError("FAIL: " + msg + " expected=" + expected + " actual=" + actual);
        }
        passed++;
    }

    private static void testT21WorkModeDictionary() {
        final List<MobileWorkspaceModel.WorkModeSpec> all = MobileWorkspaceModel.workModes();
        assertEquals(5, all.size(), "exact 5 canonical work modes");

        assertEquals("扩展副屏", MobileWorkspaceModel.workModeTitle("extend_display"), "extend title");
        assertEquals("把平板变成电脑的第二块屏幕",
            MobileWorkspaceModel.workModeDirectionSubtitle("extend_display"), "extend subtitle");

        assertEquals("镜像主屏", MobileWorkspaceModel.workModeTitle("mirror_display"), "mirror title");
        assertEquals("同步显示电脑屏幕",
            MobileWorkspaceModel.workModeDirectionSubtitle("mirror_display"), "mirror subtitle");

        assertEquals("键鼠共享", MobileWorkspaceModel.workModeTitle("input_share"), "input_share title");
        assertEquals("用电脑键鼠操控平板",
            MobileWorkspaceModel.workModeDirectionSubtitle("input_share"), "input_share subtitle");

        assertEquals("数位板", MobileWorkspaceModel.workModeTitle("drawing_tablet"), "drawing_tablet title");
        assertEquals("在平板上用笔，在电脑上看画面",
            MobileWorkspaceModel.workModeDirectionSubtitle("drawing_tablet"), "drawing_tablet subtitle");

        assertEquals("键盘与触控板", MobileWorkspaceModel.workModeTitle("keyboard_trackpad"), "kb title");
        assertEquals("用手机或平板操控电脑",
            MobileWorkspaceModel.workModeDirectionSubtitle("keyboard_trackpad"), "kb subtitle");

        // Ambiguous short label rejected
        assertTrue(MobileWorkspaceModel.isForbiddenShortLabel("键鼠"), "reject ambiguous '键鼠'");
        assertEquals(null, MobileWorkspaceModel.resolveWorkModeByNameOrAlias("键鼠"), "ambiguous alias null");

        // Legacy names resolve to canonical specs
        assertEquals("keyboard_trackpad",
            MobileWorkspaceModel.resolveWorkModeByNameOrAlias("无线触控板").id, "legacy 无线触控板");
        assertEquals("drawing_tablet",
            MobileWorkspaceModel.resolveWorkModeByNameOrAlias("数位屏画板").id, "legacy 数位屏画板");

        // Hidden on phone
        final List<MobileWorkspaceModel.WorkModeSpec> phoneModes = MobileWorkspaceModel.visibleWorkModes(true);
        assertEquals(4, phoneModes.size(), "phone hides drawing_tablet");
        for (MobileWorkspaceModel.WorkModeSpec spec : phoneModes) {
            assertFalse("drawing_tablet".equals(spec.id), "phone excludes drawing_tablet");
        }
        assertEquals(5, MobileWorkspaceModel.visibleWorkModes(false).size(), "tablet shows all 5");
    }

    private static void testT31VibeCodingQuickEntry() {
        final MobileWorkspaceModel.VibeCodingSession session =
            new MobileWorkspaceModel.VibeCodingSession(true);
        final MobileWorkspaceModel.VibeLaunchState phoneLaunch = session.openEntry(true);
        assertFalse(phoneLaunch.isSixthWorkMode, "Vibe is NOT a 6th work mode");
        assertEquals("keyboard_trackpad", phoneLaunch.targetWorkModeId, "targets keyboard_trackpad");
        assertEquals("portrait_single_hand", phoneLaunch.orientationLayout, "phone portrait single-hand");
        assertFalse(phoneLaunch.autoStartedRecording, "never auto-starts recording");
        assertFalse(phoneLaunch.autoSentMessage, "never auto-sends message");
        assertTrue(phoneLaunch.voiceAvailable, "voice available when mic present");
        assertEquals("", phoneLaunch.voiceNotice, "no warning when mic available");

        // PTT hold -> lock -> complete -> mic restored
        assertTrue(session.startHold(), "startHold succeeds");
        assertEquals(MobileWorkspaceModel.VibePttState.HOLDING, session.pttState(), "holding state");
        assertTrue(session.isActiveMicUplink(), "mic active while holding");
        assertFalse(session.isMicRouteRestored(), "mic not restored while holding");
        assertTrue(session.lockRecording(), "lockRecording succeeds");
        assertEquals(MobileWorkspaceModel.VibePttState.LOCKED, session.pttState(), "locked state");
        session.completeRecording(true);
        assertEquals(MobileWorkspaceModel.VibePttState.COMPLETED, session.pttState(), "completed state");
        assertTrue(session.isPendingSend(), "optional send preserved");
        assertTrue(session.isMicRouteRestored(), "mic restored after complete");

        // Cancel flow
        assertTrue(session.startHold(), "second hold");
        session.cancelHold();
        assertEquals(MobileWorkspaceModel.VibePttState.CANCELLED, session.pttState(), "cancelled state");
        assertFalse(session.isActiveMicUplink(), "mic stopped on cancel");
        assertFalse(session.isPendingSend(), "no send on cancel");
        assertTrue(session.isMicRouteRestored(), "mic restored on cancel");

        // Disconnect restores mic and clears lock
        assertTrue(session.startHold(), "third hold");
        assertTrue(session.lockRecording(), "third lock");
        session.onDisconnect();
        assertEquals(MobileWorkspaceModel.VibePttState.IDLE, session.pttState(), "idle on disconnect");
        assertTrue(session.isMicRouteRestored(), "mic restored on disconnect");

        // Restart never resumes speaking/lock/send
        final MobileWorkspaceModel.VibeLaunchState tabletRestart =
            session.restoreLayoutAfterRestart(false);
        assertEquals("landscape_dual_pane", tabletRestart.orientationLayout, "tablet landscape dual-pane");
        assertEquals(MobileWorkspaceModel.VibePttState.IDLE, session.pttState(), "idle after restart");
        assertFalse(session.isPendingSend(), "no pending send after restart");

        // Unavailable mic keeps hotkeys/macros usable and explains voice unavailability
        session.setMicAvailable(false);
        final MobileWorkspaceModel.VibeLaunchState noMic = session.openEntry(true);
        assertFalse(noMic.voiceAvailable, "voice unavailable");
        assertTrue(noMic.hotkeysUsable, "hotkeys still usable");
        assertTrue(noMic.macrosUsable, "macros still usable");
        assertTrue(noMic.voiceNotice.contains("语音"), "explains voice unavailability");
        assertFalse(session.startHold(), "hold refused without mic");
    }

    private static void testT17ModeOrderAndPersistence() {
        final MobileWorkspaceModel.ModeOrderController tablet =
            new MobileWorkspaceModel.ModeOrderController(false);
        assertEquals(
            Arrays.asList("extend_display", "mirror_display", "input_share", "drawing_tablet", "keyboard_trackpad"),
            tablet.orderedIds(),
            "tablet default order");
        assertEquals("extend_display", MobileWorkspaceModel.recommendedFirstLaunchMode(false),
            "tablet recommends 1-tap extend");
        assertFalse(tablet.isUserCustomized(), "initially not customized");

        final MobileWorkspaceModel.ModeOrderController phone =
            new MobileWorkspaceModel.ModeOrderController(true);
        assertEquals(
            Arrays.asList("keyboard_trackpad", "vibe_coding", "mirror_display", "extend_display", "input_share"),
            phone.orderedIds(),
            "phone default order excludes drawing_tablet");
        assertEquals("", MobileWorkspaceModel.recommendedFirstLaunchMode(true),
            "phone shows mode picker first");

        // Custom reorder prevents auto-reorder by frequency
        assertTrue(tablet.reorder(4, 0), "move keyboard_trackpad to front");
        assertTrue(tablet.isUserCustomized(), "marked customized");
        for (int i = 0; i < 20; i++) {
            tablet.recordUsage("mirror_display");
        }
        assertEquals("keyboard_trackpad", tablet.orderedIds().get(0),
            "customized order NEVER auto-reorders by usage frequency");
        assertEquals(20, tablet.usageCount("mirror_display"), "usage still tracked");

        // Temporarily unavailable mode retains saved position
        final Set<String> available = new HashSet<>(Arrays.asList("extend_display", "keyboard_trackpad"));
        final List<MobileWorkspaceModel.ModeOrderEntry> entries = tablet.entries(available);
        assertEquals("drawing_tablet", entries.get(4).id, "unavailable drawing_tablet kept at index 4");
        assertFalse(entries.get(4).available, "drawing_tablet flagged unavailable");

        // Deterministic persistence roundtrip
        tablet.setGridLayout(false);
        final String saved = tablet.serialize();
        final MobileWorkspaceModel.ModeOrderController restored =
            new MobileWorkspaceModel.ModeOrderController(false);
        restored.restore(saved, false);
        assertEquals(tablet.orderedIds(), restored.orderedIds(), "restored order matches");
        assertTrue(restored.isUserCustomized(), "restored custom flag");
        assertFalse(restored.isGridLayout(), "restored list layout preference");

        // Tolerates unknown IDs, missing IDs, and phone filtering
        final MobileWorkspaceModel.ModeOrderController partial =
            new MobileWorkspaceModel.ModeOrderController(true);
        partial.restore("v1|custom=1|grid=1|bogus_id,drawing_tablet,extend_display,vibe_coding", true);
        assertEquals(
            Arrays.asList("extend_display", "vibe_coding", "keyboard_trackpad", "mirror_display", "input_share"),
            partial.orderedIds(),
            "tolerates unknown/missing/phone-disallowed IDs");

        // Reset restores form-factor default and clears custom flag
        tablet.resetToDefault(false);
        assertFalse(tablet.isUserCustomized(), "reset clears customized flag");
        assertEquals(
            Arrays.asList("extend_display", "mirror_display", "input_share", "drawing_tablet", "keyboard_trackpad"),
            tablet.orderedIds(),
            "reset restores tablet default");

        // Last successful mode ignores failures
        final MobileWorkspaceModel.LastSuccessfulModeTracker tracker =
            new MobileWorkspaceModel.LastSuccessfulModeTracker();
        tracker.recordAttemptResult("host-a", "extend_display", true);
        tracker.recordAttemptResult("host-a", "mirror_display", false);
        assertEquals("extend_display", tracker.getLastSuccess("host-a"),
            "failed attempt does not overwrite last successful mode");
    }

    private static void testT16HomeStatesAndReturnTracker() {
        final MobileWorkspaceModel.HomeStateController home =
            new MobileWorkspaceModel.HomeStateController();
        home.setSelectedTargetId("pending-mac");

        // 1. NO_HOST_FOUND
        home.updateHosts(Collections.emptyList(), "");
        final MobileWorkspaceModel.HomeSnapshot sEmpty = home.snapshot();
        assertEquals(MobileWorkspaceModel.HomeDisplayState.NO_HOST_FOUND, sEmpty.displayState, "no host");
        assertTrue(sEmpty.showInstallEntry && sEmpty.showUsbHint && sEmpty.showQrScan && sEmpty.showManualAdd,
            "all onboarding entries shown");

        // 2. DISCOVERED_UNPAIRED preserves selectedTargetId
        final MobileWorkspaceModel.HostRecord unpaired1 = new MobileWorkspaceModel.HostRecord(
            "other-pc", "Office PC", "windows", "lan", true, false, false, 100L);
        final MobileWorkspaceModel.HostRecord unpaired2 = new MobileWorkspaceModel.HostRecord(
            "pending-mac", "Studio Mac", "macos", "lan", true, false, false, 200L);
        home.updateHosts(Arrays.asList(unpaired1, unpaired2), "");
        final MobileWorkspaceModel.HomeSnapshot sUnpaired = home.snapshot();
        assertEquals(MobileWorkspaceModel.HomeDisplayState.DISCOVERED_UNPAIRED, sUnpaired.displayState, "unpaired");
        assertEquals("pending-mac", sUnpaired.pinnedHost.id, "preserved selected target");

        // 3. SINGLE_PAIRED_HOST
        final MobileWorkspaceModel.HostRecord macA = new MobileWorkspaceModel.HostRecord(
            "mac-1", "MacBook Pro", "macos", "usb", true, true, true, 300L);
        home.updateHosts(Collections.singletonList(macA), "mac-1");
        final MobileWorkspaceModel.HomeSnapshot sSingle = home.snapshot();
        assertEquals(MobileWorkspaceModel.HomeDisplayState.SINGLE_PAIRED_HOST, sSingle.displayState, "single host");
        assertEquals("继续扩展副屏", sSingle.continueActionLabel, "explicitly named continue action");
        assertEquals(1, sSingle.tapsToEnterModeWhenActive, "1-tap enter when active");
        assertTrue(home.launchModeInOneTap("mac-1", "mirror_display"), "1-tap launch works");

        // 4. MULTI_PAIRED_HOSTS with duplicate names (never guess by duplicate name!)
        final MobileWorkspaceModel.HostRecord macB = new MobileWorkspaceModel.HostRecord(
            "mac-2", "MacBook Pro", "macos", "lan", true, true, false, 400L);
        final MobileWorkspaceModel.HostRecord oldOffline = new MobileWorkspaceModel.HostRecord(
            "win-old", "Old Win", "windows", "lan", false, true, false, 50L);
        home.updateHosts(Arrays.asList(macB, macA, oldOffline), "mac-1");
        final MobileWorkspaceModel.HomeSnapshot sMulti = home.snapshot();
        assertEquals(MobileWorkspaceModel.HomeDisplayState.MULTI_PAIRED_HOSTS, sMulti.displayState, "multi host");
        assertEquals("mac-1", sMulti.pinnedHost.id, "active host pinned on top");
        assertEquals(1, sMulti.otherHosts.size(), "other paired host in switcher");
        assertEquals(1, sMulti.offlineHistory.size(), "offline record preserved");
        assertEquals(null, home.findHostByUniqueName("MacBook Pro"), "never guesses duplicate name");
        assertEquals("mac-2", home.findHostById("mac-2").id, "exact id lookup works");

        // Switching explains impact; cancel keeps original; confirm switches
        final MobileWorkspaceModel.HostSwitchPrompt prompt = home.requestSwitchHost("mac-2");
        assertTrue(prompt.requiresConfirmation, "switch requires confirmation when active session");
        assertTrue(prompt.impactMessage.contains("MacBook Pro"), "impact explains session");
        home.cancelPendingSwitch();
        assertEquals("mac-1", home.activeHostId(), "cancel preserves active host");
        home.requestSwitchHost("mac-2");
        assertTrue(home.confirmPendingSwitch(), "confirm switches host");
        assertEquals("mac-2", home.activeHostId(), "switched to mac-2");

        // 5. OFFLINE_HISTORY_ONLY never controllable
        home.updateHosts(Collections.singletonList(oldOffline), "");
        final MobileWorkspaceModel.HomeSnapshot sOffline = home.snapshot();
        assertEquals(MobileWorkspaceModel.HomeDisplayState.OFFLINE_HISTORY_ONLY, sOffline.displayState, "offline only");
        assertEquals(1, sOffline.offlineHistory.size(), "history kept");
        assertFalse(home.canControlHost("win-old"), "offline host never controllable");
        assertFalse(home.launchModeInOneTap("win-old", "extend_display"), "cannot launch on offline host");

        // 6. IN_SETTINGS_FROM_MODE + SettingsReturnTracker
        home.setInSettingsFromMode(true);
        assertEquals(MobileWorkspaceModel.HomeDisplayState.IN_SETTINGS_FROM_MODE,
            home.snapshot().displayState, "in settings from mode state");
        home.setInSettingsFromMode(false);

        final MobileWorkspaceModel.SettingsReturnTracker ret =
            new MobileWorkspaceModel.SettingsReturnTracker();
        ret.recordEntry("DISPLAY", "mac-1", "resolution", "extend_display", true);
        final MobileWorkspaceModel.ReturnDestination alive = ret.resolveReturn(true, true, "");
        assertTrue(alive.returnedToOrigin, "returns to origin while alive");
        assertEquals("DISPLAY", alive.page, "origin page preserved");
        assertEquals("mac-1", alive.hostId, "origin hostId preserved");
        assertEquals("resolution", alive.scrollSection, "scroll section preserved");

        ret.recordEntry("DISPLAY", "mac-1", "resolution", "extend_display", true);
        final MobileWorkspaceModel.ReturnDestination gone = ret.resolveReturn(true, false, "连接已断开");
        assertFalse(gone.returnedToOrigin, "falls back when session vanished");
        assertEquals("HOME", gone.page, "returns to host home card");
        assertEquals("mac-1", gone.hostId, "retains hostId");
        assertEquals("连接已断开", gone.explanation, "explains reason");
    }

    private static void testT22SettingsGroupsAndSearch() {
        final MobileWorkspaceModel.SettingsGroup[] groups = MobileWorkspaceModel.SettingsGroup.values();
        assertEquals(6, groups.length, "exact 6 canonical settings groups");
        final String[] titles = { "通用", "连接", "显示", "输入", "音频与协同", "系统与诊断" };
        for (int i = 0; i < titles.length; i++) {
            assertEquals(titles[i], groups[i].title, "group title " + i);
        }

        // Legacy names
        final List<MobileWorkspaceModel.SettingsSearchHit> oldTrackpad =
            MobileWorkspaceModel.searchSettings("无线触控板");
        assertFalse(oldTrackpad.isEmpty(), "search matches legacy 无线触控板");
        assertEquals(MobileWorkspaceModel.SettingsGroup.INPUT, oldTrackpad.get(0).group, "maps to INPUT");
        assertTrue(!oldTrackpad.get(0).pathLabel.isEmpty()
            && !oldTrackpad.get(0).scopeLabel.isEmpty()
            && !oldTrackpad.get(0).applyTiming.isEmpty(), "hit metadata complete");

        final List<MobileWorkspaceModel.SettingsSearchHit> oldTablet =
            MobileWorkspaceModel.searchSettings("数位屏画板");
        assertFalse(oldTablet.isEmpty(), "search matches legacy 数位屏画板");
        assertEquals("stylus_pressure", oldTablet.get(0).itemId, "maps to stylus_pressure");

        // Tech terms
        assertFalse(MobileWorkspaceModel.searchSettings("AOA").isEmpty(), "matches AOA");
        assertFalse(MobileWorkspaceModel.searchSettings("RNDIS").isEmpty(), "matches RNDIS");
        assertFalse(MobileWorkspaceModel.searchSettings("HDR").isEmpty(), "matches HDR");

        // Diagnostic queries
        assertEquals("connection_health",
            MobileWorkspaceModel.searchSettings("黑屏").get(0).itemId, "matches 黑屏");
        assertFalse(MobileWorkspaceModel.searchSettings("卡顿").isEmpty(), "matches 卡顿");
        assertEquals("audio_output",
            MobileWorkspaceModel.searchSettings("没声音").get(0).itemId, "matches 没声音");
        assertEquals("resolution",
            MobileWorkspaceModel.searchSettings("字太小").get(0).itemId, "matches 字太小");

        // Empty & unmatched
        assertTrue(MobileWorkspaceModel.searchSettings("").isEmpty(), "empty query returns empty");
        assertTrue(MobileWorkspaceModel.searchSettings("不存在的设置xyz").isEmpty(), "unmatched returns empty");

        // Legacy update notice redirect -> 通用 → 更新
        final MobileWorkspaceModel.SettingsSearchHit updateTarget =
            MobileWorkspaceModel.resolveLegacySettingsRedirect("update_notice");
        assertEquals("通用 → 更新", updateTarget.pathLabel, "update notice redirect");
        assertTrue(!updateTarget.permissionNote.isEmpty(), "permission note populated");
    }

    private static void testT30HudActionsAndSafetyBadges() {
        final MobileWorkspaceModel.HudBarModel hud = new MobileWorkspaceModel.HudBarModel();
        assertEquals(
            Arrays.asList(
                MobileWorkspaceModel.HudActionId.RETURN_HOME,
                MobileWorkspaceModel.HudActionId.WORK_MODE,
                MobileWorkspaceModel.HudActionId.ROTATE,
                MobileWorkspaceModel.HudActionId.FLOATING_KEYBOARD,
                MobileWorkspaceModel.HudActionId.MORE),
            hud.primaryActions(),
            "exact 5 default HUD actions");

        assertTrue(MobileWorkspaceModel.HudBarModel.isFloatingKeyboardDistinctFromKeyboardTrackpad(),
            "FLOATING_KEYBOARD keeps video while keyboard_trackpad switches to non-video");
        assertTrue(MobileWorkspaceModel.HudBarModel.isReturnHomeDistinctFromDisconnect(),
            "RETURN_HOME distinct from DISCONNECT");

        // Customizing bar keeps MORE and reset restores defaults
        hud.customizePrimaryBar(Arrays.asList(
            MobileWorkspaceModel.HudActionId.RETURN_HOME,
            MobileWorkspaceModel.HudActionId.DISCONNECT));
        assertTrue(hud.primaryActions().contains(MobileWorkspaceModel.HudActionId.MORE),
            "MORE always preserved");
        assertFalse(hud.primaryActions().contains(MobileWorkspaceModel.HudActionId.DISCONNECT),
            "DISCONNECT stays separate from primary customization");
        hud.resetDefaults();
        assertEquals(5, hud.primaryActions().size(), "reset restores 5 default actions");

        // Mandatory unhideable safety badges
        final MobileWorkspaceModel.HudSafetyState allActive =
            new MobileWorkspaceModel.HudSafetyState(true, false, true, true, true, "链路超时");
        final List<MobileWorkspaceModel.HudSafetyBadge> badges = hud.visibleSafetyBadges(allActive);
        assertTrue(badges.contains(MobileWorkspaceModel.HudSafetyBadge.MIC_STATUS_AND_MUTE), "mic badge");
        assertTrue(badges.contains(MobileWorkspaceModel.HudSafetyBadge.STOP_CONTROL), "stop control badge");
        assertTrue(badges.contains(MobileWorkspaceModel.HudSafetyBadge.PEN_PALM_REJECTION), "pen badge");
        assertTrue(badges.contains(MobileWorkspaceModel.HudSafetyBadge.DIRECT_RETRY), "retry badge");
        for (MobileWorkspaceModel.HudSafetyBadge b : badges) {
            assertFalse(hud.isSafetyBadgeHideable(b), "safety badge unhideable: " + b);
        }

        // More drawer filters non-executable items without unlock hints
        final MobileWorkspaceModel.HudCapabilities caps = new MobileWorkspaceModel.HudCapabilities(
            true, true, true, true, true, true,
            false, "需前台麦克风权限",
            false, "",
            true, true, true, true);
        final List<MobileWorkspaceModel.HudMoreItem> drawer = hud.buildMoreDrawer(caps);
        assertEquals(11, drawer.size(), "only unsupported item without hint hidden");
        boolean foundMic = false;
        boolean foundClipboard = false;
        for (MobileWorkspaceModel.HudMoreItem item : drawer) {
            if ("mic".equals(item.id)) {
                foundMic = true;
                assertEquals("需前台麦克风权限", item.unlockHint, "mic unlock hint preserved");
            }
            if ("clipboard".equals(item.id)) {
                foundClipboard = true;
            }
        }
        assertTrue(foundMic, "explainable mic stays visible");
        assertFalse(foundClipboard, "unexecutable clipboard without hint hidden");
    }

    private static void testT33T34MotionAndExtremeLayout() {
        assertFalse(MobileWorkspaceModel.shouldAnimate(true, false), "reduced motion disables animation");
        assertFalse(MobileWorkspaceModel.shouldAnimate(false, true), "high-freq/emergency skips animation");
        assertFalse(MobileWorkspaceModel.shouldAnimate(true, true), "both true disables animation");
        assertTrue(MobileWorkspaceModel.shouldAnimate(false, false), "normal low-freq transition may animate");

        // Surrogate pair (emoji U+1F4BB 💻 + CJK) never split
        final String emojiTitle = "💻💻工作台💻电脑名称超长测试";
        final String clamped = MobileWorkspaceModel.clampDisplayTitle(emojiTitle, 5);
        assertEquals(5, clamped.codePointCount(0, clamped.length()), "exact code point count");
        assertTrue(clamped.endsWith("…"), "ends with ellipsis");
        assertEquals("💻💻工作…", clamped, "no split surrogate pairs");

        // Short strings untouched
        assertEquals("Mac 电脑", MobileWorkspaceModel.clampDisplayTitle("Mac 电脑", 10), "short unchanged");
        assertEquals("", MobileWorkspaceModel.clampDisplayTitle("   ", 5), "blank becomes empty");
        assertEquals("", MobileWorkspaceModel.clampDisplayTitle("abc", 0), "zero limit returns empty");
        assertTrue(MobileWorkspaceModel.hasReadableIconLabel("返回"), "readable icon label");
        assertFalse(MobileWorkspaceModel.hasReadableIconLabel("  "), "blank label rejected");
    }

    public static void main(String[] args) {
        testT21WorkModeDictionary();
        testT31VibeCodingQuickEntry();
        testT17ModeOrderAndPersistence();
        testT16HomeStatesAndReturnTracker();
        testT22SettingsGroupsAndSearch();
        testT30HudActionsAndSafetyBadges();
        testT33T34MotionAndExtremeLayout();
        System.out.println("MobileWorkspaceModelTest PASS (" + passed + " assertions)");
    }
}
