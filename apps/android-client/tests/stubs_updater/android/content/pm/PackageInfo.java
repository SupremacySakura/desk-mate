package android.content.pm;

public class PackageInfo {
    public String packageName = "";
    public int versionCode;
    public SigningInfo signingInfo;
    public Signature[] signatures;

    public long getLongVersionCode() {
        return versionCode;
    }
}
