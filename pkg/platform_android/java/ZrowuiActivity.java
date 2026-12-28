package com.zrowui.android;

import android.annotation.TargetApi;
import android.app.Activity;
import android.content.pm.ApplicationInfo;
import android.content.res.AssetManager;
import android.content.res.Configuration;
import android.graphics.Color;
import android.graphics.Insets;
import android.os.Build;
import android.os.Bundle;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;
import android.view.DisplayCutout;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.window.BackEvent;
import android.window.OnBackAnimationCallback;
import android.window.OnBackInvokedCallback;
import android.window.OnBackInvokedDispatcher;
import java.io.File;
import java.lang.ref.WeakReference;

/**
 * Main Android activity hosting a single full-bleed {@link ZrowuiSurfaceView} backed by native
 * Vulkan rendering in {@code libzrowui.so}.
 */
public class ZrowuiActivity extends Activity {
    private static final String TAG = "zrowui";
    private static final Object BACK_LOCK = new Object();
    private static WeakReference<ZrowuiActivity> activeActivity = new WeakReference<>(null);
    private static boolean wantedBackHandling;

    private ZrowuiSurfaceView surfaceView;
    private Object backCallback;
    private Object backDispatcher;
    private boolean interceptBack;
    private boolean lastDarkMode;
    private boolean lastRtl;

    /** Default constructor invoked by the Android framework. */
    public ZrowuiActivity() {}

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        ZrowuiNative.ensureLoaded();

        Configuration config = getResources().getConfiguration();
        float density = ZrowuiNative.Logic.normalizeDensity(getResources().getDisplayMetrics().density);
        boolean darkMode = ZrowuiNative.Logic.isDarkMode(config.uiMode);
        boolean rtl = ZrowuiNative.Logic.isRtlLayoutDirection(config.getLayoutDirection());
        lastDarkMode = darkMode;
        lastRtl = rtl;

        applyEdgeToEdge(darkMode);

        File files = getFilesDir();
        String dataDir = files != null ? files.getAbsolutePath() : "";
        File cache = getCacheDir();
        String cacheDir = cache != null ? cache.getAbsolutePath() : "";
        ApplicationInfo appInfo = getApplicationInfo();
        String apkPath = appInfo != null && appInfo.sourceDir != null ? appInfo.sourceDir : "";
        // Blisk reads the app library directory from the environment, not from app_process.
        String nativeLibDir = appInfo != null && appInfo.nativeLibraryDir != null ? appInfo.nativeLibraryDir : "";
        if (!nativeLibDir.isEmpty()) {
            try {
                Os.setenv("ZROWUI_NATIVE_LIB_DIR", nativeLibDir, true);
            } catch (ErrnoException e) {
                Log.w(TAG, "ZROWUI_NATIVE_LIB_DIR not set", e);
            }
        }
        AssetManager assetManager = getAssets();
        ZrowuiNative.nativeInit(dataDir, cacheDir, apkPath, assetManager, density, rtl, darkMode);
        ZrowuiNative.nativeLifecycle(ZrowuiNative.LIFECYCLE_CREATE);

        String probeInfo = ZrowuiNative.nativeProbeInfo();
        if (probeInfo != null && !probeInfo.isEmpty()) {
            Log.i(TAG, probeInfo);
        }
        Log.d(TAG, "nativeLibraryDir=" + nativeLibDir);

        surfaceView = new ZrowuiSurfaceView(this);
        surfaceView.setOnApplyWindowInsetsListener((view, insets) -> {
            int[] values = extractInsets(insets);
            ZrowuiNative.nativeInsetsChanged(
                    values[0],
                    values[1],
                    values[2],
                    values[3],
                    values[4]);
            return view.onApplyWindowInsets(insets);
        });
        setContentView(surfaceView);
        surfaceView.requestApplyInsets();

        final boolean applyWanted;
        synchronized (BACK_LOCK) {
            activeActivity = new WeakReference<>(this);
            applyWanted = wantedBackHandling;
        }
        applyBackHandling(applyWanted);
    }

    @Override
    protected void onStart() {
        super.onStart();
        ZrowuiNative.nativeLifecycle(ZrowuiNative.LIFECYCLE_START);
    }

    @Override
    protected void onResume() {
        super.onResume();
        ZrowuiNative.nativeLifecycle(ZrowuiNative.LIFECYCLE_RESUME);
    }

    @Override
    protected void onPause() {
        ZrowuiNative.nativeLifecycle(ZrowuiNative.LIFECYCLE_PAUSE);
        super.onPause();
    }

    @Override
    protected void onStop() {
        ZrowuiNative.nativeLifecycle(ZrowuiNative.LIFECYCLE_STOP);
        super.onStop();
    }

    @Override
    protected void onDestroy() {
        synchronized (BACK_LOCK) {
            if (activeActivity.get() == this) {
                activeActivity = new WeakReference<>(null);
            }
        }
        applyBackHandling(false);
        ZrowuiNative.nativeLifecycle(ZrowuiNative.LIFECYCLE_DESTROY);
        super.onDestroy();
    }

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        boolean darkMode = ZrowuiNative.Logic.isDarkMode(newConfig.uiMode);
        boolean rtl = ZrowuiNative.Logic.isRtlLayoutDirection(newConfig.getLayoutDirection());
        applySystemBarAppearance(darkMode);
        if (darkMode != lastDarkMode || rtl != lastRtl) {
            lastDarkMode = darkMode;
            lastRtl = rtl;
            ZrowuiNative.nativeAppearanceChanged(darkMode, rtl);
        }
        if (surfaceView != null) {
            surfaceView.requestApplyInsets();
        }
    }

    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        if (interceptBack) {
            ZrowuiNative.nativeBackInvoked();
            return;
        }
        super.onBackPressed();
    }

    /** The Android window and its input connection share the main looper. */
    public static void setEditorFromNative(boolean active) {
        final ZrowuiActivity activity;
        synchronized (BACK_LOCK) {
            activity = activeActivity.get();
        }
        if (activity != null) {
            activity.surfaceView.setEditorActive(active);
        }
    }

    /** Called by native JNI (`zrowui_back_intercept_set`) to toggle dynamic system back interception. */
    public static void setBackHandlingFromNative(final boolean enabled) {
        final ZrowuiActivity activity;
        synchronized (BACK_LOCK) {
            wantedBackHandling = enabled;
            activity = activeActivity.get();
        }
        if (activity != null) {
            activity.runOnUiThread(() -> activity.syncWantedBackHandling());
        }
    }

    /** Called by native JNI (`zrowui_back_finish`) when an intercepted back event goes unhandled by the app. */
    public static void finishFromNative() {
        final ZrowuiActivity activity;
        synchronized (BACK_LOCK) {
            wantedBackHandling = false;
            activity = activeActivity.get();
        }
        if (activity != null) {
            activity.runOnUiThread(() -> {
                if (activity.isFinishing() || activity.isDestroyed()) {
                    return;
                }
                activity.applyBackHandling(false);
                activity.finish();
            });
        }
    }

    private void syncWantedBackHandling() {
        if (isFinishing() || isDestroyed()) {
            return;
        }
        synchronized (BACK_LOCK) {
            if (activeActivity.get() != this) {
                return;
            }
            applyBackHandling(wantedBackHandling);
        }
    }

    private void applyBackHandling(boolean enabled) {
        if (ZrowuiNative.Logic.usesOnBackAnimation(Build.VERSION.SDK_INT)) {
            if (enabled) {
                if (backDispatcher == null) {
                    Api34Back.register(this);
                }
            } else if (backDispatcher != null) {
                Api33Back.unregister(this);
            }
            return;
        }
        if (ZrowuiNative.Logic.usesOnBackInvoked(Build.VERSION.SDK_INT)) {
            if (enabled) {
                if (backDispatcher == null) {
                    Api33Back.register(this);
                }
            } else if (backDispatcher != null) {
                Api33Back.unregister(this);
            }
            return;
        }
        interceptBack = enabled;
    }

    private void applyEdgeToEdge(boolean darkMode) {
        Window window = getWindow();
        if (window == null) {
            return;
        }
        View decor = window.getDecorView();
        if (ZrowuiNative.Logic.usesModernEdgeToEdge(Build.VERSION.SDK_INT)) {
            Api30Window.applyEdgeToEdge(window);
        } else {
            applyLegacyEdgeToEdge(decor);
        }
        applyTransparentSystemBars(window);
        if (ZrowuiNative.Logic.hasNavigationBarContrastEnforcement(Build.VERSION.SDK_INT)) {
            window.setNavigationBarContrastEnforced(false);
        }
        applySystemBarAppearance(darkMode);
    }

    @SuppressWarnings("deprecation")
    private static void applyLegacyEdgeToEdge(View decor) {
        decor.setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                        | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
    }

    @SuppressWarnings("deprecation")
    private static void applyTransparentSystemBars(Window window) {
        window.setStatusBarColor(Color.TRANSPARENT);
        window.setNavigationBarColor(Color.TRANSPARENT);
    }

    private void applySystemBarAppearance(boolean darkMode) {
        Window window = getWindow();
        if (window == null) {
            return;
        }
        if (ZrowuiNative.Logic.usesModernEdgeToEdge(Build.VERSION.SDK_INT)) {
            Api30Window.applySystemBarAppearance(window, darkMode);
        } else {
            applyLegacySystemBarAppearance(window.getDecorView(), darkMode);
        }
    }

    @SuppressWarnings("deprecation")
    private static void applyLegacySystemBarAppearance(View decor, boolean darkMode) {
        int lightFlags = View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR
                | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR;
        int current = decor.getSystemUiVisibility();
        decor.setSystemUiVisibility(darkMode ? (current & ~lightFlags) : (current | lightFlags));
    }

    private static int[] extractInsets(WindowInsets insets) {
        if (ZrowuiNative.Logic.usesModernEdgeToEdge(Build.VERSION.SDK_INT)) {
            return Api30Window.extractInsets(insets);
        }
        return extractInsetsApi29(insets);
    }

    @SuppressWarnings("deprecation")
    private static int[] extractInsetsApi29(WindowInsets insets) {
        DisplayCutout cutout = insets.getDisplayCutout();
        int cutoutTop = cutout != null ? cutout.getSafeInsetTop() : 0;
        int cutoutRight = cutout != null ? cutout.getSafeInsetRight() : 0;
        int cutoutBottom = cutout != null ? cutout.getSafeInsetBottom() : 0;
        int cutoutLeft = cutout != null ? cutout.getSafeInsetLeft() : 0;
        return ZrowuiNative.Logic.computeInsetsApi29(
                insets.getSystemWindowInsetTop(),
                insets.getSystemWindowInsetRight(),
                insets.getSystemWindowInsetBottom(),
                insets.getSystemWindowInsetLeft(),
                insets.getStableInsetBottom(),
                cutoutTop,
                cutoutRight,
                cutoutBottom,
                cutoutLeft);
    }

    @TargetApi(30)
    private static final class Api30Window {
        private Api30Window() {}

        @SuppressWarnings("deprecation")
        static void applyEdgeToEdge(Window window) {
            window.setDecorFitsSystemWindows(false);
            WindowManager.LayoutParams attrs = window.getAttributes();
            attrs.layoutInDisplayCutoutMode =
                    ZrowuiNative.Logic.layoutInDisplayCutoutMode(Build.VERSION.SDK_INT);
            window.setAttributes(attrs);
        }

        static void applySystemBarAppearance(Window window, boolean darkMode) {
            WindowInsetsController controller = window.getInsetsController();
            if (controller == null) {
                return;
            }
            int light = WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS
                    | WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS;
            controller.setSystemBarsAppearance(darkMode ? 0 : light, light);
        }

        static int[] extractInsets(WindowInsets insets) {
            Insets bars = insets.getInsets(
                    WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            Insets ime = insets.getInsets(WindowInsets.Type.ime());
            return ZrowuiNative.Logic.computeInsetsApi30(
                    bars.top,
                    bars.right,
                    bars.bottom,
                    bars.left,
                    ime.bottom);
        }
    }

    @TargetApi(33)
    private static final class Api33Back {
        private Api33Back() {}

        static void register(ZrowuiActivity activity) {
            OnBackInvokedDispatcher dispatcher = activity.getOnBackInvokedDispatcher();
            OnBackInvokedCallback callback = () -> ZrowuiNative.nativeBackInvoked();
            dispatcher.registerOnBackInvokedCallback(
                    OnBackInvokedDispatcher.PRIORITY_DEFAULT,
                    callback);
            activity.backDispatcher = dispatcher;
            activity.backCallback = callback;
        }

        static void unregister(ZrowuiActivity activity) {
            OnBackInvokedDispatcher dispatcher = (OnBackInvokedDispatcher) activity.backDispatcher;
            OnBackInvokedCallback callback = (OnBackInvokedCallback) activity.backCallback;
            if (dispatcher != null && callback != null) {
                dispatcher.unregisterOnBackInvokedCallback(callback);
            }
            activity.backDispatcher = null;
            activity.backCallback = null;
        }
    }

    @TargetApi(34)
    private static final class Api34Back {
        private Api34Back() {}

        static void register(ZrowuiActivity activity) {
            OnBackInvokedDispatcher dispatcher = activity.getOnBackInvokedDispatcher();
            OnBackAnimationCallback callback = new OnBackAnimationCallback() {
                private int lastEdge = ZrowuiNative.BACK_EDGE_LEFT;

                @Override
                public void onBackStarted(BackEvent backEvent) {
                    float progress = backEvent != null ? ZrowuiNative.Logic.clampBackProgress(backEvent.getProgress()) : 0.0f;
                    int edge = backEvent != null ? ZrowuiNative.Logic.normalizeBackEdge(backEvent.getSwipeEdge()) : ZrowuiNative.BACK_EDGE_LEFT;
                    lastEdge = edge;
                    ZrowuiNative.nativeBackGesture(ZrowuiNative.BACK_PHASE_START, progress, edge);
                }

                @Override
                public void onBackProgressed(BackEvent backEvent) {
                    float progress = backEvent != null ? ZrowuiNative.Logic.clampBackProgress(backEvent.getProgress()) : 0.0f;
                    int edge = backEvent != null ? ZrowuiNative.Logic.normalizeBackEdge(backEvent.getSwipeEdge()) : lastEdge;
                    lastEdge = edge;
                    ZrowuiNative.nativeBackGesture(ZrowuiNative.BACK_PHASE_MOVE, progress, edge);
                }

                @Override
                public void onBackCancelled() {
                    int edge = lastEdge;
                    lastEdge = ZrowuiNative.BACK_EDGE_LEFT;
                    ZrowuiNative.nativeBackGesture(ZrowuiNative.BACK_PHASE_CANCEL, 0.0f, edge);
                }

                @Override
                public void onBackInvoked() {
                    int edge = lastEdge;
                    lastEdge = ZrowuiNative.BACK_EDGE_LEFT;
                    ZrowuiNative.nativeBackGesture(ZrowuiNative.BACK_PHASE_END, 1.0f, edge);
                    ZrowuiNative.nativeBackInvoked();
                }
            };
            dispatcher.registerOnBackInvokedCallback(
                    OnBackInvokedDispatcher.PRIORITY_DEFAULT,
                    callback);
            activity.backDispatcher = dispatcher;
            activity.backCallback = callback;
        }
    }
}
