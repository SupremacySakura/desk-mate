package dev.deskmate.client;

import android.content.Context;
import android.content.pm.PackageManager;
import android.os.Handler;
import android.os.Looper;

import java.io.File;
import java.io.IOException;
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

    private static final class Fixture implements AutoCloseable {
        final Handler handler = new Handler(Looper.getMainLooper());
        final RecordingExecutor executor = new RecordingExecutor();
        final List<UpdatePolicy.Snapshot> events = new CopyOnWriteArrayList<>();
        final Context context = new Context(new File(System.getProperty("java.io.tmpdir")), new PackageManager(), "dev.deskmate.client");
        final AppUpdater updater;

        Fixture(AppUpdater.ManifestFetcher fetcher) {
            NativeBridge.reset();
            this.updater = new AppUpdater(context, "2.5.3", 253L, events::add, handler, executor, fetcher);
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
}
