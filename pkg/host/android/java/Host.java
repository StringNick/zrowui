package dev.zrowui.host;

import android.content.Context;
import android.content.pm.PackageManager;
import android.hardware.HardwareBuffer;
import android.media.AudioAttributes;
import android.media.Image;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.VibrationAttributes;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.HapticFeedbackConstants;
import android.view.Surface;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.Locale;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * The door between the app, which runs on a thread of its own in {@code libapp.so}, and the system. What the app said last is kept here: the activity
 * may go and come while the app lives on.
 */
final class Host {
    static final String TAG = "zrowui";
    static final Handler MAIN = new Handler(Looper.getMainLooper());

    // Words of `c/zh.h`.
    static final int EV_FIELD = 25, EV_KEY = 29;
    static final int TOUCH_DOWN = 0, TOUCH_MOVE = 1, TOUCH_UP = 2, TOUCH_CANCEL = 3;
    static final int ACTIVE = 1, INACTIVE = 2, BACKGROUND = 3, FOREGROUND = 4, MEMORY_LOW = 5;
    static final int BACK_BEGIN = 0, BACK_PROGRESS = 1, BACK_COMMIT = 2, BACK_CANCEL = 3;
    static final int AX_PRESS = 1, AX_SCROLL_DOWN = 3, AX_SCROLL_UP = 4, AX_SHOW = 5;
    static final int OK = 0, DENIED = 1, CANCELLED = 2, UNAVAILABLE = 3, FAILED = 4;
    static final int DARK = 1, REDUCED_MOTION = 2, CONTRAST = 4, BOLD_TEXT = 8, TOUCH = 16, AX_ON = 32, RTL = 64;
    static final int SHIFT = 1, CONTROL = 2, ALT = 4, META = 8;

    static Context app;
    /** The activity on the screen, or null. */
    static HostActivity window;
    /** The view whose surface the app draws on: a new window comes before the old one goes. */
    static HostView drawing;
    /** What the app was started with, one option a line. */
    static String launch = "";
    /** `opened`: the app has its window open. A benchmark closes it and opens it again for each of its scenarios. */
    static boolean started, opened, frames, back;
    static int ground;
    static byte[] tree = new byte[0];
    static final HostField field = new HostField();

    static { System.loadLibrary("app"); }

    private Host() {}

    static native void start(long caps, long uses);
    static native void feels();
    static native void surface(Surface surface);
    static native void surfaceAgain();
    static native void screen(int w, int h, float[] measures, int flags);
    static native boolean shown(int w, int h, int ms);
    static native void frame(float period);
    static native void touch(int what, int finger, float x, float y, float force, long ns);
    static native void life(int what);
    static native int motionBegin(int hz);
    static native void motionRead(int turn, long ns, float[] values, int count);
    static native void backMoves(int phase, float part, float x, float y);
    static native void axAction(int index, int generation, int what);
    static native void words(int kind, int[] words, byte[] text);
    static native void answer(long id, int status, byte[] text);
    static native void system(byte[] json);
    static native void picture(HardwareBuffer buffer, Image image, int w, int h);
    static native boolean wantsFrame();
    static native void frameCopy(ByteBuffer rgba, int w, int h);

    /** The app starts with its window, or without one for a button of a notice. */
    static void ensure(Context c) {
        app = c.getApplicationContext();
        if (started) return;
        started = true;
        if (window == null) {
            DisplayMetrics d = app.getResources().getDisplayMetrics();
            screen(d.widthPixels, d.heightPixels, new float[] {d.density, 0, 0, 0, 0, 0, app.getResources().getConfiguration().fontScale, 0}, TOUCH);
        }
        Vibrator v = app.getSystemService(Vibrator.class);
        if (v != null && v.hasVibrator()) { vibrator = v; feels(); }
        start(HostAsks.caps(app), HostPermission.uses(app));
    }

    private static Vibrator vibrator;

    /**
     * What `zrowui_haptics.Haptic` is to the system, by its code. The maker of a phone tunes each of these for its motor. A composition of our own at another
     * strength differs in the log and not in the hand.
     */
    private static final int[] ACTIONS = {
        HapticFeedbackConstants.NO_HAPTICS,
        HapticFeedbackConstants.CLOCK_TICK,     // Selection
        HapticFeedbackConstants.TOGGLE_ON,      // Level
        HapticFeedbackConstants.CONTEXT_CLICK,  // Light
        HapticFeedbackConstants.VIRTUAL_KEY,    // Medium
        HapticFeedbackConstants.LONG_PRESS,     // Heavy
        HapticFeedbackConstants.CONFIRM,        // Success
        HapticFeedbackConstants.NO_HAPTICS,     // Warning: the system has none
        HapticFeedbackConstants.REJECT,         // Failure
    };
    private static final int SUCCESS = 6, WARNING = 7;

    /** Two beats, up or down. Many phones play `CONFIRM` as the click of any key, and there is no constant for a warning. */
    private static void beats(boolean up) {
        VibrationEffect e;
        if (Build.VERSION.SDK_INT >= 30 && vibrator.areAllPrimitivesSupported(VibrationEffect.Composition.PRIMITIVE_CLICK)) {
            e = VibrationEffect.startComposition().addPrimitive(VibrationEffect.Composition.PRIMITIVE_CLICK, up ? 0.5f : 1f)
                .addPrimitive(VibrationEffect.Composition.PRIMITIVE_CLICK, up ? 1f : 0.5f, up ? 100 : 140).compose();
        } else if (up && Build.VERSION.SDK_INT >= 30) {
            act(HapticFeedbackConstants.CONFIRM);
            return;
        } else {
            // A motor that knows no parts tells the two apart by the time.
            e = VibrationEffect.createWaveform(up ? new long[] {0, 14, 100, 28} : new long[] {0, 28, 140, 14}, -1);
        }
        // As touch feedback: the switch for it in the settings of the system is obeyed.
        if (Build.VERSION.SDK_INT >= 33) vibrator.vibrate(e, VibrationAttributes.createForUsage(VibrationAttributes.USAGE_TOUCH));
        else vibrator.vibrate(e, new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ASSISTANCE_SONIFICATION).build());
    }

    /** It obeys the same switch. Without a window there is nothing a finger could be on. */
    private static void act(int constant) { if (window != null) window.view.performHapticFeedback(constant); }

    /** `code` is that of `zrowui_haptics.Haptic`. Any thread. */
    static void onFeel(int code, boolean quick) {
        MAIN.post(() -> {
            if (code <= 0 || code >= ACTIONS.length) return;
            if (quick) act(HapticFeedbackConstants.CLOCK_TICK);
            else if (code == SUCCESS || code == WARNING) beats(code == SUCCESS);
            else if (ACTIONS[code] == HapticFeedbackConstants.TOGGLE_ON && Build.VERSION.SDK_INT < 34) act(HapticFeedbackConstants.CLOCK_TICK);
            else if (ACTIONS[code] == HapticFeedbackConstants.REJECT && Build.VERSION.SDK_INT < 30)
                vibrator.vibrate(VibrationEffect.createPredefined(VibrationEffect.EFFECT_DOUBLE_CLICK), new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ASSISTANCE_SONIFICATION).build());
            else act(ACTIONS[code]);
        });
    }

    static byte[] utf8(String s) { return s.getBytes(StandardCharsets.UTF_8); }

    static void key(String name, int mods, boolean repeat, boolean down) {
        words(EV_KEY, new int[] {down ? 1 : 0, mods, repeat ? 1 : 0}, utf8(name));
    }

    static void press(String name) { key(name, 0, false, true); key(name, 0, false, false); }

    /** {@code {"Link":{"url":"..."}}}: a {@code SystemEvent}. */
    static void event(String name, Object... fields) {
        try {
            JSONObject inner = new JSONObject();
            for (int i = 0; i + 1 < fields.length; i += 2) inner.put((String) fields[i], fields[i + 1]);
            system(utf8(new JSONObject().put(name, inner).toString()));
        } catch (JSONException e) {
            Log.e(TAG, name, e);
        }
    }

    // ---- Called by `host_android.c`, on the thread of the app ----

    static void onOpen(int rgb) {
        onGround(rgb);
        MAIN.post(() -> {
            if (opened) return;
            opened = true;
            // The first time the surface is not told yet, or it is still there from the time before.
            if (drawing != null) drawing.giveSurface();
        });
    }

    static void onClose() { MAIN.post(() -> { opened = frames = false; if (window != null) window.view.tick(false); }); }

    static void onFrames(boolean on) { MAIN.post(() -> { frames = on; if (window != null) window.view.tick(on); }); }

    static void onEditor(int[] u, byte[] text) {
        String s = new String(text, StandardCharsets.UTF_8);
        MAIN.post(() -> field.take(u, s, window == null ? null : window.view));
    }

    static void onBack(boolean on) { MAIN.post(() -> { back = on; if (window != null) window.wantBack(on); }); }

    static void onGround(int rgb) { MAIN.post(() -> { ground = rgb; if (window != null) window.showGround(rgb); }); }

    static void onAx(byte[] packed) { MAIN.post(() -> { tree = packed; if (window != null) window.view.tree.changed(); }); }

    static void onAsk(long id, byte[] json) { MAIN.post(() -> HostAsks.serve(id, new String(json, StandardCharsets.UTF_8))); }

    /** Nobody looks at it any more. Any thread. */
    static void onPictureDone(Image i) { i.close(); }

    /** On the thread of a worker, which waits for it: see {@code HostKeys.serve}. */
    static byte[] onSecret(int op, byte[] app, byte[] name, byte[] value) { return HostKeys.serve(op, app, name, value); }

    static void onEnded(int code) {
        Log.i(TAG, "the app ended with " + code);
        MAIN.post(() -> {
            if (window != null) window.finishAndRemoveTask();
            System.exit(code == 0 ? 0 : 1);
        });
    }

    static byte[] onInfo(int what) {
        String s = "";
        switch (what) {
            case 0: s = "android " + Build.VERSION.RELEASE; break;
            case 1: s = app.getFilesDir().getPath(); break;
            case 2: s = app.getCacheDir().getPath(); break;
            case 3: s = Locale.getDefault().toLanguageTag(); break;
            case 4: s = app.getPackageName(); break;
            case 5:
                try {
                    s = app.getPackageManager().getPackageInfo(app.getPackageName(), 0).versionName;
                } catch (PackageManager.NameNotFoundException e) {
                    Log.e(TAG, "version", e);
                }
                break;
            case 6: s = launch; break;
            case 7: s = "/system/fonts"; break;
            default: break;
        }
        return utf8(s == null ? "" : s);
    }
}
