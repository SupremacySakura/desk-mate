package dev.deskmate.client;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/**
 * Pure-Java workspace model for DeskMate v2.5.0 mobile clients (isomorphic with HarmonyOS):
 * - T21: Unified 5 work mode dictionary & legacy alias resolution
 * - T31: Vibe Coding quick entry (layout inside keyboard_trackpad, NOT a 6th mode)
 * - T17: Phone vs tablet default order, custom reorder, persistence, and reset
 * - T16: Merged home computer card state machine, multi-host guard, and settings return tracker
 * - T22: 6 canonical settings groups & item-level search with legacy/tech/diagnostic aliases
 * - T30: Streamlined full-screen HUD action bar, More drawer capability filter, mandatory safety badges
 * - T33/T34: Reduced motion gating and Unicode-safe display title clamping
 *
 * Zero Android SDK imports so it compiles and tests directly on host JDK 17.
 */
final class MobileWorkspaceModel {
    // ---- T21 Work Mode IDs ----
    static final String MODE_EXTEND_DISPLAY = "extend_display";
    static final String MODE_MIRROR_DISPLAY = "mirror_display";
    static final String MODE_INPUT_SHARE = "input_share";
    static final String MODE_DRAWING_TABLET = "drawing_tablet";
    static final String MODE_KEYBOARD_TRACKPAD = "keyboard_trackpad";

    // ---- T31 Quick Entry ID (NOT a 6th work mode) ----
    static final String ENTRY_VIBE_CODING = "vibe_coding";
    static final String VIBE_CODING_TITLE = "Vibe Coding";
    static final String VIBE_CODING_VOICE_UNAVAILABLE_NOTICE =
        "麦克风不可用，语音对讲暂不可用；热键与指令仍可正常使用";
    static final String VIBE_CODING_RESTART_NOTICE =
        "已恢复 Vibe Coding 布局，不会自动恢复录音、锁定对讲或发送消息";

    private static final String ORDER_SERIAL_PREFIX = "v1|";

    @FunctionalInterface
    interface RustJsonInvoker {
        String invoke(String op, String reqJson);
    }

    private static volatile RustJsonInvoker rustJsonInvoker;

    static void setRustJsonInvoker(RustJsonInvoker invoker) {
        rustJsonInvoker = invoker;
    }

    private MobileWorkspaceModel() {}

    // =========================================================================
    // T21: Unified 5 Work Mode Dictionary
    // =========================================================================

    static final class WorkModeSpec {
        final String id;
        final String title;
        final String directionSubtitle;
        final String hostResource;
        final List<String> legacyAliases;
        final boolean hiddenOnPhone;
        final boolean carriesVideo;

        WorkModeSpec(String id,
                     String title,
                     String directionSubtitle,
                     String hostResource,
                     List<String> legacyAliases,
                     boolean hiddenOnPhone,
                     boolean carriesVideo) {
            this.id = id;
            this.title = title;
            this.directionSubtitle = directionSubtitle;
            this.hostResource = hostResource;
            this.legacyAliases = Collections.unmodifiableList(new ArrayList<>(legacyAliases));
            this.hiddenOnPhone = hiddenOnPhone;
            this.carriesVideo = carriesVideo;
        }
    }

    private static final List<WorkModeSpec> CANONICAL_WORK_MODES = Collections.unmodifiableList(
        Arrays.asList(
            new WorkModeSpec(
                MODE_EXTEND_DISPLAY,
                "扩展副屏",
                "把平板变成电脑的第二块屏幕",
                "独立虚拟显示目标与视频",
                Arrays.asList("扩展", "副屏", "扩展模式"),
                false,
                true),
            new WorkModeSpec(
                MODE_MIRROR_DISPLAY,
                "镜像主屏",
                "同步显示电脑屏幕",
                "选定的物理源与视频",
                Arrays.asList("镜像", "镜像模式"),
                false,
                true),
            new WorkModeSpec(
                MODE_INPUT_SHARE,
                "键鼠共享",
                "用电脑键鼠操控平板",
                "独立授权的键鼠转发与取回",
                Arrays.asList("共享键鼠", "电脑控平板"),
                false,
                false),
            new WorkModeSpec(
                MODE_DRAWING_TABLET,
                "数位板",
                "在平板上用笔，在电脑上看画面",
                "映射目标与笔输入，无视频",
                Arrays.asList("数位屏画板", "绘板", "画板"),
                true,
                false),
            new WorkModeSpec(
                MODE_KEYBOARD_TRACKPAD,
                "键盘与触控板",
                "用手机或平板操控电脑",
                "电脑输入接收，通常无视频",
                Arrays.asList("无线触控板", "触控板", "键盘模式"),
                false,
                false)));

    private static final Map<String, WorkModeSpec> WORK_MODE_BY_ID;

    static {
        final Map<String, WorkModeSpec> map = new LinkedHashMap<>();
        for (WorkModeSpec spec : CANONICAL_WORK_MODES) {
            map.put(spec.id, spec);
        }
        WORK_MODE_BY_ID = Collections.unmodifiableMap(map);
    }

    static List<WorkModeSpec> workModes() {
        return CANONICAL_WORK_MODES;
    }

    static List<WorkModeSpec> visibleWorkModes(boolean isPhone) {
        final List<WorkModeSpec> out = new ArrayList<>(CANONICAL_WORK_MODES.size());
        for (WorkModeSpec spec : CANONICAL_WORK_MODES) {
            if (isPhone && spec.hiddenOnPhone) {
                continue;
            }
            out.add(spec);
        }
        return Collections.unmodifiableList(out);
    }

    static WorkModeSpec findWorkMode(String modeId) {
        if (modeId == null) {
            return null;
        }
        return WORK_MODE_BY_ID.get(modeId.trim());
    }

    static WorkModeSpec resolveWorkModeByNameOrAlias(String raw) {
        if (raw == null) {
            return null;
        }
        final String needle = raw.trim();
        if (needle.isEmpty() || isForbiddenShortLabel(needle)) {
            return null;
        }
        final WorkModeSpec byId = WORK_MODE_BY_ID.get(needle);
        if (byId != null) {
            return byId;
        }
        final String lower = needle.toLowerCase(Locale.ROOT);
        for (WorkModeSpec spec : CANONICAL_WORK_MODES) {
            if (spec.title.toLowerCase(Locale.ROOT).equals(lower)) {
                return spec;
            }
            for (String alias : spec.legacyAliases) {
                if (alias.toLowerCase(Locale.ROOT).equals(lower)) {
                    return spec;
                }
            }
        }
        return null;
    }

    static List<WorkModeSpec> searchWorkModes(String query, boolean isPhone) {
        if (query == null) {
            return Collections.emptyList();
        }
        final String needle = query.trim().toLowerCase(Locale.ROOT);
        if (needle.isEmpty()) {
            return Collections.emptyList();
        }
        final RustJsonInvoker invoker = rustJsonInvoker;
        if (invoker != null) {
            final StringBuilder req = new StringBuilder(64);
            req.append("{\"query\":");
            appendJsonString(req, query);
            req.append(",\"isPhone\":").append(isPhone ? "true" : "false").append('}');
            final String resp = invoker.invoke("mobile_workspace.search_work_modes", req.toString());
            final List<WorkModeSpec> rustModes = parseSearchWorkModesResponse(resp);
            if (rustModes != null) {
                return rustModes;
            }
        }
        final List<WorkModeSpec> out = new ArrayList<>();
        for (WorkModeSpec spec : CANONICAL_WORK_MODES) {
            if (isPhone && spec.hiddenOnPhone) {
                continue;
            }
            boolean matched = spec.title.toLowerCase(Locale.ROOT).contains(needle)
                || spec.directionSubtitle.toLowerCase(Locale.ROOT).contains(needle)
                || spec.id.toLowerCase(Locale.ROOT).contains(needle);
            if (!matched) {
                for (String alias : spec.legacyAliases) {
                    if (alias.toLowerCase(Locale.ROOT).contains(needle)) {
                        matched = true;
                        break;
                    }
                }
            }
            if (matched) {
                out.add(spec);
            }
        }
        return Collections.unmodifiableList(out);
    }

    static String workModeTitle(String modeId) {
        final WorkModeSpec spec = findWorkMode(modeId);
        return spec != null ? spec.title : "";
    }

    static String workModeDirectionSubtitle(String modeId) {
        final WorkModeSpec spec = findWorkMode(modeId);
        return spec != null ? spec.directionSubtitle : "";
    }

    static boolean isForbiddenShortLabel(String label) {
        return label != null && "键鼠".equals(label.trim());
    }

    // =========================================================================
    // T31: Vibe Coding Quick Entry (inside keyboard_trackpad, NOT a 6th mode)
    // =========================================================================

    enum VibePttState {
        IDLE,
        HOLDING,
        LOCKED,
        CANCELLED,
        COMPLETED
    }

    static final class VibeLaunchState {
        final String entryId = ENTRY_VIBE_CODING;
        final String title = VIBE_CODING_TITLE;
        final String targetWorkModeId = MODE_KEYBOARD_TRACKPAD;
        final String layoutId = ENTRY_VIBE_CODING;
        final boolean isSixthWorkMode = false;
        final String orientationLayout;
        final boolean voiceAvailable;
        final String voiceNotice;
        final boolean hotkeysUsable = true;
        final boolean macrosUsable = true;
        final boolean autoStartedRecording = false;
        final boolean autoSentMessage = false;

        VibeLaunchState(boolean isPhone, boolean micAvailable) {
            this.orientationLayout = isPhone ? "portrait_single_hand" : "landscape_dual_pane";
            this.voiceAvailable = micAvailable;
            this.voiceNotice = micAvailable ? "" : VIBE_CODING_VOICE_UNAVAILABLE_NOTICE;
        }
    }

    static final class VibeCodingSession {
        private VibePttState pttState = VibePttState.IDLE;
        private boolean micAvailable;
        private boolean activeMicUplink;
        private boolean micRouteRestored = true;
        private boolean pendingSend;

        VibeCodingSession(boolean micAvailable) {
            this.micAvailable = micAvailable;
        }

        VibeLaunchState openEntry(boolean isPhone) {
            // Never auto-start recording or sending on quick entry.
            this.pttState = VibePttState.IDLE;
            this.activeMicUplink = false;
            this.pendingSend = false;
            return new VibeLaunchState(isPhone, micAvailable);
        }

        void setMicAvailable(boolean available) {
            this.micAvailable = available;
            if (!available && (pttState == VibePttState.HOLDING || pttState == VibePttState.LOCKED)) {
                pttState = VibePttState.CANCELLED;
                activeMicUplink = false;
                pendingSend = false;
                micRouteRestored = true;
            }
        }

        boolean startHold() {
            if (!micAvailable) {
                return false;
            }
            pttState = VibePttState.HOLDING;
            activeMicUplink = true;
            micRouteRestored = false;
            pendingSend = false;
            return true;
        }

        boolean lockRecording() {
            if (pttState != VibePttState.HOLDING) {
                return false;
            }
            pttState = VibePttState.LOCKED;
            activeMicUplink = true;
            micRouteRestored = false;
            return true;
        }

        void cancelHold() {
            pttState = VibePttState.CANCELLED;
            activeMicUplink = false;
            pendingSend = false;
            micRouteRestored = true;
        }

        void completeRecording(boolean sendImmediately) {
            if (pttState != VibePttState.HOLDING && pttState != VibePttState.LOCKED) {
                return;
            }
            pttState = VibePttState.COMPLETED;
            activeMicUplink = false;
            pendingSend = sendImmediately;
            micRouteRestored = true;
        }

        void onDisconnect() {
            pttState = VibePttState.IDLE;
            activeMicUplink = false;
            pendingSend = false;
            micRouteRestored = true;
        }

        VibeLaunchState restoreLayoutAfterRestart(boolean isPhone) {
            // Never auto-restore speaking, lock, or unfinished send after restart.
            pttState = VibePttState.IDLE;
            activeMicUplink = false;
            pendingSend = false;
            micRouteRestored = true;
            return new VibeLaunchState(isPhone, micAvailable);
        }

        VibePttState pttState() {
            return pttState;
        }

        boolean isActiveMicUplink() {
            return activeMicUplink;
        }

        boolean isMicRouteRestored() {
            return micRouteRestored;
        }

        boolean isPendingSend() {
            return pendingSend;
        }
    }

    // =========================================================================
    // T17: Phone vs Tablet Default Order, Custom Reorder & Reset
    // =========================================================================

    private static final List<String> TABLET_DEFAULT_ORDER = Collections.unmodifiableList(
        Arrays.asList(
            MODE_EXTEND_DISPLAY,
            MODE_MIRROR_DISPLAY,
            MODE_INPUT_SHARE,
            MODE_DRAWING_TABLET,
            MODE_KEYBOARD_TRACKPAD));

    private static final List<String> PHONE_DEFAULT_ORDER = Collections.unmodifiableList(
        Arrays.asList(
            MODE_KEYBOARD_TRACKPAD,
            ENTRY_VIBE_CODING,
            MODE_MIRROR_DISPLAY,
            MODE_EXTEND_DISPLAY,
            MODE_INPUT_SHARE));

    static List<String> defaultModeOrder(boolean isPhone) {
        return isPhone ? PHONE_DEFAULT_ORDER : TABLET_DEFAULT_ORDER;
    }

    static String recommendedFirstLaunchMode(boolean isPhone) {
        // Tablet recommends 1-tap extend; phone opens mode picker (no forced mode).
        return isPhone ? "" : MODE_EXTEND_DISPLAY;
    }

    static final class ModeOrderEntry {
        final String id;
        final String title;
        final boolean available;
        final boolean quickEntry;

        ModeOrderEntry(String id, String title, boolean available, boolean quickEntry) {
            this.id = id;
            this.title = title;
            this.available = available;
            this.quickEntry = quickEntry;
        }
    }

    static final class ModeOrderController {
        private boolean isPhone;
        private boolean userCustomized;
        private boolean gridLayout = true;
        private final List<String> order = new ArrayList<>();
        private final Map<String, Integer> usageCounts = new HashMap<>();

        ModeOrderController(boolean isPhone) {
            resetToDefault(isPhone);
        }

        void resetToDefault(boolean isPhone) {
            this.isPhone = isPhone;
            this.userCustomized = false;
            this.order.clear();
            this.order.addAll(defaultModeOrder(isPhone));
        }

        boolean reorder(int fromIndex, int toIndex) {
            if (fromIndex < 0 || fromIndex >= order.size()
                || toIndex < 0 || toIndex >= order.size()) {
                return false;
            }
            if (fromIndex == toIndex) {
                return false;
            }
            final String moved = order.remove(fromIndex);
            order.add(toIndex, moved);
            userCustomized = true;
            return true;
        }

        void recordUsage(String id) {
            if (id == null || !order.contains(id)) {
                return;
            }
            final Integer current = usageCounts.get(id);
            usageCounts.put(id, current == null ? 1 : current + 1);
            // PRD 6.3: once userCustomized is true (and in general for stability),
            // NEVER auto-reorder items by usage frequency.
        }

        int usageCount(String id) {
            final Integer count = usageCounts.get(id);
            return count == null ? 0 : count;
        }

        void setGridLayout(boolean gridLayout) {
            this.gridLayout = gridLayout;
        }

        boolean isGridLayout() {
            return gridLayout;
        }

        boolean isUserCustomized() {
            return userCustomized;
        }

        boolean isPhone() {
            return isPhone;
        }

        List<String> orderedIds() {
            return Collections.unmodifiableList(new ArrayList<>(order));
        }

        List<ModeOrderEntry> entries(Set<String> availableIds) {
            final List<ModeOrderEntry> out = new ArrayList<>(order.size());
            for (String id : order) {
                final boolean quick = ENTRY_VIBE_CODING.equals(id);
                final String title = quick ? VIBE_CODING_TITLE : workModeTitle(id);
                final boolean avail = availableIds == null || availableIds.contains(id);
                // Temporarily unavailable modes retain their saved position.
                out.add(new ModeOrderEntry(id, title, avail, quick));
            }
            return Collections.unmodifiableList(out);
        }

        String serialize() {
            final StringBuilder sb = new StringBuilder();
            sb.append(ORDER_SERIAL_PREFIX)
                .append("custom=").append(userCustomized ? '1' : '0')
                .append("|grid=").append(gridLayout ? '1' : '0')
                .append('|');
            for (int i = 0; i < order.size(); i++) {
                if (i > 0) {
                    sb.append(',');
                }
                sb.append(order.get(i));
            }
            return sb.toString();
        }

        void restore(String serialized, boolean isPhone) {
            this.isPhone = isPhone;
            final List<String> defaults = defaultModeOrder(isPhone);
            final Set<String> allowed = new HashSet<>(defaults);
            final LinkedHashSet<String> parsed = new LinkedHashSet<>();
            boolean custom = false;
            boolean grid = this.gridLayout;
            String csv = "";

            if (serialized != null && !serialized.trim().isEmpty()) {
                final String trimmed = serialized.trim();
                if (trimmed.startsWith(ORDER_SERIAL_PREFIX)) {
                    final String body = trimmed.substring(ORDER_SERIAL_PREFIX.length());
                    final String[] parts = body.split("\\|", -1);
                    for (int i = 0; i < parts.length; i++) {
                        final String part = parts[i];
                        if (part.startsWith("custom=")) {
                            custom = "1".equals(part.substring("custom=".length()));
                        } else if (part.startsWith("grid=")) {
                            grid = !"0".equals(part.substring("grid=".length()));
                        } else {
                            csv = part;
                        }
                    }
                } else {
                    csv = trimmed;
                    custom = true;
                }
            }

            if (!csv.isEmpty()) {
                final String[] tokens = csv.split(",");
                for (String token : tokens) {
                    final String id = token.trim();
                    if (allowed.contains(id)) {
                        parsed.add(id);
                    }
                }
            }

            // Append any missing canonical IDs in form-factor default order.
            for (String defId : defaults) {
                parsed.add(defId);
            }

            this.order.clear();
            this.order.addAll(parsed);
            this.userCustomized = custom && !csv.isEmpty();
            this.gridLayout = grid;
        }
    }

    static final class LastSuccessfulModeTracker {
        private final Map<String, String> lastSuccessByHostId = new HashMap<>();

        void recordAttemptResult(String hostId, String modeId, boolean succeeded) {
            if (!succeeded || hostId == null || hostId.trim().isEmpty()) {
                return;
            }
            if (modeId == null || modeId.trim().isEmpty()) {
                return;
            }
            // Only persist modes actually entered successfully; never overwrite with failed attempts.
            lastSuccessByHostId.put(hostId.trim(), modeId.trim());
        }

        String getLastSuccess(String hostId) {
            if (hostId == null) {
                return "";
            }
            final String v = lastSuccessByHostId.get(hostId.trim());
            return v != null ? v : "";
        }
    }

    // =========================================================================
    // T16: Merged Home Computer Card & Multi-Host State Machine
    // =========================================================================

    enum HomeDisplayState {
        NO_HOST_FOUND,
        DISCOVERED_UNPAIRED,
        SINGLE_PAIRED_HOST,
        MULTI_PAIRED_HOSTS,
        OFFLINE_HISTORY_ONLY,
        IN_SETTINGS_FROM_MODE
    }

    static final class HostRecord {
        final String id;
        final String name;
        final String os;
        final String transport;
        final boolean online;
        final boolean paired;
        final boolean activeSession;
        final long lastConnectedAtMs;

        HostRecord(String id,
                   String name,
                   String os,
                   String transport,
                   boolean online,
                   boolean paired,
                   boolean activeSession,
                   long lastConnectedAtMs) {
            this.id = id != null ? id.trim() : "";
            this.name = name != null ? name.trim() : "";
            this.os = os != null ? os.trim() : "desktop";
            this.transport = transport != null ? transport.trim() : "none";
            this.online = online;
            this.paired = paired;
            this.activeSession = activeSession;
            this.lastConnectedAtMs = Math.max(0L, lastConnectedAtMs);
        }

        boolean isControllable() {
            return online && paired;
        }
    }

    static final class HostSwitchPrompt {
        final boolean requiresConfirmation;
        final String fromHostId;
        final String targetHostId;
        final String impactMessage;

        HostSwitchPrompt(boolean requiresConfirmation,
                         String fromHostId,
                         String targetHostId,
                         String impactMessage) {
            this.requiresConfirmation = requiresConfirmation;
            this.fromHostId = fromHostId;
            this.targetHostId = targetHostId;
            this.impactMessage = impactMessage;
        }
    }

    static final class HomeSnapshot {
        final HomeDisplayState displayState;
        final HostRecord pinnedHost;
        final List<HostRecord> otherHosts;
        final List<HostRecord> offlineHistory;
        final String selectedTargetId;
        final String continueActionLabel;
        final boolean showInstallEntry;
        final boolean showUsbHint;
        final boolean showQrScan;
        final boolean showManualAdd;
        final boolean switcherExpanded;
        final int tapsToEnterModeWhenActive;

        HomeSnapshot(HomeDisplayState displayState,
                     HostRecord pinnedHost,
                     List<HostRecord> otherHosts,
                     List<HostRecord> offlineHistory,
                     String selectedTargetId,
                     String continueActionLabel,
                     boolean showInstallEntry,
                     boolean showUsbHint,
                     boolean showQrScan,
                     boolean showManualAdd,
                     boolean switcherExpanded,
                     int tapsToEnterModeWhenActive) {
            this.displayState = displayState;
            this.pinnedHost = pinnedHost;
            this.otherHosts = Collections.unmodifiableList(new ArrayList<>(otherHosts));
            this.offlineHistory = Collections.unmodifiableList(new ArrayList<>(offlineHistory));
            this.selectedTargetId = selectedTargetId;
            this.continueActionLabel = continueActionLabel;
            this.showInstallEntry = showInstallEntry;
            this.showUsbHint = showUsbHint;
            this.showQrScan = showQrScan;
            this.showManualAdd = showManualAdd;
            this.switcherExpanded = switcherExpanded;
            this.tapsToEnterModeWhenActive = tapsToEnterModeWhenActive;
        }
    }

    static final class HomeStateController {
        private final List<HostRecord> hosts = new ArrayList<>();
        private String activeHostId = "";
        private String selectedTargetId = "";
        private String preferredModeId = MODE_EXTEND_DISPLAY;
        private boolean switcherExpanded;
        private boolean inSettingsFromMode;
        private HostSwitchPrompt pendingSwitch;

        void setSelectedTargetId(String targetId) {
            this.selectedTargetId = targetId != null ? targetId.trim() : "";
        }

        void setPreferredModeId(String modeId) {
            if (modeId != null && !modeId.trim().isEmpty()) {
                this.preferredModeId = modeId.trim();
            }
        }

        void setSwitcherExpanded(boolean expanded) {
            this.switcherExpanded = expanded;
        }

        void setInSettingsFromMode(boolean inSettings) {
            this.inSettingsFromMode = inSettings;
        }

        void updateHosts(List<HostRecord> nextHosts, String activeHostId) {
            this.hosts.clear();
            if (nextHosts != null) {
                for (HostRecord h : nextHosts) {
                    if (h != null && !h.id.isEmpty()) {
                        this.hosts.add(h);
                    }
                }
            }
            this.activeHostId = activeHostId != null ? activeHostId.trim() : "";
            // Preserve selectedTargetId across discovery transitions so user choice is never reset.
            if (this.selectedTargetId.isEmpty() && !this.activeHostId.isEmpty()) {
                this.selectedTargetId = this.activeHostId;
            }
        }

        HostRecord findHostById(String hostId) {
            if (hostId == null || hostId.trim().isEmpty()) {
                return null;
            }
            final String needle = hostId.trim();
            for (HostRecord h : hosts) {
                if (h.id.equals(needle)) {
                    return h;
                }
            }
            return null;
        }

        /**
         * Resolves by exact name ONLY when unambiguous. NEVER guesses among duplicate names.
         */
        HostRecord findHostByUniqueName(String name) {
            if (name == null || name.trim().isEmpty()) {
                return null;
            }
            final String needle = name.trim().toLowerCase(Locale.ROOT);
            HostRecord match = null;
            for (HostRecord h : hosts) {
                if (h.name.toLowerCase(Locale.ROOT).equals(needle)) {
                    if (match != null) {
                        return null; // Duplicate name: refuse to guess.
                    }
                    match = h;
                }
            }
            return match;
        }

        boolean canControlHost(String hostId) {
            final HostRecord host = findHostById(hostId);
            return host != null && host.isControllable();
        }

        boolean launchModeInOneTap(String hostId, String modeId) {
            final HostRecord host = findHostById(hostId);
            if (host == null || !host.isControllable()) {
                return false;
            }
            return findWorkMode(modeId) != null || ENTRY_VIBE_CODING.equals(modeId);
        }

        HostSwitchPrompt requestSwitchHost(String targetHostId) {
            final HostRecord target = findHostById(targetHostId);
            if (target == null || !target.isControllable()) {
                pendingSwitch = null;
                return new HostSwitchPrompt(false, activeHostId, "", "目标电脑当前不可控，无法切换");
            }
            final HostRecord current = findHostById(activeHostId);
            if (current != null && current.activeSession && !current.id.equals(target.id)) {
                final String impact = "切换至「" + target.name
                    + "」将结束当前与「" + current.name + "」的会话";
                pendingSwitch = new HostSwitchPrompt(true, current.id, target.id, impact);
                return pendingSwitch;
            }
            activeHostId = target.id;
            selectedTargetId = target.id;
            pendingSwitch = null;
            return new HostSwitchPrompt(false, current != null ? current.id : "", target.id, "");
        }

        boolean confirmPendingSwitch() {
            if (pendingSwitch == null || pendingSwitch.targetHostId.isEmpty()) {
                return false;
            }
            final HostRecord target = findHostById(pendingSwitch.targetHostId);
            if (target == null || !target.isControllable()) {
                pendingSwitch = null;
                return false;
            }
            activeHostId = target.id;
            selectedTargetId = target.id;
            pendingSwitch = null;
            return true;
        }

        void cancelPendingSwitch() {
            pendingSwitch = null;
        }

        String activeHostId() {
            return activeHostId;
        }

        String selectedTargetId() {
            return selectedTargetId;
        }

        HomeSnapshot snapshot() {
            if (inSettingsFromMode) {
                final HostRecord pinned = findHostById(activeHostId);
                return new HomeSnapshot(
                    HomeDisplayState.IN_SETTINGS_FROM_MODE,
                    pinned,
                    Collections.emptyList(),
                    collectOfflineHistory(),
                    selectedTargetId,
                    continueLabel(),
                    false, false, false, false,
                    switcherExpanded,
                    pinned != null && pinned.isControllable() ? 1 : 0);
            }

            final List<HostRecord> onlinePaired = new ArrayList<>();
            final List<HostRecord> onlineUnpaired = new ArrayList<>();
            final List<HostRecord> offlineHistory = collectOfflineHistory();

            for (HostRecord h : hosts) {
                if (h.online && h.paired) {
                    onlinePaired.add(h);
                } else if (h.online) {
                    onlineUnpaired.add(h);
                }
            }

            if (onlinePaired.size() >= 2) {
                HostRecord pinned = findHostById(activeHostId);
                if (pinned == null || !pinned.isControllable()) {
                    pinned = onlinePaired.get(0);
                }
                final List<HostRecord> others = new ArrayList<>();
                for (HostRecord h : onlinePaired) {
                    if (!h.id.equals(pinned.id)) {
                        others.add(h);
                    }
                }
                return new HomeSnapshot(
                    HomeDisplayState.MULTI_PAIRED_HOSTS,
                    pinned,
                    others,
                    offlineHistory,
                    selectedTargetId,
                    continueLabel(),
                    false, false, true, true,
                    switcherExpanded,
                    1);
            }

            if (onlinePaired.size() == 1) {
                final HostRecord only = onlinePaired.get(0);
                return new HomeSnapshot(
                    HomeDisplayState.SINGLE_PAIRED_HOST,
                    only,
                    Collections.emptyList(),
                    offlineHistory,
                    selectedTargetId,
                    continueLabel(),
                    false, false, true, true,
                    false,
                    1);
            }

            if (!onlineUnpaired.isEmpty()) {
                final HostRecord target = findOnlineUnpairedTarget(onlineUnpaired);
                return new HomeSnapshot(
                    HomeDisplayState.DISCOVERED_UNPAIRED,
                    target,
                    onlineUnpaired.size() > 1 ? onlineUnpaired.subList(1, onlineUnpaired.size()) : Collections.emptyList(),
                    offlineHistory,
                    selectedTargetId,
                    "配对连接",
                    false, false, true, true,
                    false,
                    0);
            }

            if (!offlineHistory.isEmpty()) {
                return new HomeSnapshot(
                    HomeDisplayState.OFFLINE_HISTORY_ONLY,
                    null,
                    Collections.emptyList(),
                    offlineHistory,
                    selectedTargetId,
                    "重新连接或添加",
                    false, true, true, true,
                    false,
                    0);
            }

            return new HomeSnapshot(
                HomeDisplayState.NO_HOST_FOUND,
                null,
                Collections.emptyList(),
                Collections.emptyList(),
                selectedTargetId,
                "",
                true, true, true, true,
                false,
                0);
        }

        private List<HostRecord> collectOfflineHistory() {
            final List<HostRecord> out = new ArrayList<>();
            for (HostRecord h : hosts) {
                if (!h.online) {
                    out.add(h);
                }
            }
            return out;
        }

        private HostRecord findOnlineUnpairedTarget(List<HostRecord> onlineUnpaired) {
            if (!selectedTargetId.isEmpty()) {
                for (HostRecord h : onlineUnpaired) {
                    if (h.id.equals(selectedTargetId)) {
                        return h;
                    }
                }
            }
            return onlineUnpaired.get(0);
        }

        private String continueLabel() {
            final String title = workModeTitle(preferredModeId);
            if (!title.isEmpty()) {
                return "继续" + title;
            }
            if (ENTRY_VIBE_CODING.equals(preferredModeId)) {
                return "继续 " + VIBE_CODING_TITLE;
            }
            return "选择工作模式";
        }
    }

    static final class ReturnDestination {
        final String page;
        final String hostId;
        final String scrollSection;
        final String modeId;
        final boolean returnedToOrigin;
        final String explanation;

        ReturnDestination(String page,
                          String hostId,
                          String scrollSection,
                          String modeId,
                          boolean returnedToOrigin,
                          String explanation) {
            this.page = page;
            this.hostId = hostId;
            this.scrollSection = scrollSection;
            this.modeId = modeId;
            this.returnedToOrigin = returnedToOrigin;
            this.explanation = explanation;
        }
    }

    static final class SettingsReturnTracker {
        private boolean active;
        private String originPage = "HOME";
        private String hostId = "";
        private String scrollSection = "";
        private String modeId = "";
        private boolean enteredFromMode;

        void recordEntry(String originPage,
                         String hostId,
                         String scrollSection,
                         String modeId,
                         boolean enteredFromMode) {
            this.active = true;
            this.originPage = originPage != null && !originPage.trim().isEmpty()
                ? originPage.trim() : "HOME";
            this.hostId = hostId != null ? hostId.trim() : "";
            this.scrollSection = scrollSection != null ? scrollSection.trim() : "";
            this.modeId = modeId != null ? modeId.trim() : "";
            this.enteredFromMode = enteredFromMode;
        }

        boolean isActive() {
            return active;
        }

        ReturnDestination resolveReturn(boolean hostStillPresent,
                                        boolean sessionStillAlive,
                                        String sessionEndedReason) {
            if (!active) {
                return new ReturnDestination("HOME", "", "", "", false, "");
            }
            final String page = originPage;
            final String host = hostId;
            final String section = scrollSection;
            final String mode = modeId;
            final boolean fromMode = enteredFromMode;
            clear();

            if (fromMode && !sessionStillAlive) {
                final String reason = (sessionEndedReason != null && !sessionEndedReason.trim().isEmpty())
                    ? sessionEndedReason.trim()
                    : "当前会话已结束，已返回对应电脑卡片";
                return new ReturnDestination(
                    "HOME", hostStillPresent ? host : "", section, "", false, reason);
            }
            return new ReturnDestination(page, host, section, mode, true, "");
        }

        void clear() {
            active = false;
            originPage = "HOME";
            hostId = "";
            scrollSection = "";
            modeId = "";
            enteredFromMode = false;
        }
    }

    // =========================================================================
    // T22: 6 Canonical Settings Groups & Item-Level Search
    // =========================================================================

    enum SettingsGroup {
        GENERAL("general", "通用"),
        CONNECTION("connection", "连接"),
        DISPLAY("display", "显示"),
        INPUT("input", "输入"),
        AUDIO_COLLAB("audio_collab", "音频与协同"),
        SYSTEM_DIAGNOSTICS("system_diagnostics", "系统与诊断");

        final String id;
        final String title;

        SettingsGroup(String id, String title) {
            this.id = id;
            this.title = title;
        }
    }

    static final class SettingsSearchHit {
        final String itemId;
        final SettingsGroup group;
        final String title;
        final String pathLabel;
        final String scopeLabel;
        final String applyTiming;
        final String permissionNote;
        final List<String> keywords;

        SettingsSearchHit(String itemId,
                          SettingsGroup group,
                          String title,
                          String pathLabel,
                          String scopeLabel,
                          String applyTiming,
                          String permissionNote,
                          List<String> keywords) {
            this.itemId = itemId;
            this.group = group;
            this.title = title;
            this.pathLabel = pathLabel;
            this.scopeLabel = scopeLabel;
            this.applyTiming = applyTiming;
            this.permissionNote = permissionNote;
            this.keywords = Collections.unmodifiableList(new ArrayList<>(keywords));
        }
    }

    private static final List<SettingsSearchHit> SETTINGS_CATALOG = Collections.unmodifiableList(
        Arrays.asList(
            // 1. 通用
            new SettingsSearchHit("appearance_mode", SettingsGroup.GENERAL, "外观风格",
                "通用 → 外观风格", "本机应用", "立即生效", "",
                Arrays.asList("深色", "浅色", "暖灰深色", "跟随系统", "主题", "外观")),
            new SettingsSearchHit("accent_color", SettingsGroup.GENERAL, "全局主题色",
                "通用 → 主题色", "本机应用", "立即生效", "",
                Arrays.asList("颜色", "主题色", "强调色")),
            new SettingsSearchHit("default_work_mode", SettingsGroup.GENERAL, "默认工作模式",
                "通用 → 默认工作模式", "每台电脑", "下次连接生效", "",
                Arrays.asList("恢复上次", "自动连接", "默认进入")),
            new SettingsSearchHit("reduce_motion", SettingsGroup.GENERAL, "减弱界面动效",
                "通用 → 减弱界面动效", "本机应用", "立即生效", "",
                Arrays.asList("动效", "动画", "减弱动态")),
            new SettingsSearchHit("update", SettingsGroup.GENERAL, "检查更新",
                "通用 → 更新", "本机应用", "立即生效", "需安装未知应用权限（仅更新时申请）",
                Arrays.asList("版本", "升级", "更新", "关于", "开机", "下载指引")),

            // 2. 连接
            new SettingsSearchHit("usb_direct", SettingsGroup.CONNECTION, "USB 有线直连",
                "连接 → USB 直连", "本机应用", "立即生效", "需 USB 配件确认弹窗",
                Arrays.asList("USB", "有线", "AOA", "插线自动唤起", "RNDIS")),
            new SettingsSearchHit("lan_direct", SettingsGroup.CONNECTION, "局域网直连与扫码",
                "连接 → 局域网与扫码", "每台电脑", "立即生效", "扫码时按需申请摄像头权限",
                Arrays.asList("无线", "Wi-Fi", "扫码", "配对电脑", "RNDIS", "FEC")),
            new SettingsSearchHit("auto_reconnect", SettingsGroup.CONNECTION, "断线自动重连",
                "连接 → 自动重连", "全局默认", "立即生效", "",
                Arrays.asList("重连", "链路偏好", "仅手动连接", "有线优先")),

            // 3. 显示
            new SettingsSearchHit("resolution", SettingsGroup.DISPLAY, "输出分辨率与缩放",
                "显示 → 分辨率", "每台电脑", "下次连接生效", "",
                Arrays.asList("分辨率", "缩放", "字太小", "太小", "模糊", "布局", "视频")),
            new SettingsSearchHit("refresh_rate", SettingsGroup.DISPLAY, "目标刷新率",
                "显示 → 刷新率", "每台电脑", "下次连接生效", "",
                Arrays.asList("刷新率", "Hz", "帧率", "补帧")),
            new SettingsSearchHit("stream_quality", SettingsGroup.DISPLAY, "画质与性能偏好",
                "显示 → 画质偏好", "每台电脑", "立即生效", "",
                Arrays.asList("清晰", "文字清晰", "码率", "画质", "性能偏好", "卡顿")),
            new SettingsSearchHit("hdr_color", SettingsGroup.DISPLAY, "色彩空间与 HDR",
                "显示 → 色彩与 HDR", "每台电脑", "下次连接生效", "",
                Arrays.asList("HDR", "10-bit", "色彩", "sRGB", "P3", "HEVC")),
            new SettingsSearchHit("orientation_safe_area", SettingsGroup.DISPLAY, "副屏方向与安全区",
                "显示 → 画面方向", "本机应用", "立即生效", "",
                Arrays.asList("横屏", "竖屏", "安全区", "画面", "黑边")),

            // 4. 输入
            new SettingsSearchHit("trackpad_speed", SettingsGroup.INPUT, "触控板指针与滚轮速度",
                "输入 → 键盘与触控板", "每台电脑", "立即生效", "",
                Arrays.asList("鼠标", "触控", "无线触控板", "键盘与触控板", "指针", "滚轮")),
            new SettingsSearchHit("gestures", SettingsGroup.INPUT, "多指手势",
                "输入 → 手势", "每台电脑", "立即生效", "",
                Arrays.asList("手势", "三指", "四指", "触控")),
            new SettingsSearchHit("stylus_pressure", SettingsGroup.INPUT, "数位板压感与防误触",
                "输入 → 数位板", "每台电脑", "立即生效", "",
                Arrays.asList("压感", "手写笔", "数位屏画板", "数位板", "防误触", "仅笔")),
            new SettingsSearchHit("input_share_consent", SettingsGroup.INPUT, "键鼠共享与授权",
                "输入 → 键鼠共享", "独立授权", "立即生效", "需独立授权键鼠共享",
                Arrays.asList("键鼠共享", "授权", "撤销", "电脑控平板")),

            // 5. 音频与协同
            new SettingsSearchHit("audio_output", SettingsGroup.AUDIO_COLLAB, "电脑音频输出",
                "音频与协同 → 音频输出", "每台电脑", "立即生效", "",
                Arrays.asList("没声音", "声音", "音频", "无声", "默认输入")),
            new SettingsSearchHit("mic_uplink", SettingsGroup.AUDIO_COLLAB, "前台麦克风与降噪",
                "音频与协同 → 虚拟麦克风", "本机应用", "立即生效", "需前台麦克风权限（零后台录音）",
                Arrays.asList("收音", "麦克风", "虚拟麦克风", "降噪", "没声音")),
            new SettingsSearchHit("clipboard_sync", SettingsGroup.AUDIO_COLLAB, "跨端剪贴板同步",
                "音频与协同 → 剪贴板", "全局默认", "立即生效", "",
                Arrays.asList("复制", "粘贴", "剪贴板", "同步")),

            // 6. 系统与诊断
            new SettingsSearchHit("connection_health", SettingsGroup.SYSTEM_DIAGNOSTICS, "连接健康与黑屏排查",
                "系统与诊断 → 连接健康", "本次运行", "立即生效", "",
                Arrays.asList("黑屏", "断连", "连接健康", "排查", "防火墙")),
            new SettingsSearchHit("perf_monitor", SettingsGroup.SYSTEM_DIAGNOSTICS, "性能监测与延迟归因",
                "系统与诊断 → 性能监测", "本次运行", "立即生效", "",
                Arrays.asList("卡顿", "延迟", "掉帧", "丢包", "性能监测")),
            new SettingsSearchHit("drivers_logs", SettingsGroup.SYSTEM_DIAGNOSTICS, "驱动权限与问题报告",
                "系统与诊断 → 诊断报告", "本机应用", "立即生效", "按需读取本机真实权限状态",
                Arrays.asList("驱动", "日志", "报告", "权限", "本机权限"))));

    static List<SettingsSearchHit> settingsCatalog() {
        return SETTINGS_CATALOG;
    }

    static List<SettingsSearchHit> searchSettings(String query) {
        if (query == null) {
            return Collections.emptyList();
        }
        final String needle = query.trim().toLowerCase(Locale.ROOT);
        if (needle.isEmpty()) {
            return Collections.emptyList();
        }
        final RustJsonInvoker invoker = rustJsonInvoker;
        if (invoker != null) {
            final StringBuilder req = new StringBuilder(64);
            req.append("{\"query\":");
            appendJsonString(req, query);
            req.append('}');
            final String resp = invoker.invoke("mobile_workspace.search_settings", req.toString());
            final List<SettingsSearchHit> rustHits = parseSearchSettingsResponse(resp);
            if (rustHits != null) {
                return rustHits;
            }
        }
        final List<ScoredHit> scored = new ArrayList<>();
        for (int i = 0; i < SETTINGS_CATALOG.size(); i++) {
            final SettingsSearchHit item = SETTINGS_CATALOG.get(i);
            final int score = scoreSettingsHit(item, needle);
            if (score > 0) {
                scored.add(new ScoredHit(item, score, i));
            }
        }
        Collections.sort(scored, (a, b) -> {
            if (a.score != b.score) {
                return Integer.compare(b.score, a.score);
            }
            return Integer.compare(a.index, b.index);
        });
        final List<SettingsSearchHit> hits = new ArrayList<>(scored.size());
        for (ScoredHit s : scored) {
            hits.add(s.item);
        }
        return Collections.unmodifiableList(hits);
    }

    private static int scoreSettingsHit(SettingsSearchHit item, String needle) {
        final String titleLower = item.title.toLowerCase(Locale.ROOT);
        final String pathLower = item.pathLabel.toLowerCase(Locale.ROOT);
        final String idLower = item.itemId.toLowerCase(Locale.ROOT);
        int best = 0;
        if (titleLower.equals(needle) || idLower.equals(needle)) {
            best = 100;
        } else if (titleLower.contains(needle)) {
            best = Math.max(best, 70);
        } else if (pathLower.contains(needle) || idLower.contains(needle)) {
            best = Math.max(best, 60);
        }
        for (String kw : item.keywords) {
            final String kwLower = kw.toLowerCase(Locale.ROOT);
            if (kwLower.equals(needle)) {
                best = Math.max(best, 90);
            } else if (kwLower.contains(needle)) {
                best = Math.max(best, 50);
            } else if (kwLower.length() >= 2 && needle.contains(kwLower)) {
                best = Math.max(best, 20);
            }
        }
        return best;
    }

    private static final class ScoredHit {
        final SettingsSearchHit item;
        final int score;
        final int index;

        ScoredHit(SettingsSearchHit item, int score, int index) {
            this.item = item;
            this.score = score;
            this.index = index;
        }
    }

    static SettingsSearchHit resolveLegacySettingsRedirect(String legacyEntryKey) {
        if (legacyEntryKey == null) {
            return null;
        }
        final String key = legacyEntryKey.trim().toLowerCase(Locale.ROOT);
        final String targetId;
        if ("update_notice".equals(key) || "about".equals(key) || "download_guide".equals(key)) {
            targetId = "update";
        } else if ("appearance".equals(key)) {
            targetId = "appearance_mode";
        } else if ("video".equals(key)) {
            targetId = "resolution";
        } else if ("stylus".equals(key)) {
            targetId = "stylus_pressure";
        } else if ("audio".equals(key)) {
            targetId = "audio_output";
        } else if ("clipboard".equals(key)) {
            targetId = "clipboard_sync";
        } else if ("diagnostics".equals(key)) {
            targetId = "connection_health";
        } else {
            return null;
        }
        for (SettingsSearchHit item : SETTINGS_CATALOG) {
            if (item.itemId.equals(targetId)) {
                return item;
            }
        }
        return null;
    }

    // =========================================================================
    // T30: Streamlined Full-Screen HUD Action Model
    // =========================================================================

    enum HudActionId {
        RETURN_HOME("return_home", "返回", true, false, false),
        WORK_MODE("work_mode", "工作模式", false, true, false),
        ROTATE("rotate", "旋转", true, false, false),
        FLOATING_KEYBOARD("floating_keyboard", "悬浮键盘", true, false, false),
        MORE("more", "更多", true, false, false),
        DISCONNECT("disconnect", "断开连接", false, false, true);

        final String id;
        final String title;
        final boolean preservesVideo;
        final boolean switchesWorkMode;
        final boolean disconnectsSession;

        HudActionId(String id,
                    String title,
                    boolean preservesVideo,
                    boolean switchesWorkMode,
                    boolean disconnectsSession) {
            this.id = id;
            this.title = title;
            this.preservesVideo = preservesVideo;
            this.switchesWorkMode = switchesWorkMode;
            this.disconnectsSession = disconnectsSession;
        }
    }

    enum HudSafetyBadge {
        MIC_STATUS_AND_MUTE("麦克风状态与静音"),
        STOP_CONTROL("停止控制"),
        PEN_PALM_REJECTION("仅笔防误触"),
        DIRECT_RETRY("立即重试");

        final String label;

        HudSafetyBadge(String label) {
            this.label = label;
        }
    }

    static final class HudSafetyState {
        final boolean micActive;
        final boolean micMuted;
        final boolean inputShareActive;
        final boolean penActive;
        final boolean faultPresent;
        final String faultMessage;

        HudSafetyState(boolean micActive,
                       boolean micMuted,
                       boolean inputShareActive,
                       boolean penActive,
                       boolean faultPresent,
                       String faultMessage) {
            this.micActive = micActive;
            this.micMuted = micMuted;
            this.inputShareActive = inputShareActive;
            this.penActive = penActive;
            this.faultPresent = faultPresent;
            this.faultMessage = faultMessage != null ? faultMessage : "";
        }
    }

    static final class HudMoreItem {
        final String id;
        final String title;
        final boolean executable;
        final String unlockHint;

        HudMoreItem(String id, String title, boolean executable, String unlockHint) {
            this.id = id;
            this.title = title;
            this.executable = executable;
            this.unlockHint = unlockHint != null ? unlockHint : "";
        }

        boolean shouldDisplay() {
            return executable || !unlockHint.isEmpty();
        }
    }

    static final class HudCapabilities {
        final boolean canChangeResolution;
        final boolean canChangeRefreshRate;
        final boolean canChangeQuality;
        final boolean canChangeTouchMode;
        final boolean canTogglePenOnly;
        final boolean canToggleAudio;
        final boolean canToggleMic;
        final String micUnlockHint;
        final boolean canSyncClipboard;
        final String clipboardUnlockHint;
        final boolean canTogglePerfOverlay;
        final boolean canOpenDiagnostics;
        final boolean canReconnect;
        final boolean canDisconnect;

        HudCapabilities(boolean canChangeResolution,
                        boolean canChangeRefreshRate,
                        boolean canChangeQuality,
                        boolean canChangeTouchMode,
                        boolean canTogglePenOnly,
                        boolean canToggleAudio,
                        boolean canToggleMic,
                        String micUnlockHint,
                        boolean canSyncClipboard,
                        String clipboardUnlockHint,
                        boolean canTogglePerfOverlay,
                        boolean canOpenDiagnostics,
                        boolean canReconnect,
                        boolean canDisconnect) {
            this.canChangeResolution = canChangeResolution;
            this.canChangeRefreshRate = canChangeRefreshRate;
            this.canChangeQuality = canChangeQuality;
            this.canChangeTouchMode = canChangeTouchMode;
            this.canTogglePenOnly = canTogglePenOnly;
            this.canToggleAudio = canToggleAudio;
            this.canToggleMic = canToggleMic;
            this.micUnlockHint = micUnlockHint;
            this.canSyncClipboard = canSyncClipboard;
            this.clipboardUnlockHint = clipboardUnlockHint;
            this.canTogglePerfOverlay = canTogglePerfOverlay;
            this.canOpenDiagnostics = canOpenDiagnostics;
            this.canReconnect = canReconnect;
            this.canDisconnect = canDisconnect;
        }
    }

    private static final List<HudActionId> DEFAULT_HUD_PRIMARY = Collections.unmodifiableList(
        Arrays.asList(
            HudActionId.RETURN_HOME,
            HudActionId.WORK_MODE,
            HudActionId.ROTATE,
            HudActionId.FLOATING_KEYBOARD,
            HudActionId.MORE));

    static final class HudBarModel {
        private final List<HudActionId> primaryActions = new ArrayList<>();

        HudBarModel() {
            resetDefaults();
        }

        void resetDefaults() {
            primaryActions.clear();
            primaryActions.addAll(DEFAULT_HUD_PRIMARY);
        }

        List<HudActionId> primaryActions() {
            return Collections.unmodifiableList(new ArrayList<>(primaryActions));
        }

        void customizePrimaryBar(List<HudActionId> desired) {
            final LinkedHashSet<HudActionId> next = new LinkedHashSet<>();
            if (desired != null) {
                for (HudActionId action : desired) {
                    if (action != null && action != HudActionId.DISCONNECT) {
                        next.add(action);
                    }
                }
            }
            if (next.isEmpty()) {
                resetDefaults();
                return;
            }
            // Keep MORE reachable so users can always inspect capabilities or reset defaults.
            next.add(HudActionId.MORE);
            primaryActions.clear();
            primaryActions.addAll(next);
        }

        boolean isSafetyBadgeHideable(HudSafetyBadge badge) {
            // Mandatory active safety indicators cannot be permanently hidden by customization.
            return false;
        }

        List<HudSafetyBadge> visibleSafetyBadges(HudSafetyState state) {
            if (state == null) {
                return Collections.emptyList();
            }
            final List<HudSafetyBadge> badges = new ArrayList<>();
            if (state.micActive) {
                badges.add(HudSafetyBadge.MIC_STATUS_AND_MUTE);
            }
            if (state.inputShareActive) {
                badges.add(HudSafetyBadge.STOP_CONTROL);
            }
            if (state.penActive) {
                badges.add(HudSafetyBadge.PEN_PALM_REJECTION);
            }
            if (state.faultPresent) {
                badges.add(HudSafetyBadge.DIRECT_RETRY);
            }
            return Collections.unmodifiableList(badges);
        }

        List<HudMoreItem> buildMoreDrawer(HudCapabilities caps) {
            if (caps == null) {
                return Collections.emptyList();
            }
            final List<HudMoreItem> candidates = Arrays.asList(
                new HudMoreItem("resolution", "分辨率", caps.canChangeResolution, ""),
                new HudMoreItem("refresh_rate", "刷新率", caps.canChangeRefreshRate, ""),
                new HudMoreItem("quality", "画质", caps.canChangeQuality, ""),
                new HudMoreItem("touch_mode", "触控方式", caps.canChangeTouchMode, ""),
                new HudMoreItem("pen_only_palm_rejection", "仅笔防误触", caps.canTogglePenOnly, ""),
                new HudMoreItem("audio", "音频", caps.canToggleAudio, ""),
                new HudMoreItem("mic", "麦克风", caps.canToggleMic, caps.micUnlockHint),
                new HudMoreItem("clipboard", "剪贴板", caps.canSyncClipboard, caps.clipboardUnlockHint),
                new HudMoreItem("perf_overlay", "性能显示", caps.canTogglePerfOverlay, ""),
                new HudMoreItem("connection_diagnostics", "连接诊断", caps.canOpenDiagnostics, ""),
                new HudMoreItem("reconnect", "重连", caps.canReconnect, ""),
                new HudMoreItem("disconnect", "断开连接", caps.canDisconnect, ""));
            final List<HudMoreItem> filtered = new ArrayList<>();
            for (HudMoreItem item : candidates) {
                if (item.shouldDisplay()) {
                    filtered.add(item);
                }
            }
            return Collections.unmodifiableList(filtered);
        }

        static boolean isFloatingKeyboardDistinctFromKeyboardTrackpad() {
            final WorkModeSpec kbMode = findWorkMode(MODE_KEYBOARD_TRACKPAD);
            return kbMode != null
                && HudActionId.FLOATING_KEYBOARD.preservesVideo
                && !HudActionId.FLOATING_KEYBOARD.switchesWorkMode
                && !kbMode.carriesVideo;
        }

        static boolean isReturnHomeDistinctFromDisconnect() {
            return HudActionId.RETURN_HOME != HudActionId.DISCONNECT
                && !HudActionId.RETURN_HOME.disconnectsSession
                && HudActionId.DISCONNECT.disconnectsSession;
        }
    }

    // =========================================================================
    // T33/T34: Reduced Motion & Extreme Layout Helpers
    // =========================================================================

    static String clampDisplayTitle(String raw, int maxCodePoints) {
        if (raw == null) {
            return "";
        }
        final String trimmed = raw.trim();
        if (trimmed.isEmpty() || maxCodePoints <= 0) {
            return "";
        }
        final int totalCodePoints = trimmed.codePointCount(0, trimmed.length());
        if (totalCodePoints <= maxCodePoints) {
            return trimmed;
        }
        if (maxCodePoints == 1) {
            return "…";
        }
        final int endOffset = trimmed.offsetByCodePoints(0, maxCodePoints - 1);
        return trimmed.substring(0, endOffset) + "…";
    }

    static boolean shouldAnimate(boolean reducedMotion, boolean isHighFrequencyOrEmergency) {
        return !reducedMotion && !isHighFrequencyOrEmergency;
    }

    static boolean hasReadableIconLabel(String label) {
        return label != null && !label.trim().isEmpty();
    }

    // =========================================================================
    // Minimal Self-Contained JSON Helpers (for Rust mobile-core bridge)
    // =========================================================================

    private static SettingsGroup groupById(String id) {
        if (id == null) {
            return SettingsGroup.GENERAL;
        }
        for (SettingsGroup g : SettingsGroup.values()) {
            if (g.id.equals(id)) {
                return g;
            }
        }
        return SettingsGroup.GENERAL;
    }

    private static List<WorkModeSpec> parseSearchWorkModesResponse(String resp) {
        if (resp == null || resp.isEmpty()) {
            return null;
        }
        try {
            final Object rootObj = new MiniJsonParser(resp).parse();
            if (!(rootObj instanceof Map<?, ?> root) || !Boolean.TRUE.equals(root.get("ok"))) {
                return null;
            }
            final Object dataObj = root.get("data");
            if (!(dataObj instanceof List<?> list)) {
                return null;
            }
            final List<WorkModeSpec> out = new ArrayList<>(list.size());
            for (Object itemObj : list) {
                if (!(itemObj instanceof Map<?, ?> item)) {
                    continue;
                }
                final Object idObj = item.get("id");
                if (idObj instanceof String id) {
                    final WorkModeSpec spec = findWorkMode(id);
                    if (spec != null) {
                        out.add(spec);
                    }
                }
            }
            return Collections.unmodifiableList(out);
        } catch (RuntimeException ignored) {
            return null;
        }
    }

    private static List<SettingsSearchHit> parseSearchSettingsResponse(String resp) {
        if (resp == null || resp.isEmpty()) {
            return null;
        }
        try {
            final Object rootObj = new MiniJsonParser(resp).parse();
            if (!(rootObj instanceof Map<?, ?> root) || !Boolean.TRUE.equals(root.get("ok"))) {
                return null;
            }
            final Object dataObj = root.get("data");
            if (!(dataObj instanceof Map<?, ?> data)) {
                return null;
            }
            final Object hitsObj = data.get("hits");
            if (!(hitsObj instanceof List<?> list)) {
                return null;
            }
            final List<SettingsSearchHit> out = new ArrayList<>(list.size());
            for (Object entryObj : list) {
                if (!(entryObj instanceof Map<?, ?> entry)) {
                    continue;
                }
                final String itemId = stringField(entry, "itemId", "");
                if (itemId.isEmpty()) {
                    continue;
                }
                final SettingsGroup group = groupById(stringField(entry, "groupId", "general"));
                final String title = stringField(entry, "title", itemId);
                final String pathLabel = stringField(entry, "pathLabel", group.title + " → " + title);
                final String scopeLabel = stringField(entry, "scopeLabel", "");
                final String applyTiming = stringField(entry, "applyTiming", "");
                final String permissionNote = stringField(entry, "permissionNote", "");
                out.add(new SettingsSearchHit(
                    itemId, group, title, pathLabel, scopeLabel, applyTiming, permissionNote,
                    Collections.emptyList()));
            }
            return Collections.unmodifiableList(out);
        } catch (RuntimeException ignored) {
            return null;
        }
    }

    private static String stringField(Map<?, ?> map, String key, String fallback) {
        final Object v = map.get(key);
        return v instanceof String ? (String) v : fallback;
    }

    private static void appendJsonString(StringBuilder sb, String value) {
        sb.append('"');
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
        sb.append('"');
    }

    private static final class MiniJsonParser {
        private final String s;
        private int pos;

        MiniJsonParser(String s) {
            this.s = s;
        }

        Object parse() {
            skipWs();
            final Object v = parseValue();
            skipWs();
            if (pos != s.length()) {
                throw new IllegalArgumentException("trailing data at " + pos);
            }
            return v;
        }

        private Object parseValue() {
            skipWs();
            if (pos >= s.length()) {
                throw new IllegalArgumentException("unexpected EOF");
            }
            final char c = s.charAt(pos);
            if (c == '{') return parseObject();
            if (c == '[') return parseArray();
            if (c == '"') return parseString();
            if (c == 't' && s.startsWith("true", pos)) { pos += 4; return Boolean.TRUE; }
            if (c == 'f' && s.startsWith("false", pos)) { pos += 5; return Boolean.FALSE; }
            if (c == 'n' && s.startsWith("null", pos)) { pos += 4; return null; }
            if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
            throw new IllegalArgumentException("unexpected char at " + pos);
        }

        private Map<String, Object> parseObject() {
            expect('{');
            final Map<String, Object> map = new LinkedHashMap<>();
            skipWs();
            if (peek('}')) { pos++; return map; }
            while (true) {
                skipWs();
                final String key = parseString();
                skipWs();
                expect(':');
                final Object val = parseValue();
                map.put(key, val);
                skipWs();
                if (peek('}')) { pos++; return map; }
                expect(',');
            }
        }

        private List<Object> parseArray() {
            expect('[');
            final List<Object> list = new ArrayList<>();
            skipWs();
            if (peek(']')) { pos++; return list; }
            while (true) {
                list.add(parseValue());
                skipWs();
                if (peek(']')) { pos++; return list; }
                expect(',');
            }
        }

        private String parseString() {
            expect('"');
            final StringBuilder sb = new StringBuilder();
            while (pos < s.length()) {
                final char c = s.charAt(pos++);
                if (c == '"') return sb.toString();
                if (c == '\\') {
                    if (pos >= s.length()) throw new IllegalArgumentException("unterminated escape");
                    final char e = s.charAt(pos++);
                    switch (e) {
                        case '"': sb.append('"'); break;
                        case '\\': sb.append('\\'); break;
                        case '/': sb.append('/'); break;
                        case 'b': sb.append('\b'); break;
                        case 'f': sb.append('\f'); break;
                        case 'n': sb.append('\n'); break;
                        case 'r': sb.append('\r'); break;
                        case 't': sb.append('\t'); break;
                        case 'u':
                            if (pos + 4 > s.length()) throw new IllegalArgumentException("bad unicode escape");
                            sb.append((char) Integer.parseInt(s.substring(pos, pos + 4), 16));
                            pos += 4;
                            break;
                        default:
                            throw new IllegalArgumentException("unknown escape");
                    }
                } else {
                    sb.append(c);
                }
            }
            throw new IllegalArgumentException("unterminated string");
        }

        private Number parseNumber() {
            final int start = pos;
            if (peek('-')) pos++;
            while (pos < s.length() && Character.isDigit(s.charAt(pos))) pos++;
            boolean isFloat = false;
            if (peek('.')) {
                isFloat = true;
                pos++;
                while (pos < s.length() && Character.isDigit(s.charAt(pos))) pos++;
            }
            if (peek('e') || peek('E')) {
                isFloat = true;
                pos++;
                if (peek('+') || peek('-')) pos++;
                while (pos < s.length() && Character.isDigit(s.charAt(pos))) pos++;
            }
            final String raw = s.substring(start, pos);
            return isFloat ? (Number) Double.parseDouble(raw) : (Number) Long.parseLong(raw);
        }

        private void skipWs() {
            while (pos < s.length()) {
                final char c = s.charAt(pos);
                if (c == ' ' || c == '\t' || c == '\n' || c == '\r') pos++;
                else break;
            }
        }

        private boolean peek(char c) {
            return pos < s.length() && s.charAt(pos) == c;
        }

        private void expect(char c) {
            if (!peek(c)) {
                throw new IllegalArgumentException("expected '" + c + "' at " + pos);
            }
            pos++;
        }
    }
}
