package android.os;

import java.util.ArrayDeque;
import java.util.Deque;

public class Handler {
    private final Deque<Runnable> queue = new ArrayDeque<>();

    public Handler(Looper looper) {}

    public synchronized boolean post(Runnable r) {
        queue.addLast(r);
        return true;
    }

    public synchronized int pendingCount() {
        return queue.size();
    }

    public boolean runNext() {
        final Runnable r;
        synchronized (this) {
            r = queue.pollFirst();
        }
        if (r == null) {
            return false;
        }
        r.run();
        return true;
    }

    public int drainAll() {
        int count = 0;
        while (runNext()) {
            count++;
        }
        return count;
    }
}
