package dev.zrowui.host;

import android.app.Activity;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.res.Configuration;
import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.view.View;
import android.view.Window;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.window.BackEvent;
import android.window.OnBackAnimationCallback;
import android.window.OnBackInvokedCallback;
import android.window.OnBackInvokedDispatcher;
import java.util.Objects;

/** The one window. It is not made again when the device is turned or the theme changes: the app hears of it and draws. */
public class HostActivity extends Activity {
    HostView view;
    /** The app was told that it is not on the screen. */
    private static boolean away;
    private boolean backOn;
    /** The callback of Android 13, an object so that older systems never load its class. */
    private Object backCallback;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        Host.app = getApplicationContext();
        Host.window = this;
        // Any app may start this window, so only a build for trying out takes arguments from outside.
        boolean tried = (getApplicationInfo().flags & android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) != 0;
        String args = tried ? getIntent().getStringExtra("args") : null;
        if (args != null) Host.launch = args;
        Window w = getWindow();
        w.setStatusBarColor(Color.TRANSPARENT);
        w.setNavigationBarColor(Color.TRANSPARENT);
        w.setNavigationBarContrastEnforced(false);
        w.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE | WindowManager.LayoutParams.SOFT_INPUT_STATE_UNCHANGED);
        WindowManager.LayoutParams p = w.getAttributes();
        p.layoutInDisplayCutoutMode = Build.VERSION.SDK_INT >= 30 ? WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
                : WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        w.setAttributes(p);
        view = new HostView(this);
        setContentView(view);
        edgeToEdge(false);
        showGround(Host.ground);
        wantBack(Host.back);
        view.setKeepScreenOn(HostAsks.awake);
        view.requestFocus();
        if (state == null && !takenBefore(getIntent())) take(getIntent());
    }

    /** The app draws under the bars of the system; {@code light} says that their words have to be dark. */
    private void edgeToEdge(boolean light) {
        if (Build.VERSION.SDK_INT >= 30) {
            getWindow().setDecorFitsSystemWindows(false);
            int bars = WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS | WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS;
            WindowInsetsController c = getWindow().getInsetsController();
            if (c != null) c.setSystemBarsAppearance(light ? bars : 0, bars);
            return;
        }
        int flags = View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION;
        if (light) flags |= View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR;
        getWindow().getDecorView().setSystemUiVisibility(flags);
    }

    /** {@code rgb} is 0xBBGGRR. */
    void showGround(int rgb) {
        int r = rgb & 255, g = (rgb >> 8) & 255, b = (rgb >> 16) & 255;
        getWindow().getDecorView().setBackgroundColor(Color.rgb(r, g, b));
        edgeToEdge(0.299 * r + 0.587 * g + 0.114 * b >= 128);
    }

    // ---- The way back ----

    /** The app has a place to go back to. Without it the system leaves the app, and shows so while the finger moves. */
    void wantBack(boolean on) {
        if (on == backOn) return;
        backOn = on;
        if (Build.VERSION.SDK_INT < 33) return;
        OnBackInvokedDispatcher d = getOnBackInvokedDispatcher();
        if (!on) { d.unregisterOnBackInvokedCallback((OnBackInvokedCallback) backCallback); return; }
        if (backCallback == null) backCallback = Build.VERSION.SDK_INT >= 34 ? new Predictive() : (OnBackInvokedCallback) () -> Host.backMoves(Host.BACK_COMMIT, 1, 0, 0);
        d.registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT, (OnBackInvokedCallback) backCallback);
    }

    private final class Predictive implements OnBackAnimationCallback {
        private float from;

        private void say(int phase, BackEvent e) {
            float d = view.density();
            Host.backMoves(phase, e.getProgress(), Math.abs(e.getTouchX() - from) / d, e.getTouchY() / d);
        }

        @Override public void onBackStarted(BackEvent e) { from = e.getTouchX(); say(Host.BACK_BEGIN, e); }
        @Override public void onBackProgressed(BackEvent e) { say(Host.BACK_PROGRESS, e); }
        @Override public void onBackCancelled() { Host.backMoves(Host.BACK_CANCEL, 0, 0, 0); }
        @Override public void onBackInvoked() { Host.backMoves(Host.BACK_COMMIT, 1, 0, 0); }
    }

    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        if (backOn) Host.backMoves(Host.BACK_COMMIT, 1, 0, 0);
        else super.onBackPressed();
    }

    // ---- Coming and going ----

    /**
     * Android keeps the intent that a task began with. It makes the window with that one again when the process has gone without a saved state, as for an
     * update of the app, and what is new comes to onNewIntent. The list of recent apps does the same with a window that was closed.
     */
    private boolean takenBefore(Intent i) {
        if ((i.getFlags() & Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY) != 0) return true;
        if (i.getAction() == null || Intent.ACTION_MAIN.equals(i.getAction())) return false;
        // The numbers of tasks begin again when the phone does. A link may hold a secret, so only its hash is written down.
        String now = Settings.Global.getInt(getContentResolver(), Settings.Global.BOOT_COUNT, 0) + "/" + getTaskId() + "/"
                + Objects.hash(i.getAction(), i.getDataString(), i.getStringExtra("id"), i.getStringExtra("act"), i.getStringExtra("place"), i.getStringExtra("event"));
        if (now.equals(taken().getString("first", null))) return true;
        taken().edit().putString("first", now).apply();
        return false;
    }

    private SharedPreferences taken() { return getSharedPreferences("zrowui.taken", MODE_PRIVATE); }

    private void take(Intent i) {
        Uri link = Intent.ACTION_VIEW.equals(i.getAction()) ? i.getData() : null;
        if (link != null) Host.event("Link", "url", link.toString());
        HostAsks.opened(i);
    }

    @Override protected void onNewIntent(Intent i) { super.onNewIntent(i); setIntent(i); take(i); }
    @Override protected void onStart() { super.onStart(); HostMotion.back(); if (away) { HostPlace.back(); HostBluetooth.back(); Host.life(Host.FOREGROUND); } away = false; }
    @Override protected void onResume() { super.onResume(); view.putScreen(); Host.life(Host.ACTIVE); HostPermission.look(); }
    @Override protected void onPause() {
        if (Host.window == this) Host.life(Host.INACTIVE);
        // It is closed for good: the same link may begin the same task anew.
        if (isFinishing()) taken().edit().remove("first").apply();
        super.onPause();
    }
    @Override protected void onStop() {
        // A window that another one took the place of goes after the new one has come.
        if (Host.window == this) { away = true; HostSound.left(); HostPlace.left(); HostMotion.left(); HostBluetooth.left(); HostNfc.left(); Host.life(Host.BACKGROUND); }
        super.onStop();
    }
    @Override public void onTrimMemory(int level) { super.onTrimMemory(level); if (level >= TRIM_MEMORY_BACKGROUND || level == TRIM_MEMORY_RUNNING_CRITICAL) Host.life(Host.MEMORY_LOW); }
    @Override public void onConfigurationChanged(Configuration c) { super.onConfigurationChanged(c); view.putScreen(); }

    @Override public void onWindowFocusChanged(boolean on) { super.onWindowFocusChanged(on); if (on) Host.field.back(view); }

    @Override
    protected void onDestroy() {
        if (Host.window == this) Host.window = null;
        super.onDestroy();
    }

    @Override protected void onActivityResult(int code, int result, Intent data) { super.onActivityResult(code, result, data); HostAsks.result(code, result, data); }
    @Override public void onRequestPermissionsResult(int code, String[] names, int[] grants) { super.onRequestPermissionsResult(code, names, grants); if (code == HostPermission.CODE) HostPermission.answered(); }
}
