package dev.deskmate.client;

import android.app.Activity;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageInstaller;
import android.content.pm.PackageManager;
import android.content.pm.Signature;
import android.content.pm.SigningInfo;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.util.Log;

import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.lang.ref.WeakReference;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicLong;

import javax.net.ssl.HttpsURLConnection;

/**
 * Pure Android Framework in-app updater reusing DeskMate's C++ manifest parser
 * and Ed25519/SHA-256 verification via JNI, plus PackageInstaller.Session for
 * targetSdk 35 compliant installation.
 */
final class AppUpdater {
    interface Listener {
        void onUpdateSnapshot(UpdatePolicy.Snapshot snapshot);
    }

    private static final String TAG = "DeskMateUpdater";
    private static final String UPDATES_SUBDIR = "updates";
    static final String INSTALL_PREFS_NAME = "deskmate_app_updater_install";
    static final String KEY_ACTIVE_SESSION_ID = "active_session_id";
    static final String KEY_ACTIVE_COMMITTED_AT_MS = "active_committed_at_ms";
    static final String KEY_CANCELLED_SESSION_ID = "cancelled_session_id";
    static final long PERSISTED_INSTALL_TTL_MS = 15L * 60L * 1000L;
    private static final long MAX_FUTURE_CLOCK_SKEW_MS = 60L * 1000L;
    private static final int CONNECT_TIMEOUT_MS = 12_000;
    private static final int READ_TIMEOUT_MS = 25_000;
    private static final long PROGRESS_THROTTLE_MS = 100L;

    private static final AtomicLong NEXT_INSTANCE_ID = new AtomicLong(1L);
    private static WeakReference<AppUpdater> activeInstanceRef = new WeakReference<>(null);

    @FunctionalInterface
    interface ManifestFetcher {
        String fetch(long taskId, String startUrl, String mirrorPrefix) throws Exception;
    }

    private final long instanceId;
    private final Context appContext;
    private final Handler mainHandler;
    private final ExecutorService executor;
    private final ManifestFetcher manifestFetcher;

    private final String currentVersionName;
    private final long currentVersionCode;
    private final Listener listener;

    private final Object stateLock = new Object();
    private long currentGeneration = 0L;
    private int activeInstallSessionId = -1;
    private long activeInstallTaskGeneration = 0L;
    private volatile HttpURLConnection activeConnection;
    private volatile UpdatePolicy.Snapshot snapshot = UpdatePolicy.Snapshot.idle();
    private volatile String configuredMirrorPrefix = "";
    private volatile boolean disposed;

    AppUpdater(Context context, String versionName, long versionCode, Listener listener) {
        this(context, versionName, versionCode, listener,
            new Handler(Looper.getMainLooper()),
            Executors.newSingleThreadExecutor(r -> {
                final Thread t = new Thread(r, "DeskMateUpdater");
                t.setDaemon(true);
                return t;
            }),
            null,
            true);
    }

    AppUpdater(Context context, String versionName, long versionCode, Listener listener,
               Handler mainHandler, ExecutorService executor, ManifestFetcher manifestFetcher) {
        this(context, versionName, versionCode, listener, mainHandler, executor, manifestFetcher, false);
    }

    private AppUpdater(Context context, String versionName, long versionCode, Listener listener,
                       Handler mainHandler, ExecutorService executor, ManifestFetcher manifestFetcher,
                       boolean cleanupOnInit) {
        this.instanceId = NEXT_INSTANCE_ID.getAndIncrement();
        this.appContext = context.getApplicationContext();
        this.currentVersionName = versionName != null ? versionName : "0.0.0";
        this.currentVersionCode = Math.max(0L, versionCode);
        this.listener = listener;
        this.mainHandler = mainHandler;
        this.executor = executor;
        this.manifestFetcher = manifestFetcher != null ? manifestFetcher : this::fetchManifestString;
        activeInstanceRef = new WeakReference<>(this);
        if (cleanupOnInit) {
            cleanupCachedApksAsync();
        }
    }

    static boolean isInstallCallbackCurrent(int sessionId, long instanceId, long taskGen) {
        final AppUpdater inst = activeInstanceRef.get();
        if (inst == null) {
            return false;
        }
        synchronized (inst.stateLock) {
            return inst.isInstallCallbackCurrentLocked(sessionId, instanceId, taskGen);
        }
    }

    /**
     * Decides whether {@link UpdateInstallReceiver} should launch the system
     * install confirmation UI for {@code STATUS_PENDING_USER_ACTION}.
     *
     * <p>Allows launching either when the live in-memory {@code AppUpdater}
     * confirms the callback matches its active install session, OR when no
     * conflicting update task is active and the persisted metadata confirms
     * {@code sessionId} is an uncancelled, non-expired pending install.</p>
     */
    static boolean shouldLaunchInstallConfirm(Context context, int sessionId,
                                              long cbInstanceId, long cbTaskGen) {
        if (sessionId <= 0) {
            return false;
        }
        final AppUpdater inst = activeInstanceRef.get();
        if (inst != null) {
            synchronized (inst.stateLock) {
                if (inst.isInstallCallbackCurrentLocked(sessionId, cbInstanceId, cbTaskGen)) {
                    return true;
                }
                if (!inst.canUsePersistedInstallFallbackLocked()) {
                    return false;
                }
            }
        }
        return isPersistedInstallSessionValid(context, sessionId);
    }

    static boolean isPersistedInstallSessionValid(Context context, int sessionId) {
        if (context == null || sessionId <= 0) {
            return false;
        }
        final SharedPreferences prefs = getInstallPrefs(context);
        if (prefs == null) {
            return false;
        }
        if (prefs.getInt(KEY_CANCELLED_SESSION_ID, -1) == sessionId) {
            return false;
        }
        if (prefs.getInt(KEY_ACTIVE_SESSION_ID, -1) != sessionId) {
            return false;
        }
        final long committedAt = prefs.getLong(KEY_ACTIVE_COMMITTED_AT_MS, 0L);
        final long now = System.currentTimeMillis();
        return committedAt > 0L
            && now >= (committedAt - MAX_FUTURE_CLOCK_SKEW_MS)
            && (now - committedAt) <= PERSISTED_INSTALL_TTL_MS;
    }

    static void notifyPendingUserAction(int sessionId, long instanceId, long taskGen) {
        final AppUpdater inst = activeInstanceRef.get();
        if (inst != null) {
            inst.onPendingUserAction(sessionId, instanceId, taskGen);
        }
    }

    static void notifyInstallCallback(int sessionId, long instanceId, long taskGen,
                                      int status, String systemMessage) {
        notifyInstallCallback(null, sessionId, instanceId, taskGen, status, systemMessage);
    }

    static void notifyInstallCallback(Context context, int sessionId, long instanceId, long taskGen,
                                      int status, String systemMessage) {
        final AppUpdater inst = activeInstanceRef.get();
        if (inst != null) {
            inst.onInstallCallback(context, sessionId, instanceId, taskGen, status, systemMessage);
            return;
        }
        if (status != PackageInstaller.STATUS_PENDING_USER_ACTION && sessionId > 0) {
            clearPersistedInstallSession(context, sessionId, false);
        }
    }

    long getInstanceId() {
        return instanceId;
    }

    UpdatePolicy.Snapshot getSnapshot() {
        return snapshot;
    }

    void setMirrorPrefix(String prefix) {
        this.configuredMirrorPrefix = UpdatePolicy.normalizeMirrorPrefix(prefix);
    }

    boolean hasValidPersistedInstallSession() {
        final SharedPreferences prefs = getInstallPrefs(appContext);
        if (prefs == null) {
            return false;
        }
        final int storedId = prefs.getInt(KEY_ACTIVE_SESSION_ID, -1);
        return storedId > 0 && isPersistedInstallSessionValid(appContext, storedId);
    }

    void checkForUpdates(String mirrorPrefix, boolean silent) {
        final String normMirror = UpdatePolicy.normalizeMirrorPrefix(mirrorPrefix);
        final long myTask;
        final UpdatePolicy.Snapshot initialSnapshot = new UpdatePolicy.Snapshot(
            UpdatePolicy.State.CHECKING, null, 0L, 0L, "",
            silent ? "" : "正在检查更新…", silent, false, "");
        synchronized (stateLock) {
            if (disposed) {
                return;
            }
            final UpdatePolicy.Snapshot cur = snapshot;
            if (cur.state == UpdatePolicy.State.CHECKING
                    || cur.state == UpdatePolicy.State.DOWNLOADING
                    || cur.state == UpdatePolicy.State.VERIFYING
                    || cur.state == UpdatePolicy.State.INSTALLING) {
                return;
            }
            // Defer silent automatic checks when a committed PackageInstaller session is
            // still awaiting system user confirmation so we never cancel or suppress it.
            if (silent && hasValidPersistedInstallSession()) {
                return;
            }
            this.configuredMirrorPrefix = normMirror;
            // Only explicit cancel() or starting a replacement install invalidates a
            // persisted install session; a manifest check only clears in-memory ownership.
            clearActiveInstallLocked();
            myTask = ++currentGeneration;
            this.snapshot = initialSnapshot;
        }
        postIfGenerationCurrent(myTask, initialSnapshot);

        executor.execute(() -> runCheckManifest(myTask, normMirror, silent));
    }

    void startDownloadAndInstall(String mirrorPrefix) {
        final UpdatePolicy.Snapshot pre = snapshot;
        if (disposed || pre.manifest == null || !pre.manifest.hasUpdate || !pre.manifest.hasArtifact || pre.isBusy()) {
            return;
        }
        boolean canResumeInstall = false;
        if (pre.state == UpdatePolicy.State.AWAITING_PERMISSION && !pre.pendingApkPath.isEmpty()) {
            final File cached = new File(pre.pendingApkPath);
            if (cached.isFile() && cached.length() > 0L) {
                if (!canRequestPackageInstalls()) {
                    return;
                }
                canResumeInstall = true;
            }
        }
        final String normMirror = UpdatePolicy.normalizeMirrorPrefix(mirrorPrefix);
        final UpdatePolicy.ManifestInfo manifest;
        final File resumeApk;
        final long myTask;
        final UpdatePolicy.Snapshot initialSnapshot;
        synchronized (stateLock) {
            if (disposed) {
                return;
            }
            final UpdatePolicy.Snapshot cur = snapshot;
            if (cur.manifest == null || !cur.manifest.hasUpdate || !cur.manifest.hasArtifact) {
                return;
            }
            if (cur.isBusy()) {
                return;
            }
            manifest = cur.manifest;
            clearActiveAndPersistedInstallLocked(true);
            // If already verified and waiting for install permission, resume install directly.
            if (canResumeInstall
                    && cur.state == UpdatePolicy.State.AWAITING_PERMISSION
                    && !cur.pendingApkPath.isEmpty()) {
                final File cached = new File(cur.pendingApkPath);
                if (cached.isFile() && cached.length() > 0L) {
                    resumeApk = cached;
                    myTask = ++currentGeneration;
                    initialSnapshot = new UpdatePolicy.Snapshot(
                        UpdatePolicy.State.INSTALLING, manifest,
                        cached.length(), cached.length(), "",
                        "正在准备系统安装器…", false, false, cached.getAbsolutePath());
                    this.snapshot = initialSnapshot;
                } else {
                    resumeApk = null;
                    this.configuredMirrorPrefix = normMirror;
                    myTask = ++currentGeneration;
                    initialSnapshot = new UpdatePolicy.Snapshot(
                        UpdatePolicy.State.DOWNLOADING, manifest, 0L, manifest.size,
                        "", "正在连接下载服务器…", false, false, "");
                    this.snapshot = initialSnapshot;
                }
            } else {
                resumeApk = null;
                this.configuredMirrorPrefix = normMirror;
                myTask = ++currentGeneration;
                initialSnapshot = new UpdatePolicy.Snapshot(
                    UpdatePolicy.State.DOWNLOADING, manifest, 0L, manifest.size,
                    "", "正在连接下载服务器…", false, false, "");
                this.snapshot = initialSnapshot;
            }
        }
        postIfGenerationCurrent(myTask, initialSnapshot);

        if (resumeApk != null) {
            submitInstallSession(myTask, manifest, resumeApk);
        } else {
            executor.execute(() -> runDownloadVerifyAndInstall(myTask, manifest, normMirror));
        }
    }

    void onHostResumed() {
        final UpdatePolicy.Snapshot pre = snapshot;
        if (disposed
                || pre.state != UpdatePolicy.State.AWAITING_PERMISSION
                || pre.manifest == null
                || pre.pendingApkPath.isEmpty()
                || !canRequestPackageInstalls()) {
            return;
        }
        final long myTask;
        final UpdatePolicy.ManifestInfo manifest;
        final File apkFile;
        final UpdatePolicy.Snapshot next;
        synchronized (stateLock) {
            if (disposed) {
                return;
            }
            final UpdatePolicy.Snapshot cur = snapshot;
            if (cur.state != UpdatePolicy.State.AWAITING_PERMISSION
                    || cur.manifest == null
                    || cur.pendingApkPath.isEmpty()) {
                return;
            }
            manifest = cur.manifest;
            final File candidate = new File(cur.pendingApkPath);
            clearActiveAndPersistedInstallLocked(true);
            myTask = ++currentGeneration;
            if (candidate.isFile() && candidate.length() == manifest.size) {
                apkFile = candidate;
                next = new UpdatePolicy.Snapshot(
                    UpdatePolicy.State.INSTALLING, manifest,
                    candidate.length(), candidate.length(), "",
                    "正在准备系统安装器…", false, false, candidate.getAbsolutePath());
            } else {
                apkFile = null;
                next = new UpdatePolicy.Snapshot(
                    UpdatePolicy.State.AVAILABLE, manifest, 0L, manifest.size,
                    "", "权限已开启，请重新点击「立即更新」", false, false, "");
            }
            this.snapshot = next;
        }
        postIfGenerationCurrent(myTask, next);
        if (apkFile != null) {
            submitInstallSession(myTask, manifest, apkFile);
        }
    }

    void cancel() {
        final HttpURLConnection conn;
        final long cancelGen;
        final UpdatePolicy.Snapshot cancelSnap;
        final boolean shouldNotify;
        synchronized (stateLock) {
            clearActiveAndPersistedInstallLocked(true);
            cancelGen = ++currentGeneration;
            conn = activeConnection;
            activeConnection = null;
            if (disposed) {
                cancelSnap = null;
                shouldNotify = false;
            } else {
                final UpdatePolicy.Snapshot cur = snapshot;
                if (cur.manifest != null && cur.manifest.hasUpdate) {
                    cancelSnap = new UpdatePolicy.Snapshot(
                        UpdatePolicy.State.AVAILABLE, cur.manifest, 0L, cur.manifest.size,
                        "", "已取消下载", false, false, "");
                } else {
                    cancelSnap = UpdatePolicy.Snapshot.idle();
                }
                this.snapshot = cancelSnap;
                shouldNotify = true;
            }
        }
        disconnectAsync(conn);
        if (shouldNotify) {
            postIfGenerationCurrent(cancelGen, cancelSnap);
        }
        cleanupCachedApksAsync();
    }

    boolean canRequestPackageInstalls() {
        if (Build.VERSION.SDK_INT >= 26) {
            return appContext.getPackageManager().canRequestPackageInstalls();
        }
        return true;
    }

    boolean openInstallPermissionSettings(Activity activity) {
        if (activity == null) {
            return false;
        }
        try {
            final Intent intent = new Intent(
                Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                Uri.parse("package:" + appContext.getPackageName()));
            activity.startActivity(intent);
            return true;
        } catch (Throwable err) {
            Log.w(TAG, "Unable to open unknown app sources settings", err);
            return false;
        }
    }

    void dispose() {
        final HttpURLConnection conn;
        synchronized (stateLock) {
            disposed = true;
            // Do NOT clear persisted pending-install metadata here so legitimate
            // STATUS_PENDING_USER_ACTION broadcasts still launch after Activity
            // recreation or process death.
            clearActiveInstallLocked();
            currentGeneration++;
            conn = activeConnection;
            activeConnection = null;
        }
        disconnectAsync(conn);
        if (activeInstanceRef.get() == this) {
            activeInstanceRef.clear();
        }
        executor.shutdownNow();
    }

    private static void disconnectAsync(HttpURLConnection conn) {
        if (conn == null) {
            return;
        }
        final Thread t = new Thread(() -> {
            try {
                conn.disconnect();
            } catch (Throwable ignored) {
            }
        }, "DeskMateUpdaterCancel");
        t.setDaemon(true);
        t.start();
    }

    private void clearActiveInstallLocked() {
        activeInstallSessionId = -1;
        activeInstallTaskGeneration = 0L;
    }

    private void clearActiveAndPersistedInstallLocked(boolean markCancelled) {
        final int prevSessionId = activeInstallSessionId;
        clearActiveInstallLocked();
        clearPersistedInstallSession(appContext, prevSessionId, markCancelled);
    }

    private void clearActiveInstallIfMatches(long taskId, int sessionId) {
        synchronized (stateLock) {
            if (activeInstallTaskGeneration == taskId && activeInstallSessionId == sessionId) {
                clearActiveInstallLocked();
                clearPersistedInstallSession(appContext, sessionId, true);
            }
        }
    }

    boolean registerActiveInstallSession(long taskId, int sessionId) {
        synchronized (stateLock) {
            if (!isTaskActiveLocked(taskId) || sessionId <= 0) {
                return false;
            }
            activeInstallSessionId = sessionId;
            activeInstallTaskGeneration = taskId;
            persistActiveInstallSession(appContext, sessionId);
            return true;
        }
    }

    private boolean canUsePersistedInstallFallbackLocked() {
        if (disposed) {
            return true;
        }
        if (activeInstallSessionId > 0) {
            return false;
        }
        final UpdatePolicy.State st = snapshot.state;
        return st == UpdatePolicy.State.IDLE
            || st == UpdatePolicy.State.AVAILABLE
            || st == UpdatePolicy.State.UP_TO_DATE;
    }

    private static SharedPreferences getInstallPrefs(Context context) {
        if (context == null) {
            return null;
        }
        final Context app = context.getApplicationContext();
        return (app != null ? app : context)
            .getSharedPreferences(INSTALL_PREFS_NAME, Context.MODE_PRIVATE);
    }

    private static void persistActiveInstallSession(Context context, int sessionId) {
        final SharedPreferences prefs = getInstallPrefs(context);
        if (prefs == null || sessionId <= 0) {
            return;
        }
        final SharedPreferences.Editor edit = prefs.edit();
        edit.putInt(KEY_ACTIVE_SESSION_ID, sessionId);
        edit.putLong(KEY_ACTIVE_COMMITTED_AT_MS, System.currentTimeMillis());
        if (prefs.getInt(KEY_CANCELLED_SESSION_ID, -1) == sessionId) {
            edit.remove(KEY_CANCELLED_SESSION_ID);
        }
        edit.commit();
    }

    private static void clearPersistedInstallSession(Context context, int expectedSessionId,
                                                     boolean markCancelled) {
        final SharedPreferences prefs = getInstallPrefs(context);
        if (prefs == null) {
            return;
        }
        final int storedId = prefs.getInt(KEY_ACTIVE_SESSION_ID, -1);
        final int targetId = expectedSessionId > 0 ? expectedSessionId : storedId;
        boolean changed = false;
        SharedPreferences.Editor edit = null;
        if (storedId > 0 && (expectedSessionId <= 0 || storedId == expectedSessionId)) {
            edit = prefs.edit();
            edit.putInt(KEY_ACTIVE_SESSION_ID, -1);
            edit.putLong(KEY_ACTIVE_COMMITTED_AT_MS, 0L);
            changed = true;
        }
        if (markCancelled && targetId > 0) {
            if (edit == null) {
                edit = prefs.edit();
            }
            edit.putInt(KEY_CANCELLED_SESSION_ID, targetId);
            changed = true;
        }
        if (changed) {
            edit.commit();
        }
    }

    private boolean isInstallCallbackCurrentLocked(int sessionId, long cbInstanceId, long cbTaskGen) {
        if (disposed) {
            return false;
        }
        if (activeInstallSessionId <= 0 || sessionId != activeInstallSessionId) {
            return false;
        }
        if (cbInstanceId != 0L && cbInstanceId != instanceId) {
            return false;
        }
        if (cbTaskGen != 0L && cbTaskGen != activeInstallTaskGeneration) {
            return false;
        }
        if (currentGeneration != activeInstallTaskGeneration) {
            return false;
        }
        return snapshot.state == UpdatePolicy.State.INSTALLING;
    }

    private void onPendingUserAction(int sessionId, long cbInstanceId, long cbTaskGen) {
        final long gen;
        final UpdatePolicy.Snapshot next;
        synchronized (stateLock) {
            if (!isInstallCallbackCurrentLocked(sessionId, cbInstanceId, cbTaskGen)) {
                return;
            }
            final UpdatePolicy.Snapshot cur = snapshot;
            gen = currentGeneration;
            next = new UpdatePolicy.Snapshot(
                UpdatePolicy.State.INSTALLING, cur.manifest,
                cur.totalBytes, cur.totalBytes, "",
                "请在系统弹窗中确认安装更新", false, false, cur.pendingApkPath);
            this.snapshot = next;
        }
        postIfGenerationCurrent(gen, next);
    }

    private void onInstallCallback(Context context, int sessionId, long cbInstanceId, long cbTaskGen,
                                   int status, String systemMessage) {
        if (status == PackageInstaller.STATUS_PENDING_USER_ACTION) {
            onPendingUserAction(sessionId, cbInstanceId, cbTaskGen);
            return;
        }
        final long gen;
        final UpdatePolicy.Snapshot next;
        final Context prefsContext = context != null ? context : appContext;
        synchronized (stateLock) {
            if (!isInstallCallbackCurrentLocked(sessionId, cbInstanceId, cbTaskGen)) {
                if (activeInstallSessionId != sessionId && sessionId > 0) {
                    clearPersistedInstallSession(prefsContext, sessionId, false);
                }
                return;
            }
            final UpdatePolicy.Snapshot cur = snapshot;
            clearActiveAndPersistedInstallLocked(false);
            gen = ++currentGeneration;
            if (status == PackageInstaller.STATUS_SUCCESS) {
                next = new UpdatePolicy.Snapshot(
                    UpdatePolicy.State.UP_TO_DATE, cur.manifest,
                    0L, 0L, "", "更新安装完成", false, false, "");
            } else {
                final String errMsg = UpdatePolicy.mapPackageInstallerStatusMessage(status, systemMessage);
                final boolean sigMismatch = UpdatePolicy.isSignatureMismatchError(errMsg);
                next = new UpdatePolicy.Snapshot(
                    UpdatePolicy.State.FAILED, cur.manifest,
                    0L, cur.manifest != null ? cur.manifest.size : 0L,
                    errMsg, "", false, sigMismatch, "");
            }
            this.snapshot = next;
        }
        if (status == PackageInstaller.STATUS_SUCCESS) {
            cleanupCachedApksAsync();
        }
        postIfGenerationCurrent(gen, next);
    }

    private boolean isTaskActive(long taskId) {
        synchronized (stateLock) {
            return isTaskActiveLocked(taskId);
        }
    }

    private boolean isTaskActiveLocked(long taskId) {
        return !disposed && taskId > 0L && currentGeneration == taskId;
    }

    private void runCheckManifest(long taskId, String mirrorPrefix, boolean silent) {
        if (!isTaskActive(taskId)) {
            return;
        }
        String rawJson;
        try {
            final String targetUrl = applyMirror(UpdatePolicy.MANIFEST_URL, mirrorPrefix);
            rawJson = manifestFetcher.fetch(taskId, targetUrl, mirrorPrefix);
        } catch (Exception err) {
            if (!isTaskActive(taskId)) {
                return;
            }
            final String msg = formatNetworkError("检查更新失败", err);
            publishCheckFailure(taskId, msg, silent);
            return;
        }
        if (!isTaskActive(taskId)) {
            return;
        }

        final String verifiedJson;
        try {
            verifiedJson = NativeBridge.parseAndVerifyUpdateManifest(
                rawJson, currentVersionName, UpdatePolicy.PLATFORM_KEY);
        } catch (Throwable err) {
            publishCheckFailure(taskId, "本地签名校验组件异常：" + err.getMessage(), silent);
            return;
        }
        if (!isTaskActive(taskId)) {
            return;
        }

        try {
            final JSONObject obj = new JSONObject(verifiedJson != null ? verifiedJson : "{}");
            if (!obj.optBoolean("ok", false)) {
                final String err = obj.optString("error", "更新清单校验失败");
                publishCheckFailure(taskId, err, silent);
                return;
            }
            final UpdatePolicy.ManifestInfo info = new UpdatePolicy.ManifestInfo(
                obj.optString("version", ""),
                obj.optString("tag", ""),
                obj.optString("publishedAt", ""),
                obj.optString("releaseUrl", UpdatePolicy.DEFAULT_RELEASES_URL),
                obj.optString("notes", ""),
                obj.optString("url", ""),
                obj.optString("sha256", ""),
                obj.optLong("size", 0L),
                obj.optString("signature", ""),
                obj.optBoolean("hasUpdate", false),
                obj.optBoolean("hasArtifact", false));

            if (!info.hasUpdate) {
                publishForTask(taskId, new UpdatePolicy.Snapshot(
                    UpdatePolicy.State.UP_TO_DATE, info, 0L, 0L,
                    "", "当前已是最新版本（v" + currentVersionName + "）",
                    silent, false, ""));
                return;
            }
            if (!info.hasArtifact) {
                publishForTask(taskId, new UpdatePolicy.Snapshot(
                    UpdatePolicy.State.AVAILABLE, info, 0L, 0L,
                    "", "发现新版本 v" + info.version + "（该版本暂未发布 Android 安装包，可前往 Releases 查看）",
                    silent, false, ""));
                return;
            }
            publishForTask(taskId, new UpdatePolicy.Snapshot(
                UpdatePolicy.State.AVAILABLE, info, 0L, info.size,
                "", "发现新版本 v" + info.version,
                silent, false, ""));
        } catch (Exception err) {
            publishCheckFailure(taskId, "解析更新清单结果失败", silent);
        }
    }

    private void publishCheckFailure(long taskId, String errorMessage, boolean silent) {
        if (silent) {
            publishForTask(taskId, new UpdatePolicy.Snapshot(
                UpdatePolicy.State.IDLE, null, 0L, 0L,
                "", "自动检查暂未连上，可稍后手动重试", true, false, ""));
        } else {
            publishForTask(taskId, new UpdatePolicy.Snapshot(
                UpdatePolicy.State.FAILED, null, 0L, 0L,
                errorMessage, "", false, false, ""));
        }
    }

    private void runDownloadVerifyAndInstall(long taskId,
                                             UpdatePolicy.ManifestInfo manifest,
                                             String mirrorPrefix) {
        if (!isTaskActive(taskId)) {
            return;
        }
        if (!UpdatePolicy.isAllowedArtifactUrl(manifest.artifactUrl)) {
            publishForTask(taskId, new UpdatePolicy.Snapshot(
                UpdatePolicy.State.FAILED, manifest, 0L, manifest.size,
                "安装包下载地址未通过官方白名单校验", "", false, false, ""));
            return;
        }
        if (manifest.size <= 0L || manifest.size > UpdatePolicy.MAX_APK_BYTES) {
            publishForTask(taskId, new UpdatePolicy.Snapshot(
                UpdatePolicy.State.FAILED, manifest, 0L, manifest.size,
                "安装包大小异常，已中止下载", "", false, false, ""));
            return;
        }

        final File updatesDir = new File(appContext.getCacheDir(), UPDATES_SUBDIR);
        if (!updatesDir.exists() && !updatesDir.mkdirs()) {
            publishForTask(taskId, new UpdatePolicy.Snapshot(
                UpdatePolicy.State.FAILED, manifest, 0L, manifest.size,
                "无法创建更新缓存目录", "", false, false, ""));
            return;
        }
        cleanupDirectory(updatesDir);

        final File partFile = new File(updatesDir, "deskmate-update.apk.part");
        final File apkFile = new File(updatesDir, "deskmate-update.apk");

        try {
            final String downloadUrl = applyMirror(manifest.artifactUrl, mirrorPrefix);
            downloadFile(taskId, downloadUrl, mirrorPrefix, manifest, partFile);
        } catch (Exception err) {
            if (!isTaskActive(taskId)) {
                return;
            }
            deleteQuietly(partFile);
            publishForTask(taskId, new UpdatePolicy.Snapshot(
                UpdatePolicy.State.FAILED, manifest, 0L, manifest.size,
                formatNetworkError("下载安装包失败", err), "", false, false, ""));
            return;
        }

        if (!isTaskActive(taskId)) {
            return;
        }

        if (!partFile.renameTo(apkFile)) {
            if (!isTaskActive(taskId)) {
                return;
            }
            deleteQuietly(partFile);
            publishForTask(taskId, new UpdatePolicy.Snapshot(
                UpdatePolicy.State.FAILED, manifest, 0L, manifest.size,
                "保存安装包缓存失败", "", false, false, ""));
            return;
        }

        if (!publishForTask(taskId, new UpdatePolicy.Snapshot(
            UpdatePolicy.State.VERIFYING, manifest, manifest.size, manifest.size,
            "", "正在校验 SHA-256 与 Ed25519 签名…", false, false, ""))) {
            return;
        }

        final String cryptoError;
        try {
            cryptoError = NativeBridge.verifyUpdateArtifactFile(
                apkFile.getAbsolutePath(),
                manifest.version,
                UpdatePolicy.PLATFORM_KEY,
                manifest.sha256,
                manifest.size,
                manifest.signature);
        } catch (Throwable err) {
            if (!isTaskActive(taskId)) {
                return;
            }
            deleteQuietly(apkFile);
            publishForTask(taskId, new UpdatePolicy.Snapshot(
                UpdatePolicy.State.FAILED, manifest, 0L, manifest.size,
                "签名校验失败：" + err.getMessage(), "", false, false, ""));
            return;
        }

        if (!isTaskActive(taskId)) {
            return;
        }

        if (cryptoError != null && !cryptoError.isEmpty()) {
            deleteQuietly(apkFile);
            publishForTask(taskId, new UpdatePolicy.Snapshot(
                UpdatePolicy.State.FAILED, manifest, 0L, manifest.size,
                cryptoError, "", false, false, ""));
            return;
        }

        final String archiveError = verifyApkArchiveMetadata(apkFile);
        if (!isTaskActive(taskId)) {
            return;
        }
        if (!archiveError.isEmpty()) {
            deleteQuietly(apkFile);
            final boolean sigMismatch = UpdatePolicy.isSignatureMismatchError(archiveError);
            publishForTask(taskId, new UpdatePolicy.Snapshot(
                UpdatePolicy.State.FAILED, manifest, 0L, manifest.size,
                archiveError, "", false, sigMismatch, ""));
            return;
        }

        if (!canRequestPackageInstalls()) {
            publishForTask(taskId, new UpdatePolicy.Snapshot(
                UpdatePolicy.State.AWAITING_PERMISSION, manifest,
                manifest.size, manifest.size, "",
                "安装包已通过签名校验，请先允许「桌伴副屏」安装未知应用",
                false, false, apkFile.getAbsolutePath()));
            return;
        }

        proceedToInstallSession(taskId, manifest, apkFile);
    }

    private void proceedToInstallSession(long taskId, UpdatePolicy.ManifestInfo manifest, File apkFile) {
        if (!isTaskActive(taskId)) {
            return;
        }
        if (apkFile == null || !apkFile.isFile()) {
            publishForTask(taskId, new UpdatePolicy.Snapshot(
                UpdatePolicy.State.FAILED, manifest, 0L, manifest != null ? manifest.size : 0L,
                "更新安装包不存在，请重新下载", "", false, false, ""));
            return;
        }
        if (!publishForTask(taskId, new UpdatePolicy.Snapshot(
            UpdatePolicy.State.INSTALLING, manifest,
            apkFile.length(), apkFile.length(), "",
            "正在准备系统安装器…", false, false, apkFile.getAbsolutePath()))) {
            return;
        }
        submitInstallSession(taskId, manifest, apkFile);
    }

    private void submitInstallSession(long taskId, UpdatePolicy.ManifestInfo manifest, File apkFile) {
        executor.execute(() -> {
            if (!isTaskActive(taskId)) {
                return;
            }
            PackageInstaller.Session session = null;
            int sessionId = -1;
            try {
                // Re-verify integrity immediately before feeding the APK to PackageInstaller
                // to close any TOCTOU window (e.g. while returning from system settings).
                if (manifest != null) {
                    final String reverifyErr = NativeBridge.verifyUpdateArtifactFile(
                        apkFile.getAbsolutePath(),
                        manifest.version,
                        UpdatePolicy.PLATFORM_KEY,
                        manifest.sha256,
                        manifest.size,
                        manifest.signature);
                    if (!isTaskActive(taskId)) {
                        return;
                    }
                    if (reverifyErr != null && !reverifyErr.isEmpty()) {
                        deleteQuietly(apkFile);
                        publishForTask(taskId, new UpdatePolicy.Snapshot(
                            UpdatePolicy.State.FAILED, manifest, 0L, manifest.size,
                            reverifyErr, "", false, false, ""));
                        return;
                    }
                }
                if (!isTaskActive(taskId)) {
                    return;
                }
                final PackageInstaller installer = appContext.getPackageManager().getPackageInstaller();
                final PackageInstaller.SessionParams params = new PackageInstaller.SessionParams(
                    PackageInstaller.SessionParams.MODE_FULL_INSTALL);
                params.setAppPackageName(appContext.getPackageName());
                params.setSize(apkFile.length());
                sessionId = installer.createSession(params);
                session = installer.openSession(sessionId);

                final byte[] buf = new byte[64 * 1024];
                try (InputStream in = new FileInputStream(apkFile);
                     OutputStream out = session.openWrite("deskmate-update.apk", 0L, apkFile.length())) {
                    int n;
                    while ((n = in.read(buf)) >= 0) {
                        if (!isTaskActive(taskId)) {
                            session.abandon();
                            session.close();
                            session = null;
                            return;
                        }
                        if (n > 0) {
                            out.write(buf, 0, n);
                        }
                    }
                    session.fsync(out);
                }

                if (!registerActiveInstallSession(taskId, sessionId)) {
                    session.abandon();
                    session.close();
                    session = null;
                    return;
                }

                final Intent callbackIntent = new Intent(appContext, UpdateInstallReceiver.class);
                callbackIntent.setAction(UpdateInstallReceiver.ACTION_INSTALL_RESULT);
                callbackIntent.setPackage(appContext.getPackageName());
                callbackIntent.putExtra(UpdateInstallReceiver.EXTRA_INSTALL_INSTANCE_ID, instanceId);
                callbackIntent.putExtra(UpdateInstallReceiver.EXTRA_INSTALL_TASK_GEN, taskId);
                callbackIntent.putExtra(UpdateInstallReceiver.EXTRA_INSTALL_SESSION_ID, sessionId);
                int piFlags = PendingIntent.FLAG_UPDATE_CURRENT;
                if (Build.VERSION.SDK_INT >= 31) {
                    piFlags |= PendingIntent.FLAG_MUTABLE;
                }
                final PendingIntent pendingIntent = PendingIntent.getBroadcast(
                    appContext, sessionId, callbackIntent, piFlags);
                session.commit(pendingIntent.getIntentSender());
                session.close();
                session = null;
            } catch (Throwable err) {
                Log.w(TAG, "PackageInstaller commit failed", err);
                clearActiveInstallIfMatches(taskId, sessionId);
                if (session != null) {
                    try {
                        session.abandon();
                    } catch (Throwable ignored) {
                    }
                    try {
                        session.close();
                    } catch (Throwable ignored) {
                    }
                }
                if (!isTaskActive(taskId)) {
                    return;
                }
                final String msg = err.getMessage() != null && !err.getMessage().isEmpty()
                    ? ("无法启动安装器：" + err.getMessage())
                    : "无法启动系统安装器，请前往 Releases 手动安装";
                publishForTask(taskId, new UpdatePolicy.Snapshot(
                    UpdatePolicy.State.FAILED, manifest, 0L,
                    manifest != null ? manifest.size : 0L,
                    msg, "", false, false, ""));
            }
        });
    }

    private String fetchManifestString(long taskId, String startUrl, String mirrorPrefix)
            throws Exception {
        final HttpsURLConnection conn = openWithValidatedRedirects(taskId, startUrl, mirrorPrefix, false);
        synchronized (stateLock) {
            if (!isTaskActiveLocked(taskId)) {
                conn.disconnect();
                throw new IllegalStateException("已取消");
            }
            activeConnection = conn;
        }
        try {
            final int code = conn.getResponseCode();
            if (code != HttpURLConnection.HTTP_OK) {
                throw new IllegalStateException("HTTP " + code);
            }
            final long contentLen = conn.getContentLengthLong();
            if (contentLen > UpdatePolicy.MAX_MANIFEST_BYTES) {
                throw new IllegalStateException("更新清单体积超过安全限制");
            }
            final ByteArrayOutputStream out = new ByteArrayOutputStream();
            final byte[] buf = new byte[16 * 1024];
            try (InputStream in = conn.getInputStream()) {
                int total = 0;
                int n;
                while ((n = in.read(buf)) >= 0) {
                    if (!isTaskActive(taskId)) {
                        throw new IllegalStateException("已取消");
                    }
                    if (n == 0) {
                        continue;
                    }
                    total += n;
                    if (total > UpdatePolicy.MAX_MANIFEST_BYTES) {
                        throw new IllegalStateException("更新清单体积超过安全限制");
                    }
                    out.write(buf, 0, n);
                }
            }
            return new String(out.toByteArray(), StandardCharsets.UTF_8);
        } finally {
            synchronized (stateLock) {
                if (activeConnection == conn) {
                    activeConnection = null;
                }
            }
            conn.disconnect();
        }
    }

    private void downloadFile(long taskId, String startUrl, String mirrorPrefix,
                              UpdatePolicy.ManifestInfo manifest, File destFile)
            throws Exception {
        final HttpsURLConnection conn = openWithValidatedRedirects(taskId, startUrl, mirrorPrefix, true);
        synchronized (stateLock) {
            if (!isTaskActiveLocked(taskId)) {
                conn.disconnect();
                throw new IllegalStateException("已取消");
            }
            activeConnection = conn;
        }
        try {
            final int code = conn.getResponseCode();
            if (code != HttpURLConnection.HTTP_OK) {
                throw new IllegalStateException("HTTP " + code);
            }
            final long declaredLen = conn.getContentLengthLong();
            if (declaredLen > 0L && (declaredLen > UpdatePolicy.MAX_APK_BYTES || declaredLen != manifest.size)) {
                throw new IllegalStateException("服务器返回的文件大小与签名清单不一致");
            }
            final byte[] buf = new byte[64 * 1024];
            long received = 0L;
            long lastNotify = 0L;
            try (InputStream in = conn.getInputStream();
                 OutputStream out = new FileOutputStream(destFile)) {
                int n;
                while ((n = in.read(buf)) >= 0) {
                    if (!isTaskActive(taskId)) {
                        throw new IllegalStateException("已取消");
                    }
                    if (n == 0) {
                        continue;
                    }
                    received += n;
                    if (received > manifest.size || received > UpdatePolicy.MAX_APK_BYTES) {
                        throw new IllegalStateException("下载内容超过清单声明大小，已中止");
                    }
                    out.write(buf, 0, n);
                    final long now = android.os.SystemClock.uptimeMillis();
                    if (now - lastNotify >= PROGRESS_THROTTLE_MS || received == manifest.size) {
                        lastNotify = now;
                        publishForTask(taskId, new UpdatePolicy.Snapshot(
                            UpdatePolicy.State.DOWNLOADING, manifest,
                            received, manifest.size, "",
                            "正在下载安装包…", false, false, ""));
                    }
                }
            }
            if (received != manifest.size) {
                throw new IllegalStateException("下载不完整（" + received + " / " + manifest.size + " 字节）");
            }
        } finally {
            synchronized (stateLock) {
                if (activeConnection == conn) {
                    activeConnection = null;
                }
            }
            conn.disconnect();
        }
    }

    private HttpsURLConnection openWithValidatedRedirects(long taskId,
                                                          String initialUrl,
                                                          String mirrorPrefix,
                                                          boolean identityEncoding) throws Exception {
        String currentUrl = initialUrl;
        for (int hops = 0; hops <= UpdatePolicy.MAX_REDIRECTS; hops++) {
            if (!isTaskActive(taskId)) {
                throw new IllegalStateException("已取消");
            }
            if (!currentUrl.startsWith("https://") || UpdatePolicy.hasControlOrWhitespace(currentUrl)) {
                throw new SecurityException("仅允许 HTTPS 安全连接");
            }
            final URL url = new URL(currentUrl);
            final HttpURLConnection raw = (HttpURLConnection) url.openConnection();
            if (!(raw instanceof HttpsURLConnection)) {
                raw.disconnect();
                throw new SecurityException("拒绝非 HTTPS 连接");
            }
            final HttpsURLConnection conn = (HttpsURLConnection) raw;
            conn.setInstanceFollowRedirects(false);
            conn.setUseCaches(false);
            conn.setConnectTimeout(CONNECT_TIMEOUT_MS);
            conn.setReadTimeout(READ_TIMEOUT_MS);
            conn.setRequestProperty("Accept", "application/json, application/vnd.android.package-archive, */*");
            conn.setRequestProperty("User-Agent", "DeskMate-Android/" + currentVersionName);
            if (identityEncoding) {
                conn.setRequestProperty("Accept-Encoding", "identity");
            }

            final int code = conn.getResponseCode();
            if (code == HttpURLConnection.HTTP_MOVED_PERM
                    || code == HttpURLConnection.HTTP_MOVED_TEMP
                    || code == HttpURLConnection.HTTP_SEE_OTHER
                    || code == 307
                    || code == 308) {
                final String location = conn.getHeaderField("Location");
                conn.disconnect();
                if (hops == UpdatePolicy.MAX_REDIRECTS) {
                    throw new IllegalStateException("重定向次数过多");
                }
                final String nextUrl = UpdatePolicy.resolveRedirectUrl(currentUrl, location);
                if (!UpdatePolicy.isAllowedRedirectUrl(currentUrl, nextUrl, mirrorPrefix)) {
                    throw new SecurityException("重定向目标不在安全白名单内或尝试降级为 HTTP");
                }
                currentUrl = nextUrl;
                continue;
            }
            return conn;
        }
        throw new IllegalStateException("重定向次数过多");
    }

    private String verifyApkArchiveMetadata(File apkFile) {
        final PackageManager pm = appContext.getPackageManager();
        final int sigFlag = Build.VERSION.SDK_INT >= 28
            ? PackageManager.GET_SIGNING_CERTIFICATES
            : PackageManager.GET_SIGNATURES;
        final PackageInfo archiveInfo = pm.getPackageArchiveInfo(apkFile.getAbsolutePath(), sigFlag);
        if (archiveInfo == null) {
            return "无法解析下载的安装包，文件可能已损坏";
        }
        final long archiveCode = Build.VERSION.SDK_INT >= 28
            ? archiveInfo.getLongVersionCode()
            : archiveInfo.versionCode;
        final String archiveCert = extractFirstCertSha256(archiveInfo);

        String installedCert = "";
        try {
            final PackageInfo installedInfo = pm.getPackageInfo(appContext.getPackageName(), sigFlag);
            installedCert = extractFirstCertSha256(installedInfo);
        } catch (Throwable err) {
            Log.w(TAG, "Unable to read installed cert SHA-256", err);
        }

        return UpdatePolicy.evaluateArchiveCheck(
            appContext.getPackageName(),
            archiveInfo.packageName,
            currentVersionCode,
            archiveCode,
            installedCert,
            archiveCert);
    }

    @SuppressWarnings("deprecation")
    private static String extractFirstCertSha256(PackageInfo info) {
        if (info == null) {
            return "";
        }
        Signature[] sigs = null;
        if (Build.VERSION.SDK_INT >= 28) {
            final SigningInfo signingInfo = info.signingInfo;
            if (signingInfo != null) {
                sigs = signingInfo.hasMultipleSigners()
                    ? signingInfo.getApkContentsSigners()
                    : signingInfo.getSigningCertificateHistory();
            }
        } else {
            sigs = info.signatures;
        }
        if (sigs == null || sigs.length == 0 || sigs[0] == null) {
            return "";
        }
        try {
            final MessageDigest md = MessageDigest.getInstance("SHA-256");
            final byte[] digest = md.digest(sigs[0].toByteArray());
            final StringBuilder sb = new StringBuilder(digest.length * 2);
            for (byte b : digest) {
                final int v = b & 0xFF;
                sb.append(Character.forDigit(v >>> 4, 16));
                sb.append(Character.forDigit(v & 0x0F, 16));
            }
            return sb.toString();
        } catch (Exception ignored) {
            return "";
        }
    }

    private String applyMirror(String url, String mirrorPrefix) {
        try {
            final String nativeResult = NativeBridge.applyUpdateMirrorPrefix(url, mirrorPrefix);
            if (nativeResult != null && !nativeResult.isEmpty()) {
                return nativeResult;
            }
        } catch (Throwable ignored) {
        }
        return UpdatePolicy.applyMirrorPrefix(url, mirrorPrefix);
    }

    /**
     * Publishes a snapshot from an async task only if its generation token is
     * still current both when enqueuing and at the exact main-thread commit point.
     */
    boolean publishForTask(long taskId, UpdatePolicy.Snapshot next) {
        if (!isTaskActive(taskId)) {
            return false;
        }
        mainHandler.post(() -> {
            final Listener target;
            synchronized (stateLock) {
                if (!isTaskActiveLocked(taskId)) {
                    return;
                }
                this.snapshot = next;
                target = this.listener;
            }
            if (target != null) {
                target.onUpdateSnapshot(next);
            }
        });
        return true;
    }

    long currentTaskGeneration() {
        synchronized (stateLock) {
            return currentGeneration;
        }
    }

    private void postIfGenerationCurrent(long gen, UpdatePolicy.Snapshot next) {
        mainHandler.post(() -> {
            final Listener target;
            synchronized (stateLock) {
                if (!isTaskActiveLocked(gen)) {
                    return;
                }
                target = this.listener;
            }
            if (target != null) {
                target.onUpdateSnapshot(next);
            }
        });
    }

    private void cleanupCachedApksAsync() {
        executor.execute(() -> {
            final File dir = new File(appContext.getCacheDir(), UPDATES_SUBDIR);
            if (dir.isDirectory()) {
                cleanupDirectory(dir);
            }
        });
    }

    private static void cleanupDirectory(File dir) {
        final File[] files = dir.listFiles();
        if (files == null) {
            return;
        }
        for (File f : files) {
            if (f != null && f.isFile()) {
                deleteQuietly(f);
            }
        }
    }

    private static void deleteQuietly(File file) {
        if (file != null && file.exists()) {
            //noinspection ResultOfMethodCallIgnored
            file.delete();
        }
    }

    private static String formatNetworkError(String prefix, Exception err) {
        final String detail = err != null && err.getMessage() != null ? err.getMessage().trim() : "";
        if (detail.isEmpty()) {
            return prefix + "，请检查网络或切换 GitHub 加速线路后重试";
        }
        if (err instanceof SecurityException) {
            return prefix + "：" + detail;
        }
        return prefix + "（" + detail + "）";
    }
}
