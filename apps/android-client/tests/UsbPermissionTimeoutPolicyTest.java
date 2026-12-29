package dev.deskmate.client;

public final class UsbPermissionTimeoutPolicyTest {
    private static void assertEq(boolean expected, boolean actual, String msg) {
        if (expected != actual) {
            throw new AssertionError(msg + ": expected=" + expected + ", actual=" + actual);
        }
    }

    public static void main(String[] args) {
        final long timeout = UsbPermissionTimeoutPolicy.DEFAULT_TIMEOUT_MS;
        assertEq(false, UsbPermissionTimeoutPolicy.isExpired(0L, 20_000L, timeout),
            "unset request timestamp should not expire");
        assertEq(false, UsbPermissionTimeoutPolicy.isExpired(1_000L, 15_999L, timeout),
            "request just before 15s should stay pending");
        assertEq(true, UsbPermissionTimeoutPolicy.isExpired(1_000L, 16_000L, timeout),
            "request at exactly 15s should expire");
        assertEq(true, UsbPermissionTimeoutPolicy.isExpired(1_000L, 30_000L, timeout),
            "request past 15s should expire");
        assertEq(false, UsbPermissionTimeoutPolicy.isExpired(5_000L, 4_000L, timeout),
            "clock rewind should not falsely expire");
        assertEq(true, UsbPermissionTimeoutPolicy.isExpired(1_000L, 1_000L, 0L),
            "zero timeout expires immediately when requested");
        assertEq(true, UsbPermissionTimeoutPolicy.shouldResetOnAttach(false, false),
            "fresh attach without permission should reset pending flag");
        assertEq(false, UsbPermissionTimeoutPolicy.shouldResetOnAttach(true, false),
            "attach with permission already granted does not need reset");
        assertEq(false, UsbPermissionTimeoutPolicy.shouldResetOnAttach(false, true),
            "attach while auto-start suspended should not reset");
        System.out.println("UsbPermissionTimeoutPolicyTest: ALL PASSED");
    }
}
