package dev.zrowui.host;

import android.appwidget.AppWidgetManager;
import android.appwidget.AppWidgetProvider;
import android.content.Context;
import android.os.Bundle;
import android.os.SystemClock;
import android.text.format.DateUtils;
import android.util.Log;
import android.view.View;
import android.widget.RemoteViews;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** A widget of the home screen. The builder makes a class of it for each of `mobile.widgets`; the layouts are in `android/res`. */
abstract class HostWidget extends AppWidgetProvider {
    /** Its place in `mobile.widgets`. */
    abstract int number();

    private String id(Context c) { return HostGlance.widgets(c).get(number()); }

    @Override
    public void onUpdate(Context c, AppWidgetManager m, int[] ids) { for (int w : ids) draw(c, m, w, id(c)); }

    @Override
    public void onAppWidgetOptionsChanged(Context c, AppWidgetManager m, int w, Bundle options) { draw(c, m, w, id(c)); }

    static void draw(Context c, AppWidgetManager m, int w, String widget) {
        try {
            JSONObject card = HostGlance.card(c, widget);
            if (card == null) card = first(c, widget);
            Bundle o = m.getAppWidgetOptions(w);
            // Upright: the smallest width goes with the largest height.
            int width = o.getInt(AppWidgetManager.OPTION_APPWIDGET_MIN_WIDTH), height = o.getInt(AppWidgetManager.OPTION_APPWIDGET_MAX_HEIGHT);
            m.updateAppWidget(w, width < 200 ? small(c, card) : list(c, card, Math.max(1, (height - 48) / 50)));
        } catch (JSONException e) {
            Log.e(Host.TAG, "widget", e);
        }
    }

    /** Until the app has said something it shows what it is for. */
    private static JSONObject first(Context c, String widget) throws JSONException {
        int n = HostGlance.widgets(c).indexOf(widget);
        return new JSONObject().put("id", widget).put("title", c.getString(HostGlance.id(c, "string", "zrowui_widget_title_" + n))).put("value", "")
            .put("note", c.getString(HostGlance.id(c, "string", "zrowui_widget_about_" + n))).put("rows", new JSONArray()).put("place", "");
    }

    private static int view(Context c, String name) { return HostGlance.id(c, "id", name); }

    private static void text(Context c, RemoteViews v, String name, String text) {
        v.setTextViewText(view(c, name), text);
        v.setViewVisibility(view(c, name), text.isEmpty() ? View.GONE : View.VISIBLE);
    }

    private static RemoteViews whole(Context c, String layout, JSONObject card) throws JSONException {
        RemoteViews v = new RemoteViews(c.getPackageName(), HostGlance.id(c, "layout", layout));
        text(c, v, "zrowui_title", card.getString("title"));
        text(c, v, "zrowui_value", card.getString("value"));
        text(c, v, "zrowui_note", card.getJSONArray("rows").length() == 0 ? card.getString("note") : "");
        v.setOnClickPendingIntent(android.R.id.background, HostGlance.press(c, HostGlance.event("Widget", card.getString("id"), "", "", card.getString("place")), true));
        return v;
    }

    private static RemoteViews small(Context c, JSONObject card) throws JSONException {
        RemoteViews v = whole(c, "zrowui_widget_small", card);
        JSONArray rows = card.getJSONArray("rows");
        v.setViewVisibility(view(c, "zrowui_row"), rows.length() == 0 ? View.GONE : View.VISIBLE);
        if (rows.length() > 0) mark(c, v, rows.getJSONObject(0));
        return v;
    }

    private static void mark(Context c, RemoteViews v, JSONObject row) throws JSONException {
        String state = row.getString("state");
        v.setImageViewResource(view(c, "zrowui_mark"), HostGlance.mark(c, state));
        v.setInt(view(c, "zrowui_mark"), "setColorFilter", HostGlance.color(c, state));
        v.setTextViewText(view(c, "zrowui_row_title"), row.getString("title"));
    }

    private static RemoteViews list(Context c, JSONObject card, int room) throws JSONException {
        RemoteViews v = whole(c, "zrowui_widget", card);
        JSONArray rows = card.getJSONArray("rows");
        v.removeAllViews(view(c, "zrowui_rows"));
        for (int i = 0; i < Math.min(room, rows.length()); i++) v.addView(view(c, "zrowui_rows"), row(c, card.getString("id"), rows.getJSONObject(i)));
        return v;
    }

    private static RemoteViews row(Context c, String widget, JSONObject r) throws JSONException {
        RemoteViews v = new RemoteViews(c.getPackageName(), HostGlance.id(c, "layout", "zrowui_widget_row"));
        String id = r.getString("id"), place = r.getString("place"), state = r.getString("state");
        mark(c, v, r);
        text(c, v, "zrowui_row_detail", r.getString("detail"));
        v.setOnClickPendingIntent(view(c, "zrowui_row"), HostGlance.press(c, HostGlance.event("Widget", widget, id, "", place), true));
        JSONArray actions = r.getJSONArray("actions");
        for (int i = 0; i < 2; i++) {
            JSONObject a = i < actions.length() ? actions.getJSONObject(i) : null;
            // Of two looks for each button the one that fits is shown: the ground of a view cannot be changed from here before Android 12.
            String plain = "zrowui_plain_" + i, main = "zrowui_main_" + i;
            boolean red = a != null && a.getBoolean("destructive");
            text(c, v, plain, red ? a.getString("title") : "");
            text(c, v, main, a != null && !red ? a.getString("title") : "");
            if (a != null) v.setOnClickPendingIntent(view(c, red ? plain : main), HostGlance.press(c, HostGlance.event("Widget", widget, id, a.getString("id"), place), false));
        }
        long since = r.getLong("since_ms");
        boolean clock = since > 0 && actions.length() == 0, runs = clock && HostGlance.runs(state);
        v.setViewVisibility(view(c, "zrowui_clock"), runs ? View.VISIBLE : View.GONE);
        if (runs) v.setChronometer(view(c, "zrowui_clock"), SystemClock.elapsedRealtime() - (System.currentTimeMillis() - since), null, true);
        text(c, v, "zrowui_when", clock && !runs ? DateUtils.getRelativeTimeSpanString(since, System.currentTimeMillis(), DateUtils.MINUTE_IN_MILLIS, DateUtils.FORMAT_ABBREV_RELATIVE).toString() : "");
        return v;
    }
}
