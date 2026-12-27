package dev.deskmate.client;

import java.util.Arrays;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * Pure Java policy and one-shot per-session state machine for user-selectable
 * default mode after connecting to a DeskMate host.
 *
 * Keep zero Android SDK imports so it compiles and tests on host JDK 17.
 */
final class DefaultConnectModePolicy {
    static final String MODE_STAY_HOME = "stay_home";
    static final String MODE_EXTEND_DISPLAY = "extend_display";
    static final String MODE_MIRROR_DISPLAY = "mirror_display";
    static final String MODE_KEYBOARD_TRACKPAD = "keyboard_trackpad";
    static final String MODE_DRAWING_TABLET = "drawing_tablet";
    static final String MODE_INPUT_SHARE = "input_share";
    /**
     * Layout alias inside Keyboard & Trackpad (NOT a 6th work mode).
     */
    static final String MODE_VIBE_CODING = "vibe_coding";
    static final String MODE_RESTORE_LAST = "restore_last";

    static final String NOTICE_MIRROR_UNSUPPORTED =
        "当前电脑端不支持镜像主屏，已停留在首页";
    static final String NOTICE_DRAWING_TABLET_PHONE_UNSUPPORTED =
        "当前设备为手机形态，不支持数位板模式，已停留在首页";
    static final String NOTICE_DRAWING_TABLET_HOST_UNSUPPORTED =
        "当前电脑端不支持数位板模式，已停留在首页";
    static final String NOTICE_INPUT_SHARE_REQUIRES_CONSENT =
        "键鼠共享需要独立授权与验证后才能进入，已停留在首页";
    static final String NOTICE_INPUT_SHARE_RESTART_REVIEW =
        "应用重启后不会自动恢复键鼠共享，请确认后重新授权进入";
    static final String NOTICE_VIBE_RESTART_REVIEW =
        "应用重启后不会自动恢复录音或锁定对讲，请确认后继续进入 Vibe 布局";
    static final String NOTICE_RESTART_PENDING_REVIEW =
        "应用重启后已保留待继续任务，请确认后再进入";

    static final class Option {
        final String value;
        final String title;
        final String subtitle;

        Option(String value, String title, String subtitle) {
            this.value = value;
            this.title = title;
            this.subtitle = subtitle;
        }
    }

    enum Action {
        NONE,
        ENTER_MODE,
        STAY_HOME_WITH_NOTICE
    }

    static final class Decision {
        final Action action;
        final String targetWorkMode;
        final String noticeMessage;
        final boolean openVibeLayout;
        final boolean resumeRecording;
        final boolean resumePttLock;
        final boolean resumePendingSend;
        final boolean requiresReview;

        private Decision(
                Action action,
                String targetWorkMode,
                String noticeMessage,
                boolean openVibeLayout,
                boolean resumeRecording,
                boolean resumePttLock,
                boolean resumePendingSend,
                boolean requiresReview) {
            this.action = action;
            this.targetWorkMode = targetWorkMode;
            this.noticeMessage = noticeMessage;
            this.openVibeLayout = openVibeLayout;
            this.resumeRecording = resumeRecording;
            this.resumePttLock = resumePttLock;
            this.resumePendingSend = resumePendingSend;
            this.requiresReview = requiresReview;
        }

        static Decision none() {
            return new Decision(Action.NONE, "", "", false, false, false, false, false);
        }

        static Decision enterMode(String targetWorkMode) {
            return new Decision(Action.ENTER_MODE, targetWorkMode, "", false, false, false, false, false);
        }

        static Decision enterVibeCoding() {
            return new Decision(
                Action.ENTER_MODE, MODE_KEYBOARD_TRACKPAD, "", true, false, false, false, false);
        }

        static Decision stayHomeWithNotice(String noticeMessage) {
            return new Decision(
                Action.STAY_HOME_WITH_NOTICE, "", noticeMessage, false, false, false, false, false);
        }

        static Decision stayHomeForReview(
                String targetWorkMode, String noticeMessage, boolean openVibeLayout) {
            return new Decision(
                Action.STAY_HOME_WITH_NOTICE,
                targetWorkMode,
                noticeMessage,
                openVibeLayout,
                false,
                false,
                false,
                true);
        }
    }

    static final class RestartRecoveryState {
        final PendingTaskIntent pendingIntent;
        final boolean reviewRequired;
        final boolean autoEnterAllowed;
        final boolean openVibeLayout;
        final boolean resumeRecording;
        final boolean resumePttLock;
        final boolean resumePendingSend;
        final String noticeMessage;

        RestartRecoveryState(
                PendingTaskIntent pendingIntent,
                boolean reviewRequired,
                boolean autoEnterAllowed,
                boolean openVibeLayout,
                boolean resumeRecording,
                boolean resumePttLock,
                boolean resumePendingSend,
                String noticeMessage) {
            this.pendingIntent = pendingIntent;
            this.reviewRequired = reviewRequired;
            this.autoEnterAllowed = autoEnterAllowed;
            this.openVibeLayout = openVibeLayout;
            this.resumeRecording = resumeRecording;
            this.resumePttLock = resumePttLock;
            this.resumePendingSend = resumePendingSend;
            this.noticeMessage = noticeMessage;
        }
    }

    /**
     * Unified launch intent capturing explicit user clicks across both
     * already-connected and pending-connect paths.
     */
    static final class PendingTaskIntent {
        final String hostId;
        final String targetMode;
        final String transportPreference;
        final boolean explicitUserClick;
        final boolean createdBeforeRestart;

        PendingTaskIntent(
                String hostId,
                String targetMode,
                String transportPreference,
                boolean explicitUserClick,
                boolean createdBeforeRestart) {
            this.hostId = normalizeHostId(hostId);
            this.targetMode = targetMode == null ? "" : targetMode.trim();
            this.transportPreference = transportPreference == null ? "" : transportPreference.trim();
            this.explicitUserClick = explicitUserClick;
            this.createdBeforeRestart = createdBeforeRestart;
        }

        PendingTaskIntent markCreatedBeforeRestart() {
            return new PendingTaskIntent(
                hostId, targetMode, transportPreference, explicitUserClick, true);
        }

        boolean isVibeCodingLayout() {
            return isVibeCodingAlias(targetMode);
        }

        String resolvedWorkMode() {
            return normalizeLastWorkMode(targetMode);
        }

        boolean isSensitiveInput() {
            return MODE_INPUT_SHARE.equals(resolvedWorkMode());
        }

        boolean matchesHost(String currentHostId) {
            final String normalizedCurrent = normalizeHostId(currentHostId);
            return !hostId.isEmpty() && hostId.equals(normalizedCurrent);
        }

        RestartRecoveryState consumeAfterRestart() {
            final String resolved = resolvedWorkMode();
            final boolean vibe = isVibeCodingLayout();
            if (createdBeforeRestart) {
                final String notice;
                if (isSensitiveInput()) {
                    notice = NOTICE_INPUT_SHARE_RESTART_REVIEW;
                } else if (vibe) {
                    notice = NOTICE_VIBE_RESTART_REVIEW;
                } else {
                    notice = NOTICE_RESTART_PENDING_REVIEW;
                }
                final PendingTaskIntent reviewable = new PendingTaskIntent(
                    hostId, resolved.isEmpty() ? targetMode : (vibe ? MODE_VIBE_CODING : resolved),
                    transportPreference, false, true);
                return new RestartRecoveryState(
                    reviewable, true, false, vibe, false, false, false, notice);
            }
            return new RestartRecoveryState(
                this, false, !resolved.isEmpty(), vibe, false, false, false, "");
        }
    }

    /**
     * Per-computer mode memory keyed strictly by stable hostId (never by display name alone).
     */
    static final class PerHostModeMemory {
        private static final class Entry {
            String defaultPreference = "";
            String lastSuccessfulWorkMode = "";
            boolean lastWasVibeLayout = false;
        }

        private final Map<String, Entry> entries = new LinkedHashMap<>();

        private Entry getOrCreate(String normalizedHostId) {
            Entry entry = entries.get(normalizedHostId);
            if (entry == null) {
                entry = new Entry();
                entries.put(normalizedHostId, entry);
            }
            return entry;
        }

        void setHostDefaultPreference(String hostId, String rawPref) {
            final String id = normalizeHostId(hostId);
            if (id.isEmpty()) {
                return;
            }
            final Entry entry = getOrCreate(id);
            entry.defaultPreference = normalizePreference(rawPref);
        }

        String getHostDefaultPreference(String hostId, String fallbackGlobalPref) {
            final String fallback = normalizePreference(fallbackGlobalPref);
            final String id = normalizeHostId(hostId);
            if (id.isEmpty()) {
                return fallback;
            }
            final Entry entry = entries.get(id);
            if (entry == null || entry.defaultPreference.isEmpty()) {
                return fallback;
            }
            return entry.defaultPreference;
        }

        boolean recordModeOutcome(String hostId, String rawWorkMode, boolean succeeded) {
            if (!succeeded) {
                return false;
            }
            final String id = normalizeHostId(hostId);
            if (id.isEmpty()) {
                return false;
            }
            final boolean isVibe = isVibeCodingAlias(rawWorkMode);
            final String normalized = normalizeLastWorkMode(rawWorkMode);
            if (normalized.isEmpty()) {
                return false;
            }
            final Entry entry = getOrCreate(id);
            entry.lastSuccessfulWorkMode = normalized;
            entry.lastWasVibeLayout = isVibe;
            return true;
        }

        String getLastSuccessfulWorkMode(String hostId) {
            final String id = normalizeHostId(hostId);
            if (id.isEmpty()) {
                return "";
            }
            final Entry entry = entries.get(id);
            return entry == null ? "" : entry.lastSuccessfulWorkMode;
        }

        boolean wasLastModeVibeLayout(String hostId) {
            final String id = normalizeHostId(hostId);
            if (id.isEmpty()) {
                return false;
            }
            final Entry entry = entries.get(id);
            return entry != null && entry.lastWasVibeLayout;
        }

        boolean removeHost(String hostId) {
            final String id = normalizeHostId(hostId);
            if (id.isEmpty()) {
                return false;
            }
            return entries.remove(id) != null;
        }

        int size() {
            return entries.size();
        }
    }

    private static final List<Option> OPTIONS = Collections.unmodifiableList(Arrays.asList(
        new Option(
            MODE_STAY_HOME,
            "停留在首页",
            "连接后停留在首页，手动选择模式"
        ),
        new Option(
            MODE_EXTEND_DISPLAY,
            "扩展副屏",
            "连接后自动进入扩展副屏"
        ),
        new Option(
            MODE_MIRROR_DISPLAY,
            "镜像主屏",
            "连接后自动进入镜像主屏"
        ),
        new Option(
            MODE_KEYBOARD_TRACKPAD,
            "键盘与触控板",
            "连接后自动进入键盘与触控板"
        ),
        new Option(
            MODE_DRAWING_TABLET,
            "数位板",
            "连接后自动进入数位板"
        ),
        new Option(
            MODE_RESTORE_LAST,
            "恢复上次模式",
            "自动进入上一次实际进入过的工作模式；若尚无有效记录则停留在首页"
        )
    ));

    private static final Option INPUT_SHARE_OPTION = new Option(
        MODE_INPUT_SHARE,
        "键鼠共享",
        "用电脑键鼠操控本设备原生应用（需独立授权与验证）"
    );

    private DefaultConnectModePolicy() {}

    static List<Option> options() {
        return OPTIONS;
    }

    static String normalizeHostId(String rawHostId) {
        if (rawHostId == null) {
            return "";
        }
        return rawHostId.trim();
    }

    static boolean isVibeCodingAlias(String raw) {
        return raw != null && MODE_VIBE_CODING.equals(raw.trim());
    }

    static boolean isWorkMode(String raw) {
        if (raw == null) {
            return false;
        }
        final String trimmed = raw.trim();
        return MODE_EXTEND_DISPLAY.equals(trimmed)
            || MODE_MIRROR_DISPLAY.equals(trimmed)
            || MODE_KEYBOARD_TRACKPAD.equals(trimmed)
            || MODE_DRAWING_TABLET.equals(trimmed)
            || MODE_INPUT_SHARE.equals(trimmed);
    }

    static String normalizePreference(String raw) {
        if (raw == null) {
            return MODE_STAY_HOME;
        }
        final String trimmed = raw.trim();
        if (MODE_INPUT_SHARE.equals(trimmed)) {
            return MODE_INPUT_SHARE;
        }
        for (Option opt : OPTIONS) {
            if (opt.value.equals(trimmed)) {
                return opt.value;
            }
        }
        return MODE_STAY_HOME;
    }

    static String normalizeLastWorkMode(String raw) {
        if (raw == null) {
            return "";
        }
        final String trimmed = raw.trim();
        if (MODE_VIBE_CODING.equals(trimmed)) {
            return MODE_KEYBOARD_TRACKPAD;
        }
        if (isWorkMode(trimmed)) {
            return trimmed;
        }
        return "";
    }

    static Option findOption(String raw) {
        final String normalized = normalizePreference(raw);
        if (MODE_INPUT_SHARE.equals(normalized)) {
            return INPUT_SHARE_OPTION;
        }
        for (Option opt : OPTIONS) {
            if (opt.value.equals(normalized)) {
                return opt;
            }
        }
        return OPTIONS.get(0);
    }

    static String preferenceTitle(String raw) {
        return findOption(raw).title;
    }

    static String workModeTitle(String rawWorkMode) {
        final String normalized = normalizeLastWorkMode(rawWorkMode);
        if (normalized.isEmpty()) {
            return "";
        }
        return findOption(normalized).title;
    }

    static String recommendedQuickAction(boolean isPhone, String rawLastSuccessfulMode) {
        if (isPhone) {
            return "";
        }
        final String last = normalizeLastWorkMode(rawLastSuccessfulMode);
        return last.isEmpty() ? MODE_EXTEND_DISPLAY : last;
    }

    static String recommendedQuickActionTitle(boolean isPhone, String rawLastSuccessfulMode) {
        return workModeTitle(recommendedQuickAction(isPhone, rawLastSuccessfulMode));
    }

    static String summaryText(String rawPreference, String rawLastWorkMode) {
        final Option opt = findOption(rawPreference);
        if (MODE_RESTORE_LAST.equals(opt.value)) {
            final String lastTitle = workModeTitle(rawLastWorkMode);
            if (!lastTitle.isEmpty()) {
                return "恢复上次模式 · 当前记忆：" + lastTitle;
            }
            return "恢复上次模式 · 暂无记录，将停留在首页";
        }
        return opt.subtitle;
    }

    static String diagnosticPreferenceLabel(String rawPreference) {
        final Option opt = findOption(rawPreference);
        return opt.title + " (" + opt.value + ")";
    }

    static String diagnosticLastWorkModeLabel(String rawLastWorkMode) {
        final String normalized = normalizeLastWorkMode(rawLastWorkMode);
        if (normalized.isEmpty()) {
            return "暂无记录";
        }
        return workModeTitle(normalized) + " (" + normalized + ")";
    }

    /**
     * Stateful one-shot per-session gate preventing bounce-back when the user
     * returns to HOME within an active session, and avoiding interrupting any
     * non-HOME page when a session becomes ready.
     */
    static final class SessionController {
        private boolean wasConnected = false;
        private boolean autoEnterConsumedForSession = false;

        boolean wasConnected() {
            return wasConnected;
        }

        boolean isAutoEnterConsumedForSession() {
            return autoEnterConsumedForSession;
        }

        void resetSession() {
            wasConnected = false;
            autoEnterConsumedForSession = false;
        }

        void markActiveSessionConsumed() {
            wasConnected = true;
            autoEnterConsumedForSession = true;
        }

        void markConsumedForCurrentSession() {
            markActiveSessionConsumed();
        }

        Decision evaluate(
                boolean connected,
                boolean sessionReady,
                boolean frameReady,
                boolean isOnHomePage,
                String rawPreference,
                String rawLastWorkMode,
                boolean hostSupportsMirrorDisplay,
                boolean hostSupportsStylusPen,
                boolean isPhone) {
            return evaluate(
                connected,
                sessionReady,
                frameReady,
                isOnHomePage,
                rawPreference,
                rawLastWorkMode,
                hostSupportsMirrorDisplay,
                hostSupportsStylusPen,
                isPhone,
                false,
                false,
                false,
                null,
                "");
        }

        Decision evaluate(
                boolean connected,
                boolean sessionReady,
                boolean frameReady,
                boolean isOnHomePage,
                String rawPreference,
                String rawLastWorkMode,
                boolean hostSupportsMirrorDisplay,
                boolean hostSupportsStylusPen,
                boolean isPhone,
                boolean inputShareConsentGranted,
                boolean inputShareAoaHidVerified,
                boolean lastWasVibeLayout,
                PendingTaskIntent pendingIntent,
                String currentHostId) {
            if (!connected) {
                wasConnected = false;
                autoEnterConsumedForSession = false;
                return Decision.none();
            }

            wasConnected = true;

            final boolean intentMatchesHost = pendingIntent != null
                && (pendingIntent.hostId.isEmpty() || pendingIntent.matchesHost(currentHostId));
            final boolean hasExplicitClick = intentMatchesHost && pendingIntent.explicitUserClick;

            if (intentMatchesHost && pendingIntent.createdBeforeRestart) {
                if (!sessionReady) {
                    return Decision.none();
                }
                final RestartRecoveryState recovery = pendingIntent.consumeAfterRestart();
                autoEnterConsumedForSession = true;
                return Decision.stayHomeForReview(
                    recovery.pendingIntent.resolvedWorkMode(),
                    recovery.noticeMessage,
                    recovery.openVibeLayout);
            }

            final String target;
            final boolean wantVibe;
            if (hasExplicitClick) {
                if (!sessionReady) {
                    return Decision.none();
                }
                target = pendingIntent.resolvedWorkMode();
                wantVibe = pendingIntent.isVibeCodingLayout();
                if (target.isEmpty()) {
                    return Decision.none();
                }
            } else {
                if (autoEnterConsumedForSession) {
                    return Decision.none();
                }

                if (!sessionReady) {
                    return Decision.none();
                }

                if (!isOnHomePage) {
                    autoEnterConsumedForSession = true;
                    return Decision.none();
                }

                final String pref = normalizePreference(rawPreference);
                if (MODE_STAY_HOME.equals(pref)) {
                    autoEnterConsumedForSession = true;
                    return Decision.none();
                }

                if (MODE_RESTORE_LAST.equals(pref)) {
                    wantVibe = lastWasVibeLayout || isVibeCodingAlias(rawLastWorkMode);
                    final String normalizedLast = normalizeLastWorkMode(rawLastWorkMode);
                    target = (wantVibe && normalizedLast.isEmpty())
                        ? MODE_KEYBOARD_TRACKPAD
                        : normalizedLast;
                } else {
                    wantVibe = false;
                    target = pref;
                }
                if (target.isEmpty()) {
                    autoEnterConsumedForSession = true;
                    return Decision.none();
                }
            }

            if (MODE_MIRROR_DISPLAY.equals(target) && !hostSupportsMirrorDisplay) {
                autoEnterConsumedForSession = true;
                return Decision.stayHomeWithNotice(NOTICE_MIRROR_UNSUPPORTED);
            }

            if (MODE_DRAWING_TABLET.equals(target)) {
                if (isPhone) {
                    autoEnterConsumedForSession = true;
                    return Decision.stayHomeWithNotice(NOTICE_DRAWING_TABLET_PHONE_UNSUPPORTED);
                }
                if (!hostSupportsStylusPen) {
                    autoEnterConsumedForSession = true;
                    return Decision.stayHomeWithNotice(NOTICE_DRAWING_TABLET_HOST_UNSUPPORTED);
                }
            }

            if (MODE_INPUT_SHARE.equals(target)) {
                if (!hasExplicitClick || !inputShareConsentGranted || !inputShareAoaHidVerified) {
                    autoEnterConsumedForSession = true;
                    return Decision.stayHomeWithNotice(NOTICE_INPUT_SHARE_REQUIRES_CONSENT);
                }
            }

            if (MODE_EXTEND_DISPLAY.equals(target) && !frameReady) {
                return Decision.none();
            }

            autoEnterConsumedForSession = true;
            if (MODE_KEYBOARD_TRACKPAD.equals(target) && wantVibe) {
                return Decision.enterVibeCoding();
            }
            return Decision.enterMode(target);
        }
    }
}
