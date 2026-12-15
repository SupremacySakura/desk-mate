package dev.deskmate.client;

import java.util.Arrays;
import java.util.Collections;
import java.util.List;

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
    static final String MODE_RESTORE_LAST = "restore_last";

    static final String NOTICE_MIRROR_UNSUPPORTED =
        "当前电脑端不支持镜像主屏，已停留在首页";
    static final String NOTICE_DRAWING_TABLET_PHONE_UNSUPPORTED =
        "当前设备为手机形态，不支持数位板模式，已停留在首页";
    static final String NOTICE_DRAWING_TABLET_HOST_UNSUPPORTED =
        "当前电脑端不支持数位板模式，已停留在首页";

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

        private Decision(Action action, String targetWorkMode, String noticeMessage) {
            this.action = action;
            this.targetWorkMode = targetWorkMode;
            this.noticeMessage = noticeMessage;
        }

        static Decision none() {
            return new Decision(Action.NONE, "", "");
        }

        static Decision enterMode(String targetWorkMode) {
            return new Decision(Action.ENTER_MODE, targetWorkMode, "");
        }

        static Decision stayHomeWithNotice(String noticeMessage) {
            return new Decision(Action.STAY_HOME_WITH_NOTICE, "", noticeMessage);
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

    private DefaultConnectModePolicy() {}

    static List<Option> options() {
        return OPTIONS;
    }

    static String normalizePreference(String raw) {
        if (raw == null) {
            return MODE_STAY_HOME;
        }
        final String trimmed = raw.trim();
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
        if (MODE_EXTEND_DISPLAY.equals(trimmed)
                || MODE_MIRROR_DISPLAY.equals(trimmed)
                || MODE_KEYBOARD_TRACKPAD.equals(trimmed)
                || MODE_DRAWING_TABLET.equals(trimmed)) {
            return trimmed;
        }
        return "";
    }

    static Option findOption(String raw) {
        final String normalized = normalizePreference(raw);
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
            if (!connected) {
                wasConnected = false;
                autoEnterConsumedForSession = false;
                return Decision.none();
            }

            wasConnected = true;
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

            final String target = MODE_RESTORE_LAST.equals(pref)
                ? normalizeLastWorkMode(rawLastWorkMode)
                : pref;
            if (target.isEmpty()) {
                autoEnterConsumedForSession = true;
                return Decision.none();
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

            if (MODE_EXTEND_DISPLAY.equals(target) && !frameReady) {
                return Decision.none();
            }

            autoEnterConsumedForSession = true;
            return Decision.enterMode(target);
        }
    }
}
