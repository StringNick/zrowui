package dev.zrowui.host;

import android.app.Activity;
import android.content.ContentProviderOperation;
import android.content.ContentResolver;
import android.content.ContentUris;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.content.OperationApplicationException;
import android.database.ContentObserver;
import android.database.Cursor;
import android.net.Uri;
import android.os.RemoteException;
import android.provider.CalendarContract;
import android.provider.CalendarContract.Calendars;
import android.provider.CalendarContract.Events;
import android.provider.CalendarContract.Instances;
import android.provider.CalendarContract.Reminders;
import java.time.Instant;
import java.time.LocalDate;
import java.time.ZoneId;
import java.time.ZoneOffset;
import java.time.format.DateTimeFormatter;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** The calendar: the editor of the system, which needs no permission, and reading and changing it, which does. */
final class HostCalendar {
    private HostCalendar() {}

    static long caps(Context c) { return c.getPackageManager().resolveContentProvider(CalendarContract.AUTHORITY, 0) == null ? 0 : HostAsks.CALENDAR; }

    /** All that reads or writes runs here, one after the other. */
    private static final ExecutorService SIDE = Executors.newSingleThreadExecutor(r -> new Thread(r, "zrowui.calendar"));

    private interface Work { void run() throws JSONException; }

    /** False for an ask that is not of this part. */
    static boolean serve(long id, String op, JSONObject a) throws JSONException {
        switch (op) {
            case "AddEvent": edit(id, a.getJSONObject("event")); return true;
            case "ReadEvents": when(id, () -> read(id, a.getLong("from_ms"), a.getLong("until_ms"))); return true;
            case "SaveEvent": when(id, () -> save(id, a.getJSONObject("event"))); return true;
            case "DeleteEvent": when(id, () -> delete(id, a.getString("id"))); return true;
            default: return false;
        }
    }

    private static void when(long id, Work w) {
        HostPermission.when(id, "Calendar", () -> SIDE.execute(() -> {
            try {
                w.run();
            } catch (SecurityException e) {
                HostAsks.fail(id, Host.DENIED);
            } catch (JSONException | RuntimeException e) {
                HostAsks.fail(id, e);
            }
        }));
    }

    private static ContentResolver system() { return Host.app.getContentResolver(); }

    private static Cursor query(Uri u, String[] columns, String where, String... args) {
        Cursor c = system().query(u, columns, where, args, null);
        if (c == null) throw new IllegalStateException("the calendar does not answer");
        return c;
    }

    // ---- Times: the system keeps a whole day from midnight to midnight in UTC, the app knows it in the time zone of the device ----

    private static final long DAY_MS = 86400000;

    private static LocalDate day(long ms, ZoneId z) { return Instant.ofEpochMilli(ms).atZone(z).toLocalDate(); }
    private static long begin(LocalDate d, ZoneId z) { return d.atStartOfDay(z).toInstant().toEpochMilli(); }
    private static long here(long utc) { return begin(day(utc, ZoneOffset.UTC), ZoneId.systemDefault()); }

    // ---- Reading ----

    /** iOS looks no further than four years at once. */
    private static final long MOST_MS = 1460 * DAY_MS;
    private static final String AT = "#at=";
    /** Those that the device itself tells of; the others are mails. */
    private static final String RINGS = Reminders.METHOD + " IN (" + Reminders.METHOD_DEFAULT + "," + Reminders.METHOD_ALERT + "," + Reminders.METHOD_ALARM + ")";

    private static boolean set(String s) { return s != null && !s.isEmpty(); }
    private static String or(String s) { return s == null ? "" : s; }

    /** The first reminder of one event, or of all with a null `event`. */
    private static Map<Long, Integer> reminders(Long event) {
        Map<Long, Integer> first = new HashMap<>();
        try (Cursor c = query(Reminders.CONTENT_URI, new String[] {Reminders.EVENT_ID, Reminders.MINUTES}, RINGS + (event == null ? "" : " AND " + Reminders.EVENT_ID + "=" + event))) {
            // Less than nothing stands for what the calendar has as its usual.
            while (c.moveToNext()) if (c.getInt(1) >= 0) first.merge(c.getLong(0), c.getInt(1), Math::max);
        }
        return first;
    }

    private static JSONArray events(long from, long until) throws JSONException {
        List<JSONObject> out = new ArrayList<>();
        if (until < from) return new JSONArray();
        Map<Long, Integer> first = reminders(null);
        // A day more on both sides: whole days are kept in another time zone.
        Uri.Builder u = Instances.CONTENT_URI.buildUpon();
        ContentUris.appendId(u, from - DAY_MS);
        ContentUris.appendId(u, until + DAY_MS);
        String[] columns = {Instances.EVENT_ID, Instances.BEGIN, Instances.END, Instances.ALL_DAY, Instances.TITLE, Instances.EVENT_LOCATION, Instances.DESCRIPTION, Instances.CALENDAR_DISPLAY_NAME,
            Instances.RRULE, Instances.RDATE};
        try (Cursor c = query(u.build(), columns, null)) {
            while (c.moveToNext()) {
                long b = c.getLong(1), e = c.getLong(2), event = c.getLong(0);
                boolean allDay = c.getInt(3) != 0;
                String id = set(c.getString(8)) || set(c.getString(9)) ? event + AT + b : String.valueOf(event);
                if (allDay) { b = here(b); e = here(e); }
                if (b >= until || e <= from && b < from) continue;
                Integer remind = first.get(event);
                out.add(new JSONObject().put("id", id).put("title", or(c.getString(4))).put("place", or(c.getString(5))).put("notes", or(c.getString(6))).put("begin_ms", b).put("end_ms", e)
                    .put("all_day", allDay).put("remind_min", remind == null ? JSONObject.NULL : remind).put("calendar", or(c.getString(7)))
                    .put("ahead_min", ZoneId.systemDefault().getRules().getOffset(Instant.ofEpochMilli(b)).getTotalSeconds() / 60));
            }
        }
        out.sort((x, y) -> {
            int by = Long.compare(x.optLong("begin_ms"), y.optLong("begin_ms"));
            if (by == 0) by = Long.compare(x.optLong("end_ms"), y.optLong("end_ms"));
            return by != 0 ? by : x.optString("id").compareTo(y.optString("id"));
        });
        return new JSONArray(out);
    }

    /** What the app was told last, null before it has read anything, and of which time. Only touched on `SIDE`. */
    private static String seen;
    private static long seenFrom, seenUntil;

    private static void read(long id, long from, long until) throws JSONException {
        if (until > from && (until - from > MOST_MS || until - from < 0)) { HostAsks.fail(id, new Exception("more than four years at once")); return; }
        JSONArray all = events(from, until);
        seen = all.toString();
        seenFrom = from;
        seenUntil = until;
        Host.MAIN.post(HostCalendar::watch);
        HostAsks.reply(id, "Events", "events", all);
    }

    private static ContentObserver ear;
    private static boolean looks;

    /** The system tells of every change, of the app's own too, and of many that nobody sees. The app hears of those that make its last answer untrue. */
    private static void watch() {
        if (ear != null) return;
        ear = new ContentObserver(Host.MAIN) {
            @Override public void onChange(boolean own) {
                if (looks) return;
                looks = true;
                Host.MAIN.postDelayed(() -> { looks = false; SIDE.execute(HostCalendar::look); }, 500);
            }
        };
        system().registerContentObserver(CalendarContract.CONTENT_URI, true, ear);
    }

    private static void look() {
        try {
            String now = events(seenFrom, seenUntil).toString();
            if (now.equals(seen)) return;
            seen = now;
            Host.system(Host.utf8("\"CalendarChanged\""));
        } catch (JSONException | RuntimeException e) {
            android.util.Log.w(Host.TAG, "calendar", e);
        }
    }

    // ---- Changing ----

    private static final String[] RULE = {Events.DTSTART, Events.DURATION, Events.RRULE, Events.RDATE, Events.EXRULE, Events.ALL_DAY, Events.EVENT_TIMEZONE};

    /** An event of the system and which of its times is meant, null for all of them. */
    private static final class Row {
        final long event;
        final Long at;
        final boolean repeats, exception, allDay, synced;
        final long calendar;
        final String without;
        /** The rule as it is, for writing it again. */
        final ContentValues rule = new ContentValues();
        Row(long event, Long at, Cursor c) {
            this.event = event;
            this.at = at;
            repeats = set(c.getString(0)) || set(c.getString(1));
            exception = set(c.getString(2)) || set(c.getString(3));
            allDay = c.getInt(4) != 0;
            synced = set(c.getString(7));
            calendar = c.getLong(8);
            without = or(c.getString(9));
            for (int k = 0; k < RULE.length; k++) if (!c.isNull(10 + k)) rule.put(RULE[k], c.getString(10 + k));
        }
        Uri uri() { return ContentUris.withAppendedId(Events.CONTENT_URI, event); }
    }

    /** Null when there is none with this id. */
    private static Row find(String id) {
        long event;
        Long at = null;
        try {
            int cut = id.lastIndexOf(AT);
            event = Long.parseLong(cut < 0 ? id : id.substring(0, cut));
            if (cut >= 0) at = Long.parseLong(id.substring(cut + AT.length()));
        } catch (NumberFormatException e) {
            return null;
        }
        Row r;
        String[] columns = {Events.RRULE, Events.RDATE, Events.ORIGINAL_ID, Events.ORIGINAL_SYNC_ID, Events.ALL_DAY, Events.CALENDAR_ACCESS_LEVEL, Events.STATUS,
            Events._SYNC_ID, Events.CALENDAR_ID, Events.EXDATE, RULE[0], RULE[1], RULE[2], RULE[3], RULE[4], RULE[5], RULE[6]};
        try (Cursor c = query(Events.CONTENT_URI, columns, Events._ID + "=? AND " + Events.DELETED + "=0", String.valueOf(event))) {
            if (!c.moveToFirst() || !c.isNull(6) && c.getInt(6) == Events.STATUS_CANCELED) return null;
            r = new Row(event, at, c);
            // The system itself does not refuse.
            if (c.getInt(5) < Calendars.CAL_ACCESS_CONTRIBUTOR) throw new IllegalStateException("this calendar cannot be changed");
        }
        if (at == null) return r;
        if (!r.repeats) return null;
        Uri.Builder u = Instances.CONTENT_URI.buildUpon();
        ContentUris.appendId(u, at);
        ContentUris.appendId(u, at);
        try (Cursor c = query(u.build(), new String[] {Instances.BEGIN}, Instances.EVENT_ID + "=? AND " + Instances.BEGIN + "=?", String.valueOf(event), String.valueOf(at))) {
            return c.moveToFirst() ? r : null;
        }
    }

    /** The calendar by its name, or that for new events; null when there is none the app may write into. */
    private static Long calendar(String name) {
        Long best = null;
        boolean bestIsFirst = false;
        try (Cursor c = query(Calendars.CONTENT_URI, new String[] {Calendars._ID, Calendars.CALENDAR_DISPLAY_NAME, Calendars.IS_PRIMARY},
                Calendars.CALENDAR_ACCESS_LEVEL + ">=" + Calendars.CAL_ACCESS_CONTRIBUTOR + (name.isEmpty() ? " AND " + Calendars.VISIBLE + "=1" : ""))) {
            while (c.moveToNext()) {
                if (!name.isEmpty() && !name.equals(c.getString(1))) continue;
                boolean first = c.getInt(2) != 0;
                if (best != null && (bestIsFirst || !first)) continue;
                best = c.getLong(0);
                bestIsFirst = first;
            }
        }
        return best;
    }

    private static void remind(long event, Integer min) {
        // Untouched when it is the one that is there: the event may have others besides.
        if (java.util.Objects.equals(reminders(event).get(event), min)) return;
        system().delete(Reminders.CONTENT_URI, Reminders.EVENT_ID + "=" + event + " AND " + RINGS, null);
        if (min == null) return;
        ContentValues v = new ContentValues();
        v.put(Reminders.EVENT_ID, event);
        v.put(Reminders.MINUTES, min);
        v.put(Reminders.METHOD, Reminders.METHOD_ALERT);
        system().insert(Reminders.CONTENT_URI, v);
    }

    /**
     * Puts one time of many aside, and `instead` in its place unless that is null. A series that has not been synced yet, or never is, loses all its
     * other times in `Instances` when an exception is made to it: that time is taken out of its rule then, and `instead` is an event like any other.
     */
    private static long aside(Row r, ContentValues instead) {
        if (r.synced) {
            ContentValues v = instead == null ? new ContentValues() : instead;
            v.put(Events.ORIGINAL_INSTANCE_TIME, r.at);
            v.put(Events.STATUS, instead == null ? Events.STATUS_CANCELED : Events.STATUS_CONFIRMED);
            return made(system().insert(ContentUris.withAppendedId(Events.CONTENT_EXCEPTION_URI, r.event), v));
        }
        String time = DateTimeFormatter.ofPattern("yyyyMMdd'T'HHmmss'Z'").withZone(ZoneOffset.UTC).format(Instant.ofEpochMilli(r.at));
        ArrayList<ContentProviderOperation> both = new ArrayList<>();
        // The times are worked out anew only when the rule is written too.
        both.add(ContentProviderOperation.newUpdate(r.uri()).withValues(r.rule).withValue(Events.EXDATE, r.without.isEmpty() ? time : r.without + "," + time).withExpectedCount(1).build());
        if (instead != null) both.add(ContentProviderOperation.newInsert(Events.CONTENT_URI).withValues(instead).withValue(Events.CALENDAR_ID, r.calendar).build());
        try {
            Uri last = system().applyBatch(CalendarContract.AUTHORITY, both)[both.size() - 1].uri;
            return instead == null ? r.event : made(last);
        } catch (RemoteException | OperationApplicationException e) {
            throw new IllegalStateException(e);
        }
    }

    private static long made(Uri made) {
        long event = made == null ? -1 : ContentUris.parseId(made);
        if (event < 0) throw new IllegalStateException("the calendar did not take it");
        return event;
    }

    private static void save(long id, JSONObject a) throws JSONException {
        String of = a.getString("id");
        Row r = of.isEmpty() ? null : find(of);
        Long into = of.isEmpty() ? calendar(a.getString("calendar")) : null;
        if (r == null && into == null) { HostAsks.missing(id); return; }
        ContentValues v = new ContentValues();
        v.put(Events.TITLE, a.getString("title"));
        v.put(Events.EVENT_LOCATION, a.getString("place"));
        v.put(Events.DESCRIPTION, a.getString("notes"));
        boolean one = r != null && r.at != null;
        if (r == null || one || !r.repeats) {
            long begin = a.getLong("begin_ms"), end = a.getLong("end_ms");
            boolean allDay = a.getBoolean("all_day");
            if (end < begin) { HostAsks.fail(id, new Exception("it ends before it begins")); return; }
            if (allDay) {
                ZoneId z = ZoneId.systemDefault();
                LocalDate first = day(begin, z), last = end > begin ? day(end - 1, z) : first;
                begin = begin(first, ZoneOffset.UTC);
                end = begin(last.plusDays(1), ZoneOffset.UTC);
            }
            v.put(Events.DTSTART, begin);
            // An exception is made from its length alone.
            if (one && r.synced) v.put(Events.DURATION, allDay ? "P" + (end - begin) / DAY_MS + "D" : "PT" + (end - begin) / 1000 + "S");
            else v.put(Events.DTEND, end);
            v.put(Events.ALL_DAY, allDay ? 1 : 0);
            if (allDay) v.put(Events.EVENT_TIMEZONE, "UTC");
            else if (r == null || one && !r.synced || r.allDay) v.put(Events.EVENT_TIMEZONE, ZoneId.systemDefault().getId());
        }
        long event;
        if (r == null || one) {
            if (r == null) v.put(Events.CALENDAR_ID, into);
            event = r == null ? made(system().insert(Events.CONTENT_URI, v)) : aside(r, v);
        } else {
            event = r.event;
            if (system().update(r.uri(), v, null, null) == 0) { HostAsks.missing(id); return; }
        }
        remind(event, a.isNull("remind_min") ? null : a.getInt("remind_min"));
        changed();
        HostAsks.reply(id, "Text", "text", String.valueOf(event));
    }

    private static void delete(long id, String of) throws JSONException {
        Row r = find(of);
        if (r == null) { HostAsks.missing(id); return; }
        if (r.at != null) {
            aside(r, null);
        } else if (r.exception) {
            ContentValues gone = new ContentValues();
            gone.put(Events.STATUS, Events.STATUS_CANCELED);
            // Deleted, the time it stands for would come back as it was.
            system().update(r.uri(), gone, null, null);
        } else {
            system().delete(r.uri(), null, null);
            if (r.repeats) system().delete(Events.CONTENT_URI, Events.ORIGINAL_ID + "=?", new String[] {String.valueOf(r.event)});
        }
        changed();
        HostAsks.done(id);
    }

    private static void changed() throws JSONException { if (seen != null) seen = events(seenFrom, seenUntil).toString(); }

    // ---- The editor of the system ----

    /** The number of the newest event, -1 when it cannot be read. */
    private static long newest() {
        try (Cursor c = system().query(Events.CONTENT_URI, new String[] {Events._ID}, null, null, Events._ID + " DESC")) {
            return c == null ? -1 : c.moveToFirst() ? c.getLong(0) : 0;
        } catch (RuntimeException e) {
            return -1;
        }
    }

    private static void edit(long id, JSONObject a) throws JSONException {
        long begin = a.getLong("begin_ms"), end = a.getLong("end_ms");
        if (a.getBoolean("all_day")) {
            // Midday: the right day, whether the calendar app reads it on the clock of the device or in UTC.
            ZoneId z = ZoneId.systemDefault();
            LocalDate first = day(begin, z), last = end > begin ? day(end - 1, z) : first;
            begin = first.atTime(12, 0).atZone(z).toInstant().toEpochMilli();
            end = last.atTime(12, 0).atZone(z).toInstant().toEpochMilli();
        }
        Intent i = new Intent(Intent.ACTION_INSERT, Events.CONTENT_URI).putExtra(Events.TITLE, a.getString("title")).putExtra(Events.EVENT_LOCATION, a.getString("place"))
            .putExtra(Events.DESCRIPTION, a.getString("notes")).putExtra(CalendarContract.EXTRA_EVENT_BEGIN_TIME, begin).putExtra(CalendarContract.EXTRA_EVENT_END_TIME, end)
            .putExtra(CalendarContract.EXTRA_EVENT_ALL_DAY, a.getBoolean("all_day"));
        boolean may = HostPermission.allows(HostPermission.state("Calendar"));
        SIDE.execute(() -> {
            long before = may ? newest() : -1;
            Host.MAIN.post(() -> HostAsks.startFor(id, i, (result, data) -> {
                // The calendar apps do not say how it ended: they come back with "cancelled" in either case. An app that may look finds out.
                if (result == Activity.RESULT_OK || before < 0) HostAsks.done(id);
                else SIDE.execute(() -> added(id, before));
            }));
        });
    }

    /** The event is written a moment after the editor is gone. */
    private static void added(long id, long before) {
        for (int k = 0; k < 8; k++) {
            if (newest() > before) { HostAsks.done(id); return; }
            android.os.SystemClock.sleep(250);
        }
        HostAsks.fail(id, Host.CANCELLED);
    }
}
