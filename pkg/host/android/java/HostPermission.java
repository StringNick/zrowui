package dev.zrowui.host;

import android.Manifest;
import android.app.NotificationManager;
import android.app.admin.DevicePolicyManager;
import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.location.LocationManager;
import android.os.Build;
import java.util.ArrayDeque;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/** What the person lets the app do ({@code Permission} in permission.blood): read without a question, asked for, and looked at again on the way back
 *  from the settings. Everything here runs on the UI thread. */
final class HostPermission {
    private HostPermission() {}

    /** {@code Use} in permission.blood, in its order. The builder writes those of the app into the manifest. */
    private static final List<String> USES = Arrays.asList("camera", "photos", "face_id", "local_network", "notifications", "push", "microphone", "speech", "location", "exact_location", "photo_library",
        "motion", "contacts", "calendar", "bluetooth", "nfc");
    private static long declared = -1;

    static long uses(Context c) {
        if (declared >= 0) return declared;
        long bits = 0;
        try {
            android.os.Bundle b = c.getPackageManager().getApplicationInfo(c.getPackageName(), PackageManager.GET_META_DATA).metaData;
            String all = b == null ? null : b.getString("zrowui.uses");
            if (all != null) for (String u : all.split(",")) if (USES.contains(u)) bits |= 1L << USES.indexOf(u);
        } catch (PackageManager.NameNotFoundException e) {
            throw new IllegalStateException(e);
        }
        return declared = bits;
    }

    static boolean uses(String key) { return (uses(Host.app) >> USES.indexOf(key) & 1) == 1; }

    /** The names of the system, the one that gives most first. Empty: nothing to ask for. */
    private static String[] names(String of) {
        switch (of) {
            case "Camera": return new String[] {Manifest.permission.CAMERA};
            case "Microphone": case "Speech": return new String[] {Manifest.permission.RECORD_AUDIO};
            // Never the exact one alone: some versions of Android 12 ignore such a question.
            case "Location": return uses("exact_location") ? new String[] {Manifest.permission.ACCESS_FINE_LOCATION, Manifest.permission.ACCESS_COARSE_LOCATION}
                    : new String[] {Manifest.permission.ACCESS_COARSE_LOCATION};
            case "PhotoLibrary":
                if (Build.VERSION.SDK_INT >= 34) return new String[] {Manifest.permission.READ_MEDIA_IMAGES, Manifest.permission.READ_MEDIA_VIDEO, Manifest.permission.READ_MEDIA_VISUAL_USER_SELECTED};
                if (Build.VERSION.SDK_INT >= 33) return new String[] {Manifest.permission.READ_MEDIA_IMAGES, Manifest.permission.READ_MEDIA_VIDEO};
                return new String[] {Manifest.permission.READ_EXTERNAL_STORAGE};
            case "Motion": return Build.VERSION.SDK_INT >= 29 ? new String[] {Manifest.permission.ACTIVITY_RECOGNITION} : new String[0];
            case "Contacts": return new String[] {Manifest.permission.READ_CONTACTS};
            case "Calendar": return new String[] {Manifest.permission.READ_CALENDAR, Manifest.permission.WRITE_CALENDAR};
            // Before Android 12 whoever looks for devices could tell where the phone is, and has to be allowed that.
            case "Bluetooth": return Build.VERSION.SDK_INT >= 31 ? new String[] {Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT}
                    : new String[] {Manifest.permission.ACCESS_FINE_LOCATION};
            case "Notices": return Build.VERSION.SDK_INT >= 33 ? new String[] {Manifest.permission.POST_NOTIFICATIONS} : new String[0];
            default: return new String[0];
        }
    }

    private static boolean known(String of) {
        switch (of) {
            case "Camera": return uses("camera");
            case "Microphone": return uses("microphone");
            case "Speech": return uses("speech");
            case "Location": return uses("location") || uses("exact_location");
            case "AddPhotos": return uses("photos");
            case "PhotoLibrary": return uses("photo_library");
            case "Notices": return uses("notifications") || uses("push") || HostGlance.live(Host.app);
            case "Motion": return uses("motion");
            case "Contacts": return uses("contacts");
            case "Calendar": return uses("calendar");
            case "Bluetooth": return uses("bluetooth");
            default: return false;
        }
    }

    private static boolean has(String name) { return Host.app.checkSelfPermission(name) == PackageManager.PERMISSION_GRANTED; }

    /** The system does not tell "never asked" from "never ask again". It does say when the person has said no once, and that is kept here. */
    private static SharedPreferences refused() { return Host.app.getSharedPreferences("zrowui.permissions", Context.MODE_PRIVATE); }

    static String state(String of) {
        if (!known(of)) return "Unavailable";
        if (of.equals("Camera") && Host.app.getSystemService(DevicePolicyManager.class).getCameraDisabled(null)) return "Forbidden";
        if (of.equals("Location") && !Host.app.getSystemService(LocationManager.class).isLocationEnabled()) return "Forbidden";
        String[] names = names(of);
        if (of.equals("Notices") && names.length == 0) return Host.app.getSystemService(NotificationManager.class).areNotificationsEnabled() ? "Allowed" : "Blocked";
        // All of the library, both kinds; where the device is, the first name.
        boolean all = names.length == 0 || has(names[0]) && (!of.equals("PhotoLibrary") || names.length == 1 || has(names[1]));
        boolean some = false;
        for (String n : names) some |= has(n);
        if (all || some) {
            if (names.length > 0) refused().edit().remove(names[0]).apply();
            return all ? "Allowed" : "Limited";
        }
        if (Host.window != null && Host.window.shouldShowRequestPermissionRationale(names[0])) {
            refused().edit().putBoolean(names[0], true).apply();
            return "Denied";
        }
        return refused().getBoolean(names[0], false) ? "Blocked" : "Unasked";
    }

    static boolean allows(String state) { return state.equals("Allowed") || state.equals("Limited"); }

    // ---- What the app asks ----

    /** What the app knows of each it has read, to tell it when that is another one. */
    private static final Map<String, String> told = new HashMap<>();

    static void read(long id, String of) { tell(id, of, state(of)); }

    /** Asks also where the answer seems to be fixed: the person may have set it back to a question, and else the system answers by itself at once. */
    static void ask(long id, String of) {
        String now = state(of);
        if (now.equals("Allowed") || now.equals("Unavailable") || now.equals("Forbidden")) { tell(id, of, now); return; }
        request(of, () -> tell(id, of, state(of)));
    }

    private static void tell(long id, String of, String state) {
        told.put(of, state);
        HostAsks.reply(id, "Permission", "of", of, "state", state);
    }

    /** Goes on with `yes` when the person allows it, asking when that can change something; else the ask is answered. */
    static void when(long id, String of, Runnable yes) {
        String now = state(of);
        if (allows(now)) { yes.run(); return; }
        if (now.equals("Unavailable")) { HostAsks.fail(id, Host.UNAVAILABLE); return; }
        if (now.equals("Forbidden")) { HostAsks.fail(id, Host.DENIED); return; }
        request(of, () -> { if (allows(state(of))) yes.run(); else HostAsks.fail(id, Host.DENIED); });
    }

    /** The app is in front again. */
    static void look() {
        if (!open.isEmpty()) return;
        for (String of : told.keySet().toArray(new String[0])) {
            String now = state(of);
            if (now.equals(told.put(of, now))) continue;
            Host.event("Permission", "of", of, "state", now);
        }
    }

    // ---- The question of the system ----

    private static final class Question {
        final String of;
        final Runnable then;
        Question(String of, Runnable then) { this.of = of; this.then = then; }
    }

    /** The first is on the screen, the others wait: of two at once the system would answer the second with nothing. */
    private static final ArrayDeque<Question> open = new ArrayDeque<>();
    static final int CODE = 1;

    private static void request(String of, Runnable then) {
        if (Host.window == null || names(of).length == 0) { then.run(); return; }
        open.add(new Question(of, then));
        if (open.size() == 1) Host.window.requestPermissions(names(of), CODE);
    }

    static void answered() {
        // It stays the first until it is settled: what `then` asks for goes behind the others.
        if (open.isEmpty()) return;
        open.peek().then.run();
        open.remove();
        Question next = open.peek();
        if (next == null) return;
        // The answer to the one before may have settled this one too.
        if (allows(state(next.of)) || Host.window == null) answered();
        else Host.window.requestPermissions(names(next.of), CODE);
    }
}
