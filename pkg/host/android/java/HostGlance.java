package dev.zrowui.host;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.appwidget.AppWidgetManager;
import android.content.BroadcastReceiver;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;
import java.util.Arrays;
import java.util.List;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** What the app shows outside of its window (`Live` and `WidgetCard` in live.blood): a notice that stays while work goes on, and the data of the widgets. */
public final class HostGlance extends BroadcastReceiver {
    static final String PRESS = "dev.zrowui.PRESS";
    private static final String AWAY = "dev.zrowui.AWAY", CHANNEL = "zrowui.live";
    private static final int ASKS = 0xFFFF9500, DONE = 0xFF34C759, FAILED = 0xFFFF3B30, PAUSED = 0xFF8E8E93;

    // ---- What the builder has written about it ----

    private static Bundle facts(Context c) {
        try {
            Bundle b = c.getPackageManager().getApplicationInfo(c.getPackageName(), PackageManager.GET_META_DATA).metaData;
            return b == null ? Bundle.EMPTY : b;
        } catch (PackageManager.NameNotFoundException e) {
            throw new IllegalStateException(e);
        }
    }

    static boolean live(Context c) { return facts(c).getBoolean("zrowui.live"); }

    /** Their ids; the class of the first is `HostWidget0`. */
    static List<String> widgets(Context c) {
        String all = facts(c).getString("zrowui.widgets", "");
        return all.isEmpty() ? List.of() : Arrays.asList(all.split(","));
    }

    static int color(Context c, String state) {
        switch (state) {
            case "Asks": return ASKS;
            case "Done": return DONE;
            case "Failed": return FAILED;
            case "Paused": return PAUSED;
            default: return c.getColor(id(c, "color", "zrowui_tint"));
        }
    }

    static int mark(Context c, String state) { return id(c, "drawable", "zrowui_mark_" + state.toLowerCase(java.util.Locale.ROOT)); }

    static int id(Context c, String kind, String name) { return c.getResources().getIdentifier(name, kind, c.getPackageName()); }

    static boolean runs(String state) { return state.equals("Busy") || state.equals("Asks"); }

    // ---- Work that goes on ----

    /** What is shown now, and which of them the person has put away: those stay away until the app ends them. */
    private static SharedPreferences kept(Context c) { return c.getSharedPreferences("zrowui.live", Context.MODE_PRIVATE); }

    static void show(long id, JSONObject live) throws JSONException {
        String name = live.getString("id");
        if (kept(Host.app).getBoolean("away/" + name, false)) { HostAsks.fail(id, Host.CANCELLED); return; }
        HostPermission.when(id, "Notices", () -> {
            try {
                post(Host.app, live, 0);
                kept(Host.app).edit().putString("live/" + name, live.toString()).apply();
                HostAsks.done(id);
            } catch (JSONException | RuntimeException e) {
                HostAsks.fail(id, e);
            }
        });
    }

    static void end(String name, double keep) throws JSONException {
        Context c = Host.app;
        String last = kept(c).getString("live/" + name, null);
        boolean away = kept(c).getBoolean("away/" + name, false);
        kept(c).edit().remove("live/" + name).remove("away/" + name).apply();
        if (keep > 0 && last != null && !away) {
            JSONObject live = new JSONObject(last).put("actions", new JSONArray()).put("alert", false);
            post(c, live, Math.round(keep * 1000));
        } else {
            c.getSystemService(NotificationManager.class).cancel(name, 1);
        }
    }

    private static void post(Context c, JSONObject l, long leaves) throws JSONException {
        NotificationManager m = c.getSystemService(NotificationManager.class);
        // Named as the app: the person finds it in the settings beside the kinds of `NoticeKinds`.
        m.createNotificationChannel(new NotificationChannel(CHANNEL, c.getApplicationInfo().loadLabel(c.getPackageManager()), NotificationManager.IMPORTANCE_HIGH));
        String name = l.getString("id"), place = l.getString("place"), state = l.getString("state"), status = l.getString("status"), detail = l.getString("detail");
        Notification.Builder b = new Notification.Builder(c, CHANNEL).setSmallIcon(HostNotices.smallIcon(c)).setContentTitle(l.getString("title")).setContentText(status)
            .setColor(color(c, state)).setOngoing(leaves == 0).setCategory(Notification.CATEGORY_PROGRESS).setVisibility(Notification.VISIBILITY_PUBLIC)
            .setContentIntent(press(c, event("Live", name, null, "", place), true)).setDeleteIntent(away(c, name));
        if (!detail.isEmpty()) b.setStyle(new Notification.BigTextStyle().bigText(status + "\n" + detail));
        if (Build.VERSION.SDK_INT >= 31) b.setForegroundServiceBehavior(Notification.FOREGROUND_SERVICE_IMMEDIATE);
        if (leaves > 0) b.setTimeoutAfter(leaves);
        if (!l.isNull("progress")) b.setProgress(1000, (int) Math.round(1000 * Math.max(0, Math.min(1, l.getDouble("progress")))), false);
        long since = l.getLong("since_ms");
        b.setShowWhen(since > 0).setWhen(since).setUsesChronometer(since > 0 && runs(state));
        // Only what asks to be heard is: a group whose summary makes the sound has none here.
        if (l.getBoolean("alert")) b.setOnlyAlertOnce(false);
        else b.setOnlyAlertOnce(true).setGroup(CHANNEL).setGroupAlertBehavior(Notification.GROUP_ALERT_SUMMARY);
        JSONArray actions = l.getJSONArray("actions");
        for (int i = 0; i < Math.min(2, actions.length()); i++) {
            JSONObject a = actions.getJSONObject(i);
            Notification.Action.Builder one = new Notification.Action.Builder(null, a.getString("title"), press(c, event("Live", name, null, a.getString("id"), place), false));
            if (Build.VERSION.SDK_INT >= 31) one.setAuthenticationRequired(a.getBoolean("guarded"));
            b.addAction(one.build());
        }
        // Since Android 16 it stands in the status bar with its time or its part.
        Bundle more = new Bundle();
        more.putBoolean("android.requestPromotedOngoing", true);
        m.notify(name, 1, b.addExtras(more).build());
    }

    private static PendingIntent away(Context c, String name) {
        Intent i = new Intent(c, HostGlance.class).setAction(AWAY).setData(Uri.fromParts("live", name, null)).putExtra("id", name).putExtra("key", HostNotices.key(c));
        return PendingIntent.getBroadcast(c, 0, i, PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
    }

    // ---- Widgets ----

    private static SharedPreferences cards(Context c) { return c.getSharedPreferences("zrowui.widgets", Context.MODE_PRIVATE); }

    static JSONObject card(Context c, String widget) {
        try {
            String s = cards(c).getString(widget, null);
            return s == null ? null : new JSONObject(s);
        } catch (JSONException e) {
            return null;
        }
    }

    static void set(long id, JSONObject card) throws JSONException {
        Context c = Host.app;
        int at = widgets(c).indexOf(card.getString("id"));
        if (at < 0) { HostAsks.missing(id); return; }
        String s = card.toString();
        if (!s.equals(cards(c).getString(card.getString("id"), null))) {
            cards(c).edit().putString(card.getString("id"), s).apply();
            AppWidgetManager m = AppWidgetManager.getInstance(c);
            for (int w : m.getAppWidgetIds(new ComponentName(c, "dev.zrowui.host.HostWidget" + at))) HostWidget.draw(c, m, w, card.getString("id"));
        }
        HostAsks.done(id);
    }

    // ---- A tap on either ----

    /** A `SystemEvent` as its JSON. */
    static String event(String name, String id, String row, String action, String place) throws JSONException {
        JSONObject f = new JSONObject().put("id", id).put("action", action).put("place", place);
        if (row != null) f.put("row", row);
        return new JSONObject().put(name, f).toString();
    }

    static PendingIntent press(Context c, String event, boolean opens) {
        Intent i = new Intent(c, opens ? HostActivity.class : HostGlance.class).setAction(PRESS).setData(Uri.fromParts("press", event, null));
        i.putExtra("event", event).putExtra("key", HostNotices.key(c));
        int flags = PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE;
        return opens ? PendingIntent.getActivity(c, 0, i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK), flags) : PendingIntent.getBroadcast(c, 0, i, flags);
    }

    static void pressed(Context c, Intent i) {
        String event = i.getStringExtra("event");
        // Every app can start the window: only what the app itself has made is taken.
        if (!PRESS.equals(i.getAction()) || event == null || !HostNotices.key(c).equals(i.getStringExtra("key"))) return;
        Host.system(Host.utf8(event));
        i.setAction(null);
    }

    @Override
    public void onReceive(Context c, Intent i) {
        if (AWAY.equals(i.getAction())) {
            String id = i.getStringExtra("id");
            if (id != null && HostNotices.key(c).equals(i.getStringExtra("key"))) {
                kept(c).edit().putBoolean("away/" + id, true).apply();
            }
            return;
        }
        if (!PRESS.equals(i.getAction())) { Log.w(Host.TAG, "not a press: " + i); return; }
        // As for the button of a notice: the app is started without a window when it does not run.
        Host.ensure(c);
        pressed(c, i);
        PendingResult open = goAsync();
        Host.MAIN.postDelayed(open::finish, 3000);
    }
}
