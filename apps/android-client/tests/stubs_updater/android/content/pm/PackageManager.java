package android.content.pm;

public class PackageManager {
    public static final int GET_SIGNING_CERTIFICATES = 0x08000000;
    public static final int GET_SIGNATURES = 0x00000040;

    public boolean canRequestPackageInstalls() {
        return true;
    }

    public PackageInstaller getPackageInstaller() {
        return new PackageInstaller();
    }

    public PackageInfo getPackageArchiveInfo(String archiveFilePath, int flags) {
        return null;
    }

    public PackageInfo getPackageInfo(String packageName, int flags) {
        return null;
    }
}
