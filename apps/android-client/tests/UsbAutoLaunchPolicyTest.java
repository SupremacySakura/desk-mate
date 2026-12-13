package dev.deskmate.client;

public final class UsbAutoLaunchPolicyTest {
    private static void assertEq(Object expected, Object actual, String msg) {
        if ((expected == null && actual != null)
                || (expected != null && !expected.equals(actual))) {
            throw new AssertionError(msg + ": expected=" + expected + ", actual=" + actual);
        }
    }

    public static void main(String[] args) {
        assertEq(true, UsbAutoLaunchPolicy.DEFAULT_ENABLED, "default should be enabled");
        assertEq("dev.deskmate.client.UsbAccessoryAutoLaunchAlias",
            UsbAutoLaunchPolicy.aliasClassName("dev.deskmate.client"),
            "alias class name with normal package");
        assertEq("dev.deskmate.client.UsbAccessoryAutoLaunchAlias",
            UsbAutoLaunchPolicy.aliasClassName("dev.deskmate.client."),
            "alias class name with trailing dot");
        assertEq("dev.deskmate.client.UsbAccessoryAutoLaunchAlias",
            UsbAutoLaunchPolicy.aliasClassName(""),
            "alias class name fallback for empty package");
        assertEq(UsbAutoLaunchPolicy.COMPONENT_STATE_ENABLED,
            UsbAutoLaunchPolicy.componentEnabledState(true),
            "enabled state mapping");
        assertEq(UsbAutoLaunchPolicy.COMPONENT_STATE_DISABLED,
            UsbAutoLaunchPolicy.componentEnabledState(false),
            "disabled state mapping");
        assertEq(true,
            UsbAutoLaunchPolicy.isEnabledFromComponentState(UsbAutoLaunchPolicy.COMPONENT_STATE_ENABLED),
            "enabled from enabled state");
        assertEq(true,
            UsbAutoLaunchPolicy.isEnabledFromComponentState(0),
            "enabled from default state");
        assertEq(false,
            UsbAutoLaunchPolicy.isEnabledFromComponentState(UsbAutoLaunchPolicy.COMPONENT_STATE_DISABLED),
            "disabled from disabled state");
        System.out.println("UsbAutoLaunchPolicyTest: ALL PASSED");
    }
}
