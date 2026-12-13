package dev.deskmate.client;

/**
 * Pure-Java policy helper for Android USB Accessory auto-launch activity-alias.
 * Keeps manifest alias name, preference key, and PackageManager state mapping
 * testable on host JDK without Android SDK dependencies.
 */
public final class UsbAutoLaunchPolicy {
    public static final String PREF_KEY = "deskMateUsbAutoLaunch";
    public static final boolean DEFAULT_ENABLED = true;
    public static final String ALIAS_SIMPLE_NAME = "UsbAccessoryAutoLaunchAlias";

    // Mirror PackageManager.COMPONENT_ENABLED_STATE_ENABLED (1) and DISABLED (2).
    public static final int COMPONENT_STATE_ENABLED = 1;
    public static final int COMPONENT_STATE_DISABLED = 2;

    private UsbAutoLaunchPolicy() {}

    public static String aliasClassName(String packageName) {
        final String pkg = packageName == null ? "" : packageName.trim();
        if (pkg.isEmpty()) {
            return "dev.deskmate.client." + ALIAS_SIMPLE_NAME;
        }
        return pkg.endsWith(".") ? (pkg + ALIAS_SIMPLE_NAME) : (pkg + "." + ALIAS_SIMPLE_NAME);
    }

    public static int componentEnabledState(boolean enabled) {
        return enabled ? COMPONENT_STATE_ENABLED : COMPONENT_STATE_DISABLED;
    }

    public static boolean isEnabledFromComponentState(int componentState) {
        if (componentState == COMPONENT_STATE_DISABLED) {
            return false;
        }
        return true;
    }
}
