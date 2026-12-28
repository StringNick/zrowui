package dev.zrowui.host;

import android.content.Context;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.view.Display;
import org.json.JSONException;
import org.json.JSONObject;

/** How the device is held and moved, and the steps of the person. Everything here runs on the UI thread. */
final class HostMotion {
    private HostMotion() {}

    private static SensorManager system(Context c) { return c.getSystemService(SensorManager.class); }
    private static Sensor sensor(Context c, int type) { return system(c).getDefaultSensor(type); }

    /** Where each sensor goes in what `zh_motion_read` takes, 3 or 4 values each. The last one needs a compass, which not every device has. */
    private static final int[] TYPES = {Sensor.TYPE_GRAVITY, Sensor.TYPE_LINEAR_ACCELERATION, Sensor.TYPE_GYROSCOPE, Sensor.TYPE_GAME_ROTATION_VECTOR, Sensor.TYPE_ROTATION_VECTOR};
    private static final int[] PLACES = {0, 3, 6, 9, 13};
    private static final int NORTH = 4, NEEDED = (1 << NORTH) - 1;

    static long caps(Context c) {
        long all = HostAsks.MOTION;
        for (int i = 0; i < NORTH; i++) if (sensor(c, TYPES[i]) == null) all = 0;
        return sensor(c, Sensor.TYPE_STEP_COUNTER) == null ? all : all | HostAsks.STEPS;
    }

    /** False for an ask that is not of this part. */
    static boolean serve(long id, String op, JSONObject a) throws JSONException {
        switch (op) {
            case "WatchMotion":
                rest();
                hz = Host.motionBegin((int) Math.min(a.getLong("hz"), 100));
                go();
                HostAsks.done(id);
                return true;
            case "StopMotion": rest(); hz = 0; HostAsks.done(id); return true;
            case "WatchSteps": watchSteps(id); return true;
            case "StopSteps": stopSteps(); HostAsks.done(id); return true;
            default: return false;
        }
    }

    // ---- How it is held ----

    /** 0 when nobody wants to know. */
    private static int hz;
    private static Readings readings;
    /** The window is on the screen. */
    private static boolean here;

    private static final class Readings implements SensorEventListener {
        private final float[] values = new float[17], q = new float[4];
        private int seen;

        @Override public void onSensorChanged(SensorEvent e) {
            if (readings != this) return;
            int i = 0;
            while (TYPES[i] != e.sensor.getType()) i++;
            if (i < 3) System.arraycopy(e.values, 0, values, PLACES[i], 3);
            else {
                SensorManager.getQuaternionFromVector(q, e.values);
                System.arraycopy(q, 1, values, PLACES[i], 3);
                values[PLACES[i] + 3] = q[0];
            }
            seen |= 1 << i;
            // The sensors come one after the other: the first one makes a reading of the last words of all.
            if (i != 0 || (seen & NEEDED) != NEEDED) return;
            Display d = Host.window == null ? null : Host.window.view.getDisplay();
            Host.motionRead(d == null ? 0 : d.getRotation(), e.timestamp, values, seen == NEEDED ? 13 : 17);
        }

        @Override public void onAccuracyChanged(Sensor s, int how) {}
    }

    private static void go() {
        if (hz == 0 || !here || readings != null) return;
        readings = new Readings();
        for (int type : TYPES) {
            Sensor s = sensor(Host.app, type);
            if (s != null) system(Host.app).registerListener(readings, s, 1000000 / hz, Host.MAIN);
        }
    }

    private static void rest() {
        if (readings != null) system(Host.app).unregisterListener(readings);
        readings = null;
    }

    // ---- Steps ----

    private static Steps steps;
    /** Counts the asks: one that waited for the person may be out of date. */
    private static int asked;

    /** The sensor counts since the device was started. */
    private static final class Steps implements SensorEventListener {
        private long from = -1, told;

        @Override public void onSensorChanged(SensorEvent e) {
            if (steps != this) return;
            long all = (long) e.values[0];
            if (from < 0) from = all;
            if (all - from <= told) return;
            told = all - from;
            Host.event("Steps", "count", told);
        }

        @Override public void onAccuracyChanged(Sensor s, int how) {}
    }

    private static void watchSteps(long id) {
        stopSteps();
        int mine = asked;
        HostPermission.when(id, "Motion", () -> {
            if (mine != asked) { HostAsks.fail(id, Host.CANCELLED); return; }
            steps = new Steps();
            hearSteps();
            HostAsks.done(id);
        });
    }

    private static void hearSteps() { system(Host.app).registerListener(steps, sensor(Host.app, Sensor.TYPE_STEP_COUNTER), SensorManager.SENSOR_DELAY_UI, Host.MAIN); }

    private static void stopSteps() {
        asked++;
        if (steps != null) system(Host.app).unregisterListener(steps);
        steps = null;
    }

    // ---- Coming and going ----

    /** The steps stay on: the sensor counts only while somebody listens, though the system tells an app off the screen nothing. */
    static void left() { here = false; rest(); }

    static void back() {
        here = true;
        go();
        if (steps == null) return;
        // It says how many there are to everyone who begins to listen.
        system(Host.app).unregisterListener(steps);
        hearSteps();
    }
}
