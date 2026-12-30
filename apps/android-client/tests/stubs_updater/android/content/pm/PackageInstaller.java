package android.content.pm;

import android.content.IntentSender;
import java.io.IOException;
import java.io.OutputStream;

public class PackageInstaller {
    public static final int STATUS_PENDING_USER_ACTION = -1;
    public static final int STATUS_SUCCESS = 0;
    public static final int STATUS_FAILURE = 1;
    public static final String EXTRA_SESSION_ID = "android.content.pm.extra.SESSION_ID";
    public static final String EXTRA_STATUS = "android.content.pm.extra.STATUS";
    public static final String EXTRA_STATUS_MESSAGE = "android.content.pm.extra.STATUS_MESSAGE";

    public static class SessionParams {
        public static final int MODE_FULL_INSTALL = 1;

        public SessionParams(int mode) {}
        public void setAppPackageName(String appPackageName) {}
        public void setSize(long sizeBytes) {}
    }

    public static class Session implements AutoCloseable {
        public OutputStream openWrite(String name, long offsetBytes, long lengthBytes) throws IOException {
            throw new IOException("stub");
        }

        public void fsync(OutputStream out) throws IOException {}
        public void commit(IntentSender statusReceiver) {}
        public void abandon() {}

        @Override
        public void close() {}
    }

    public int createSession(SessionParams params) throws IOException {
        throw new IOException("stub");
    }

    public Session openSession(int sessionId) throws IOException {
        throw new IOException("stub");
    }
}
