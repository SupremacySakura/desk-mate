package dev.deskmate.client;

import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/**
 * Pure-Java data model, strict JSON serializer/parser, UTF-8 byte-safe truncation,
 * recent-apps LRU cache, and 350ms debounced scene matcher for Touch Bar custom scenes.
 *
 * <p>Zero Android framework / zero {@code org.json} dependencies so it compiles and tests
 * directly under {@code javac --release 17 -Werror -Xlint:all}.
 */
public final class TouchBarCustomScenes {

    public static final String STORAGE_KEY_CONFIG = "deskMateTouchBarCustomConfig";
    public static final String STORAGE_KEY_RECENT_APPS = "deskMateTouchBarRecentApps";

    public static final int SCHEMA_VERSION = 1;
    public static final int MIN_SLOTS = 4;
    public static final int MAX_SLOTS = 8;
    public static final int MAX_SCENES = 12;
    public static final int MAX_RECENT_APPS = 24;
    public static final int MAX_LABEL_LEN = 8;
    public static final int MAX_SCENE_NAME_LEN = 16;
    public static final int MAX_TEXT_SNIPPET_UTF8_BYTES = 256;
    public static final long AUTO_SWITCH_DEBOUNCE_MS = 350L;
    public static final long MODIFIER_LOCK_THRESHOLD_MS = 260L;
    public static final long AUTO_PASTE_DELAY_MS = 80L;
    public static final int MAX_JSON_LENGTH = 256 * 1024;
    public static final int MAX_JSON_DEPTH = 32;

    public static final String SCENE_ID_GENERAL = "general";
    public static final String SCENE_ID_IDE = "ide";
    public static final String SCENE_ID_BROWSER = "browser";
    public static final String SCENE_ID_MEDIA_EDIT = "media_edit";

    public static final String ACTION_SHORTCUT = "shortcut";
    public static final String ACTION_SYSTEM = "system_action";
    public static final String ACTION_TEXT_SNIPPET = "text_snippet";
    public static final String ACTION_MODIFIER_HOLD = "modifier_hold";

    public static final String ACCENT_NEUTRAL = "neutral";
    public static final String ACCENT_COBALT = "cobalt";
    public static final String ACCENT_AMBER = "amber";
    public static final String ACCENT_EMERALD = "emerald";
    public static final String ACCENT_VIOLET = "violet";
    public static final String ACCENT_CORAL = "coral";

    public static final String[] ACCENT_COLORS = {
        ACCENT_NEUTRAL, ACCENT_COBALT, ACCENT_AMBER, ACCENT_EMERALD, ACCENT_VIOLET, ACCENT_CORAL
    };

    public static final String[] ICON_WHITELIST = {
        "", "copy", "edit", "refresh", "screenshot", "play", "pause",
        "skip-back", "skip-forward", "audio", "audio-off", "music", "video",
        "display", "settings", "performance", "power", "back", "arrow-left",
        "arrow-right", "check", "touch", "info"
    };

    private static final Set<String> ICON_SET;
    private static final Set<String> ACCENT_SET;

    public static final int TB_ACTION_TOGGLE_MUTE = 3;
    public static final int TB_ACTION_MEDIA_PLAY_PAUSE = 4;
    public static final int TB_ACTION_MEDIA_NEXT = 5;
    public static final int TB_ACTION_MEDIA_PREV = 6;
    public static final int TB_ACTION_COPY_TEXT = 8;
    public static final int TB_ACTION_SWITCH_INPUT_METHOD = 9;
    public static final int TB_ACTION_LOCK_SCREEN = 10;
    public static final int TB_ACTION_TRIGGER_SCREENSHOT = 11;

    public static final int[] ALLOWED_SYSTEM_ACTIONS = {
        TB_ACTION_TRIGGER_SCREENSHOT,
        TB_ACTION_LOCK_SCREEN,
        TB_ACTION_SWITCH_INPUT_METHOD,
        TB_ACTION_TOGGLE_MUTE,
        TB_ACTION_MEDIA_PLAY_PAUSE,
        TB_ACTION_MEDIA_PREV,
        TB_ACTION_MEDIA_NEXT
    };

    public static final int APP_CATEGORY_MIN = 0;
    public static final int APP_CATEGORY_MAX = 7;

    public static final String[] APP_CATEGORY_NAMES = {
        "通用", "IDE", "浏览器", "终端", "媒体", "设计", "办公", "聊天"
    };

    public static final int HID_KEY_LCTRL = TabletExpressKeys.HID_KEY_LCTRL;
    public static final int HID_KEY_LSHIFT = TabletExpressKeys.HID_KEY_LSHIFT;
    public static final int HID_KEY_LALT = TabletExpressKeys.HID_KEY_LALT;
    public static final int HID_KEY_LMETA = TabletExpressKeys.HID_KEY_LMETA;

    public static final int HID_MOD_SHIFT = TabletExpressKeys.HID_MOD_SHIFT;
    public static final int HID_MOD_CTRL = TabletExpressKeys.HID_MOD_CTRL;
    public static final int HID_MOD_ALT = TabletExpressKeys.HID_MOD_ALT;
    public static final int HID_MOD_META = TabletExpressKeys.HID_MOD_META;
    public static final int HID_MOD_ALL = HID_MOD_SHIFT | HID_MOD_CTRL | HID_MOD_ALT | HID_MOD_META;

    public static final String MATCH_SOURCE_PINNED = "pinned";
    public static final String MATCH_SOURCE_APP_ID = "app_id";
    public static final String MATCH_SOURCE_CATEGORY = "category";
    public static final String MATCH_SOURCE_DEFAULT = "default";

    static {
        final Set<String> icons = new HashSet<>();
        Collections.addAll(icons, ICON_WHITELIST);
        ICON_SET = Collections.unmodifiableSet(icons);

        final Set<String> accents = new HashSet<>();
        Collections.addAll(accents, ACCENT_COLORS);
        ACCENT_SET = Collections.unmodifiableSet(accents);
    }

    private TouchBarCustomScenes() {}

    public static final class WinOverride {
        public final int modMask;
        public final int hidUsage;

        public WinOverride(int modMask, int hidUsage) {
            this.modMask = modMask & HID_MOD_ALL;
            this.hidUsage = Math.max(0, Math.min(0xFF, hidUsage));
        }

        public WinOverride copy() {
            return new WinOverride(modMask, hidUsage);
        }
    }

    public static final class TouchBarSlot {
        public String id;
        public String label;
        public String icon;
        public String accentColor;
        public String actionType;
        // shortcut
        public boolean usePrimaryMod;
        public int modMask;
        public int hidUsage;
        public WinOverride winOverride;
        // system_action
        public int systemActionKind;
        // text_snippet
        public String textSnippet;
        public boolean autoPaste;
        // modifier_hold
        public int modifierUsage;

        public TouchBarSlot(
                String id,
                String label,
                String icon,
                String accentColor,
                String actionType,
                boolean usePrimaryMod,
                int modMask,
                int hidUsage,
                WinOverride winOverride,
                int systemActionKind,
                String textSnippet,
                boolean autoPaste,
                int modifierUsage) {
            this.id = sanitizeId(id, "slot");
            this.label = normalizeLabel(label);
            this.icon = normalizeIcon(icon);
            this.accentColor = normalizeAccentColor(accentColor);
            this.actionType = normalizeActionType(actionType);
            this.usePrimaryMod = usePrimaryMod;
            this.modMask = modMask & HID_MOD_ALL;
            this.hidUsage = Math.max(0, Math.min(0xFF, hidUsage));
            this.winOverride = winOverride != null ? winOverride.copy() : null;
            this.systemActionKind = isAllowedSystemActionKind(systemActionKind)
                ? systemActionKind : TB_ACTION_TRIGGER_SCREENSHOT;
            this.textSnippet = truncateUtf8Bytes(textSnippet != null ? textSnippet : "",
                MAX_TEXT_SNIPPET_UTF8_BYTES);
            this.autoPaste = autoPaste;
            this.modifierUsage = isAllowedModifierUsage(modifierUsage)
                ? modifierUsage : HID_KEY_LSHIFT;
        }

        public TouchBarSlot copy() {
            return new TouchBarSlot(
                id, label, icon, accentColor, actionType,
                usePrimaryMod, modMask, hidUsage,
                winOverride != null ? winOverride.copy() : null,
                systemActionKind, textSnippet, autoPaste, modifierUsage);
        }

        public static TouchBarSlot shortcut(
                String id, String label, String icon, String accentColor,
                boolean usePrimaryMod, int modMask, int hidUsage, WinOverride winOverride) {
            return new TouchBarSlot(
                id, label, icon, accentColor, ACTION_SHORTCUT,
                usePrimaryMod, modMask, hidUsage, winOverride,
                TB_ACTION_TRIGGER_SCREENSHOT, "", false, HID_KEY_LSHIFT);
        }

        public static TouchBarSlot systemAction(
                String id, String label, String icon, String accentColor, int systemActionKind) {
            return new TouchBarSlot(
                id, label, icon, accentColor, ACTION_SYSTEM,
                false, 0, 0, null,
                systemActionKind, "", false, HID_KEY_LSHIFT);
        }

        public static TouchBarSlot textSnippet(
                String id, String label, String icon, String accentColor,
                String textSnippet, boolean autoPaste) {
            return new TouchBarSlot(
                id, label, icon, accentColor, ACTION_TEXT_SNIPPET,
                false, 0, 0, null,
                TB_ACTION_TRIGGER_SCREENSHOT, textSnippet, autoPaste, HID_KEY_LSHIFT);
        }

        public static TouchBarSlot modifierHold(
                String id, String label, String icon, String accentColor,
                boolean usePrimaryMod, int modifierUsage) {
            return new TouchBarSlot(
                id, label, icon, accentColor, ACTION_MODIFIER_HOLD,
                usePrimaryMod, 0, 0, null,
                TB_ACTION_TRIGGER_SCREENSHOT, "", false, modifierUsage);
        }
    }

    public static final class TouchBarScene {
        public String id;
        public String name;
        public boolean isBuiltIn;
        public boolean autoSwitchEnabled;
        public List<String> autoMatchAppIds;
        public List<Integer> autoMatchCategories;
        public List<TouchBarSlot> slots;

        public TouchBarScene(
                String id,
                String name,
                boolean isBuiltIn,
                boolean autoSwitchEnabled,
                List<String> autoMatchAppIds,
                List<Integer> autoMatchCategories,
                List<TouchBarSlot> slots) {
            this.id = sanitizeId(id, "scene");
            this.name = normalizeSceneName(name);
            this.isBuiltIn = isBuiltIn;
            this.autoSwitchEnabled = autoSwitchEnabled;
            this.autoMatchAppIds = normalizeAppIdList(autoMatchAppIds);
            this.autoMatchCategories = normalizeCategoryList(autoMatchCategories);
            this.slots = normalizeSlots(slots, this.id);
        }

        public TouchBarScene copy() {
            final List<TouchBarSlot> copiedSlots = new ArrayList<>(slots.size());
            for (final TouchBarSlot slot : slots) {
                copiedSlots.add(slot.copy());
            }
            return new TouchBarScene(
                id, name, isBuiltIn, autoSwitchEnabled,
                new ArrayList<>(autoMatchAppIds),
                new ArrayList<>(autoMatchCategories),
                copiedSlots);
        }
    }

    public static final class TouchBarConfig {
        public int schemaVersion;
        public String defaultSceneId;
        public String pinnedSceneId;
        public boolean preferAppSceneOverLyrics;
        public List<TouchBarScene> scenes;

        public TouchBarConfig(
                int schemaVersion,
                String defaultSceneId,
                String pinnedSceneId,
                boolean preferAppSceneOverLyrics,
                List<TouchBarScene> scenes) {
            this.schemaVersion = SCHEMA_VERSION;
            this.scenes = new ArrayList<>();
            if (scenes != null) {
                final Set<String> seenIds = new HashSet<>();
                for (final TouchBarScene scene : scenes) {
                    if (scene == null) continue;
                    if (this.scenes.size() >= MAX_SCENES) break;
                    final TouchBarScene copy = scene.copy();
                    if (seenIds.contains(copy.id)) {
                        copy.id = makeUniqueSceneId(copy.id, seenIds);
                    }
                    seenIds.add(copy.id);
                    this.scenes.add(copy);
                }
            }
            if (this.scenes.isEmpty()) {
                this.scenes.addAll(createDefaultBuiltInScenes());
            }
            this.defaultSceneId = findSceneById(this.scenes, defaultSceneId) != null
                ? defaultSceneId
                : (findSceneById(this.scenes, SCENE_ID_GENERAL) != null
                    ? SCENE_ID_GENERAL : this.scenes.get(0).id);
            this.pinnedSceneId = (pinnedSceneId != null && !pinnedSceneId.isEmpty()
                    && findSceneById(this.scenes, pinnedSceneId) != null)
                ? pinnedSceneId : "";
            this.preferAppSceneOverLyrics = preferAppSceneOverLyrics;
        }

        public TouchBarConfig copy() {
            final List<TouchBarScene> copied = new ArrayList<>(scenes.size());
            for (final TouchBarScene s : scenes) {
                copied.add(s.copy());
            }
            return new TouchBarConfig(
                schemaVersion, defaultSceneId, pinnedSceneId, preferAppSceneOverLyrics, copied);
        }
    }

    public static final class RecentAppRecord {
        public final String hostOs;
        public final String appId;
        public final String appName;
        public final int appCategory;
        public final long lastSeenAt;

        public RecentAppRecord(String hostOs, String appId, String appName, int appCategory, long lastSeenAt) {
            this.hostOs = normalizeHostOs(hostOs);
            this.appId = appId != null ? appId.trim() : "";
            final String cleanName = appName != null ? appName.trim() : "";
            this.appName = cleanName.isEmpty() ? this.appId : cleanName;
            this.appCategory = clampCategory(appCategory);
            this.lastSeenAt = Math.max(0L, lastSeenAt);
        }
    }

    public static final class RecentAppUpdateResult {
        public final List<RecentAppRecord> list;
        public final boolean dirty;

        public RecentAppUpdateResult(List<RecentAppRecord> list, boolean dirty) {
            this.list = list;
            this.dirty = dirty;
        }
    }

    public static final class ResolvedShortcut {
        public final int modMask;
        public final int hidUsage;

        public ResolvedShortcut(int modMask, int hidUsage) {
            this.modMask = modMask & HID_MOD_ALL;
            this.hidUsage = Math.max(0, Math.min(0xFF, hidUsage));
        }
    }

    public static final class ResolvedModifier {
        public final int modBit;
        public final int hidUsage;

        public ResolvedModifier(int modBit, int hidUsage) {
            this.modBit = modBit & HID_MOD_ALL;
            this.hidUsage = hidUsage;
        }
    }

    public static final class MatchResult {
        public final String sceneId;
        public final String matchSource;
        public final boolean explicitAppMatch;

        public MatchResult(String sceneId, String matchSource, boolean explicitAppMatch) {
            this.sceneId = sceneId;
            this.matchSource = matchSource;
            this.explicitAppMatch = explicitAppMatch;
        }
    }

    public static final class MatcherStepResult {
        public final String activeSceneId;
        public final String matchSource;
        public final boolean explicitAppMatch;
        public final boolean switched;
        public final boolean shouldSwitchAwayFromLyrics;

        public MatcherStepResult(
                String activeSceneId,
                String matchSource,
                boolean explicitAppMatch,
                boolean switched,
                boolean shouldSwitchAwayFromLyrics) {
            this.activeSceneId = activeSceneId;
            this.matchSource = matchSource;
            this.explicitAppMatch = explicitAppMatch;
            this.switched = switched;
            this.shouldSwitchAwayFromLyrics = shouldSwitchAwayFromLyrics;
        }
    }

    /**
     * Pure state machine implementing scene matching priority + 350ms debounce.
     */
    public static final class TouchBarSceneMatcher {
        private String currentSceneId = "";
        private boolean currentExplicitAppMatch = false;
        private String pendingSceneId = "";
        private long pendingSinceMs = 0L;

        public void reset() {
            currentSceneId = "";
            currentExplicitAppMatch = false;
            pendingSceneId = "";
            pendingSinceMs = 0L;
        }

        public String getCurrentSceneId() {
            return currentSceneId;
        }

        public boolean isCurrentExplicitAppMatch() {
            return currentExplicitAppMatch;
        }

        public void forceScene(String sceneId, boolean explicitAppMatch) {
            currentSceneId = sceneId != null ? sceneId : "";
            currentExplicitAppMatch = explicitAppMatch;
            pendingSceneId = "";
            pendingSinceMs = 0L;
        }

        public static MatchResult resolveImmediate(
                TouchBarConfig config, String activeAppId, int activeAppCategory) {
            final TouchBarConfig safe = config != null ? config : createDefaultConfig();
            if (safe.pinnedSceneId != null && !safe.pinnedSceneId.isEmpty()) {
                final TouchBarScene pinned = findSceneById(safe.scenes, safe.pinnedSceneId);
                if (pinned != null) {
                    return new MatchResult(pinned.id, MATCH_SOURCE_PINNED, false);
                }
            }
            final String needleApp = activeAppId != null ? activeAppId.trim() : "";
            if (!needleApp.isEmpty()) {
                for (final TouchBarScene scene : safe.scenes) {
                    if (!scene.autoSwitchEnabled) continue;
                    for (final String bound : scene.autoMatchAppIds) {
                        if (!bound.isEmpty() && bound.equalsIgnoreCase(needleApp)) {
                            return new MatchResult(scene.id, MATCH_SOURCE_APP_ID, true);
                        }
                    }
                }
            }
            if (activeAppCategory >= APP_CATEGORY_MIN && activeAppCategory <= APP_CATEGORY_MAX) {
                for (final TouchBarScene scene : safe.scenes) {
                    if (!scene.autoSwitchEnabled) continue;
                    for (final Integer cat : scene.autoMatchCategories) {
                        if (cat != null && cat == activeAppCategory) {
                            return new MatchResult(scene.id, MATCH_SOURCE_CATEGORY, false);
                        }
                    }
                }
            }
            final TouchBarScene fallback = findSceneById(safe.scenes, safe.defaultSceneId);
            if (fallback != null) {
                return new MatchResult(fallback.id, MATCH_SOURCE_DEFAULT, false);
            }
            final TouchBarScene general = findSceneById(safe.scenes, SCENE_ID_GENERAL);
            if (general != null) {
                return new MatchResult(general.id, MATCH_SOURCE_DEFAULT, false);
            }
            return new MatchResult(safe.scenes.get(0).id, MATCH_SOURCE_DEFAULT, false);
        }

        public MatcherStepResult update(
                TouchBarConfig config, String activeAppId, int activeAppCategory, long nowMs) {
            final TouchBarConfig safe = config != null ? config : createDefaultConfig();
            final MatchResult target = resolveImmediate(safe, activeAppId, activeAppCategory);

            if (currentSceneId.isEmpty() || findSceneById(safe.scenes, currentSceneId) == null) {
                final boolean changed = !target.sceneId.equals(currentSceneId);
                currentSceneId = target.sceneId;
                currentExplicitAppMatch = target.explicitAppMatch;
                pendingSceneId = "";
                pendingSinceMs = 0L;
                final boolean takeLyrics = changed && safe.preferAppSceneOverLyrics && target.explicitAppMatch;
                return new MatcherStepResult(
                    currentSceneId, target.matchSource, currentExplicitAppMatch, changed, takeLyrics);
            }

            if (MATCH_SOURCE_PINNED.equals(target.matchSource)) {
                final boolean changed = !target.sceneId.equals(currentSceneId);
                currentSceneId = target.sceneId;
                currentExplicitAppMatch = false;
                pendingSceneId = "";
                pendingSinceMs = 0L;
                return new MatcherStepResult(
                    currentSceneId, MATCH_SOURCE_PINNED, false, changed, false);
            }

            if (target.sceneId.equals(currentSceneId)) {
                currentExplicitAppMatch = target.explicitAppMatch;
                pendingSceneId = "";
                pendingSinceMs = 0L;
                return new MatcherStepResult(
                    currentSceneId, target.matchSource, currentExplicitAppMatch, false, false);
            }

            if (!target.sceneId.equals(pendingSceneId)) {
                pendingSceneId = target.sceneId;
                pendingSinceMs = nowMs;
                return new MatcherStepResult(
                    currentSceneId, target.matchSource, currentExplicitAppMatch, false, false);
            }

            if (nowMs < pendingSinceMs) {
                pendingSinceMs = nowMs;
            }
            if ((nowMs - pendingSinceMs) >= AUTO_SWITCH_DEBOUNCE_MS) {
                currentSceneId = target.sceneId;
                currentExplicitAppMatch = target.explicitAppMatch;
                pendingSceneId = "";
                pendingSinceMs = 0L;
                final boolean takeLyrics = safe.preferAppSceneOverLyrics && target.explicitAppMatch;
                return new MatcherStepResult(
                    currentSceneId, target.matchSource, currentExplicitAppMatch, true, takeLyrics);
            }

            return new MatcherStepResult(
                currentSceneId, target.matchSource, currentExplicitAppMatch, false, false);
        }
    }

    // -------------------------------------------------------------------------
    // Normalization & Validation Helpers
    // -------------------------------------------------------------------------

    public static boolean isAllowedSystemActionKind(int kind) {
        for (final int allowed : ALLOWED_SYSTEM_ACTIONS) {
            if (allowed == kind) return true;
        }
        return false;
    }

    public static boolean isAllowedModifierUsage(int hidUsage) {
        return hidUsage == HID_KEY_LCTRL
            || hidUsage == HID_KEY_LSHIFT
            || hidUsage == HID_KEY_LALT
            || hidUsage == HID_KEY_LMETA;
    }

    public static int modifierBitForUsage(int hidUsage) {
        switch (hidUsage) {
            case HID_KEY_LCTRL: return HID_MOD_CTRL;
            case HID_KEY_LSHIFT: return HID_MOD_SHIFT;
            case HID_KEY_LALT: return HID_MOD_ALT;
            case HID_KEY_LMETA: return HID_MOD_META;
            default: return HID_MOD_SHIFT;
        }
    }

    public static String normalizeActionType(String actionType) {
        if (ACTION_SYSTEM.equals(actionType)) return ACTION_SYSTEM;
        if (ACTION_TEXT_SNIPPET.equals(actionType)) return ACTION_TEXT_SNIPPET;
        if (ACTION_MODIFIER_HOLD.equals(actionType)) return ACTION_MODIFIER_HOLD;
        return ACTION_SHORTCUT;
    }

    public static String normalizeAccentColor(String accentColor) {
        if (accentColor != null && ACCENT_SET.contains(accentColor)) {
            return accentColor;
        }
        return ACCENT_NEUTRAL;
    }

    public static String normalizeIcon(String icon) {
        if (icon != null && ICON_SET.contains(icon)) {
            return icon;
        }
        return "";
    }

    public static String normalizeHostOs(String hostOs) {
        if (hostOs == null) return "unknown";
        final String lower = hostOs.trim().toLowerCase(Locale.ROOT);
        if (lower.startsWith("mac") || "darwin".equals(lower)) return "macos";
        if (lower.startsWith("win")) return "windows";
        return "unknown";
    }

    public static int clampCategory(int cat) {
        if (cat < APP_CATEGORY_MIN || cat > APP_CATEGORY_MAX) return 0;
        return cat;
    }

    public static String appCategoryName(int cat) {
        final int idx = clampCategory(cat);
        return APP_CATEGORY_NAMES[idx];
    }

    public static String systemActionLabel(int kind) {
        switch (kind) {
            case TB_ACTION_TRIGGER_SCREENSHOT: return "截屏";
            case TB_ACTION_LOCK_SCREEN: return "锁屏";
            case TB_ACTION_SWITCH_INPUT_METHOD: return "切输入法";
            case TB_ACTION_TOGGLE_MUTE: return "静音";
            case TB_ACTION_MEDIA_PLAY_PAUSE: return "播放/暂停";
            case TB_ACTION_MEDIA_PREV: return "上一首";
            case TB_ACTION_MEDIA_NEXT: return "下一首";
            default: return "系统动作";
        }
    }

    public static String systemActionShortHint(int kind) {
        switch (kind) {
            case TB_ACTION_TRIGGER_SCREENSHOT: return "系统截屏";
            case TB_ACTION_LOCK_SCREEN: return "锁定屏幕";
            case TB_ACTION_SWITCH_INPUT_METHOD: return "输入法";
            case TB_ACTION_TOGGLE_MUTE: return "音量静音";
            case TB_ACTION_MEDIA_PLAY_PAUSE: return "媒体播停";
            case TB_ACTION_MEDIA_PREV: return "上一曲";
            case TB_ACTION_MEDIA_NEXT: return "下一曲";
            default: return "系统";
        }
    }

    public static String normalizeLabel(String raw) {
        final String trimmed = raw != null ? raw.trim() : "";
        if (trimmed.isEmpty()) return "快捷";
        return truncateCodePoints(trimmed, MAX_LABEL_LEN);
    }

    public static String normalizeSceneName(String raw) {
        final String trimmed = raw != null ? raw.trim() : "";
        if (trimmed.isEmpty()) return "未命名场景";
        return truncateCodePoints(trimmed, MAX_SCENE_NAME_LEN);
    }

    public static String truncateCodePoints(String input, int maxCodePoints) {
        if (input == null || input.isEmpty() || maxCodePoints <= 0) return "";
        int count = 0;
        int idx = 0;
        final int len = input.length();
        while (idx < len && count < maxCodePoints) {
            final int cp = input.codePointAt(idx);
            idx += Character.charCount(cp);
            count++;
        }
        return input.substring(0, idx);
    }

    /**
     * Truncates a string to at most {@code maxBytes} UTF-8 bytes without ever splitting
     * a multi-byte UTF-8 character or a UTF-16 surrogate pair.
     */
    public static String truncateUtf8Bytes(String input, int maxBytes) {
        if (input == null || input.isEmpty() || maxBytes <= 0) return "";
        final byte[] full = input.getBytes(StandardCharsets.UTF_8);
        if (full.length <= maxBytes) return input;
        int usedBytes = 0;
        int idx = 0;
        final int len = input.length();
        while (idx < len) {
            final int cp = input.codePointAt(idx);
            final int charBytes;
            if (cp <= 0x7F) {
                charBytes = 1;
            } else if (cp <= 0x7FF) {
                charBytes = 2;
            } else if (cp <= 0xFFFF) {
                charBytes = 3;
            } else {
                charBytes = 4;
            }
            if (usedBytes + charBytes > maxBytes) {
                break;
            }
            usedBytes += charBytes;
            idx += Character.charCount(cp);
        }
        return input.substring(0, idx);
    }

    public static int utf8ByteLength(String input) {
        if (input == null || input.isEmpty()) return 0;
        return input.getBytes(StandardCharsets.UTF_8).length;
    }

    private static String sanitizeId(String raw, String fallbackPrefix) {
        if (raw == null) return fallbackPrefix + "_1";
        final String trimmed = raw.trim();
        if (trimmed.isEmpty()) return fallbackPrefix + "_1";
        final StringBuilder sb = new StringBuilder();
        for (int i = 0; i < trimmed.length() && sb.length() < 48; i++) {
            final char c = trimmed.charAt(i);
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
                    || (c >= '0' && c <= '9') || c == '_' || c == '-') {
                sb.append(c);
            }
        }
        return sb.length() > 0 ? sb.toString() : fallbackPrefix + "_1";
    }

    private static String makeUniqueSceneId(String base, Set<String> existing) {
        final String cleanBase = sanitizeId(base, "scene");
        if (!existing.contains(cleanBase)) return cleanBase;
        for (int i = 2; i < 1000; i++) {
            final String candidate = cleanBase + "_" + i;
            if (!existing.contains(candidate)) return candidate;
        }
        return cleanBase + "_" + System.nanoTime();
    }

    private static List<String> normalizeAppIdList(List<String> raw) {
        final List<String> out = new ArrayList<>();
        if (raw == null) return out;
        final Set<String> seenLower = new HashSet<>();
        for (final String item : raw) {
            if (item == null) continue;
            final String trimmed = item.trim();
            if (trimmed.isEmpty()) continue;
            final String key = trimmed.toLowerCase(Locale.ROOT);
            if (seenLower.add(key)) {
                out.add(trimmed);
                if (out.size() >= MAX_RECENT_APPS) break;
            }
        }
        return out;
    }

    private static List<Integer> normalizeCategoryList(List<Integer> raw) {
        final List<Integer> out = new ArrayList<>();
        if (raw == null) return out;
        final Set<Integer> seen = new HashSet<>();
        for (final Integer item : raw) {
            if (item == null) continue;
            final int v = item;
            if (v >= APP_CATEGORY_MIN && v <= APP_CATEGORY_MAX && seen.add(v)) {
                out.add(v);
            }
        }
        return out;
    }

    private static List<TouchBarSlot> normalizeSlots(List<TouchBarSlot> raw, String sceneId) {
        final List<TouchBarSlot> out = new ArrayList<>();
        if (raw != null) {
            for (final TouchBarSlot slot : raw) {
                if (slot == null) continue;
                if (out.size() >= MAX_SLOTS) break;
                out.add(slot.copy());
            }
        }
        if (out.size() < MIN_SLOTS) {
            final List<TouchBarSlot> defaults = defaultFallbackSlots(sceneId);
            int padIdx = 0;
            while (out.size() < MIN_SLOTS) {
                final TouchBarSlot template = defaults.get(padIdx % defaults.size()).copy();
                template.id = sceneId + "_pad_" + (out.size() + 1);
                out.add(template);
                padIdx++;
            }
        }
        return out;
    }

    private static List<TouchBarSlot> defaultFallbackSlots(String sceneId) {
        final List<TouchBarSlot> list = new ArrayList<>(4);
        list.add(TouchBarSlot.shortcut(sceneId + "_undo", "撤销", "back", ACCENT_NEUTRAL, true, 0, 0x1D, null));
        list.add(TouchBarSlot.shortcut(sceneId + "_copy", "复制", "copy", ACCENT_NEUTRAL, true, 0, 0x06, null));
        list.add(TouchBarSlot.shortcut(sceneId + "_paste", "粘贴", "edit", ACCENT_NEUTRAL, true, 0, 0x19, null));
        list.add(TouchBarSlot.systemAction(sceneId + "_shot", "截屏", "screenshot", ACCENT_COBALT,
            TB_ACTION_TRIGGER_SCREENSHOT));
        return list;
    }

    // -------------------------------------------------------------------------
    // Built-in Presets (4 scenes)
    // -------------------------------------------------------------------------

    public static TouchBarScene createBuiltInScene(String sceneId) {
        if (SCENE_ID_GENERAL.equals(sceneId)) {
            final List<TouchBarSlot> slots = new ArrayList<>();
            slots.add(TouchBarSlot.shortcut("gen_undo", "撤销", "back", ACCENT_NEUTRAL, true, 0, 0x1D, null));
            slots.add(TouchBarSlot.shortcut("gen_all", "全选", "check", ACCENT_NEUTRAL, true, 0, 0x04, null));
            slots.add(TouchBarSlot.shortcut("gen_copy", "复制", "copy", ACCENT_NEUTRAL, true, 0, 0x06, null));
            slots.add(TouchBarSlot.shortcut("gen_paste", "粘贴", "edit", ACCENT_NEUTRAL, true, 0, 0x19, null));
            slots.add(TouchBarSlot.systemAction("gen_shot", "截屏", "screenshot", ACCENT_COBALT,
                TB_ACTION_TRIGGER_SCREENSHOT));
            slots.add(TouchBarSlot.systemAction("gen_lock", "锁屏", "power", ACCENT_CORAL,
                TB_ACTION_LOCK_SCREEN));
            final List<Integer> cats = new ArrayList<>();
            cats.add(0);
            cats.add(6);
            cats.add(7);
            return new TouchBarScene(SCENE_ID_GENERAL, "通用效率", true, true,
                Collections.emptyList(), cats, slots);
        }
        if (SCENE_ID_IDE.equals(sceneId)) {
            final List<TouchBarSlot> slots = new ArrayList<>();
            slots.add(TouchBarSlot.shortcut("ide_cmd", "命令面板", "settings", ACCENT_COBALT,
                true, HID_MOD_SHIFT, 0x13, null));
            slots.add(TouchBarSlot.shortcut("ide_find", "页内搜索", "info", ACCENT_NEUTRAL,
                true, 0, 0x09, null));
            slots.add(TouchBarSlot.shortcut("ide_grep", "全局搜索", "display", ACCENT_NEUTRAL,
                true, HID_MOD_SHIFT, 0x09, null));
            slots.add(TouchBarSlot.shortcut("ide_run", "运行", "play", ACCENT_EMERALD,
                false, 0, 0x3E, null));
            slots.add(TouchBarSlot.shortcut("ide_term", "终端", "performance", ACCENT_NEUTRAL,
                false, HID_MOD_CTRL, 0x35, null));
            slots.add(TouchBarSlot.shortcut("ide_fmt", "格式化", "edit", ACCENT_NEUTRAL,
                false, HID_MOD_SHIFT | HID_MOD_ALT, 0x09, null));
            slots.add(TouchBarSlot.shortcut("ide_cmt", "注释", "check", ACCENT_NEUTRAL,
                true, 0, 0x38, null));
            final List<Integer> cats = new ArrayList<>();
            cats.add(1);
            cats.add(3);
            return new TouchBarScene(SCENE_ID_IDE, "IDE 开发", true, true,
                Collections.emptyList(), cats, slots);
        }
        if (SCENE_ID_BROWSER.equals(sceneId)) {
            final List<TouchBarSlot> slots = new ArrayList<>();
            slots.add(TouchBarSlot.shortcut("br_back", "后退", "arrow-left", ACCENT_NEUTRAL,
                true, 0, 0x2F, new WinOverride(HID_MOD_ALT, 0x50)));
            slots.add(TouchBarSlot.shortcut("br_fwd", "前进", "arrow-right", ACCENT_NEUTRAL,
                true, 0, 0x30, new WinOverride(HID_MOD_ALT, 0x4F)));
            slots.add(TouchBarSlot.shortcut("br_reload", "刷新", "refresh", ACCENT_NEUTRAL,
                true, 0, 0x15, null));
            slots.add(TouchBarSlot.shortcut("br_new", "新标签", "display", ACCENT_COBALT,
                true, 0, 0x17, null));
            slots.add(TouchBarSlot.shortcut("br_close", "关标签", "power", ACCENT_NEUTRAL,
                true, 0, 0x1A, null));
            slots.add(TouchBarSlot.shortcut("br_addr", "地址栏", "edit", ACCENT_NEUTRAL,
                true, 0, 0x0F, null));
            final List<Integer> cats = new ArrayList<>();
            cats.add(2);
            return new TouchBarScene(SCENE_ID_BROWSER, "浏览器", true, true,
                Collections.emptyList(), cats, slots);
        }
        if (SCENE_ID_MEDIA_EDIT.equals(sceneId)) {
            final List<TouchBarSlot> slots = new ArrayList<>();
            slots.add(TouchBarSlot.systemAction("me_play", "播停", "play", ACCENT_EMERALD,
                TB_ACTION_MEDIA_PLAY_PAUSE));
            slots.add(TouchBarSlot.systemAction("me_mute", "静音", "audio-off", ACCENT_NEUTRAL,
                TB_ACTION_TOGGLE_MUTE));
            slots.add(TouchBarSlot.systemAction("me_prev", "上一首", "skip-back", ACCENT_NEUTRAL,
                TB_ACTION_MEDIA_PREV));
            slots.add(TouchBarSlot.systemAction("me_next", "下一首", "skip-forward", ACCENT_NEUTRAL,
                TB_ACTION_MEDIA_NEXT));
            slots.add(TouchBarSlot.shortcut("me_cut", "剪切", "edit", ACCENT_AMBER,
                true, 0, 0x1B, null));
            slots.add(TouchBarSlot.shortcut("me_undo", "撤销", "back", ACCENT_NEUTRAL,
                true, 0, 0x1D, null));
            final List<Integer> cats = new ArrayList<>();
            cats.add(4);
            cats.add(5);
            return new TouchBarScene(SCENE_ID_MEDIA_EDIT, "媒体与剪辑", true, true,
                Collections.emptyList(), cats, slots);
        }
        return null;
    }

    public static List<TouchBarScene> createDefaultBuiltInScenes() {
        final List<TouchBarScene> list = new ArrayList<>(4);
        list.add(createBuiltInScene(SCENE_ID_GENERAL));
        list.add(createBuiltInScene(SCENE_ID_IDE));
        list.add(createBuiltInScene(SCENE_ID_BROWSER));
        list.add(createBuiltInScene(SCENE_ID_MEDIA_EDIT));
        return list;
    }

    public static TouchBarConfig createDefaultConfig() {
        return new TouchBarConfig(
            SCHEMA_VERSION,
            SCENE_ID_GENERAL,
            "",
            true,
            createDefaultBuiltInScenes());
    }

    // -------------------------------------------------------------------------
    // Scene & Slot CRUD Operations
    // -------------------------------------------------------------------------

    public static TouchBarScene findSceneById(List<TouchBarScene> scenes, String id) {
        if (scenes == null || id == null || id.isEmpty()) return null;
        for (final TouchBarScene s : scenes) {
            if (s != null && id.equals(s.id)) return s;
        }
        return null;
    }

    public static TouchBarConfig resetBuiltInScene(TouchBarConfig config, String sceneId) {
        final TouchBarConfig next = config != null ? config.copy() : createDefaultConfig();
        final TouchBarScene fresh = createBuiltInScene(sceneId);
        if (fresh == null) return next;
        for (int i = 0; i < next.scenes.size(); i++) {
            if (sceneId.equals(next.scenes.get(i).id)) {
                next.scenes.set(i, fresh);
                return next;
            }
        }
        if (next.scenes.size() < MAX_SCENES) {
            next.scenes.add(fresh);
        }
        return next;
    }

    public static TouchBarConfig createCustomScene(TouchBarConfig config, String name) {
        final TouchBarConfig next = config != null ? config.copy() : createDefaultConfig();
        if (next.scenes.size() >= MAX_SCENES) return next;
        final Set<String> used = new HashSet<>();
        for (final TouchBarScene s : next.scenes) used.add(s.id);
        final String newId = makeUniqueSceneId("custom", used);
        final String cleanName = normalizeSceneName(
            (name != null && !name.trim().isEmpty()) ? name : ("自定义场景 " + (next.scenes.size() + 1)));
        final TouchBarScene created = new TouchBarScene(
            newId, cleanName, false, true,
            Collections.emptyList(), Collections.emptyList(),
            defaultFallbackSlots(newId));
        next.scenes.add(created);
        return next;
    }

    public static TouchBarConfig duplicateScene(TouchBarConfig config, String sourceSceneId) {
        final TouchBarConfig next = config != null ? config.copy() : createDefaultConfig();
        if (next.scenes.size() >= MAX_SCENES) return next;
        final TouchBarScene source = findSceneById(next.scenes, sourceSceneId);
        if (source == null) return next;
        final Set<String> used = new HashSet<>();
        for (final TouchBarScene s : next.scenes) used.add(s.id);
        final String newId = makeUniqueSceneId(source.id + "_copy", used);
        final TouchBarScene dup = source.copy();
        dup.id = newId;
        dup.name = normalizeSceneName(source.name + " 副本");
        dup.isBuiltIn = false;
        dup.autoMatchAppIds = new ArrayList<>();
        dup.autoMatchCategories = new ArrayList<>();
        for (int i = 0; i < dup.slots.size(); i++) {
            dup.slots.get(i).id = newId + "_slot_" + (i + 1);
        }
        next.scenes.add(dup);
        return next;
    }

    public static TouchBarConfig deleteScene(TouchBarConfig config, String sceneId) {
        final TouchBarConfig next = config != null ? config.copy() : createDefaultConfig();
        if (next.scenes.size() <= 1) return next;
        for (int i = 0; i < next.scenes.size(); i++) {
            final TouchBarScene s = next.scenes.get(i);
            if (sceneId != null && sceneId.equals(s.id)) {
                if (s.isBuiltIn) return next;
                next.scenes.remove(i);
                if (sceneId.equals(next.pinnedSceneId)) {
                    next.pinnedSceneId = "";
                }
                if (sceneId.equals(next.defaultSceneId)) {
                    next.defaultSceneId = findSceneById(next.scenes, SCENE_ID_GENERAL) != null
                        ? SCENE_ID_GENERAL : next.scenes.get(0).id;
                }
                break;
            }
        }
        return next;
    }

    public static TouchBarConfig bindAppIdToScene(TouchBarConfig config, String sceneId, String appId) {
        final TouchBarConfig next = config != null ? config.copy() : createDefaultConfig();
        final String clean = appId != null ? appId.trim() : "";
        if (clean.isEmpty()) return next;
        final TouchBarScene target = findSceneById(next.scenes, sceneId);
        if (target == null) return next;
        // Remove from all other scenes to prevent ambiguous appId bindings.
        for (final TouchBarScene s : next.scenes) {
            if (!s.id.equals(sceneId)) {
                removeIgnoreCase(s.autoMatchAppIds, clean);
            }
        }
        boolean exists = false;
        for (final String bound : target.autoMatchAppIds) {
            if (bound.equalsIgnoreCase(clean)) {
                exists = true;
                break;
            }
        }
        if (!exists && target.autoMatchAppIds.size() < MAX_RECENT_APPS) {
            target.autoMatchAppIds.add(clean);
        }
        return next;
    }

    public static TouchBarConfig unbindAppIdFromScene(TouchBarConfig config, String sceneId, String appId) {
        final TouchBarConfig next = config != null ? config.copy() : createDefaultConfig();
        final String clean = appId != null ? appId.trim() : "";
        if (clean.isEmpty()) return next;
        final TouchBarScene target = findSceneById(next.scenes, sceneId);
        if (target != null) {
            removeIgnoreCase(target.autoMatchAppIds, clean);
        }
        return next;
    }

    private static void removeIgnoreCase(List<String> list, String needle) {
        for (int i = list.size() - 1; i >= 0; i--) {
            if (list.get(i).equalsIgnoreCase(needle)) {
                list.remove(i);
            }
        }
    }

    public static boolean addSlotToScene(TouchBarScene scene) {
        if (scene == null || scene.slots.size() >= MAX_SLOTS) return false;
        final int idx = scene.slots.size() + 1;
        scene.slots.add(TouchBarSlot.shortcut(
            scene.id + "_slot_" + idx + "_" + (System.nanoTime() & 0xFFFFL),
            "快捷 " + idx, "", ACCENT_NEUTRAL, true, 0, 0x06, null));
        return true;
    }

    public static boolean removeSlotFromScene(TouchBarScene scene, int index) {
        if (scene == null || scene.slots.size() <= MIN_SLOTS) return false;
        if (index < 0 || index >= scene.slots.size()) return false;
        scene.slots.remove(index);
        return true;
    }

    public static boolean moveSlotInScene(TouchBarScene scene, int fromIndex, int toIndex) {
        if (scene == null) return false;
        if (fromIndex < 0 || fromIndex >= scene.slots.size()) return false;
        if (toIndex < 0 || toIndex >= scene.slots.size()) return false;
        if (fromIndex == toIndex) return false;
        final TouchBarSlot item = scene.slots.remove(fromIndex);
        scene.slots.add(toIndex, item);
        return true;
    }

    // -------------------------------------------------------------------------
    // Recent Apps LRU Cache (max 24, dirty-flagged)
    // -------------------------------------------------------------------------

    public static RecentAppUpdateResult recordRecentApp(
            List<RecentAppRecord> current,
            String hostOs,
            String appId,
            String appName,
            int appCategory,
            long nowMs) {
        final List<RecentAppRecord> safeCurrent = current != null ? current : Collections.emptyList();
        final String cleanAppId = appId != null ? appId.trim() : "";
        if (cleanAppId.isEmpty()) {
            return new RecentAppUpdateResult(new ArrayList<>(safeCurrent), false);
        }
        final String normOs = normalizeHostOs(hostOs);
        final String cleanName = (appName != null && !appName.trim().isEmpty())
            ? appName.trim() : cleanAppId;
        final int normCat = clampCategory(appCategory);

        if (!safeCurrent.isEmpty()) {
            final RecentAppRecord head = safeCurrent.get(0);
            if (head != null
                    && head.hostOs.equals(normOs)
                    && head.appId.equalsIgnoreCase(cleanAppId)
                    && head.appName.equals(cleanName)
                    && head.appCategory == normCat) {
                return new RecentAppUpdateResult(new ArrayList<>(safeCurrent), false);
            }
        }

        final List<RecentAppRecord> next = new ArrayList<>(Math.min(MAX_RECENT_APPS, safeCurrent.size() + 1));
        next.add(new RecentAppRecord(normOs, cleanAppId, cleanName, normCat, nowMs));
        for (final RecentAppRecord rec : safeCurrent) {
            if (rec == null || rec.appId.isEmpty()) continue;
            if (rec.hostOs.equals(normOs) && rec.appId.equalsIgnoreCase(cleanAppId)) {
                continue;
            }
            next.add(rec);
            if (next.size() >= MAX_RECENT_APPS) break;
        }
        return new RecentAppUpdateResult(next, true);
    }

    // -------------------------------------------------------------------------
    // Shortcut / Modifier Resolution & Hint Formatting
    // -------------------------------------------------------------------------

    public static ResolvedShortcut resolveShortcutForHost(TouchBarSlot slot, boolean isMacLayout) {
        if (slot == null) return new ResolvedShortcut(0, 0);
        if (!isMacLayout && slot.winOverride != null && slot.winOverride.hidUsage > 0) {
            return new ResolvedShortcut(slot.winOverride.modMask, slot.winOverride.hidUsage);
        }
        int mask = slot.modMask & HID_MOD_ALL;
        if (slot.usePrimaryMod) {
            mask |= isMacLayout ? HID_MOD_META : HID_MOD_CTRL;
        }
        return new ResolvedShortcut(mask, slot.hidUsage);
    }

    public static ResolvedModifier resolveModifierForHost(TouchBarSlot slot, boolean isMacLayout) {
        if (slot == null) return new ResolvedModifier(HID_MOD_SHIFT, HID_KEY_LSHIFT);
        final int usage;
        if (slot.usePrimaryMod) {
            usage = isMacLayout ? HID_KEY_LMETA : HID_KEY_LCTRL;
        } else {
            usage = isAllowedModifierUsage(slot.modifierUsage) ? slot.modifierUsage : HID_KEY_LSHIFT;
        }
        return new ResolvedModifier(modifierBitForUsage(usage), usage);
    }

    public static String formatModifierLabel(int hidUsage, boolean isMacLayout) {
        switch (hidUsage) {
            case HID_KEY_LMETA: return isMacLayout ? "⌘" : "Win";
            case HID_KEY_LCTRL: return isMacLayout ? "⌃" : "Ctrl";
            case HID_KEY_LALT: return isMacLayout ? "⌥" : "Alt";
            case HID_KEY_LSHIFT: return isMacLayout ? "⇧" : "Shift";
            default: return isMacLayout ? "⇧" : "Shift";
        }
    }

    public static String formatSlotHint(TouchBarSlot slot, boolean isMacLayout) {
        if (slot == null) return "";
        if (ACTION_SYSTEM.equals(slot.actionType)) {
            return systemActionShortHint(slot.systemActionKind);
        }
        if (ACTION_TEXT_SNIPPET.equals(slot.actionType)) {
            return slot.autoPaste ? "发送并粘贴" : "写入剪贴板";
        }
        if (ACTION_MODIFIER_HOLD.equals(slot.actionType)) {
            final ResolvedModifier mod = resolveModifierForHost(slot, isMacLayout);
            return "按住 " + formatModifierLabel(mod.hidUsage, isMacLayout);
        }
        final ResolvedShortcut sc = resolveShortcutForHost(slot, isMacLayout);
        if (sc.hidUsage == 0) return "未绑定";
        final String keyLabel = TabletExpressKeys.keyShortLabel(sc.hidUsage, isMacLayout, false);
        if (isMacLayout) {
            final StringBuilder sb = new StringBuilder();
            if ((sc.modMask & HID_MOD_CTRL) != 0) sb.append("⌃");
            if ((sc.modMask & HID_MOD_ALT) != 0) sb.append("⌥");
            if ((sc.modMask & HID_MOD_SHIFT) != 0) sb.append("⇧");
            if ((sc.modMask & HID_MOD_META) != 0) sb.append("⌘");
            sb.append(keyLabel);
            return sb.toString();
        }
        final List<String> parts = new ArrayList<>(5);
        if ((sc.modMask & HID_MOD_CTRL) != 0) parts.add("Ctrl");
        if ((sc.modMask & HID_MOD_ALT) != 0) parts.add("Alt");
        if ((sc.modMask & HID_MOD_SHIFT) != 0) parts.add("Shift");
        if ((sc.modMask & HID_MOD_META) != 0) parts.add("Win");
        parts.add(keyLabel);
        final StringBuilder sb = new StringBuilder();
        for (int i = 0; i < parts.size(); i++) {
            if (i > 0) sb.append('+');
            sb.append(parts.get(i));
        }
        return sb.toString();
    }

    // -------------------------------------------------------------------------
    // Pure-Java JSON Serialization
    // -------------------------------------------------------------------------

    public static String serializeConfig(TouchBarConfig config) {
        final TouchBarConfig safe = config != null ? config : createDefaultConfig();
        final StringBuilder sb = new StringBuilder(1024);
        sb.append("{\"schemaVersion\":").append(SCHEMA_VERSION);
        sb.append(",\"defaultSceneId\":");
        appendJsonString(sb, safe.defaultSceneId);
        sb.append(",\"pinnedSceneId\":");
        appendJsonString(sb, safe.pinnedSceneId);
        sb.append(",\"preferAppSceneOverLyrics\":").append(safe.preferAppSceneOverLyrics);
        sb.append(",\"scenes\":[");
        for (int i = 0; i < safe.scenes.size(); i++) {
            if (i > 0) sb.append(',');
            appendSceneJson(sb, safe.scenes.get(i));
        }
        sb.append("]}");
        return sb.toString();
    }

    private static void appendSceneJson(StringBuilder sb, TouchBarScene scene) {
        sb.append("{\"id\":");
        appendJsonString(sb, scene.id);
        sb.append(",\"name\":");
        appendJsonString(sb, scene.name);
        sb.append(",\"isBuiltIn\":").append(scene.isBuiltIn);
        sb.append(",\"autoSwitchEnabled\":").append(scene.autoSwitchEnabled);
        sb.append(",\"autoMatchAppIds\":[");
        for (int i = 0; i < scene.autoMatchAppIds.size(); i++) {
            if (i > 0) sb.append(',');
            appendJsonString(sb, scene.autoMatchAppIds.get(i));
        }
        sb.append("],\"autoMatchCategories\":[");
        for (int i = 0; i < scene.autoMatchCategories.size(); i++) {
            if (i > 0) sb.append(',');
            sb.append(scene.autoMatchCategories.get(i));
        }
        sb.append("],\"slots\":[");
        for (int i = 0; i < scene.slots.size(); i++) {
            if (i > 0) sb.append(',');
            appendSlotJson(sb, scene.slots.get(i));
        }
        sb.append("]}");
    }

    private static void appendSlotJson(StringBuilder sb, TouchBarSlot slot) {
        sb.append("{\"id\":");
        appendJsonString(sb, slot.id);
        sb.append(",\"label\":");
        appendJsonString(sb, slot.label);
        sb.append(",\"icon\":");
        appendJsonString(sb, slot.icon);
        sb.append(",\"accentColor\":");
        appendJsonString(sb, slot.accentColor);
        sb.append(",\"actionType\":");
        appendJsonString(sb, slot.actionType);
        sb.append(",\"usePrimaryMod\":").append(slot.usePrimaryMod);
        sb.append(",\"modMask\":").append(slot.modMask);
        sb.append(",\"hidUsage\":").append(slot.hidUsage);
        if (slot.winOverride != null) {
            sb.append(",\"winOverride\":{\"modMask\":").append(slot.winOverride.modMask)
                .append(",\"hidUsage\":").append(slot.winOverride.hidUsage).append('}');
        }
        sb.append(",\"systemActionKind\":").append(slot.systemActionKind);
        sb.append(",\"textSnippet\":");
        appendJsonString(sb, slot.textSnippet);
        sb.append(",\"autoPaste\":").append(slot.autoPaste);
        sb.append(",\"modifierUsage\":").append(slot.modifierUsage);
        sb.append('}');
    }

    public static String serializeRecentApps(List<RecentAppRecord> list) {
        final StringBuilder sb = new StringBuilder(512);
        sb.append('[');
        if (list != null) {
            final int limit = Math.min(MAX_RECENT_APPS, list.size());
            for (int i = 0; i < limit; i++) {
                final RecentAppRecord rec = list.get(i);
                if (rec == null || rec.appId.isEmpty()) continue;
                if (sb.length() > 1) sb.append(',');
                sb.append("{\"hostOs\":");
                appendJsonString(sb, rec.hostOs);
                sb.append(",\"appId\":");
                appendJsonString(sb, rec.appId);
                sb.append(",\"appName\":");
                appendJsonString(sb, rec.appName);
                sb.append(",\"appCategory\":").append(rec.appCategory);
                sb.append(",\"lastSeenAt\":").append(rec.lastSeenAt);
                sb.append('}');
            }
        }
        sb.append(']');
        return sb.toString();
    }

    private static void appendJsonString(StringBuilder sb, String value) {
        sb.append('"');
        if (value != null) {
            for (int i = 0; i < value.length(); i++) {
                final char c = value.charAt(i);
                switch (c) {
                    case '"': sb.append("\\\""); break;
                    case '\\': sb.append("\\\\"); break;
                    case '\b': sb.append("\\b"); break;
                    case '\f': sb.append("\\f"); break;
                    case '\n': sb.append("\\n"); break;
                    case '\r': sb.append("\\r"); break;
                    case '\t': sb.append("\\t"); break;
                    default:
                        if (c < 0x20) {
                            sb.append(String.format(Locale.US, "\\u%04x", (int) c));
                        } else {
                            sb.append(c);
                        }
                        break;
                }
            }
        }
        sb.append('"');
    }

    // -------------------------------------------------------------------------
    // Pure-Java Strict Fault-Tolerant JSON Parser
    // -------------------------------------------------------------------------

    public static TouchBarConfig parseConfigJson(String json) {
        if (json == null || json.isEmpty() || json.length() > MAX_JSON_LENGTH) {
            return createDefaultConfig();
        }
        try {
            final Object root = new JsonReader(json).parse();
            if (!(root instanceof Map<?, ?>)) {
                return createDefaultConfig();
            }
            final Map<?, ?> map = (Map<?, ?>) root;
            final String defaultSceneId = optString(map, "defaultSceneId", SCENE_ID_GENERAL);
            final String pinnedSceneId = optString(map, "pinnedSceneId", "");
            final boolean preferOverLyrics = optBoolean(map, "preferAppSceneOverLyrics", true);
            final Object scenesObj = map.get("scenes");
            if (!(scenesObj instanceof List<?>)) {
                return createDefaultConfig();
            }
            final List<?> rawScenes = (List<?>) scenesObj;
            final List<TouchBarScene> parsedScenes = new ArrayList<>();
            for (final Object item : rawScenes) {
                if (parsedScenes.size() >= MAX_SCENES) break;
                if (!(item instanceof Map<?, ?>)) continue;
                final TouchBarScene scene = parseSceneMap((Map<?, ?>) item, parsedScenes.size());
                if (scene != null) {
                    parsedScenes.add(scene);
                }
            }
            if (parsedScenes.isEmpty()) {
                return createDefaultConfig();
            }
            return new TouchBarConfig(
                SCHEMA_VERSION, defaultSceneId, pinnedSceneId, preferOverLyrics, parsedScenes);
        } catch (Exception ignored) {
            return createDefaultConfig();
        }
    }

    private static TouchBarScene parseSceneMap(Map<?, ?> map, int index) {
        final String id = sanitizeId(optString(map, "id", "scene_" + (index + 1)), "scene");
        final String name = optString(map, "name", "场景 " + (index + 1));
        final boolean isBuiltIn = optBoolean(map, "isBuiltIn", false);
        final boolean autoSwitch = optBoolean(map, "autoSwitchEnabled", true);

        final List<String> appIds = new ArrayList<>();
        final Object rawApps = map.get("autoMatchAppIds");
        if (rawApps instanceof List<?>) {
            for (final Object a : (List<?>) rawApps) {
                if (a instanceof String) appIds.add((String) a);
            }
        }

        final List<Integer> cats = new ArrayList<>();
        final Object rawCats = map.get("autoMatchCategories");
        if (rawCats instanceof List<?>) {
            for (final Object c : (List<?>) rawCats) {
                if (c instanceof Number) {
                    cats.add(((Number) c).intValue());
                }
            }
        }

        final List<TouchBarSlot> slots = new ArrayList<>();
        final Object rawSlots = map.get("slots");
        if (rawSlots instanceof List<?>) {
            int slotIdx = 0;
            for (final Object s : (List<?>) rawSlots) {
                if (slots.size() >= MAX_SLOTS) break;
                if (s instanceof Map<?, ?>) {
                    slots.add(parseSlotMap((Map<?, ?>) s, id, slotIdx++));
                }
            }
        }

        return new TouchBarScene(id, name, isBuiltIn, autoSwitch, appIds, cats, slots);
    }

    private static TouchBarSlot parseSlotMap(Map<?, ?> map, String sceneId, int index) {
        final String id = sanitizeId(optString(map, "id", sceneId + "_slot_" + (index + 1)), "slot");
        final String label = optString(map, "label", "快捷");
        final String icon = optString(map, "icon", "");
        final String accent = optString(map, "accentColor", ACCENT_NEUTRAL);
        final String actionType = optString(map, "actionType", ACTION_SHORTCUT);
        final boolean usePrimary = optBoolean(map, "usePrimaryMod", false);
        final int modMask = optInt(map, "modMask", 0);
        final int hidUsage = optInt(map, "hidUsage", 0);
        WinOverride winOverride = null;
        final Object winObj = map.get("winOverride");
        if (winObj instanceof Map<?, ?>) {
            final Map<?, ?> wm = (Map<?, ?>) winObj;
            final int wUsage = optInt(wm, "hidUsage", 0);
            if (wUsage > 0) {
                winOverride = new WinOverride(optInt(wm, "modMask", 0), wUsage);
            }
        }
        final int sysKind = optInt(map, "systemActionKind", TB_ACTION_TRIGGER_SCREENSHOT);
        final String snippet = optString(map, "textSnippet", "");
        final boolean autoPaste = optBoolean(map, "autoPaste", false);
        final int modUsage = optInt(map, "modifierUsage", HID_KEY_LSHIFT);

        return new TouchBarSlot(
            id, label, icon, accent, actionType,
            usePrimary, modMask, hidUsage, winOverride,
            sysKind, snippet, autoPaste, modUsage);
    }

    public static List<RecentAppRecord> parseRecentAppsJson(String json) {
        final List<RecentAppRecord> out = new ArrayList<>();
        if (json == null || json.isEmpty() || json.length() > MAX_JSON_LENGTH) {
            return out;
        }
        try {
            final Object root = new JsonReader(json).parse();
            if (!(root instanceof List<?>)) return out;
            final Set<String> seen = new HashSet<>();
            for (final Object item : (List<?>) root) {
                if (out.size() >= MAX_RECENT_APPS) break;
                if (!(item instanceof Map<?, ?>)) continue;
                final Map<?, ?> map = (Map<?, ?>) item;
                final String appId = optString(map, "appId", "").trim();
                if (appId.isEmpty()) continue;
                final String hostOs = normalizeHostOs(optString(map, "hostOs", "unknown"));
                final String key = hostOs + "|" + appId.toLowerCase(Locale.ROOT);
                if (!seen.add(key)) continue;
                final String appName = optString(map, "appName", appId);
                final int appCat = optInt(map, "appCategory", 0);
                final long lastSeen = optLong(map, "lastSeenAt", 0L);
                out.add(new RecentAppRecord(hostOs, appId, appName, appCat, lastSeen));
            }
        } catch (Exception ignored) {
            return new ArrayList<>();
        }
        return out;
    }

    private static String optString(Map<?, ?> map, String key, String fallback) {
        final Object v = map.get(key);
        return v instanceof String ? (String) v : fallback;
    }

    private static boolean optBoolean(Map<?, ?> map, String key, boolean fallback) {
        final Object v = map.get(key);
        return v instanceof Boolean ? (Boolean) v : fallback;
    }

    private static int optInt(Map<?, ?> map, String key, int fallback) {
        final Object v = map.get(key);
        return v instanceof Number ? ((Number) v).intValue() : fallback;
    }

    private static long optLong(Map<?, ?> map, String key, long fallback) {
        final Object v = map.get(key);
        return v instanceof Number ? ((Number) v).longValue() : fallback;
    }

    private static final class JsonReader {
        private final String src;
        private final int len;
        private int pos;

        JsonReader(String src) {
            this.src = src;
            this.len = src.length();
        }

        Object parse() {
            skipWs();
            final Object val = readValue(0);
            skipWs();
            if (pos != len) {
                throw new IllegalArgumentException("trailing characters");
            }
            return val;
        }

        private Object readValue(int depth) {
            if (depth > MAX_JSON_DEPTH) {
                throw new IllegalArgumentException("max depth exceeded");
            }
            skipWs();
            if (pos >= len) throw new IllegalArgumentException("unexpected EOF");
            final char c = src.charAt(pos);
            if (c == '{') return readObject(depth + 1);
            if (c == '[') return readArray(depth + 1);
            if (c == '"') return readString();
            if (c == 't') return readLiteral("true", Boolean.TRUE);
            if (c == 'f') return readLiteral("false", Boolean.FALSE);
            if (c == 'n') return readLiteral("null", null);
            if (c == '-' || (c >= '0' && c <= '9')) return readNumber();
            throw new IllegalArgumentException("unexpected char: " + c);
        }

        private Map<String, Object> readObject(int depth) {
            pos++; // '{'
            final Map<String, Object> map = new HashMap<>();
            skipWs();
            if (pos < len && src.charAt(pos) == '}') {
                pos++;
                return map;
            }
            while (true) {
                skipWs();
                if (pos >= len || src.charAt(pos) != '"') {
                    throw new IllegalArgumentException("expected string key");
                }
                final String key = readString();
                skipWs();
                if (pos >= len || src.charAt(pos) != ':') {
                    throw new IllegalArgumentException("expected ':'");
                }
                pos++;
                final Object val = readValue(depth);
                map.put(key, val);
                skipWs();
                if (pos >= len) throw new IllegalArgumentException("unterminated object");
                final char sep = src.charAt(pos++);
                if (sep == '}') return map;
                if (sep != ',') throw new IllegalArgumentException("expected ',' or '}'");
            }
        }

        private List<Object> readArray(int depth) {
            pos++; // '['
            final List<Object> list = new ArrayList<>();
            skipWs();
            if (pos < len && src.charAt(pos) == ']') {
                pos++;
                return list;
            }
            while (true) {
                list.add(readValue(depth));
                skipWs();
                if (pos >= len) throw new IllegalArgumentException("unterminated array");
                final char sep = src.charAt(pos++);
                if (sep == ']') return list;
                if (sep != ',') throw new IllegalArgumentException("expected ',' or ']'");
            }
        }

        private String readString() {
            pos++; // '"'
            final StringBuilder sb = new StringBuilder();
            while (pos < len) {
                final char c = src.charAt(pos++);
                if (c == '"') return sb.toString();
                if (c == '\\') {
                    if (pos >= len) throw new IllegalArgumentException("unterminated escape");
                    final char esc = src.charAt(pos++);
                    switch (esc) {
                        case '"': sb.append('"'); break;
                        case '\\': sb.append('\\'); break;
                        case '/': sb.append('/'); break;
                        case 'b': sb.append('\b'); break;
                        case 'f': sb.append('\f'); break;
                        case 'n': sb.append('\n'); break;
                        case 'r': sb.append('\r'); break;
                        case 't': sb.append('\t'); break;
                        case 'u':
                            if (pos + 4 > len) throw new IllegalArgumentException("short unicode escape");
                            final int code = Integer.parseInt(src.substring(pos, pos + 4), 16);
                            sb.append((char) code);
                            pos += 4;
                            break;
                        default:
                            throw new IllegalArgumentException("invalid escape: " + esc);
                    }
                } else {
                    sb.append(c);
                }
            }
            throw new IllegalArgumentException("unterminated string");
        }

        private Object readLiteral(String expected, Object value) {
            if (!src.startsWith(expected, pos)) {
                throw new IllegalArgumentException("invalid literal");
            }
            pos += expected.length();
            return value;
        }

        private Number readNumber() {
            final int start = pos;
            if (pos < len && src.charAt(pos) == '-') pos++;
            boolean isFloat = false;
            while (pos < len) {
                final char c = src.charAt(pos);
                if (c >= '0' && c <= '9') {
                    pos++;
                } else if (c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-') {
                    isFloat = true;
                    pos++;
                } else {
                    break;
                }
            }
            final String token = src.substring(start, pos);
            return isFloat ? Double.valueOf(token) : Long.valueOf(token);
        }

        private void skipWs() {
            while (pos < len) {
                final char c = src.charAt(pos);
                if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                    pos++;
                } else {
                    break;
                }
            }
        }
    }
}
