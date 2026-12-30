package dev.deskmate.client;

import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.IntentSender;
import android.content.pm.PackageInstaller;
import android.content.pm.PackageManager;
import android.os.Handler;
import android.os.Looper;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;

/**
 * Host-side regression tests compiling and exercising the real AppUpdater.java
 * with controllable Handler, ExecutorService, ManifestFetcher, and NativeBridge stubs.
 */
final class AppUpdaterRaceTest {
    private static int checks;

    private static final String UP_TO_DATE_JSON =
        "{\"ok\":true,\"hasUpdate\":false,\"hasArtifact\":false,\"version\":\"2.5.3\"}";
    private static final String AVAILABLE_V260_JSON =
        "{\"ok\":true,\"hasUpdate\":true,\"hasArtifact\":true,\"version\":\"2.6.0\","
        + "\"tag\":\"v2.6.0\",\"url\":\"https://github.com/SupremacySakura/desk-mate/releases/download/v2.6.0/app.apk\","
        + "\"sha256\":\"abc\",\"size\":1024,\"signature\":\"sig\"}";
    private static final String AVAILABLE_STALE_V999_JSON =
        "{\"ok\":true,\"hasUpdate\":true,\"hasArtifact\":true,\"version\":\"9.9.9\","
        + "\"tag\":\"v9.9.9\",\"url\":\"https://github.com/SupremacySakura/desk-mate/releases/download/v9.9.9/app.apk\","
        + "\"sha256\":\"def\",\"size\":2048,\"signature\":\"sig2\"}";
    private static final String AVAILABLE_NO_ARTIFACT_JSON =
        "{\"ok\":true,\"hasUpdate\":true,\"hasArtifact\":false,\"version\":\"2.6.1\",\"tag\":\"v2.6.1\"}";
    private static final String VERIFY_ERROR_JSON =
        "{\"ok\":false,\"error\":\"stale verification error\"}";

    private static void check(boolean cond, String msg) {
        checks++;
        if (!cond) {
            throw new AssertionError("FAIL: " + msg);
        }
    }

    private static void checkEq(Object expected, Object actual, String msg) {
        checks++;
        if (expected == null ? actual != null : !expected.equals(actual)) {
            throw new AssertionError("FAIL: " + msg + " (expected=" + expected + ", actual=" + actual + ")");
        }
    }

    private static void awaitLatch(CountDownLatch latch, String name) throws InterruptedException {
        check(latch.await(5, TimeUnit.SECONDS), "timed out waiting for " + name);
    }

    private static void awaitFuture(Future<?> future, String name) throws Exception {
        future.get(5, TimeUnit.SECONDS);
        check(true, "future completed: " + name);
    }

    private static final class RecordingExecutor extends java.util.concurrent.AbstractExecutorService {
        private final ExecutorService delegate = Executors.newCachedThreadPool(r -> {
            final Thread t = new Thread(r, "AppUpdaterRaceTestWorker");
            t.setDaemon(true);
            return t;
        });
        private final List<Runnable> captured = new CopyOnWriteArrayList<>();
        private final AtomicBoolean manualMode = new AtomicBoolean(false);

        void setManual(boolean manual) {
            manualMode.set(manual);
        }

        List<Runnable> drainCaptured() {
            final List<Runnable> out = new ArrayList<>(captured);
            captured.clear();
            return out;
        }

        Future<?> runAsync(Runnable r) {
            return delegate.submit(r);
        }

        @Override
        public void execute(Runnable command) {
            if (manualMode.get()) {
                captured.add(command);
            } else {
                delegate.execute(command);
            }
        }

        @Override
        public void shutdown() {
            delegate.shutdown();
        }

        @Override
        public List<Runnable> shutdownNow() {
            return delegate.shutdownNow();
        }

        @Override
        public boolean isShutdown() {
            return delegate.isShutdown();
        }

        @Override
        public boolean isTerminated() {
            return delegate.isTerminated();
        }

        @Override
        public boolean awaitTermination(long timeout, TimeUnit unit) throws InterruptedException {
            return delegate.awaitTermination(timeout, unit);
        }
    }

    private static final class FakePackageInstaller extends PackageInstaller {
        final int sessionIdToReturn;
        final boolean throwOnCommit;
        volatile int committedCount;

        FakePackageInstaller(int sessionIdToReturn, boolean throwOnCommit) {
            this.sessionIdToReturn = sessionIdToReturn;
            this.throwOnCommit = throwOnCommit;
        }

        @Override
        public int createSession(SessionParams params) {
            return sessionIdToReturn;
        }

        @Override
        public Session openSession(int sessionId) {
            return new Session() {
                @Override
                public OutputStream openWrite(String name, long offsetBytes, long lengthBytes) {
                    return new ByteArrayOutputStream();
                }

                @Override
                public void commit(IntentSender statusReceiver) {
                    if (throwOnCommit) {
                        throw new RuntimeException("commit failed");
                    }
                    committedCount++;
                }
            };
        }
    }

    private static final class FakePackageManager extends PackageManager {
        final FakePackageInstaller installer;

        FakePackageManager(FakePackageInstaller installer) {
            this.installer = installer;
        }

        @Override
        public PackageInstaller getPackageInstaller() {
            return installer;
        }
    }

    private static UpdatePolicy.ManifestInfo sampleManifest(String version, long size) {
        return new UpdatePolicy.ManifestInfo(
            version, "v" + version, "", UpdatePolicy.DEFAULT_RELEASES_URL, "",
            "https://github.com/SupremacySakura/desk-mate/releases/download/v" + version + "/app.apk",
            "abc", size, "sig", true, true);
    }

    private static File writeTempApk(String name, int size) throws IOException {
        final File f = File.createTempFile(name, ".apk");
        f.deleteOnExit();
        try (FileOutputStream out = new FileOutputStream(f)) {
            out.write(new byte[size]);
        }
        return f;
    }

    private static Fixture newInstallFixture(AppUpdater.ManifestFetcher fetcher,
                                             int sessionId,
                                             boolean throwOnCommit) {
        return newInstallFixture(fetcher, sessionId, throwOnCommit, true);
    }

    private static Fixture newRecreatedInstallFixture(AppUpdater.ManifestFetcher fetcher,
                                                      int sessionId,
                                                      boolean throwOnCommit) {
        return newInstallFixture(fetcher, sessionId, throwOnCommit, false);
    }

    private static Fixture newInstallFixture(AppUpdater.ManifestFetcher fetcher,
                                             int sessionId,
                                             boolean throwOnCommit,
                                             boolean resetPrefs) {
        NativeBridge.reset();
        if (resetPrefs) {
            Context.resetSharedPreferencesForTest();
        }
        PendingIntent.lastBroadcastIntent = null;
        PendingIntent.lastRequestCode = -1;
        final FakePackageInstaller installer = new FakePackageInstaller(sessionId, throwOnCommit);
        final FakePackageManager pm = new FakePackageManager(installer);
        final Handler handler = new Handler(Looper.getMainLooper());
        final RecordingExecutor executor = new RecordingExecutor();
        final List<UpdatePolicy.Snapshot> events = new CopyOnWriteArrayList<>();
        final Context context = new Context(new File(System.getProperty("java.io.tmpdir")), pm, "dev.deskmate.client");
        final AppUpdater updater = new AppUpdater(context, "2.5.3", 253L, events::add, handler, executor, fetcher);
        return new Fixture(handler, executor, events, context, updater, installer);
    }

    private static Intent buildInstallCallbackIntent(int sessionId, long instanceId, long taskGen,
                                                     int status, String message, Intent confirmIntent) {
        final Intent intent = new Intent();
        intent.setAction(UpdateInstallReceiver.ACTION_INSTALL_RESULT);
        intent.putExtra(PackageInstaller.EXTRA_SESSION_ID, sessionId);
        intent.putExtra(UpdateInstallReceiver.EXTRA_INSTALL_SESSION_ID, sessionId);
        intent.putExtra(UpdateInstallReceiver.EXTRA_INSTALL_INSTANCE_ID, instanceId);
        intent.putExtra(UpdateInstallReceiver.EXTRA_INSTALL_TASK_GEN, taskGen);
        intent.putExtra(PackageInstaller.EXTRA_STATUS, status);
        if (message != null) {
            intent.putExtra(PackageInstaller.EXTRA_STATUS_MESSAGE, message);
        }
        if (confirmIntent != null) {
            intent.putExtra(Intent.EXTRA_INTENT, confirmIntent);
        }
        return intent;
    }

    private static final class Fixture implements AutoCloseable {
        final Handler handler;
        final RecordingExecutor executor;
        final List<UpdatePolicy.Snapshot> events;
        final Context context;
        final AppUpdater updater;
        final FakePackageInstaller installer;

        Fixture(AppUpdater.ManifestFetcher fetcher) {
            NativeBridge.reset();
            this.handler = new Handler(Looper.getMainLooper());
            this.executor = new RecordingExecutor();
            this.events = new CopyOnWriteArrayList<>();
            this.context = new Context(new File(System.getProperty("java.io.tmpdir")), new PackageManager(), "dev.deskmate.client");
            this.updater = new AppUpdater(context, "2.5.3", 253L, events::add, handler, executor, fetcher);
            this.installer = null;
        }

        Fixture(Handler handler, RecordingExecutor executor, List<UpdatePolicy.Snapshot> events,
                Context context, AppUpdater updater, FakePackageInstaller installer) {
            this.handler = handler;
            this.executor = executor;
            this.events = events;
            this.context = context;
            this.updater = updater;
            this.installer = installer;
        }

        @Override
        public void close() {
            updater.dispose();
            executor.shutdownNow();
            NativeBridge.reset();
        }
    }

    public static void main(String[] args) throws Exception {
        testStaleManifestSuccessIgnoredAfterCancelAndRestart();
        testStaleManifestAvailableIgnoredAfterCancelAndRestart();
        testStaleManifestVerifyErrorJsonIgnoredAfterCancelAndRestart();
        testStaleManifestVerifyExceptionIgnoredAfterCancelAndRestart();
        testStaleManifestMalformedJsonIgnoredAfterCancelAndRestart();
        testStaleFetchExceptionIgnoredAfterCancelAndRestart();
        testQueuedCallbackBeforeCancelDroppedAtMainThreadCommitPoint();
        testQueuedFailureAndProgressCallbacksDroppedAtCommitPoint();
        testCancelWithoutRestartDropsQueuedStaleResult();
        testCancelWithExistingManifestRestoresAvailable();
        testDisposeDropsQueuedCallbacksAndBlocksNewChecks();
        testNormalCheckLifecycleAndSilentFailure();
        testConcurrentStressNoStaleOverwrite();
        testStaleInstallCallbackFromOldInstanceIgnored();
        testStaleInstallCallbackAfterCancelAndNewCheckIgnored();
        testMatchingActiveInstallLifecycleAndDuplicateIgnored();
        testInstallCommitFailureClearsActiveSession();
        testReceiverLaunchesConfirmAfterDisposeWithNoActiveInstance();
        testReceiverLaunchesConfirmWithRecreatedIdleInstance();
        testReceiverRejectsStaleCallbacksWhenNewInstanceIsChecking();
        testReceiverRejectsConfirmAfterExplicitCancelAndDispose();
        testReceiverTerminalSuccessClearsPersistedSessionAndBlocksDuplicateConfirm();
        testReceiverCollidingSessionIdDoesNotClearActiveNewSession();
        testSilentAutoCheckDefersAndPreservesPersistedInstallConfirm();
        System.out.println("AppUpdaterRaceTest passed (" + checks + " checks)");
    }

    private static void testStaleManifestSuccessIgnoredAfterCancelAndRestart() throws Exception {
        final CountDownLatch task1InVerify = new CountDownLatch(1);
        final CountDownLatch releaseTask1 = new CountDownLatch(1);
        final CountDownLatch task1Done = new CountDownLatch(1);
        final AtomicInteger fetchCount = new AtomicInteger();

        try (Fixture f = new Fixture((taskId, url, mirror) -> {
            final int n = fetchCount.incrementAndGet();
            return n == 1 ? UP_TO_DATE_JSON : AVAILABLE_V260_JSON;
        })) {
            NativeBridge.manifestVerifier = (raw, ver, platform) -> {
                if (UP_TO_DATE_JSON.equals(raw)) {
                    task1InVerify.countDown();
                    try {
                        releaseTask1.await(5, TimeUnit.SECONDS);
                    } finally {
                        task1Done.countDown();
                    }
                    return UP_TO_DATE_JSON;
                }
                return raw;
            };

            f.executor.setManual(true);
            f.updater.checkForUpdates("", false);
            final long gen1 = f.updater.currentTaskGeneration();
            final List<Runnable> first = f.executor.drainCaptured();
            checkEq(1, first.size(), "task 1 submitted");
            final Future<?> f1 = f.executor.runAsync(first.get(0));
            awaitLatch(task1InVerify, "task1 inside parseAndVerifyUpdateManifest");

            // Cancel check #1 and immediately start check #2 while task #1 is still in-flight.
            f.updater.cancel();
            final long cancelGen = f.updater.currentTaskGeneration();
            check(cancelGen > gen1, "cancel increments generation");
            checkEq(UpdatePolicy.State.IDLE, f.updater.getSnapshot().state, "state IDLE after cancel");

            f.updater.checkForUpdates("", false);
            final long gen2 = f.updater.currentTaskGeneration();
            check(gen2 > cancelGen, "check #2 increments generation");
            checkEq(UpdatePolicy.State.CHECKING, f.updater.getSnapshot().state, "state CHECKING for check #2");

            // Release stale task #1 returning UP_TO_DATE.
            releaseTask1.countDown();
            awaitLatch(task1Done, "task1 verify finished");
            awaitFuture(f1, "task1 runnable finished");

            // Drain main handler: only check #2's CHECKING must commit.
            f.handler.drainAll();
            checkEq(UpdatePolicy.State.CHECKING, f.updater.getSnapshot().state,
                "stale UP_TO_DATE must not overwrite check #2 CHECKING");
            for (UpdatePolicy.Snapshot ev : f.events) {
                check(ev.state != UpdatePolicy.State.UP_TO_DATE,
                    "listener must not receive stale UP_TO_DATE");
            }
            checkEq(UpdatePolicy.State.CHECKING, f.events.get(f.events.size() - 1).state,
                "latest listener event is CHECKING");

            // Now run check #2 (along with cancel()'s cleanup task) and confirm it completes normally.
            final List<Runnable> second = f.executor.drainCaptured();
            checkEq(2, second.size(), "cancel cleanup and task 2 submitted");
            for (Runnable r : second) {
                awaitFuture(f.executor.runAsync(r), "second batch runnable finished");
            }
            f.handler.drainAll();
            checkEq(UpdatePolicy.State.AVAILABLE, f.updater.getSnapshot().state, "check #2 commits AVAILABLE");
            checkEq("2.6.0", f.updater.getSnapshot().manifest.version, "check #2 version is 2.6.0");
        }
    }

    private static void testStaleManifestAvailableIgnoredAfterCancelAndRestart() throws Exception {
        final CountDownLatch task1InVerify = new CountDownLatch(1);
        final CountDownLatch releaseTask1 = new CountDownLatch(1);

        try (Fixture f = new Fixture((taskId, url, mirror) ->
            taskId == 1L ? AVAILABLE_STALE_V999_JSON : AVAILABLE_V260_JSON)) {
            NativeBridge.manifestVerifier = (raw, ver, platform) -> {
                if (AVAILABLE_STALE_V999_JSON.equals(raw)) {
                    task1InVerify.countDown();
                    releaseTask1.await(5, TimeUnit.SECONDS);
                }
                return raw;
            };

            f.executor.setManual(true);
            f.updater.checkForUpdates("", false);
            final Future<?> f1 = f.executor.runAsync(f.executor.drainCaptured().get(0));
            awaitLatch(task1InVerify, "task1 in verify");

            f.updater.cancel();
            f.updater.checkForUpdates("", false);

            releaseTask1.countDown();
            awaitFuture(f1, "stale task1");
            f.handler.drainAll();

            checkEq(UpdatePolicy.State.CHECKING, f.updater.getSnapshot().state,
                "stale v9.9.9 AVAILABLE must not overwrite check #2");
            for (UpdatePolicy.Snapshot ev : f.events) {
                check(ev.manifest == null || !"9.9.9".equals(ev.manifest.version),
                    "listener must not receive stale v9.9.9 manifest");
            }
        }
    }

    private static void testStaleManifestVerifyErrorJsonIgnoredAfterCancelAndRestart() throws Exception {
        runStaleVerifyCase("verify error JSON", (raw, ver, platform) -> VERIFY_ERROR_JSON);
    }

    private static void testStaleManifestVerifyExceptionIgnoredAfterCancelAndRestart() throws Exception {
        runStaleVerifyCase("verify RuntimeException", (raw, ver, platform) -> {
            throw new RuntimeException("boom from verifier");
        });
    }

    private static void testStaleManifestMalformedJsonIgnoredAfterCancelAndRestart() throws Exception {
        runStaleVerifyCase("malformed JSON", (raw, ver, platform) -> "not-json");
    }

    private static void runStaleVerifyCase(String label, NativeBridge.ManifestVerifier afterLatch) throws Exception {
        final CountDownLatch task1InVerify = new CountDownLatch(1);
        final CountDownLatch releaseTask1 = new CountDownLatch(1);

        try (Fixture f = new Fixture((taskId, url, mirror) -> UP_TO_DATE_JSON)) {
            NativeBridge.manifestVerifier = (raw, ver, platform) -> {
                task1InVerify.countDown();
                releaseTask1.await(5, TimeUnit.SECONDS);
                return afterLatch.verify(raw, ver, platform);
            };

            f.executor.setManual(true);
            f.updater.checkForUpdates("", false);
            final Future<?> f1 = f.executor.runAsync(f.executor.drainCaptured().get(0));
            awaitLatch(task1InVerify, label + " entered verify");

            f.updater.cancel();
            f.updater.checkForUpdates("", false);

            releaseTask1.countDown();
            awaitFuture(f1, label + " task1 exited");
            f.handler.drainAll();

            checkEq(UpdatePolicy.State.CHECKING, f.updater.getSnapshot().state,
                label + ": state must remain CHECKING");
            for (UpdatePolicy.Snapshot ev : f.events) {
                check(ev.state != UpdatePolicy.State.FAILED,
                    label + ": listener must not receive stale FAILED");
            }
        }
    }

    private static void testStaleFetchExceptionIgnoredAfterCancelAndRestart() throws Exception {
        final CountDownLatch task1InFetch = new CountDownLatch(1);
        final CountDownLatch releaseTask1 = new CountDownLatch(1);

        try (Fixture f = new Fixture((taskId, url, mirror) -> {
            task1InFetch.countDown();
            releaseTask1.await(5, TimeUnit.SECONDS);
            throw new IOException("connection reset");
        })) {
            f.executor.setManual(true);
            f.updater.checkForUpdates("", false);
            final Future<?> f1 = f.executor.runAsync(f.executor.drainCaptured().get(0));
            awaitLatch(task1InFetch, "task1 in fetch");

            f.updater.cancel();
            f.updater.checkForUpdates("", false);

            releaseTask1.countDown();
            awaitFuture(f1, "task1 fetch exception finished");
            f.handler.drainAll();

            checkEq(UpdatePolicy.State.CHECKING, f.updater.getSnapshot().state,
                "stale fetch IOException must not overwrite check #2");
            for (UpdatePolicy.Snapshot ev : f.events) {
                check(ev.state != UpdatePolicy.State.FAILED,
                    "listener must not receive stale fetch FAILED");
            }
        }
    }

    private static void testQueuedCallbackBeforeCancelDroppedAtMainThreadCommitPoint() throws Exception {
        try (Fixture f = new Fixture((taskId, url, mirror) -> UP_TO_DATE_JSON)) {
            f.executor.setManual(true);
            f.updater.checkForUpdates("", false);
            final List<Runnable> first = f.executor.drainCaptured();

            // Task #1 completes completely and posts its UP_TO_DATE callback to mainHandler
            // BEFORE cancel() is called!
            awaitFuture(f.executor.runAsync(first.get(0)), "task1 completed and posted callback");
            check(f.handler.pendingCount() >= 2, "initial CHECKING and stale UP_TO_DATE queued on mainHandler");

            // Snapshot must NOT have been prematurely mutated on the background thread.
            checkEq(UpdatePolicy.State.CHECKING, f.updater.getSnapshot().state,
                "background thread must not mutate snapshot before main-thread commit");

            // Now user cancels and immediately starts check #2 BEFORE mainHandler executes task #1's callback.
            f.updater.cancel();
            f.updater.checkForUpdates("", false);

            // Drain all queued callbacks (including task #1's already-posted UP_TO_DATE and cancel's IDLE).
            f.handler.drainAll();

            checkEq(UpdatePolicy.State.CHECKING, f.updater.getSnapshot().state,
                "queued stale UP_TO_DATE must be dropped at commit point");
            checkEq(1, f.events.size(), "only check #2 CHECKING callback should be delivered");
            checkEq(UpdatePolicy.State.CHECKING, f.events.get(0).state, "delivered event is CHECKING");
        }
    }

    private static void testQueuedFailureAndProgressCallbacksDroppedAtCommitPoint() throws Exception {
        try (Fixture f = new Fixture((taskId, url, mirror) -> UP_TO_DATE_JSON)) {
            final UpdatePolicy.ManifestInfo manifest = new UpdatePolicy.ManifestInfo(
                "2.6.0", "v2.6.0", "", UpdatePolicy.DEFAULT_RELEASES_URL, "",
                "https://github.com/SupremacySakura/desk-mate/releases/download/v2.6.0/app.apk",
                "abc", 1000L, "sig", true, true);

            f.executor.setManual(true);
            f.updater.checkForUpdates("", false);
            final long gen1 = f.updater.currentTaskGeneration();

            // Simulate progress, verifying, and failure callbacks posted by task #1 while gen1 is active.
            check(f.updater.publishForTask(gen1, new UpdatePolicy.Snapshot(
                UpdatePolicy.State.DOWNLOADING, manifest, 500L, 1000L, "", "50%", false, false, "")),
                "stale progress enqueued while gen1 active");
            check(f.updater.publishForTask(gen1, new UpdatePolicy.Snapshot(
                UpdatePolicy.State.VERIFYING, manifest, 1000L, 1000L, "", "verifying", false, false, "")),
                "stale verifying enqueued while gen1 active");
            check(f.updater.publishForTask(gen1, new UpdatePolicy.Snapshot(
                UpdatePolicy.State.FAILED, manifest, 0L, 1000L, "stale error", "", false, false, "")),
                "stale failure enqueued while gen1 active");

            // Cancel + start check #2 before main thread drains.
            f.updater.cancel();
            f.updater.checkForUpdates("", false);

            // Publishing for gen1 after cancel must be rejected immediately.
            check(!f.updater.publishForTask(gen1, new UpdatePolicy.Snapshot(
                UpdatePolicy.State.UP_TO_DATE, manifest, 0L, 0L, "", "late", false, false, "")),
                "late publishForTask rejected immediately");

            f.handler.drainAll();
            checkEq(UpdatePolicy.State.CHECKING, f.updater.getSnapshot().state,
                "state stays CHECKING after dropping queued stale callbacks");
            checkEq(1, f.events.size(), "only check #2 CHECKING delivered");
        }
    }

    private static void testCancelWithoutRestartDropsQueuedStaleResult() throws Exception {
        try (Fixture f = new Fixture((taskId, url, mirror) -> UP_TO_DATE_JSON)) {
            f.executor.setManual(true);
            f.updater.checkForUpdates("", false);
            awaitFuture(f.executor.runAsync(f.executor.drainCaptured().get(0)), "task1 posted UP_TO_DATE");

            f.updater.cancel();
            f.handler.drainAll();

            checkEq(UpdatePolicy.State.IDLE, f.updater.getSnapshot().state, "state stays IDLE after cancel");
            checkEq(1, f.events.size(), "only cancel IDLE delivered");
            checkEq(UpdatePolicy.State.IDLE, f.events.get(0).state, "delivered event is IDLE");
        }
    }

    private static void testCancelWithExistingManifestRestoresAvailable() throws Exception {
        try (Fixture f = new Fixture((taskId, url, mirror) -> AVAILABLE_V260_JSON)) {
            f.executor.setManual(true);
            f.updater.checkForUpdates("", false);
            awaitFuture(f.executor.runAsync(f.executor.drainCaptured().get(0)), "check completed");
            f.handler.drainAll();
            checkEq(UpdatePolicy.State.AVAILABLE, f.updater.getSnapshot().state, "AVAILABLE before cancel");

            f.updater.cancel();
            f.handler.drainAll();
            checkEq(UpdatePolicy.State.AVAILABLE, f.updater.getSnapshot().state, "AVAILABLE preserved after cancel");
            checkEq("已取消下载", f.updater.getSnapshot().statusMessage, "cancel status message");
        }
    }

    private static void testDisposeDropsQueuedCallbacksAndBlocksNewChecks() throws Exception {
        try (Fixture f = new Fixture((taskId, url, mirror) -> UP_TO_DATE_JSON)) {
            f.executor.setManual(true);
            f.updater.checkForUpdates("", false);
            awaitFuture(f.executor.runAsync(f.executor.drainCaptured().get(0)), "task1 posted");

            f.updater.dispose();
            f.updater.checkForUpdates("", false);
            f.handler.drainAll();

            checkEq(0, f.events.size(), "disposed updater must not deliver queued callbacks");
        }
    }

    private static void testNormalCheckLifecycleAndSilentFailure() throws Exception {
        // 1. Up-to-date
        try (Fixture f = new Fixture((taskId, url, mirror) -> UP_TO_DATE_JSON)) {
            f.executor.setManual(true);
            f.updater.checkForUpdates("", false);
            awaitFuture(f.executor.runAsync(f.executor.drainCaptured().get(0)), "up-to-date check");
            f.handler.drainAll();
            checkEq(UpdatePolicy.State.UP_TO_DATE, f.updater.getSnapshot().state, "up-to-date state");
            checkEq(2, f.events.size(), "CHECKING then UP_TO_DATE");
        }

        // 2. Available without artifact
        try (Fixture f = new Fixture((taskId, url, mirror) -> AVAILABLE_NO_ARTIFACT_JSON)) {
            f.executor.setManual(true);
            f.updater.checkForUpdates("", false);
            awaitFuture(f.executor.runAsync(f.executor.drainCaptured().get(0)), "no-artifact check");
            f.handler.drainAll();
            checkEq(UpdatePolicy.State.AVAILABLE, f.updater.getSnapshot().state, "available without artifact");
            check(!f.updater.getSnapshot().manifest.hasArtifact, "hasArtifact false");
        }

        // 3. Manual failure -> FAILED
        try (Fixture f = new Fixture((taskId, url, mirror) -> {
            throw new IOException("offline");
        })) {
            f.executor.setManual(true);
            f.updater.checkForUpdates("", false);
            awaitFuture(f.executor.runAsync(f.executor.drainCaptured().get(0)), "manual failure");
            f.handler.drainAll();
            checkEq(UpdatePolicy.State.FAILED, f.updater.getSnapshot().state, "manual check failure is FAILED");
        }

        // 4. Silent failure -> IDLE
        try (Fixture f = new Fixture((taskId, url, mirror) -> {
            throw new IOException("offline");
        })) {
            f.executor.setManual(true);
            f.updater.checkForUpdates("", true);
            awaitFuture(f.executor.runAsync(f.executor.drainCaptured().get(0)), "silent failure");
            f.handler.drainAll();
            checkEq(UpdatePolicy.State.IDLE, f.updater.getSnapshot().state, "silent check failure is IDLE");
        }
    }

    private static void testConcurrentStressNoStaleOverwrite() throws Exception {
        final int rounds = 40;
        final List<Future<?>> allTasks = new ArrayList<>();
        try (Fixture f = new Fixture((taskId, url, mirror) ->
            "{\"ok\":true,\"hasUpdate\":true,\"hasArtifact\":true,\"version\":\"2.6." + taskId + "\","
            + "\"tag\":\"v2.6." + taskId + "\",\"url\":\"https://github.com/SupremacySakura/desk-mate/releases/download/v2.6." + taskId + "/app.apk\","
            + "\"sha256\":\"abc\",\"size\":1024,\"signature\":\"sig\"}")) {
            NativeBridge.manifestVerifier = (raw, ver, platform) -> {
                Thread.sleep((Math.abs(raw.hashCode()) % 7) + 1L);
                return raw;
            };
            f.executor.setManual(true);

            long lastGen = -1L;
            for (int i = 0; i < rounds; i++) {
                f.updater.checkForUpdates("", false);
                lastGen = f.updater.currentTaskGeneration();
                final List<Runnable> captured = f.executor.drainCaptured();
                for (Runnable r : captured) {
                    allTasks.add(f.executor.runAsync(r));
                }
                if (i < rounds - 1) {
                    f.updater.cancel();
                }
            }
            for (Future<?> fut : allTasks) {
                awaitFuture(fut, "stress task");
            }
            f.handler.drainAll();

            checkEq(UpdatePolicy.State.AVAILABLE, f.updater.getSnapshot().state,
                "final stress state must be AVAILABLE from last generation");
            checkEq("2.6." + lastGen, f.updater.getSnapshot().manifest.version,
                "final stress version must match last generation " + lastGen);
        }
    }

    private static long startRealInstallSession(Fixture f, File apk, UpdatePolicy.ManifestInfo manifest)
            throws Exception {
        f.executor.setManual(true);
        f.updater.checkForUpdates("", false);
        final long genAwaiting = f.updater.currentTaskGeneration();
        f.executor.drainCaptured(); // skip manifest fetch
        check(f.updater.publishForTask(genAwaiting, new UpdatePolicy.Snapshot(
            UpdatePolicy.State.AWAITING_PERMISSION, manifest,
            apk.length(), apk.length(), "", "awaiting", false, false, apk.getAbsolutePath())),
            "publish AWAITING_PERMISSION");
        f.handler.drainAll();
        f.updater.onHostResumed();
        final long installGen = f.updater.currentTaskGeneration();
        f.handler.drainAll();
        final List<Runnable> tasks = f.executor.drainCaptured();
        checkEq(1, tasks.size(), "submitInstallSession task scheduled");
        awaitFuture(f.executor.runAsync(tasks.get(0)), "submitInstallSession");
        return installGen;
    }

    private static void testStaleInstallCallbackFromOldInstanceIgnored() throws Exception {
        final File apk = writeTempApk("old_inst", 64);
        final UpdatePolicy.ManifestInfo manifest = sampleManifest("2.6.0", apk.length());
        final Fixture oldFix = newInstallFixture((t, u, m) -> AVAILABLE_V260_JSON, 101, false);
        final long oldInstanceId = oldFix.updater.getInstanceId();
        final long oldInstallGen;
        final Intent capturedIntent;
        try {
            oldInstallGen = startRealInstallSession(oldFix, apk, manifest);
            checkEq(1, oldFix.installer.committedCount, "old install committed");
            capturedIntent = PendingIntent.lastBroadcastIntent;
            check(capturedIntent != null, "callback Intent created");
            checkEq(oldInstanceId,
                capturedIntent.getLongExtra(UpdateInstallReceiver.EXTRA_INSTALL_INSTANCE_ID, 0L),
                "callback Intent carries old instanceId");
            checkEq(oldInstallGen,
                capturedIntent.getLongExtra(UpdateInstallReceiver.EXTRA_INSTALL_TASK_GEN, 0L),
                "callback Intent carries old taskGen");
            checkEq(101,
                capturedIntent.getIntExtra(UpdateInstallReceiver.EXTRA_INSTALL_SESSION_ID, -1),
                "callback Intent carries sessionId 101");
        } finally {
            oldFix.close();
        }

        // Activity recreated: new AppUpdater instance starts a fresh checkForUpdates().
        try (Fixture newFix = newInstallFixture((t, u, m) -> AVAILABLE_V260_JSON, 101, false)) {
            check(newFix.updater.getInstanceId() != oldInstanceId, "new instance has distinct id");
            newFix.executor.setManual(true);
            newFix.updater.checkForUpdates("", false);
            final long newCheckGen = newFix.updater.currentTaskGeneration();
            newFix.handler.drainAll();
            checkEq(UpdatePolicy.State.CHECKING, newFix.updater.getSnapshot().state,
                "new instance is CHECKING");
            final int eventsBefore = newFix.events.size();

            // Late callbacks from old instance (sessionId=101) arrive with old extras.
            check(!AppUpdater.isInstallCallbackCurrent(101, oldInstanceId, oldInstallGen),
                "old callback must not be current");
            AppUpdater.notifyPendingUserAction(101, oldInstanceId, oldInstallGen);
            AppUpdater.notifyInstallCallback(101, oldInstanceId, oldInstallGen,
                PackageInstaller.STATUS_SUCCESS, "");
            AppUpdater.notifyInstallCallback(101, oldInstanceId, oldInstallGen,
                PackageInstaller.STATUS_FAILURE, "stale failure");
            // Even without custom extras, new instance has no active install session.
            AppUpdater.notifyInstallCallback(101, 0L, 0L,
                PackageInstaller.STATUS_FAILURE, "stale failure no extras");
            newFix.handler.drainAll();

            checkEq(newCheckGen, newFix.updater.currentTaskGeneration(),
                "stale callback must NOT bump new instance generation");
            checkEq(UpdatePolicy.State.CHECKING, newFix.updater.getSnapshot().state,
                "new instance must remain CHECKING");
            checkEq(eventsBefore, newFix.events.size(),
                "new instance listener must NOT receive stale install events");

            // New instance's checkForUpdates completes normally.
            for (Runnable r : newFix.executor.drainCaptured()) {
                awaitFuture(newFix.executor.runAsync(r), "new checkForUpdates");
            }
            newFix.handler.drainAll();
            checkEq(UpdatePolicy.State.AVAILABLE, newFix.updater.getSnapshot().state,
                "new check completes AVAILABLE");

            // Even if the new instance starts a NEW install that happens to reuse sessionId=101,
            // the old instance's callback carrying oldInstanceId must STILL be ignored!
            final long newInstallGen = startRealInstallSession(newFix, apk, manifest);
            final int eventsBeforeReused = newFix.events.size();
            check(!AppUpdater.isInstallCallbackCurrent(101, oldInstanceId, oldInstallGen),
                "old instanceId callback rejected even if sessionId collides");
            AppUpdater.notifyInstallCallback(101, oldInstanceId, oldInstallGen,
                PackageInstaller.STATUS_FAILURE, "colliding sessionId");
            newFix.handler.drainAll();
            checkEq(newInstallGen, newFix.updater.currentTaskGeneration(),
                "colliding sessionId from old instance must not bump generation");
            checkEq(UpdatePolicy.State.INSTALLING, newFix.updater.getSnapshot().state,
                "new install remains INSTALLING");
            checkEq(eventsBeforeReused, newFix.events.size(),
                "no event emitted for colliding old instance callback");
        }
    }

    private static void testStaleInstallCallbackAfterCancelAndNewCheckIgnored() throws Exception {
        final File apk = writeTempApk("cancel_inst", 64);
        final UpdatePolicy.ManifestInfo manifest = sampleManifest("2.6.0", apk.length());
        try (Fixture f = newInstallFixture((t, u, m) -> AVAILABLE_V260_JSON, 101, false)) {
            final long installGen = startRealInstallSession(f, apk, manifest);
            final long instId = f.updater.getInstanceId();
            check(AppUpdater.isInstallCallbackCurrent(101, instId, installGen),
                "active install session is current before cancel");

            f.updater.cancel();
            f.updater.checkForUpdates("", false);
            final long checkGen = f.updater.currentTaskGeneration();
            f.handler.drainAll();
            final int eventsBefore = f.events.size();

            check(!AppUpdater.isInstallCallbackCurrent(101, instId, installGen),
                "cancelled install callback is no longer current");
            AppUpdater.notifyPendingUserAction(101, instId, installGen);
            AppUpdater.notifyInstallCallback(101, instId, installGen,
                PackageInstaller.STATUS_SUCCESS, "");
            AppUpdater.notifyInstallCallback(101, instId, installGen,
                PackageInstaller.STATUS_FAILURE, "late fail");
            f.handler.drainAll();

            checkEq(checkGen, f.updater.currentTaskGeneration(),
                "late callback after cancel must NOT bump generation");
            checkEq(UpdatePolicy.State.CHECKING, f.updater.getSnapshot().state,
                "state stays CHECKING after late install callback");
            checkEq(eventsBefore, f.events.size(),
                "listener must NOT receive late callback after cancel");
        }
    }

    private static void testMatchingActiveInstallLifecycleAndDuplicateIgnored() throws Exception {
        final File apk = writeTempApk("match_ok", 64);
        final UpdatePolicy.ManifestInfo manifest = sampleManifest("2.6.0", apk.length());

        // 1. PENDING_USER_ACTION -> STATUS_SUCCESS -> duplicate late STATUS_FAILURE ignored
        try (Fixture f = newInstallFixture((t, u, m) -> AVAILABLE_V260_JSON, 202, false)) {
            final long installGen = startRealInstallSession(f, apk, manifest);
            final long instId = f.updater.getInstanceId();

            // Mismatched sessionId ignored
            AppUpdater.notifyInstallCallback(101, instId, installGen,
                PackageInstaller.STATUS_FAILURE, "wrong session");
            f.handler.drainAll();
            checkEq(UpdatePolicy.State.INSTALLING, f.updater.getSnapshot().state,
                "mismatched sessionId must be ignored");

            // Matching PENDING_USER_ACTION keeps INSTALLING and session active
            AppUpdater.notifyPendingUserAction(202, instId, installGen);
            f.handler.drainAll();
            checkEq(UpdatePolicy.State.INSTALLING, f.updater.getSnapshot().state,
                "PENDING_USER_ACTION keeps INSTALLING");
            checkEq("请在系统弹窗中确认安装更新", f.updater.getSnapshot().statusMessage,
                "PENDING_USER_ACTION updates status message");
            check(AppUpdater.isInstallCallbackCurrent(202, instId, installGen),
                "PENDING_USER_ACTION must keep session active");

            // Matching STATUS_SUCCESS completes install
            AppUpdater.notifyInstallCallback(202, instId, installGen,
                PackageInstaller.STATUS_SUCCESS, "");
            f.handler.drainAll();
            final long successGen = f.updater.currentTaskGeneration();
            checkEq(UpdatePolicy.State.UP_TO_DATE, f.updater.getSnapshot().state,
                "matching STATUS_SUCCESS transitions to UP_TO_DATE");
            check(!AppUpdater.isInstallCallbackCurrent(202, instId, installGen),
                "terminal STATUS_SUCCESS clears active session");

            // Duplicate late failure ignored
            AppUpdater.notifyInstallCallback(202, instId, installGen,
                PackageInstaller.STATUS_FAILURE, "duplicate");
            f.handler.drainAll();
            checkEq(successGen, f.updater.currentTaskGeneration(),
                "duplicate callback after STATUS_SUCCESS must not bump generation");
            checkEq(UpdatePolicy.State.UP_TO_DATE, f.updater.getSnapshot().state,
                "state stays UP_TO_DATE");
        }

        // 2. Matching STATUS_FAILURE -> duplicate late STATUS_SUCCESS ignored
        try (Fixture f = newInstallFixture((t, u, m) -> AVAILABLE_V260_JSON, 303, false)) {
            final long installGen = startRealInstallSession(f, apk, manifest);
            final long instId = f.updater.getInstanceId();

            AppUpdater.notifyInstallCallback(303, instId, installGen,
                PackageInstaller.STATUS_FAILURE, "disk error");
            f.handler.drainAll();
            final long failGen = f.updater.currentTaskGeneration();
            checkEq(UpdatePolicy.State.FAILED, f.updater.getSnapshot().state,
                "matching STATUS_FAILURE transitions to FAILED");

            AppUpdater.notifyInstallCallback(303, instId, installGen,
                PackageInstaller.STATUS_SUCCESS, "");
            f.handler.drainAll();
            checkEq(failGen, f.updater.currentTaskGeneration(),
                "duplicate callback after STATUS_FAILURE must not bump generation");
            checkEq(UpdatePolicy.State.FAILED, f.updater.getSnapshot().state,
                "state stays FAILED");
        }
    }

    private static void testInstallCommitFailureClearsActiveSession() throws Exception {
        final File apk = writeTempApk("commit_fail", 64);
        final UpdatePolicy.ManifestInfo manifest = sampleManifest("2.6.0", apk.length());
        try (Fixture f = newInstallFixture((t, u, m) -> AVAILABLE_V260_JSON, 404, true)) {
            final long installGen = startRealInstallSession(f, apk, manifest);
            final long instId = f.updater.getInstanceId();
            f.handler.drainAll();
            checkEq(UpdatePolicy.State.FAILED, f.updater.getSnapshot().state,
                "commit failure publishes FAILED");
            check(!AppUpdater.isInstallCallbackCurrent(404, instId, installGen),
                "commit failure clears active session");
            check(!AppUpdater.isPersistedInstallSessionValid(f.context, 404),
                "commit failure clears persisted session");
        }
    }

    private static void testReceiverLaunchesConfirmAfterDisposeWithNoActiveInstance() throws Exception {
        final File apk = writeTempApk("recreate_null", 64);
        final UpdatePolicy.ManifestInfo manifest = sampleManifest("2.6.0", apk.length());
        final Fixture oldFix = newInstallFixture((t, u, m) -> AVAILABLE_V260_JSON, 101, false);
        final long oldInstId = oldFix.updater.getInstanceId();
        final long oldGen;
        try {
            oldGen = startRealInstallSession(oldFix, apk, manifest);
            check(AppUpdater.isPersistedInstallSessionValid(oldFix.context, 101),
                "persisted session 101 recorded before commit");
        } finally {
            oldFix.close();
        }

        // Simulate fresh process context receiving broadcast while activeInstanceRef is null.
        final Context receiverCtx = new Context(
            new File(System.getProperty("java.io.tmpdir")), new PackageManager(), "dev.deskmate.client");
        final Intent confirm = new Intent("android.content.pm.action.CONFIRM_INSTALL", null);
        final Intent broadcast = buildInstallCallbackIntent(
            101, oldInstId, oldGen, PackageInstaller.STATUS_PENDING_USER_ACTION, null, confirm);
        new UpdateInstallReceiver().onReceive(receiverCtx, broadcast);

        checkEq(1, receiverCtx.startedActivities.size(),
            "confirm Intent MUST launch when old AppUpdater disposed and no new instance exists");
        checkEq(confirm, receiverCtx.startedActivities.get(0),
            "launched intent must be the confirm intent");
        check((confirm.getFlags() & Intent.FLAG_ACTIVITY_NEW_TASK) != 0,
            "confirm intent must include FLAG_ACTIVITY_NEW_TASK");
    }

    private static void testReceiverLaunchesConfirmWithRecreatedIdleInstance() throws Exception {
        final File apk = writeTempApk("recreate_idle", 64);
        final UpdatePolicy.ManifestInfo manifest = sampleManifest("2.6.0", apk.length());
        final Fixture oldFix = newInstallFixture((t, u, m) -> AVAILABLE_V260_JSON, 101, false);
        final long oldInstId = oldFix.updater.getInstanceId();
        final long oldGen;
        try {
            oldGen = startRealInstallSession(oldFix, apk, manifest);
        } finally {
            oldFix.close();
        }

        try (Fixture newFix = newRecreatedInstallFixture((t, u, m) -> AVAILABLE_V260_JSON, 102, false)) {
            checkEq(UpdatePolicy.State.IDLE, newFix.updater.getSnapshot().state, "new instance is IDLE");
            final int eventsBefore = newFix.events.size();
            final Intent confirm = new Intent("android.content.pm.action.CONFIRM_INSTALL", null);
            final Intent broadcast = buildInstallCallbackIntent(
                101, oldInstId, oldGen, PackageInstaller.STATUS_PENDING_USER_ACTION, null, confirm);
            new UpdateInstallReceiver().onReceive(newFix.context, broadcast);
            newFix.handler.drainAll();

            checkEq(1, newFix.context.startedActivities.size(),
                "confirm Intent MUST launch when recreated AppUpdater is IDLE");
            checkEq(UpdatePolicy.State.IDLE, newFix.updater.getSnapshot().state,
                "new IDLE instance state must not be corrupted by old pending action");
            checkEq(eventsBefore, newFix.events.size(),
                "new IDLE instance listener must not receive stale install state event");
        }
    }

    private static void testReceiverRejectsStaleCallbacksWhenNewInstanceIsChecking() throws Exception {
        final File apk = writeTempApk("recreate_checking", 64);
        final UpdatePolicy.ManifestInfo manifest = sampleManifest("2.6.0", apk.length());
        final Fixture oldFix = newInstallFixture((t, u, m) -> AVAILABLE_V260_JSON, 101, false);
        final long oldInstId = oldFix.updater.getInstanceId();
        final long oldGen;
        try {
            oldGen = startRealInstallSession(oldFix, apk, manifest);
        } finally {
            oldFix.close();
        }

        try (Fixture newFix = newRecreatedInstallFixture((t, u, m) -> AVAILABLE_V260_JSON, 102, false)) {
            newFix.executor.setManual(true);
            newFix.updater.checkForUpdates("", false);
            final long newCheckGen = newFix.updater.currentTaskGeneration();
            newFix.handler.drainAll();
            checkEq(UpdatePolicy.State.CHECKING, newFix.updater.getSnapshot().state,
                "new instance is CHECKING");
            final int eventsBefore = newFix.events.size();

            final UpdateInstallReceiver receiver = new UpdateInstallReceiver();
            final Intent confirm = new Intent("android.content.pm.action.CONFIRM_INSTALL", null);
            receiver.onReceive(newFix.context, buildInstallCallbackIntent(
                101, oldInstId, oldGen, PackageInstaller.STATUS_PENDING_USER_ACTION, null, confirm));
            receiver.onReceive(newFix.context, buildInstallCallbackIntent(
                101, oldInstId, oldGen, PackageInstaller.STATUS_SUCCESS, "", null));
            receiver.onReceive(newFix.context, buildInstallCallbackIntent(
                101, oldInstId, oldGen, PackageInstaller.STATUS_FAILURE, "stale fail", null));
            newFix.handler.drainAll();

            checkEq(0, newFix.context.startedActivities.size(),
                "stale confirm UI MUST NOT launch while new update check is running");
            checkEq(newCheckGen, newFix.updater.currentTaskGeneration(),
                "stale callbacks must not bump new instance generation");
            checkEq(UpdatePolicy.State.CHECKING, newFix.updater.getSnapshot().state,
                "new instance must remain CHECKING");
            checkEq(eventsBefore, newFix.events.size(),
                "new instance listener must not receive stale install events");
        }
    }

    private static void testReceiverRejectsConfirmAfterExplicitCancelAndDispose() throws Exception {
        final File apk = writeTempApk("cancel_dispose", 64);
        final UpdatePolicy.ManifestInfo manifest = sampleManifest("2.6.0", apk.length());
        final Fixture oldFix = newInstallFixture((t, u, m) -> AVAILABLE_V260_JSON, 101, false);
        final long oldInstId = oldFix.updater.getInstanceId();
        final long oldGen;
        try {
            oldGen = startRealInstallSession(oldFix, apk, manifest);
            oldFix.updater.cancel();
            check(!AppUpdater.isPersistedInstallSessionValid(oldFix.context, 101),
                "cancel must invalidate persisted session 101");
        } finally {
            oldFix.close();
        }

        final Context receiverCtx = new Context(
            new File(System.getProperty("java.io.tmpdir")), new PackageManager(), "dev.deskmate.client");
        final Intent confirm = new Intent("android.content.pm.action.CONFIRM_INSTALL", null);
        new UpdateInstallReceiver().onReceive(receiverCtx, buildInstallCallbackIntent(
            101, oldInstId, oldGen, PackageInstaller.STATUS_PENDING_USER_ACTION, null, confirm));

        checkEq(0, receiverCtx.startedActivities.size(),
            "confirm Intent MUST NOT launch after explicit cancel() + dispose()");
    }

    private static void testReceiverTerminalSuccessClearsPersistedSessionAndBlocksDuplicateConfirm()
            throws Exception {
        final File apk = writeTempApk("term_clear", 64);
        final UpdatePolicy.ManifestInfo manifest = sampleManifest("2.6.0", apk.length());
        final Fixture oldFix = newInstallFixture((t, u, m) -> AVAILABLE_V260_JSON, 101, false);
        final long oldInstId = oldFix.updater.getInstanceId();
        final long oldGen;
        try {
            oldGen = startRealInstallSession(oldFix, apk, manifest);
            check(AppUpdater.isPersistedInstallSessionValid(oldFix.context, 101),
                "session 101 persisted");
        } finally {
            oldFix.close();
        }

        final Context receiverCtx = new Context(
            new File(System.getProperty("java.io.tmpdir")), new PackageManager(), "dev.deskmate.client");
        final UpdateInstallReceiver receiver = new UpdateInstallReceiver();
        receiver.onReceive(receiverCtx, buildInstallCallbackIntent(
            101, oldInstId, oldGen, PackageInstaller.STATUS_SUCCESS, "", null));
        check(!AppUpdater.isPersistedInstallSessionValid(receiverCtx, 101),
            "terminal STATUS_SUCCESS must clear persisted session 101");

        final Intent confirm = new Intent("android.content.pm.action.CONFIRM_INSTALL", null);
        receiver.onReceive(receiverCtx, buildInstallCallbackIntent(
            101, oldInstId, oldGen, PackageInstaller.STATUS_PENDING_USER_ACTION, null, confirm));
        checkEq(0, receiverCtx.startedActivities.size(),
            "duplicate late STATUS_PENDING_USER_ACTION after STATUS_SUCCESS must be rejected");
    }

    private static void testReceiverCollidingSessionIdDoesNotClearActiveNewSession() throws Exception {
        final File apk = writeTempApk("collide_101", 64);
        final UpdatePolicy.ManifestInfo manifest = sampleManifest("2.6.0", apk.length());
        final Fixture oldFix = newInstallFixture((t, u, m) -> AVAILABLE_V260_JSON, 101, false);
        final long oldInstId = oldFix.updater.getInstanceId();
        final long oldGen;
        try {
            oldGen = startRealInstallSession(oldFix, apk, manifest);
        } finally {
            oldFix.close();
        }

        try (Fixture newFix = newRecreatedInstallFixture((t, u, m) -> AVAILABLE_V260_JSON, 101, false)) {
            startRealInstallSession(newFix, apk, manifest);
            check(AppUpdater.isPersistedInstallSessionValid(newFix.context, 101),
                "new session 101 persisted");

            // Stale terminal failure from old instance with colliding sessionId=101 arrives.
            new UpdateInstallReceiver().onReceive(newFix.context, buildInstallCallbackIntent(
                101, oldInstId, oldGen, PackageInstaller.STATUS_FAILURE, "stale collide", null));
            newFix.handler.drainAll();

            checkEq(UpdatePolicy.State.INSTALLING, newFix.updater.getSnapshot().state,
                "new session remains INSTALLING");
            check(AppUpdater.isPersistedInstallSessionValid(newFix.context, 101),
                "colliding stale failure MUST NOT clear persisted state of active new session 101");
        }
    }

    private static void testSilentAutoCheckDefersAndPreservesPersistedInstallConfirm() throws Exception {
        final File apk = writeTempApk("silent_auto_101", 64);
        final UpdatePolicy.ManifestInfo manifest = sampleManifest("2.6.0", apk.length());
        final Fixture oldFix = newInstallFixture((t, u, m) -> AVAILABLE_V260_JSON, 101, false);
        final long oldInstId = oldFix.updater.getInstanceId();
        final long oldGen;
        try {
            oldGen = startRealInstallSession(oldFix, apk, manifest);
            check(AppUpdater.isPersistedInstallSessionValid(oldFix.context, 101),
                "before recreate: session 101 persisted");
        } finally {
            oldFix.close();
        }

        // Activity recreated: new AppUpdater is IDLE, and Home schedules a silent auto-check.
        try (Fixture newFix = newRecreatedInstallFixture((t, u, m) -> AVAILABLE_V260_JSON, 102, false)) {
            newFix.executor.setManual(true);
            check(newFix.updater.hasValidPersistedInstallSession(),
                "new instance sees valid persisted install session");
            newFix.updater.checkForUpdates("", true);
            newFix.handler.drainAll();

            checkEq(0, newFix.executor.drainCaptured().size(),
                "silent auto-check must be deferred while persisted install awaits confirmation");
            checkEq(UpdatePolicy.State.IDLE, newFix.updater.getSnapshot().state,
                "silent auto-check deferral keeps new instance IDLE");
            check(AppUpdater.isPersistedInstallSessionValid(newFix.context, 101),
                "silent auto-check MUST NOT clear persisted session 101");

            // Legitimate STATUS_PENDING_USER_ACTION broadcast arrives -> MUST launch confirm UI.
            final Intent confirm = new Intent("android.content.pm.action.CONFIRM_INSTALL", null);
            new UpdateInstallReceiver().onReceive(newFix.context, buildInstallCallbackIntent(
                101, oldInstId, oldGen, PackageInstaller.STATUS_PENDING_USER_ACTION, null, confirm));
            checkEq(1, newFix.context.startedActivities.size(),
                "real UpdateInstallReceiver must launch confirm dialog after deferred silent check");
            checkEq(confirm, newFix.context.startedActivities.get(0),
                "launched confirm intent matches session 101");
        }
    }
}
