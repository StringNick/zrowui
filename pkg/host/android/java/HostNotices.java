package dev.zrowui.host;

import android.app.AlarmManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.RemoteInput;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.service.notification.StatusBarNotification;
import android.util.Log;
import java.util.UUID;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** Notices of the app itself: kinds are channels, and a button or an answer comes back also while the app is closed. */
public final class HostNotices extends BroadcastReceiver {
    private static final String SHOW = "dev.zrowui.SHOW", ACT = "dev.zrowui.ACT", WORDS = "words";
    /** `Notification.FLAG_LIFETIME_EXTENDED_BY_DIRECT_REPLY`, which the SDK does not show. */
    private static final int KEPT_FOR_ANSWER = 1 << 16;

    /** They are kept: a notice for later, or a button after a restart, comes to a process that has not heard of them. */
    private static SharedPreferences kept(Context c) { return c.getSharedPreferences("zrowui.notices", Context.MODE_PRIVATE); }

    /** The window can be started by every app of the phone. What it takes for the button of a notice carries this, which only the app itself knows. */
    static String key(Context c) {
        SharedPreferences p = c.getSharedPreferences("zrowui.key", Context.MODE_PRIVATE);
        String k = p.getString("key", null);
        if (k == null) p.edit().putString("key", k = UUID.randomUUID().toString()).commit();
        return k;
    }

    static void setKinds(JSONArray kinds) throws JSONException {
        NotificationManager m = Host.app.getSystemService(NotificationManager.class);
        SharedPreferences.Editor e = kept(Host.app).edit().clear();
        for (int i = 0; i < kinds.length(); i++) {
            JSONObject k = kinds.getJSONObject(i);
            // How loud a channel is belongs to the person once it is there: only its name is changed later.
            int level = k.getBoolean("urgent") ? NotificationManager.IMPORTANCE_HIGH : NotificationManager.IMPORTANCE_LOW;
            m.createNotificationChannel(new NotificationChannel(k.getString("id"), k.getString("title"), level));
            e.putString(k.getString("id"), k.getJSONArray("actions").toString());
        }
        e.apply();
    }

    static void send(JSONObject n) throws JSONException {
        long after = Math.round(n.getDouble("after_s") * 1000);
        if (after <= 0) { show(Host.app, n); return; }
        // Not to the second: a clock that wakes the phone exactly needs a permission of its own.
        Host.app.getSystemService(AlarmManager.class).setAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, System.currentTimeMillis() + after, later(n.getString("id"), n.toString()));
    }

    private static PendingIntent later(String id, String json) {
        Intent i = new Intent(Host.app, HostNotices.class).setAction(SHOW).setData(Uri.fromParts("notice", id, null)).putExtra("notice", json).putExtra("key", key(Host.app));
        return PendingIntent.getBroadcast(Host.app, 0, i, PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
    }

    static void cancel(String id) {
        Host.app.getSystemService(AlarmManager.class).cancel(later(id, ""));
        Host.app.getSystemService(NotificationManager.class).cancel(id, 0);
    }

    private static Intent back(Context c, JSONObject n, String action, boolean opens) throws JSONException {
        Intent i = new Intent(c, opens ? HostActivity.class : HostNotices.class).setAction(ACT);
        i.setData(Uri.fromParts("notice", n.getString("id") + "/" + action, null));
        i.putExtra("id", n.getString("id")).putExtra("place", n.getString("place")).putExtra("act", action).putExtra("key", key(c));
        return opens ? i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK) : i;
    }

    static int smallIcon(Context c) {
        // Only the shape of it is seen: the one color icon of the app, when it has one.
        int own = c.getResources().getIdentifier("ic_launcher_monochrome", "mipmap", c.getPackageName());
        return own != 0 ? own : android.R.drawable.stat_notify_chat;
    }

    private static void show(Context c, JSONObject n) throws JSONException {
        String kind = n.getString("kind"), id = n.getString("id"), thread = n.getString("thread");
        Notification.Builder b = new Notification.Builder(c, kind).setSmallIcon(smallIcon(c)).setContentTitle(n.getString("title")).setContentText(n.getString("body"))
            .setStyle(new Notification.BigTextStyle().bigText(n.getString("body"))).setAutoCancel(true).setWhen(System.currentTimeMillis()).setShowWhen(true)
            .setContentIntent(PendingIntent.getActivity(c, 0, back(c, n, "", true), PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE));
        if (!thread.isEmpty()) b.setGroup(thread);
        // In a group whose summary makes the sound, and there is none.
        if (n.getBoolean("silent")) b.setGroup(thread.isEmpty() ? "silent" : thread).setGroupAlertBehavior(Notification.GROUP_ALERT_SUMMARY);
        JSONArray actions = new JSONArray(kept(c).getString(kind, "[]"));
        for (int i = 0; i < actions.length(); i++) {
            JSONObject a = actions.getJSONObject(i);
            boolean reply = a.getBoolean("reply"), opens = a.getBoolean("opens");
            // The words of an answer are put into it by the system.
            int flags = PendingIntent.FLAG_UPDATE_CURRENT | (reply && Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : reply ? 0 : PendingIntent.FLAG_IMMUTABLE);
            Intent to = back(c, n, a.getString("id"), opens && !reply);
            PendingIntent p = opens && !reply ? PendingIntent.getActivity(c, 0, to, flags) : PendingIntent.getBroadcast(c, 0, to, flags);
            Notification.Action.Builder one = new Notification.Action.Builder(null, a.getString("title"), p);
            if (reply) one.addRemoteInput(new RemoteInput.Builder(WORDS).setLabel(a.getString("title")).build());
            if (Build.VERSION.SDK_INT >= 31) one.setAuthenticationRequired(a.getBoolean("guarded"));
            b.addAction(one.build());
        }
        c.getSystemService(NotificationManager.class).notify(id, 0, b.build());
    }

    /** A notice or one of its buttons was pressed. */
    static void pressed(Context c, Intent i) {
        String id = i.getStringExtra("id");
        if (!ACT.equals(i.getAction()) || id == null || !key(c).equals(i.getStringExtra("key"))) return;
        NotificationManager m = c.getSystemService(NotificationManager.class);
        Bundle words = RemoteInput.getResultsFromIntent(i);
        if (words == null) m.cancel(id, 0);
        else answered(c, m, id);
        CharSequence text = words == null ? null : words.getCharSequence(WORDS);
        Host.event("Notice", "id", id, "action", i.getStringExtra("act"), "text", text == null ? "" : text.toString(), "place", i.getStringExtra("place"));
        i.setAction(null);
    }

    /**
     * The shade keeps a notice that was answered, against `cancel`, until the app has put up another in its place. That one has no buttons: what was
     * answered cannot be approved any more, however long the shade takes.
     */
    private static void answered(Context c, NotificationManager m, String id) {
        for (StatusBarNotification s : m.getActiveNotifications()) if (id.equals(s.getTag())) {
            Notification n = Notification.Builder.recoverBuilder(c, s.getNotification()).setOnlyAlertOnce(true).build();
            n.actions = null;
            n.flags &= ~KEPT_FOR_ANSWER;
            m.notify(id, 0, n);
        }
        Host.MAIN.postDelayed(() -> m.cancel(id, 0), 1500);
    }

    @Override
    public void onReceive(Context c, Intent i) {
        try {
            if (SHOW.equals(i.getAction())) {
                if (!key(c).equals(i.getStringExtra("key"))) return;
                String json = i.getStringExtra("notice");
                if (json == null) return;
                show(c, new JSONObject(json));
                return;
            }
        } catch (JSONException e) {
            Log.e(Host.TAG, "notice", e);
            return;
        }
        // The app may not run: it is started without a window, does what the button asks for and is left alone.
        Host.ensure(c);
        pressed(c, i);
        PendingResult open = goAsync();
        Host.MAIN.postDelayed(open::finish, 3000);
    }
}
