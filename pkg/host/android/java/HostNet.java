package dev.zrowui.host;

import android.app.job.JobInfo;
import android.app.job.JobParameters;
import android.app.job.JobScheduler;
import android.app.job.JobService;
import android.content.ComponentName;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.os.Build;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;

/** The network, and time to go on after the app has left the screen: a job, for as long as the app holds its token. */
public final class HostNet extends JobService {
    private static boolean watching;
    private static int next = 1;
    private static final Set<Integer> held = new HashSet<>();
    private static final Map<Integer, HostNet> running = new HashMap<>();
    private static final Map<Integer, JobParameters> about = new HashMap<>();

    static void watch() {
        if (watching) return;
        watching = true;
        ConnectivityManager m = Host.app.getSystemService(ConnectivityManager.class);
        if (m.getActiveNetwork() == null) tell(null);
        m.registerDefaultNetworkCallback(new ConnectivityManager.NetworkCallback() {
            private String last = "";

            @Override
            public void onCapabilitiesChanged(Network n, NetworkCapabilities c) {
                // The strength of the signal changes all the time.
                String now = kind(c) + c.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_METERED);
                if (!now.equals(last)) tell(c);
                last = now;
            }

            @Override public void onLost(Network n) { last = ""; tell(null); }
        }, Host.MAIN);
    }

    private static String kind(NetworkCapabilities c) {
        return c.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) ? "Wifi" : c.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR) ? "Cellular"
            : c.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET) ? "Wired" : "Other";
    }

    private static void tell(NetworkCapabilities c) {
        Host.event("Reach", "online", c != null, "kind", c == null ? "None" : kind(c), "costly", c != null && !c.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_METERED));
    }

    static void begin(long id) {
        int token = next++;
        JobInfo.Builder b = new JobInfo.Builder(token, new ComponentName(Host.app, HostNet.class));
        if (Build.VERSION.SDK_INT >= 31) b.setExpedited(true);
        else b.setOverrideDeadline(0);
        held.add(token);
        if (Host.app.getSystemService(JobScheduler.class).schedule(b.build()) != JobScheduler.RESULT_SUCCESS) { held.remove(token); HostAsks.fail(id, Host.UNAVAILABLE); return; }
        HostAsks.reply(id, "Token", "token", token);
    }

    static void end(int token) {
        held.remove(token);
        HostNet s = running.remove(token);
        if (s != null) s.jobFinished(about.remove(token), false);
        else Host.app.getSystemService(JobScheduler.class).cancel(token);
    }

    @Override
    public boolean onStartJob(JobParameters p) {
        // One of a process that is gone has nothing left to do.
        if (!held.contains(p.getJobId())) return false;
        running.put(p.getJobId(), this);
        about.put(p.getJobId(), p);
        return true;
    }

    @Override
    public boolean onStopJob(JobParameters p) {
        held.remove(p.getJobId());
        running.remove(p.getJobId());
        about.remove(p.getJobId());
        return false;
    }
}
