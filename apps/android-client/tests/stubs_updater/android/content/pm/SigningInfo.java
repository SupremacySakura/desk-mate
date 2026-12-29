package android.content.pm;

public class SigningInfo {
    public boolean hasMultipleSigners() {
        return false;
    }

    public Signature[] getApkContentsSigners() {
        return new Signature[0];
    }

    public Signature[] getSigningCertificateHistory() {
        return new Signature[0];
    }
}
