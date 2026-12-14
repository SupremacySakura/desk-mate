package dev.deskmate.client;

import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

public final class TouchBarCustomScenesTest {

    private static void assertTrue(boolean cond, String msg) {
        if (!cond) {
            throw new AssertionError("ASSERTION FAILED: " + msg);
        }
    }

    private static void assertEquals(Object expected, Object actual, String msg) {
        if (expected == null ? actual != null : !expected.equals(actual)) {
            throw new AssertionError("ASSERTION FAILED: " + msg
                + " (expected=" + expected + ", actual=" + actual + ")");
        }
    }

    private static void testBuiltInPresetsAndReset() {
        final TouchBarCustomScenes.TouchBarConfig def = TouchBarCustomScenes.createDefaultConfig();
        assertEquals(TouchBarCustomScenes.SCHEMA_VERSION, def.schemaVersion, "schemaVersion");
        assertEquals(4, def.scenes.size(), "4 built-in presets");
        assertEquals(TouchBarCustomScenes.SCENE_ID_GENERAL, def.defaultSceneId, "default general");
        assertEquals("", def.pinnedSceneId, "no initial pin");
        assertTrue(def.preferAppSceneOverLyrics, "preferAppSceneOverLyrics default true");

        final TouchBarCustomScenes.TouchBarScene general =
            TouchBarCustomScenes.findSceneById(def.scenes, TouchBarCustomScenes.SCENE_ID_GENERAL);
        assertTrue(general != null && general.isBuiltIn && general.slots.size() == 6, "general preset");
        final TouchBarCustomScenes.TouchBarScene ide =
            TouchBarCustomScenes.findSceneById(def.scenes, TouchBarCustomScenes.SCENE_ID_IDE);
        assertTrue(ide != null && ide.isBuiltIn && ide.slots.size() == 7, "ide preset");
        final TouchBarCustomScenes.TouchBarScene browser =
            TouchBarCustomScenes.findSceneById(def.scenes, TouchBarCustomScenes.SCENE_ID_BROWSER);
        assertTrue(browser != null && browser.isBuiltIn && browser.slots.size() == 6, "browser preset");
        final TouchBarCustomScenes.TouchBarScene media =
            TouchBarCustomScenes.findSceneById(def.scenes, TouchBarCustomScenes.SCENE_ID_MEDIA_EDIT);
        assertTrue(media != null && media.isBuiltIn && media.slots.size() == 6, "media_edit preset");

        // Modify general and reset single built-in
        general.name = "改名通用";
        general.slots.get(0).label = "改名";
        final TouchBarCustomScenes.TouchBarConfig reset =
            TouchBarCustomScenes.resetBuiltInScene(def, TouchBarCustomScenes.SCENE_ID_GENERAL);
        final TouchBarCustomScenes.TouchBarScene generalAfter =
            TouchBarCustomScenes.findSceneById(reset.scenes, TouchBarCustomScenes.SCENE_ID_GENERAL);
        assertEquals("通用效率", generalAfter.name, "single built-in reset restores name");
        assertEquals("撤销", generalAfter.slots.get(0).label, "single built-in reset restores slot");
    }

    private static void testJsonRoundTripAndCorruptionRecovery() {
        final TouchBarCustomScenes.TouchBarConfig cfg = TouchBarCustomScenes.createDefaultConfig();
        final TouchBarCustomScenes.TouchBarConfig withCustom =
            TouchBarCustomScenes.createCustomScene(cfg, "Figma 专属");
        final TouchBarCustomScenes.TouchBarScene custom = withCustom.scenes.get(withCustom.scenes.size() - 1);
        custom.slots.set(0, TouchBarCustomScenes.TouchBarSlot.shortcut(
            "s1", "导出", "copy", TouchBarCustomScenes.ACCENT_COBALT,
            true, TouchBarCustomScenes.HID_MOD_SHIFT, 0x08,
            new TouchBarCustomScenes.WinOverride(TouchBarCustomScenes.HID_MOD_CTRL | TouchBarCustomScenes.HID_MOD_ALT, 0x08)));
        custom.slots.set(1, TouchBarCustomScenes.TouchBarSlot.systemAction(
            "s2", "输入法", "info", TouchBarCustomScenes.ACCENT_VIOLET,
            TouchBarCustomScenes.TB_ACTION_SWITCH_INPUT_METHOD));
        custom.slots.set(2, TouchBarCustomScenes.TouchBarSlot.textSnippet(
            "s3", "常用语", "edit", TouchBarCustomScenes.ACCENT_EMERALD,
            "你好 DeskMate! \"quoted\" \\path\nline2", true));
        custom.slots.set(3, TouchBarCustomScenes.TouchBarSlot.modifierHold(
            "s4", "按住Shift", "touch", TouchBarCustomScenes.ACCENT_AMBER,
            false, TouchBarCustomScenes.HID_KEY_LSHIFT));
        withCustom.preferAppSceneOverLyrics = false;
        final TouchBarCustomScenes.TouchBarConfig bound =
            TouchBarCustomScenes.bindAppIdToScene(withCustom, custom.id, "com.figma.Desktop");

        final String json = TouchBarCustomScenes.serializeConfig(bound);
        final TouchBarCustomScenes.TouchBarConfig parsed = TouchBarCustomScenes.parseConfigJson(json);

        assertEquals(5, parsed.scenes.size(), "round-trip scene count");
        assertTrue(!parsed.preferAppSceneOverLyrics, "preferAppSceneOverLyrics round-trip");
        final TouchBarCustomScenes.TouchBarScene pCustom =
            TouchBarCustomScenes.findSceneById(parsed.scenes, custom.id);
        assertTrue(pCustom != null, "custom scene present");
        assertEquals("Figma 专属", pCustom.name, "custom scene name");
        assertEquals(1, pCustom.autoMatchAppIds.size(), "bound appId count");
        assertEquals("com.figma.Desktop", pCustom.autoMatchAppIds.get(0), "bound appId");
        assertTrue(pCustom.slots.get(0).winOverride != null, "winOverride round-trip");
        assertEquals(TouchBarCustomScenes.TB_ACTION_SWITCH_INPUT_METHOD,
            pCustom.slots.get(1).systemActionKind, "systemActionKind round-trip");
        assertEquals("你好 DeskMate! \"quoted\" \\path\nline2",
            pCustom.slots.get(2).textSnippet, "textSnippet escapes round-trip");
        assertTrue(pCustom.slots.get(2).autoPaste, "autoPaste round-trip");
        assertEquals(TouchBarCustomScenes.ACTION_MODIFIER_HOLD,
            pCustom.slots.get(3).actionType, "modifier_hold round-trip");
        assertEquals(TouchBarCustomScenes.HID_KEY_LSHIFT,
            pCustom.slots.get(3).modifierUsage, "modifierUsage round-trip");

        // Corrupt JSON recovery
        assertEquals(4, TouchBarCustomScenes.parseConfigJson(null).scenes.size(), "null json");
        assertEquals(4, TouchBarCustomScenes.parseConfigJson("").scenes.size(), "empty json");
        assertEquals(4, TouchBarCustomScenes.parseConfigJson("{bad json").scenes.size(), "broken json");
        assertEquals(4, TouchBarCustomScenes.parseConfigJson("[]").scenes.size(), "array root");

        // Deeply nested JSON rejection
        final StringBuilder deep = new StringBuilder();
        for (int i = 0; i < 40; i++) deep.append("{\"a\":");
        deep.append("1");
        for (int i = 0; i < 40; i++) deep.append("}");
        assertEquals(4, TouchBarCustomScenes.parseConfigJson(deep.toString()).scenes.size(), "deep json fallback");

        // Invalid fields sanitization: unknown icon, unknown accent, invalid systemActionKind (8=CopyText not allowed in system_action),
        // invalid modifierUsage, 2 slots padded to 4
        final String dirty = "{\"schemaVersion\":99,\"defaultSceneId\":\"missing\",\"pinnedSceneId\":\"missing\","
            + "\"scenes\":[{\"id\":\"s_dirty\",\"name\":\"超长场景名称一二三四五六七八九十零\",\"slots\":["
            + "{\"id\":\"a\",\"label\":\"一二三四五六七八九十\",\"icon\":\"evil_icon\",\"accentColor\":\"neon\","
            + "\"actionType\":\"system_action\",\"systemActionKind\":8},"
            + "{\"id\":\"b\",\"label\":\"\",\"icon\":\"copy\",\"accentColor\":\"coral\","
            + "\"actionType\":\"modifier_hold\",\"modifierUsage\":4}"
            + "]}]}";
        final TouchBarCustomScenes.TouchBarConfig repaired = TouchBarCustomScenes.parseConfigJson(dirty);
        assertEquals(1, repaired.scenes.size(), "repaired scene count");
        assertEquals("s_dirty", repaired.defaultSceneId, "repaired defaultSceneId");
        assertEquals("", repaired.pinnedSceneId, "cleared invalid pinnedSceneId");
        final TouchBarCustomScenes.TouchBarScene rs = repaired.scenes.get(0);
        assertEquals(TouchBarCustomScenes.MAX_SCENE_NAME_LEN,
            rs.name.codePointCount(0, rs.name.length()), "scene name clamped to 16");
        assertEquals(TouchBarCustomScenes.MIN_SLOTS, rs.slots.size(), "slots padded to MIN_SLOTS=4");
        assertEquals(TouchBarCustomScenes.MAX_LABEL_LEN,
            rs.slots.get(0).label.codePointCount(0, rs.slots.get(0).label.length()), "label clamped to 8");
        assertEquals("", rs.slots.get(0).icon, "invalid icon stripped");
        assertEquals(TouchBarCustomScenes.ACCENT_NEUTRAL, rs.slots.get(0).accentColor, "invalid accent normalized");
        assertEquals(TouchBarCustomScenes.TB_ACTION_TRIGGER_SCREENSHOT,
            rs.slots.get(0).systemActionKind, "disallowed systemActionKind repaired");
        assertEquals(TouchBarCustomScenes.HID_KEY_LSHIFT,
            rs.slots.get(1).modifierUsage, "disallowed modifierUsage repaired");
    }

    private static void testUtf8ByteSafeTruncation() {
        // 3-byte Chinese characters: 85 * 3 = 255 bytes; 86 * 3 = 258 bytes (>256)
        final StringBuilder cn = new StringBuilder();
        for (int i = 0; i < 100; i++) cn.append('中');
        final String truncatedCn = TouchBarCustomScenes.truncateUtf8Bytes(
            cn.toString(), TouchBarCustomScenes.MAX_TEXT_SNIPPET_UTF8_BYTES);
        assertEquals(85, truncatedCn.length(), "85 Chinese chars fit in 256 bytes");
        assertEquals(255, truncatedCn.getBytes(StandardCharsets.UTF_8).length, "255 UTF-8 bytes");

        // 4-byte emoji (UTF-16 surrogate pair): 64 * 4 = 256 bytes; 65 * 4 = 260 bytes
        final StringBuilder emoji = new StringBuilder();
        for (int i = 0; i < 70; i++) emoji.append("\uD83D\uDE80");
        final String truncatedEmoji = TouchBarCustomScenes.truncateUtf8Bytes(
            emoji.toString(), TouchBarCustomScenes.MAX_TEXT_SNIPPET_UTF8_BYTES);
        assertEquals(64, truncatedEmoji.codePointCount(0, truncatedEmoji.length()), "64 emoji fit in 256 bytes");
        assertEquals(256, truncatedEmoji.getBytes(StandardCharsets.UTF_8).length, "256 UTF-8 bytes");

        // Mixed boundary: 254 ASCII bytes + 4-byte emoji -> emoji must NOT be split
        final StringBuilder mixed = new StringBuilder();
        for (int i = 0; i < 254; i++) mixed.append('a');
        mixed.append("\uD83D\uDE80");
        final String truncatedMixed = TouchBarCustomScenes.truncateUtf8Bytes(
            mixed.toString(), TouchBarCustomScenes.MAX_TEXT_SNIPPET_UTF8_BYTES);
        assertEquals(254, truncatedMixed.length(), "emoji dropped cleanly at 254B boundary");
        assertTrue(!Character.isHighSurrogate(truncatedMixed.charAt(truncatedMixed.length() - 1)),
            "no orphan high surrogate");
    }

    private static void testSceneAndSlotCrudBounds() {
        TouchBarCustomScenes.TouchBarConfig cfg = TouchBarCustomScenes.createDefaultConfig();
        // Add up to MAX_SCENES (12)
        for (int i = 0; i < 15; i++) {
            cfg = TouchBarCustomScenes.createCustomScene(cfg, "场景" + i);
        }
        assertEquals(TouchBarCustomScenes.MAX_SCENES, cfg.scenes.size(), "capped at MAX_SCENES=12");

        // Built-in cannot be deleted
        final TouchBarCustomScenes.TouchBarConfig afterBuiltInDel =
            TouchBarCustomScenes.deleteScene(cfg, TouchBarCustomScenes.SCENE_ID_GENERAL);
        assertEquals(TouchBarCustomScenes.MAX_SCENES, afterBuiltInDel.scenes.size(), "built-in protected");

        // Deleting a pinned custom scene clears pinnedSceneId
        final String customId = cfg.scenes.get(cfg.scenes.size() - 1).id;
        cfg.pinnedSceneId = customId;
        final TouchBarCustomScenes.TouchBarConfig afterDel =
            TouchBarCustomScenes.deleteScene(cfg, customId);
        assertEquals(TouchBarCustomScenes.MAX_SCENES - 1, afterDel.scenes.size(), "custom deleted");
        assertEquals("", afterDel.pinnedSceneId, "pinned cleared on delete");

        // Duplicate scene
        final TouchBarCustomScenes.TouchBarConfig afterDup =
            TouchBarCustomScenes.duplicateScene(afterDel, TouchBarCustomScenes.SCENE_ID_IDE);
        assertEquals(TouchBarCustomScenes.MAX_SCENES, afterDup.scenes.size(), "duplicated");
        assertTrue(!afterDup.scenes.get(afterDup.scenes.size() - 1).isBuiltIn, "duplicate is custom");

        // Slot add/remove/reorder bounds (4..8)
        final TouchBarCustomScenes.TouchBarScene s = afterDup.scenes.get(afterDup.scenes.size() - 1);
        while (s.slots.size() < TouchBarCustomScenes.MAX_SLOTS) {
            assertTrue(TouchBarCustomScenes.addSlotToScene(s), "add slot");
        }
        assertTrue(!TouchBarCustomScenes.addSlotToScene(s), "cannot exceed MAX_SLOTS=8");
        final String firstId = s.slots.get(0).id;
        assertTrue(TouchBarCustomScenes.moveSlotInScene(s, 0, 2), "move slot");
        assertEquals(firstId, s.slots.get(2).id, "slot moved to index 2");
        while (s.slots.size() > TouchBarCustomScenes.MIN_SLOTS) {
            assertTrue(TouchBarCustomScenes.removeSlotFromScene(s, s.slots.size() - 1), "remove slot");
        }
        assertTrue(!TouchBarCustomScenes.removeSlotFromScene(s, 0), "cannot drop below MIN_SLOTS=4");
    }

    private static void testSceneMatcherPriorityAndDebounce() {
        TouchBarCustomScenes.TouchBarConfig cfg = TouchBarCustomScenes.createDefaultConfig();
        cfg = TouchBarCustomScenes.createCustomScene(cfg, "VSCode 专属");
        final String customId = cfg.scenes.get(cfg.scenes.size() - 1).id;
        cfg = TouchBarCustomScenes.bindAppIdToScene(cfg, customId, "com.microsoft.VSCode");

        // Priority: exact appId beats category (1 = IDE)
        final TouchBarCustomScenes.MatchResult mApp =
            TouchBarCustomScenes.TouchBarSceneMatcher.resolveImmediate(cfg, "  COM.MICROSOFT.VSCODE ", 1);
        assertEquals(customId, mApp.sceneId, "exact appId beats category");
        assertEquals(TouchBarCustomScenes.MATCH_SOURCE_APP_ID, mApp.matchSource, "source app_id");
        assertTrue(mApp.explicitAppMatch, "explicitAppMatch true");

        // Category match when appId not bound
        final TouchBarCustomScenes.MatchResult mCat =
            TouchBarCustomScenes.TouchBarSceneMatcher.resolveImmediate(cfg, "com.jetbrains.intellij", 1);
        assertEquals(TouchBarCustomScenes.SCENE_ID_IDE, mCat.sceneId, "category 1 matches ide");
        assertEquals(TouchBarCustomScenes.MATCH_SOURCE_CATEGORY, mCat.matchSource, "source category");

        // Pinned beats everything
        cfg.pinnedSceneId = TouchBarCustomScenes.SCENE_ID_BROWSER;
        final TouchBarCustomScenes.MatchResult mPin =
            TouchBarCustomScenes.TouchBarSceneMatcher.resolveImmediate(cfg, "com.microsoft.VSCode", 1);
        assertEquals(TouchBarCustomScenes.SCENE_ID_BROWSER, mPin.sceneId, "pinned beats appId");
        assertEquals(TouchBarCustomScenes.MATCH_SOURCE_PINNED, mPin.matchSource, "source pinned");

        // Clear pin and test 350ms debounce
        cfg.pinnedSceneId = "";
        final TouchBarCustomScenes.TouchBarSceneMatcher matcher =
            new TouchBarCustomScenes.TouchBarSceneMatcher();

        // Initial snap to general
        final TouchBarCustomScenes.MatcherStepResult s0 = matcher.update(cfg, "com.apple.finder", 0, 1000L);
        assertEquals(TouchBarCustomScenes.SCENE_ID_GENERAL, s0.activeSceneId, "initial general");

        // Rapid Cmd+Tab through Chrome (browser) for 200ms -> must NOT switch
        final TouchBarCustomScenes.MatcherStepResult s1 = matcher.update(cfg, "com.google.Chrome", 2, 1100L);
        assertTrue(!s1.switched, "t+0ms no switch");
        assertEquals(TouchBarCustomScenes.SCENE_ID_GENERAL, s1.activeSceneId, "still general");

        final TouchBarCustomScenes.MatcherStepResult s2 = matcher.update(cfg, "com.google.Chrome", 2, 1300L);
        assertTrue(!s2.switched, "t+200ms no switch");

        // Switch mid-window to VSCode -> debounce resets at t=1350
        final TouchBarCustomScenes.MatcherStepResult s3 = matcher.update(cfg, "com.microsoft.VSCode", 1, 1350L);
        assertTrue(!s3.switched, "target changed resets debounce");
        assertEquals(TouchBarCustomScenes.SCENE_ID_GENERAL, s3.activeSceneId, "still general");

        // At t=1699 (349ms) -> still not switched
        final TouchBarCustomScenes.MatcherStepResult s4 = matcher.update(cfg, "com.microsoft.VSCode", 1, 1699L);
        assertTrue(!s4.switched, "349ms still pending");

        // At t=1700 (350ms) -> switches to VSCode custom scene & requests lyrics handover
        final TouchBarCustomScenes.MatcherStepResult s5 = matcher.update(cfg, "com.microsoft.VSCode", 1, 1700L);
        assertTrue(s5.switched, "350ms commits switch");
        assertEquals(customId, s5.activeSceneId, "switched to VSCode custom scene");
        assertTrue(s5.shouldSwitchAwayFromLyrics, "explicit appId triggers preferAppSceneOverLyrics");
    }

    private static void testRecentAppsLruAndDirtyFlag() {
        List<TouchBarCustomScenes.RecentAppRecord> list = new ArrayList<>();
        // Empty appId -> not dirty
        TouchBarCustomScenes.RecentAppUpdateResult r0 =
            TouchBarCustomScenes.recordRecentApp(list, "macos", "   ", "Finder", 0, 100L);
        assertTrue(!r0.dirty && r0.list.isEmpty(), "empty appId ignored");

        // First app -> dirty
        TouchBarCustomScenes.RecentAppUpdateResult r1 =
            TouchBarCustomScenes.recordRecentApp(list, "macos", "com.apple.Safari", "Safari", 2, 200L);
        assertTrue(r1.dirty && r1.list.size() == 1, "first app recorded");
        list = r1.list;

        // Polling same foreground app again -> NOT dirty (zero disk write)
        TouchBarCustomScenes.RecentAppUpdateResult r2 =
            TouchBarCustomScenes.recordRecentApp(list, "macos", "COM.APPLE.SAFARI", "Safari", 2, 245L);
        assertTrue(!r2.dirty, "unchanged head is not dirty");

        // Add 25 more distinct apps -> capped at 24 LRU
        for (int i = 0; i < 25; i++) {
            final TouchBarCustomScenes.RecentAppUpdateResult ri =
                TouchBarCustomScenes.recordRecentApp(list, "windows", "app" + i + ".exe", "App " + i, i % 8, 300L + i);
            assertTrue(ri.dirty, "new app is dirty");
            list = ri.list;
        }
        assertEquals(TouchBarCustomScenes.MAX_RECENT_APPS, list.size(), "capped at 24");
        assertEquals("app24.exe", list.get(0).appId, "most recent at head");

        // JSON round-trip
        final String json = TouchBarCustomScenes.serializeRecentApps(list);
        final List<TouchBarCustomScenes.RecentAppRecord> parsed =
            TouchBarCustomScenes.parseRecentAppsJson(json);
        assertEquals(TouchBarCustomScenes.MAX_RECENT_APPS, parsed.size(), "recent apps round-trip");
        assertEquals("app24.exe", parsed.get(0).appId, "head preserved");
    }

    private static void testShortcutFormattingAndWinOverride() {
        final TouchBarCustomScenes.TouchBarScene browser =
            TouchBarCustomScenes.createBuiltInScene(TouchBarCustomScenes.SCENE_ID_BROWSER);
        final TouchBarCustomScenes.TouchBarSlot back = browser.slots.get(0);
        final TouchBarCustomScenes.ResolvedShortcut macSc =
            TouchBarCustomScenes.resolveShortcutForHost(back, true);
        final TouchBarCustomScenes.ResolvedShortcut winSc =
            TouchBarCustomScenes.resolveShortcutForHost(back, false);
        assertEquals(TouchBarCustomScenes.HID_MOD_META, macSc.modMask, "mac back uses Meta");
        assertEquals(0x2F, macSc.hidUsage, "mac back uses [");
        assertEquals(TouchBarCustomScenes.HID_MOD_ALT, winSc.modMask, "win back uses Alt");
        assertEquals(0x50, winSc.hidUsage, "win back uses Left Arrow");
        assertEquals("⌘[", TouchBarCustomScenes.formatSlotHint(back, true), "mac hint");
        assertEquals("Alt+←", TouchBarCustomScenes.formatSlotHint(back, false), "win hint");

        final TouchBarCustomScenes.TouchBarSlot modSlot =
            TouchBarCustomScenes.TouchBarSlot.modifierHold("m1", "主修饰", "", "neutral", true, 0);
        assertEquals(TouchBarCustomScenes.HID_KEY_LMETA,
            TouchBarCustomScenes.resolveModifierForHost(modSlot, true).hidUsage, "mac primary mod LMETA");
        assertEquals(TouchBarCustomScenes.HID_KEY_LCTRL,
            TouchBarCustomScenes.resolveModifierForHost(modSlot, false).hidUsage, "win primary mod LCTRL");
    }

    private static void testSceneMatcherClockRollbackProtection() {
        final TouchBarCustomScenes.TouchBarConfig cfg = TouchBarCustomScenes.createDefaultConfig();
        final TouchBarCustomScenes.TouchBarSceneMatcher matcher =
            new TouchBarCustomScenes.TouchBarSceneMatcher();
        // Start in general scene
        final TouchBarCustomScenes.MatcherStepResult s0 = matcher.update(cfg, "", 0, 10_000L);
        assertEquals(TouchBarCustomScenes.SCENE_ID_GENERAL, s0.activeSceneId, "init general");

        // Candidate browser arrives at t=10_000 (starts debounce)
        final TouchBarCustomScenes.MatcherStepResult s1 =
            matcher.update(cfg, "com.apple.Safari", 2, 10_000L);
        assertEquals(TouchBarCustomScenes.SCENE_ID_GENERAL, s1.activeSceneId, "pending browser");

        // Clock rolls back to t=5_000: pendingSinceMs should clamp to 5_000, not get stuck forever
        final TouchBarCustomScenes.MatcherStepResult s2 =
            matcher.update(cfg, "com.apple.Safari", 2, 5_000L);
        assertEquals(TouchBarCustomScenes.SCENE_ID_GENERAL, s2.activeSceneId, "still pending after rollback");

        // After >= 350 ms from rolled-back anchor (t=5_350), switch must succeed
        final TouchBarCustomScenes.MatcherStepResult s3 =
            matcher.update(cfg, "com.apple.Safari", 2, 5_350L);
        assertEquals(TouchBarCustomScenes.SCENE_ID_BROWSER, s3.activeSceneId, "switched after rollback + debounce");
        assertTrue(s3.switched, "switched flag true after rollback");
    }

    public static void main(String[] args) {
        testBuiltInPresetsAndReset();
        testJsonRoundTripAndCorruptionRecovery();
        testUtf8ByteSafeTruncation();
        testSceneAndSlotCrudBounds();
        testSceneMatcherPriorityAndDebounce();
        testRecentAppsLruAndDirtyFlag();
        testShortcutFormattingAndWinOverride();
        testSceneMatcherClockRollbackProtection();
        System.out.println("TouchBarCustomScenesTest: ALL PASSED");
    }
}
