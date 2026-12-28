package dev.zrowui.host;

import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Rect;
import android.net.Uri;
import android.provider.Settings;
import android.util.Log;
import android.util.SparseArray;
import android.view.ActionMode;
import android.view.Menu;
import android.view.MenuItem;
import android.view.View;
import org.json.JSONException;
import org.json.JSONObject;
import org.json.JSONTokener;

/** Does what the app asks for (`HostAsk` in system.blood) and answers each ask once. Everything here runs on the UI thread. */
final class HostAsks {
    // Bits of `Ability` (caps.blood), in its order.
    static final long CLIPBOARD = 1L << 2, SOFT_KEYBOARD = 1L << 3, SYSTEM_BACK = 1L << 4, EDIT_MENU = 1L << 5, OPEN_URL = 1L << 6, LINKS = 1L << 7,
        SHARE = 1L << 8, NOTICES = 1L << 9, NOTICE_REPLY = 1L << 10, SECRETS = 1L << 13, BIOMETRICS = 1L << 14, SCAN_CODE = 1L << 15, PICK_PHOTO = 1L << 16, PICK_FILE = 1L << 17,
        REACH = 1L << 18, BACKGROUND_TIME = 1L << 19, KEEP_AWAKE = 1L << 20, SETTINGS = 1L << 22, PERMISSIONS = 1L << 23, TAKE_PHOTO = 1L << 24, LIVE_CAMERA = 1L << 25, RECORD_SOUND = 1L << 26, SPEECH_TO_TEXT = 1L << 27, LOCATION = 1L << 28, SAVE_PHOTO = 1L << 29, LIVE = 1L << 30, WIDGETS = 1L << 31,
        MOTION = 1L << 32, STEPS = 1L << 33, CONTACTS = 1L << 34, CALENDAR = 1L << 35, BLUETOOTH = 1L << 36, NFC = 1L << 37;

    private HostAsks() {}

    /** What the app has not named in `mobile.uses` it does not have. A number on the icon and messages from a server are not here:
     *  no launcher shows the first for all apps, and the second needs the library of a store. */
    static long caps(Context c) {
        long all = CLIPBOARD | SOFT_KEYBOARD | SYSTEM_BACK | EDIT_MENU | OPEN_URL | LINKS | SHARE | SECRETS | PICK_PHOTO | PICK_FILE | REACH | BACKGROUND_TIME | KEEP_AWAKE | SETTINGS | PERMISSIONS;
        if (HostPermission.uses("notifications") || HostPermission.uses("push")) all |= NOTICES | NOTICE_REPLY;
        if (HostPermission.uses("face_id")) all |= BIOMETRICS;
        if (HostPermission.uses("camera") && c.getPackageManager().hasSystemFeature(PackageManager.FEATURE_CAMERA_ANY)) all |= SCAN_CODE | TAKE_PHOTO | LIVE_CAMERA;
        if (HostPermission.uses("microphone") && c.getPackageManager().hasSystemFeature(PackageManager.FEATURE_MICROPHONE)) {
            all |= RECORD_SOUND;
            if (HostPermission.uses("speech") && HostSound.hears(c)) all |= SPEECH_TO_TEXT;
        }
        if ((HostPermission.uses("location") || HostPermission.uses("exact_location")) && HostPlace.here(c)) all |= LOCATION;
        if (HostPermission.uses("photos")) all |= SAVE_PHOTO;
        if (HostGlance.live(c)) all |= LIVE;
        if (!HostGlance.widgets(c).isEmpty()) all |= WIDGETS;
        if (HostPermission.uses("motion")) all |= HostMotion.caps(c);
        if (HostPermission.uses("contacts")) all |= HostContacts.caps(c);
        if (HostPermission.uses("calendar")) all |= HostCalendar.caps(c);
        if (HostPermission.uses("bluetooth")) all |= HostBluetooth.caps(c);
        if (HostPermission.uses("nfc")) all |= HostNfc.caps(c);
        return all;
    }

    static void done(long id) { Host.answer(id, Host.OK, null); }
    static void fail(long id, int status) { Host.answer(id, status, null); }
    static void missing(long id) { Host.answer(id, Host.OK, Host.utf8("\"Missing\"")); }
    static void fail(long id, Throwable e) { Host.answer(id, Host.FAILED, Host.utf8(String.valueOf(e.getMessage()))); }
    /** {@code reply("Text", "text", s)}: a {@code HostReply}. */
    static void reply(long id, String name, Object... fields) {
        try {
            JSONObject inner = new JSONObject();
            for (int i = 0; i + 1 < fields.length; i += 2) inner.put((String) fields[i], fields[i + 1]);
            Host.answer(id, Host.OK, Host.utf8(new JSONObject().put(name, inner).toString()));
        } catch (JSONException e) {
            fail(id, e);
        }
    }

    static void serve(long id, String json) {
        try {
            Object ask = new JSONTokener(json).nextValue();
            String op = ask instanceof JSONObject ? ((JSONObject) ask).keys().next() : ask.toString();
            JSONObject a = ask instanceof JSONObject ? ((JSONObject) ask).getJSONObject(op) : new JSONObject();
            serve(id, op, a);
        } catch (JSONException | RuntimeException e) {
            Log.e(Host.TAG, "ask", e);
            fail(id, e);
        }
    }

    private static void serve(long id, String op, JSONObject a) throws JSONException {
        switch (op) {
            case "Copy": clipboard().setPrimaryClip(ClipData.newPlainText("", a.getString("text"))); done(id); return;
            case "Paste": reply(id, "Text", "text", pasted()); return;
            case "OpenUrl": openUrl(id, a.getString("url")); return;
            case "EditMenu": editMenu(id, a); return;
            case "Share": HostPick.share(id, a); return;
            case "PickPhoto": HostPick.photo(id, a.getBoolean("many")); return;
            case "PickFile": HostPick.file(id, a.getJSONArray("types"), a.getBoolean("many")); return;
            case "ScanCode": scan(id, a.getString("title")); return;
            case "TakePhoto": HostPick.take(id, false, 0); return;
            case "TakeVideo": HostPick.take(id, true, a.getDouble("max_s")); return;
            case "CameraRun": HostLive.run(id, a.getJSONObject("camera")); return;
            case "CameraStop": HostLive.stop(); done(id); return;
            case "CameraPhoto": HostLive.photo(id); return;
            case "CameraFocus": HostLive.focus(id, a); return;
            case "RecordSound": case "Listen": HostSound.run(id, op, a); return;
            case "StopSound": HostSound.stop(id, a.getBoolean("keep")); return;
            case "Locate": HostPlace.once(id, a.getBoolean("exact")); return;
            case "WatchLocation": HostPlace.watch(id, a.getBoolean("exact")); return;
            case "StopLocation": HostPlace.stop(); done(id); return;
            case "SavePhoto": HostSave.run(id, a.getString("path")); return;
            case "LiveShow": HostGlance.show(id, a.getJSONObject("live")); return;
            case "LiveEnd": HostGlance.end(a.getString("id"), a.getDouble("keep_s")); done(id); return;
            case "WidgetSet": HostGlance.set(id, a.getJSONObject("card")); return;
            case "NoticeKinds": HostNotices.setKinds(a.getJSONArray("kinds")); done(id); return;
            case "ReadPermission": HostPermission.read(id, a.getString("of")); return;
            case "AskPermission": HostPermission.ask(id, a.getString("of")); return;
            case "NoticePermission": HostPermission.when(id, "Notices", () -> done(id)); return;
            case "Notify": notify(id, a.getJSONObject("notice")); return;
            case "CancelNotice": HostNotices.cancel(a.getString("id")); done(id); return;
            case "SecretSet": HostKeys.set(id, a.getString("key"), a.getString("value"), a.getBoolean("guarded")); return;
            case "SecretGet": HostKeys.get(id, a.getString("key"), a.getString("reason")); return;
            case "SecretDelete": HostKeys.delete(id, a.getString("key")); return;
            case "Authenticate": HostKeys.owner(id, a.getString("reason")); return;
            case "WatchReach": done(id); HostNet.watch(); return;
            case "BackgroundBegin": HostNet.begin(id); return;
            case "BackgroundEnd": HostNet.end(a.getInt("token")); done(id); return;
            case "KeepAwake": awake = a.getBoolean("on"); if (Host.window != null) Host.window.view.setKeepScreenOn(awake); done(id); return;
            case "OpenSettings":
                start(new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", Host.app.getPackageName(), null)));
                done(id);
                return;
            default:
                if (HostMotion.serve(id, op, a) || HostContacts.serve(id, op, a) || HostCalendar.serve(id, op, a) || HostBluetooth.serve(id, op, a) || HostNfc.serve(id, op, a)) return;
                fail(id, Host.UNAVAILABLE);
        }
    }

    /** Kept for a window that comes later. */
    static boolean awake;

    private static void notify(long id, JSONObject notice) {
        HostPermission.when(id, "Notices", () -> {
            try {
                HostNotices.send(notice);
                done(id);
            } catch (JSONException | RuntimeException e) {
                fail(id, e);
            }
        });
    }

    private static void scan(long id, String title) {
        HostPermission.when(id, "Camera", () -> startFor(id, new Intent(Host.app, HostScanner.class).putExtra("title", title), (result, data) -> {
            String code = data == null ? null : data.getStringExtra("code");
            if (code == null) fail(id, Host.CANCELLED);
            else reply(id, "Text", "text", code);
        }));
    }

    private static ClipboardManager clipboard() { return (ClipboardManager) Host.app.getSystemService(Context.CLIPBOARD_SERVICE); }

    private static String pasted() {
        ClipData d = clipboard().getPrimaryClip();
        return d == null || d.getItemCount() == 0 ? "" : d.getItemAt(0).coerceToText(Host.app).toString();
    }

    static void start(Intent i) {
        if (Host.window != null) Host.window.startActivity(i);
        else Host.app.startActivity(i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    private static void openUrl(long id, String url) {
        try {
            start(new Intent(Intent.ACTION_VIEW, Uri.parse(url)).addCategory(Intent.CATEGORY_BROWSABLE));
            done(id);
        } catch (ActivityNotFoundException e) {
            fail(id, Host.UNAVAILABLE);
        }
    }

    // ---- Cut, Copy and Paste ----

    private static ActionMode menu;

    /** A finger beside the bar and a change of the text put it away. */
    static void touched() { if (menu != null) menu.finish(); }

    private static void editMenu(long id, JSONObject a) throws JSONException {
        if (Host.window == null) { fail(id, Host.CANCELLED); return; }
        if (menu != null) menu.finish();
        HostView v = Host.window.view;
        JSONObject at = a.getJSONObject("at");
        float d = v.density();
        Rect r = new Rect(Math.round((float) at.getDouble("x") * d), Math.round((float) at.getDouble("y") * d), Math.round((float) (at.getDouble("x") + at.getDouble("w")) * d),
                Math.round((float) (at.getDouble("y") + at.getDouble("h")) * d));
        boolean[] answered = {false};
        String[] names = {"cut", "copy", "paste", "select-all"};
        int[] titles = {android.R.string.cut, android.R.string.copy, android.R.string.paste, android.R.string.selectAll};
        boolean[] wanted = {a.getBoolean("cut"), a.getBoolean("copy"), a.getBoolean("paste") && clipboard().hasPrimaryClip(), a.getBoolean("select_all")};
        menu = v.startActionMode(new ActionMode.Callback2() {
            @Override
            public boolean onCreateActionMode(ActionMode m, Menu bar) {
                for (int i = 0; i < names.length; i++) if (wanted[i]) bar.add(Menu.NONE, i, i, titles[i]).setShowAsAction(MenuItem.SHOW_AS_ACTION_ALWAYS);
                return bar.size() > 0;
            }

            @Override public boolean onPrepareActionMode(ActionMode m, Menu bar) { return false; }
            @Override public boolean onActionItemClicked(ActionMode m, MenuItem item) { answered[0] = true; reply(id, "Text", "text", names[item.getItemId()]); m.finish(); return true; }
            @Override public void onDestroyActionMode(ActionMode m) { if (m == menu) menu = null; if (!answered[0]) fail(id, Host.CANCELLED); }
            @Override public void onGetContentRect(ActionMode m, View view, Rect out) { out.set(r); }
        }, ActionMode.TYPE_FLOATING);
        if (menu == null) fail(id, Host.CANCELLED);
    }

    // ---- What other parts of the system bring back ----

    interface Result { void take(int result, Intent data); }

    /** Each has one number for as long as it waits. The window may be made again in between, the process may not: then there is nobody to answer. */
    private static final SparseArray<Result> results = new SparseArray<>();
    private static int next = HostPermission.CODE + 1;

    static void startFor(long id, Intent i, Result r) { startFor(id, i, null, r); }

    /** `other` is for a system that has nobody for `i`. */
    static void startFor(long id, Intent i, Intent other, Result r) {
        if (Host.window == null) { fail(id, Host.CANCELLED); return; }
        int code = next++;
        results.put(code, r);
        try {
            Host.window.startActivityForResult(i, code);
        } catch (ActivityNotFoundException e) {
            results.remove(code);
            if (other != null) startFor(id, other, null, r);
            else fail(id, Host.UNAVAILABLE);
        }
    }

    static void opened(Intent i) { HostNotices.pressed(Host.app, i); HostGlance.pressed(Host.app, i); }

    static void result(int code, int result, Intent data) {
        Result r = results.get(code);
        results.remove(code);
        if (r != null) r.take(result, data);
    }
}
