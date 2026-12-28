package dev.zrowui.host;

import android.content.Context;
import android.content.pm.PackageManager;
import android.location.Location;
import android.location.LocationListener;
import android.location.LocationManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Looper;
import java.util.List;
import org.json.JSONException;
import org.json.JSONObject;

/** Where the device is: once, or while the app is on the screen. Everything here runs on the UI thread, and only after the permission is given. */
final class HostPlace {
    private HostPlace() {}

    /** The system may take a minute, or longer in a cellar. An app that asked once wants to know sooner. */
    private static final long PATIENCE_MS = 20000, RECENT_MS = 10 * 60000;

    static boolean here(Context c) { return c.getPackageManager().hasSystemFeature(PackageManager.FEATURE_LOCATION); }

    private static LocationManager system() { return Host.app.getSystemService(LocationManager.class); }

    /** Where to ask, the best first; null when the device has nothing that is switched on. */
    private static String source(boolean exact) {
        List<String> on = system().getProviders(true);
        // The fused one weighs all the others, and is there from Android 12 on.
        if (Build.VERSION.SDK_INT >= 31 && on.contains(LocationManager.FUSED_PROVIDER)) return LocationManager.FUSED_PROVIDER;
        String first = exact ? LocationManager.GPS_PROVIDER : LocationManager.NETWORK_PROVIDER, second = exact ? LocationManager.NETWORK_PROVIDER : LocationManager.GPS_PROVIDER;
        // Before Android 12 the exact source is closed to an app that may only know about where it is.
        boolean fine = Host.app.checkSelfPermission(android.Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED;
        for (String s : new String[] {first, second}) if (on.contains(s) && (fine || !s.equals(LocationManager.GPS_PROVIDER))) return s;
        return null;
    }

    private static JSONObject at(Location l) {
        try {
            return new JSONObject().put("latitude", l.getLatitude()).put("longitude", l.getLongitude()).put("within_m", l.hasAccuracy() ? l.getAccuracy() : 0).put("at_ms", l.getTime());
        } catch (JSONException e) {
            throw new IllegalStateException(e);
        }
    }

    private static class Ear implements LocationListener {
        @Override public void onLocationChanged(Location l) {}
        // Before Android 11 the system calls these and has none of its own.
        @Override public void onProviderEnabled(String p) {}
        @Override public void onProviderDisabled(String p) {}
        @Override @SuppressWarnings("deprecation") public void onStatusChanged(String p, int status, Bundle b) {}
    }

    @SuppressWarnings("MissingPermission")
    private static void listen(boolean exact, String from, LocationListener ear) {
        if (Build.VERSION.SDK_INT >= 31) {
            int how = exact ? android.location.LocationRequest.QUALITY_HIGH_ACCURACY : android.location.LocationRequest.QUALITY_BALANCED_POWER_ACCURACY;
            system().requestLocationUpdates(from, new android.location.LocationRequest.Builder(1000).setQuality(how).build(), Host.app.getMainExecutor(), ear);
        } else {
            system().requestLocationUpdates(from, 1000, 0, ear, Looper.getMainLooper());
        }
    }

    // ---- Once ----

    @SuppressWarnings("MissingPermission")
    static void once(long id, boolean exact) {
        HostPermission.when(id, "Location", () -> {
            String from = source(exact);
            if (from == null) { HostAsks.fail(id, new Exception("the place is not known")); return; }
            // About where it was a little while ago is about where it is.
            Location last = exact ? null : system().getLastKnownLocation(from);
            if (last != null && System.currentTimeMillis() - last.getTime() < RECENT_MS) { HostAsks.reply(id, "Location", "at", at(last)); return; }
            boolean[] over = {false};
            Ear ear = new Ear() {
                @Override public void onLocationChanged(Location l) {
                    if (over[0]) return;
                    over[0] = true;
                    system().removeUpdates(this);
                    HostAsks.reply(id, "Location", "at", at(l));
                }
            };
            listen(exact, from, ear);
            Host.MAIN.postDelayed(() -> {
                if (over[0]) return;
                over[0] = true;
                system().removeUpdates(ear);
                HostAsks.fail(id, new Exception("the place is not known"));
            }, PATIENCE_MS);
        });
    }

    // ---- While the app is on the screen ----

    private static Ear watch;
    private static boolean watchExact;

    static void watch(long id, boolean exact) {
        HostPermission.when(id, "Location", () -> {
            left();
            watchExact = exact;
            watch = new Ear() { @Override public void onLocationChanged(Location l) { if (watch == this) Host.event("Location", "at", at(l)); } };
            back();
            HostAsks.done(id);
        });
    }

    static void stop() { left(); watch = null; }

    static void left() { if (watch != null) system().removeUpdates(watch); }

    static void back() {
        // It may have been taken away in the settings meanwhile.
        String from = watch == null || !HostPermission.allows(HostPermission.state("Location")) ? null : source(watchExact);
        if (from != null) listen(watchExact, from, watch);
    }
}
