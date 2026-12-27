package dev.deskmate.client;

import java.util.LinkedHashMap;
import java.util.Map;

/**
 * Pure Java state machine and independent trusted-host allow-list for
 * Mode 5 (Input Share / 键鼠共享) consent, revocation, background persistent
 * stop banner, and capability gating (PRD v2.5.0 Sections 5.1, 5.2, H02-H04).
 *
 * Strictly zero Android SDK imports so it compiles and tests on host JDK 17.
 */
final class InputShareConsentState {
    enum Phase {
        IDLE,
        UNSUPPORTED_COMBINATION,
        PROMPTING_CONSENT,
        STANDBY_READY,
        ACTIVELY_CONTROLLING,
        REVOKED_OR_STOPPED
    }

    enum ConsentChoice {
        DENY,
        ALLOW_ONCE,
        ALLOW_ALWAYS
    }

    enum StopReason {
        NONE,
        USER_TAPPED_STOP,
        USER_REVOKED_TRUST,
        SCREEN_LOCKED,
        MODE_EXITED,
        TRANSPORT_DISCONNECTED,
        CONSENT_TIMED_OUT,
        CONSENT_CANCELLED,
        HOST_UNVERIFIED_COMBINATION
    }

    // Exact PRD 5.2 user-facing Chinese labels.
    static final String SCOPE_EXPLANATION =
        "允许此电脑使用键盘和鼠标操控本设备上的第三方应用";
    static final String STOP_EXPLANATION =
        "退到后台仍可通过常驻状态栏或桌伴随时停止，也可在电脑端按紧急快捷键取回";

    static final String CHOICE_LABEL_ALLOW_ONCE = "仅本次允许";
    static final String CHOICE_LABEL_ALLOW_ALWAYS = "始终允许这台电脑";
    static final String CHOICE_LABEL_DENY = "拒绝控制";

    static final String STATUS_STANDBY_READY = "已就绪，按快捷键控制此平板";
    static final String STATUS_ACTIVELY_CONTROLLING = "正在被电脑控制 · 点击停止";
    static final String STOP_BUTTON_LABEL = "停止键鼠共享";

    static final String UNSUPPORTED_COMBINATION_EXPLANATION =
        "当前设备与电脑组合尚未验证支持 AOA HID 键鼠共享，已保留扩展副屏、镜像主屏、键盘与触控板、数位板四项原有模式";
    static final String WEAK_IDENTITY_EXPLANATION =
        "无法核验稳定可信电脑身份（仅有名称、序列号或临时 USB 标识），仅支持「仅本次允许」";

    static final ConsentChoice DEFAULT_PROMPT_CHOICE = ConsentChoice.ALLOW_ONCE;

    private InputShareConsentState() {}

    static String normalizeText(String raw) {
        return raw == null ? "" : raw.trim();
    }

    static String choiceLabel(ConsentChoice choice) {
        if (choice == ConsentChoice.ALLOW_ONCE) {
            return CHOICE_LABEL_ALLOW_ONCE;
        }
        if (choice == ConsentChoice.ALLOW_ALWAYS) {
            return CHOICE_LABEL_ALLOW_ALWAYS;
        }
        return CHOICE_LABEL_DENY;
    }

    /**
     * Independent trusted host allow-list strictly separate from regular pairing
     * storage and per-host mode preferences.
     *
     * Bound ONLY to a non-empty verified {@code hostIdentityHash}. Two hosts with
     * the exact same display name but different identity hashes never share trust.
     */
    static final class TrustedHostAllowList {
        private final Map<String, String> trustedDisplayNamesByHash = new LinkedHashMap<>();

        boolean grantAlways(
                String hostIdentityHash, String hostDisplayName, boolean verifiedStable) {
            if (!verifiedStable) {
                return false;
            }
            final String hash = normalizeText(hostIdentityHash);
            if (hash.isEmpty()) {
                return false;
            }
            trustedDisplayNamesByHash.put(hash, normalizeText(hostDisplayName));
            return true;
        }

        boolean isTrusted(String hostIdentityHash, boolean verifiedStable) {
            if (!verifiedStable) {
                return false;
            }
            final String hash = normalizeText(hostIdentityHash);
            if (hash.isEmpty()) {
                return false;
            }
            return trustedDisplayNamesByHash.containsKey(hash);
        }

        boolean revoke(String hostIdentityHash) {
            final String hash = normalizeText(hostIdentityHash);
            if (hash.isEmpty()) {
                return false;
            }
            return trustedDisplayNamesByHash.remove(hash) != null;
        }

        String getHostDisplayName(String hostIdentityHash) {
            final String hash = normalizeText(hostIdentityHash);
            if (hash.isEmpty()) {
                return "";
            }
            final String name = trustedDisplayNamesByHash.get(hash);
            return name == null ? "" : name;
        }

        int size() {
            return trustedDisplayNamesByHash.size();
        }

        void clear() {
            trustedDisplayNamesByHash.clear();
        }
    }

    /**
     * Per-client lifecycle controller enforcing explicit consent, independent
     * trust allow-list checks, monotonic authGeneration fencing, background
     * persistent stop banner requirement, and immediate revocation/stop.
     */
    static final class InputShareConsentController {
        private final TrustedHostAllowList allowList;
        private Phase phase = Phase.IDLE;
        private StopReason stopReason = StopReason.NONE;

        private String hostDisplayName = "";
        private String hostIdentityHash = "";
        private boolean hostIdentityVerifiedStable = false;
        private boolean aoaHidVerified = false;
        private long sessionGen = 0L;

        private long nextAuthGeneration = 0L;
        private long activeAuthGeneration = 0L;

        private boolean allowAlwaysOptionEnabled = false;
        private ConsentChoice defaultChoice = DEFAULT_PROMPT_CHOICE;
        private ConsentChoice lastEffectiveChoice = ConsentChoice.DENY;
        private boolean persistedLongTerm = false;
        private boolean trustedHostRecognized = false;
        private boolean preservesOtherFourModes = true;
        private boolean mustSendStopControl = false;
        private boolean appInBackground = false;

        private long lastEventAtMs = 0L;
        private long promptOpenedAtMs = 0L;
        private String explanation = "";

        InputShareConsentController() {
            this(new TrustedHostAllowList());
        }

        InputShareConsentController(TrustedHostAllowList allowList) {
            this.allowList = allowList == null ? new TrustedHostAllowList() : allowList;
        }

        TrustedHostAllowList getAllowList() {
            return allowList;
        }

        Phase getPhase() {
            return phase;
        }

        StopReason getStopReason() {
            return stopReason;
        }

        String getHostDisplayName() {
            return hostDisplayName;
        }

        String getHostIdentityHash() {
            return hostIdentityHash;
        }

        boolean isHostIdentityVerifiedStable() {
            return hostIdentityVerifiedStable;
        }

        boolean isAoaHidVerified() {
            return aoaHidVerified;
        }

        long getSessionGen() {
            return sessionGen;
        }

        long getAuthGeneration() {
            return activeAuthGeneration;
        }

        long getIssuedAuthCount() {
            return nextAuthGeneration;
        }

        boolean isAllowAlwaysOptionEnabled() {
            return allowAlwaysOptionEnabled;
        }

        ConsentChoice getDefaultChoice() {
            return defaultChoice;
        }

        ConsentChoice getLastEffectiveChoice() {
            return lastEffectiveChoice;
        }

        boolean wasPersistedLongTerm() {
            return persistedLongTerm;
        }

        boolean isTrustedHostRecognized() {
            return trustedHostRecognized;
        }

        boolean preservesOtherFourModes() {
            return preservesOtherFourModes;
        }

        boolean isMustSendStopControl() {
            return mustSendStopControl;
        }

        boolean isAppInBackground() {
            return appInBackground;
        }

        long getLastEventAtMs() {
            return lastEventAtMs;
        }

        long getPromptOpenedAtMs() {
            return promptOpenedAtMs;
        }

        String getExplanation() {
            return explanation;
        }

        boolean isAuthorized() {
            return activeAuthGeneration > 0L
                && (phase == Phase.STANDBY_READY || phase == Phase.ACTIVELY_CONTROLLING);
        }

        boolean isActivelyControlling() {
            return activeAuthGeneration > 0L && phase == Phase.ACTIVELY_CONTROLLING;
        }

        boolean isPersistentStopBannerRequired() {
            return phase == Phase.STANDBY_READY || phase == Phase.ACTIVELY_CONTROLLING;
        }

        String statusLabel() {
            if (phase == Phase.STANDBY_READY) {
                return STATUS_STANDBY_READY;
            }
            if (phase == Phase.ACTIVELY_CONTROLLING) {
                return STATUS_ACTIVELY_CONTROLLING;
            }
            if (phase == Phase.PROMPTING_CONSENT) {
                return SCOPE_EXPLANATION;
            }
            if (phase == Phase.UNSUPPORTED_COMBINATION) {
                return UNSUPPORTED_COMBINATION_EXPLANATION;
            }
            if (phase == Phase.REVOKED_OR_STOPPED) {
                return explanation.isEmpty() ? STOP_BUTTON_LABEL : explanation;
            }
            return "";
        }

        Phase requestEntry(
                String hostDisplayName,
                String hostIdentityHash,
                boolean hostIdentityVerifiedStable,
                boolean aoaHidVerified,
                long sessionGen,
                long nowMs) {
            this.hostDisplayName = normalizeText(hostDisplayName);
            this.hostIdentityHash = normalizeText(hostIdentityHash);
            this.hostIdentityVerifiedStable = hostIdentityVerifiedStable;
            this.aoaHidVerified = aoaHidVerified;
            this.sessionGen = sessionGen;
            this.lastEventAtMs = nowMs;

            // Any new entry request invalidates prior authGeneration and never auto-activates.
            this.activeAuthGeneration = 0L;
            this.persistedLongTerm = false;
            this.lastEffectiveChoice = ConsentChoice.DENY;
            this.preservesOtherFourModes = true;
            this.mustSendStopControl = false;

            if (!aoaHidVerified) {
                this.phase = Phase.UNSUPPORTED_COMBINATION;
                this.stopReason = StopReason.HOST_UNVERIFIED_COMBINATION;
                this.allowAlwaysOptionEnabled = false;
                this.defaultChoice = DEFAULT_PROMPT_CHOICE;
                this.trustedHostRecognized = false;
                this.explanation = UNSUPPORTED_COMBINATION_EXPLANATION;
                return this.phase;
            }

            final boolean stableIdentity =
                hostIdentityVerifiedStable && !this.hostIdentityHash.isEmpty();
            this.trustedHostRecognized =
                allowList.isTrusted(this.hostIdentityHash, stableIdentity);
            this.phase = Phase.PROMPTING_CONSENT;
            this.stopReason = StopReason.NONE;
            this.allowAlwaysOptionEnabled = stableIdentity;
            this.defaultChoice = DEFAULT_PROMPT_CHOICE;
            this.promptOpenedAtMs = nowMs;
            this.explanation = stableIdentity ? SCOPE_EXPLANATION : WEAK_IDENTITY_EXPLANATION;
            return this.phase;
        }

        Phase respondToPrompt(ConsentChoice choice, long nowMs) {
            if (phase != Phase.PROMPTING_CONSENT) {
                return phase;
            }
            lastEventAtMs = nowMs;

            if (choice == null || choice == ConsentChoice.DENY) {
                activeAuthGeneration = 0L;
                persistedLongTerm = false;
                lastEffectiveChoice = ConsentChoice.DENY;
                phase = Phase.REVOKED_OR_STOPPED;
                stopReason = StopReason.CONSENT_CANCELLED;
                mustSendStopControl = false;
                explanation = "已拒绝控制请求";
                return phase;
            }

            if (choice == ConsentChoice.ALLOW_ONCE) {
                activeAuthGeneration = ++nextAuthGeneration;
                persistedLongTerm = false;
                lastEffectiveChoice = ConsentChoice.ALLOW_ONCE;
                phase = Phase.STANDBY_READY;
                stopReason = StopReason.NONE;
                mustSendStopControl = false;
                explanation = STATUS_STANDBY_READY;
                return phase;
            }

            // ALLOW_ALWAYS: persist ONLY when identity is verified stable and hash non-empty.
            final boolean persisted = allowList.grantAlways(
                hostIdentityHash, hostDisplayName, hostIdentityVerifiedStable);
            activeAuthGeneration = ++nextAuthGeneration;
            phase = Phase.STANDBY_READY;
            stopReason = StopReason.NONE;
            mustSendStopControl = false;
            if (persisted) {
                persistedLongTerm = true;
                trustedHostRecognized = true;
                lastEffectiveChoice = ConsentChoice.ALLOW_ALWAYS;
                explanation = STATUS_STANDBY_READY;
            } else {
                // Safe downgrade to ALLOW_ONCE for unverified/weak host identity.
                persistedLongTerm = false;
                trustedHostRecognized = false;
                lastEffectiveChoice = ConsentChoice.ALLOW_ONCE;
                explanation = WEAK_IDENTITY_EXPLANATION;
            }
            return phase;
        }

        Phase onPromptTimeout(long nowMs) {
            if (phase != Phase.PROMPTING_CONSENT) {
                return phase;
            }
            lastEventAtMs = nowMs;
            activeAuthGeneration = 0L;
            persistedLongTerm = false;
            lastEffectiveChoice = ConsentChoice.DENY;
            phase = Phase.REVOKED_OR_STOPPED;
            stopReason = StopReason.CONSENT_TIMED_OUT;
            mustSendStopControl = false;
            explanation = "授权请求已超时，未授予控制权";
            return phase;
        }

        Phase onPromptDismissed() {
            if (phase != Phase.PROMPTING_CONSENT) {
                return phase;
            }
            activeAuthGeneration = 0L;
            persistedLongTerm = false;
            lastEffectiveChoice = ConsentChoice.DENY;
            phase = Phase.REVOKED_OR_STOPPED;
            stopReason = StopReason.CONSENT_CANCELLED;
            mustSendStopControl = false;
            explanation = "已取消授权请求，未授予控制权";
            return phase;
        }

        boolean onHostFocusEntered(long authGeneration) {
            if (phase != Phase.STANDBY_READY && phase != Phase.ACTIVELY_CONTROLLING) {
                return false;
            }
            if (authGeneration <= 0L || authGeneration != activeAuthGeneration) {
                return false;
            }
            phase = Phase.ACTIVELY_CONTROLLING;
            explanation = STATUS_ACTIVELY_CONTROLLING;
            return true;
        }

        boolean onHostFocusLeft(long authGeneration) {
            if (phase != Phase.STANDBY_READY && phase != Phase.ACTIVELY_CONTROLLING) {
                return false;
            }
            if (authGeneration <= 0L || authGeneration != activeAuthGeneration) {
                return false;
            }
            phase = Phase.STANDBY_READY;
            explanation = STATUS_STANDBY_READY;
            return true;
        }

        void onUserTapStop() {
            invalidateAndStop(StopReason.USER_TAPPED_STOP, "已停止键鼠共享，控制权已归还电脑");
        }

        boolean onRevokeHost(String targetHostIdentityHash) {
            final String hash = normalizeText(targetHostIdentityHash);
            final boolean removed = allowList.revoke(hash);
            final boolean matchesCurrent =
                !hash.isEmpty() && hash.equals(this.hostIdentityHash);
            if (matchesCurrent) {
                trustedHostRecognized = false;
                invalidateAndStop(
                    StopReason.USER_REVOKED_TRUST, "已撤销该电脑的长期授权并停止键鼠共享");
            }
            return removed || matchesCurrent;
        }

        void onScreenLocked() {
            invalidateAndStop(StopReason.SCREEN_LOCKED, "屏幕已锁定，已立即停止键鼠共享");
        }

        void onExitMode() {
            invalidateAndStop(StopReason.MODE_EXITED, "已退出键鼠共享模式");
        }

        void onTransportDisconnected() {
            invalidateAndStop(StopReason.TRANSPORT_DISCONNECTED, "连接已断开，键鼠共享已自动失效");
        }

        void onAppMovedToBackground() {
            appInBackground = true;
        }

        void onAppReturnedToForeground() {
            appInBackground = false;
        }

        void acknowledgeStopControlSent() {
            mustSendStopControl = false;
        }

        private void invalidateAndStop(StopReason reason, String reasonText) {
            activeAuthGeneration = 0L;
            persistedLongTerm = false;
            phase = Phase.REVOKED_OR_STOPPED;
            stopReason = reason;
            mustSendStopControl = true;
            explanation = reasonText;
        }
    }
}
