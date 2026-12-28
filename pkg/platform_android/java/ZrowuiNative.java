package com.zrowui.android;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.res.AssetManager;
import android.content.res.Configuration;
import android.net.Uri;
import android.os.IBinder;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.View;
import android.view.WindowManager;
import android.view.inputmethod.InputMethodManager;

/**
 * JNI bridge to {@code libzrowui.so} and pure Java bridge logic shared across the Android runtime.
 *
 * <p>Loading {@code libzrowui} happens automatically when {@link ZrowuiNative} initializes unless
 * {@value #SKIP_NATIVE_LOAD_PROPERTY} is {@code "true"} (used by plain-JDK tests when exercising
 * {@link #normalizeTouchAction(int)} directly). Pure helpers in {@link Logic} never trigger
 * {@link ZrowuiNative} class initialization or {@code System.loadLibrary}.
 */
public final class ZrowuiNative {
    public static final String SKIP_NATIVE_LOAD_PROPERTY = "zrowui.skipNativeLoad";

    public static final int ACTION_UNKNOWN = -1;
    public static final int ACTION_DOWN = 0;
    public static final int ACTION_UP = 1;
    public static final int ACTION_MOVE = 2;
    public static final int ACTION_CANCEL = 3;

    public static final int KEY_ACTION_UNKNOWN = -1;
    public static final int KEY_ACTION_DOWN = 0;
    public static final int KEY_ACTION_UP = 1;

    public static final int LIFECYCLE_CREATE = 0;
    public static final int LIFECYCLE_START = 1;
    public static final int LIFECYCLE_RESUME = 2;
    public static final int LIFECYCLE_PAUSE = 3;
    public static final int LIFECYCLE_STOP = 4;
    public static final int LIFECYCLE_DESTROY = 5;

    public static final int BACK_PHASE_START = 0;
    public static final int BACK_PHASE_MOVE = 1;
    public static final int BACK_PHASE_CANCEL = 2;
    public static final int BACK_PHASE_END = 3;

    public static final int BACK_EDGE_LEFT = 0;
    public static final int BACK_EDGE_RIGHT = 1;

    private static volatile boolean loaded;

    static {
        if (!Boolean.getBoolean(SKIP_NATIVE_LOAD_PROPERTY)) {
            ensureLoaded();
        }
    }

    private ZrowuiNative() {}

    /** Loads {@code libzrowui.so} once if not already loaded. */
    public static synchronized void ensureLoaded() {
        if (!loaded) {
            System.loadLibrary("zrowui");
            loaded = true;
        }
    }

    /** Returns {@code true} if {@code libzrowui.so} has been loaded via {@link #ensureLoaded()}. */
    public static boolean isLoaded() {
        return loaded;
    }

    // --- JNI entry points (exact 14 exports implemented by jni.blood) ---

    public static native void nativeInit(
            String dataDir,
            String cacheDir,
            String apkPath,
            AssetManager assetManager,
            float density,
            boolean rtl,
            boolean darkMode);

    public static native void nativeSurfaceCreated(Surface surface, int widthPx, int heightPx);

    public static native void nativeSurfaceChanged(int widthPx, int heightPx);

    public static native void nativeSurfaceDestroyed();

    public static native void nativeTouch(int action, int pointerId, float xPx, float yPx, long timeNs);

    public static native void nativeKey(int action, int keyCode, int unicodeChar, int metaState);

    public static native void nativeCommitText(String text);

    public static native void nativeSetComposingText(String text);

    public static native void nativeInsetsChanged(int topPx, int rightPx, int bottomPx, int leftPx, int imeBottomPx);

    public static native void nativeAppearanceChanged(boolean darkMode, boolean rtl);

    public static native void nativeLifecycle(int state);

    public static native void nativeBackInvoked();

    public static native void nativeBackGesture(int phase, float progress, int edge);

    public static native String nativeProbeInfo();

    /** Normalizes a masked Android {@link MotionEvent} action into {@code ACTION_*} constants. */
    public static int normalizeTouchAction(int androidActionMasked) {
        return Logic.normalizeTouchAction(androidActionMasked);
    }

    /** Requests the soft keyboard for {@code view}. */
    public static boolean showSoftInput(View view) {
        return Platform.showSoftInput(view);
    }

    /** Hides the soft keyboard associated with {@code view}'s window. */
    public static boolean hideSoftInput(View view) {
        return Platform.hideSoftInput(view);
    }

    /** Reads plain text from the primary clipboard, or returns {@code null} if unavailable. */
    public static String readClipboardText(Context context) {
        return Platform.readClipboardText(context);
    }

    /** Writes plain text to the primary clipboard. */
    public static boolean writeClipboardText(Context context, String text) {
        return Platform.writeClipboardText(context, text);
    }

    /** Launches an {@link Intent#ACTION_VIEW} activity for {@code url}. */
    public static boolean openUrl(Context context, String url) {
        return Platform.openUrl(context, url);
    }

    /**
     * Pure Java logic helpers testable on a plain host JDK without loading {@code libzrowui.so}
     * or invoking stubbed {@code android.jar} methods at runtime.
     */
    public static final class Logic {
        private static final int MAX_DELETE_BATCH = 1024;

        private Logic() {}

        /** Normalizes a masked Android {@link MotionEvent} action into {@code ACTION_*} constants. */
        public static int normalizeTouchAction(int androidActionMasked) {
            switch (androidActionMasked) {
                case MotionEvent.ACTION_DOWN:
                case MotionEvent.ACTION_POINTER_DOWN:
                    return ACTION_DOWN;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_POINTER_UP:
                    return ACTION_UP;
                case MotionEvent.ACTION_MOVE:
                    return ACTION_MOVE;
                case MotionEvent.ACTION_CANCEL:
                    return ACTION_CANCEL;
                default:
                    return ACTION_UNKNOWN;
            }
        }

        /** Normalizes an Android {@link KeyEvent} action into {@code KEY_ACTION_*}. */
        public static int normalizeKeyAction(int androidKeyAction) {
            switch (androidKeyAction) {
                case KeyEvent.ACTION_DOWN:
                    return KEY_ACTION_DOWN;
                case KeyEvent.ACTION_UP:
                    return KEY_ACTION_UP;
                default:
                    return KEY_ACTION_UNKNOWN;
            }
        }

        /**
         * Returns {@code true} for hardware/system keys that must keep their Android default
         * handling (Back navigation, Home, volume, power, telephony, media headset hook).
         */
        public static boolean isSystemPassthroughKey(int keyCode) {
            switch (keyCode) {
                case KeyEvent.KEYCODE_BACK:
                case KeyEvent.KEYCODE_HOME:
                case KeyEvent.KEYCODE_VOLUME_UP:
                case KeyEvent.KEYCODE_VOLUME_DOWN:
                case KeyEvent.KEYCODE_VOLUME_MUTE:
                case KeyEvent.KEYCODE_POWER:
                case KeyEvent.KEYCODE_CAMERA:
                case KeyEvent.KEYCODE_CALL:
                case KeyEvent.KEYCODE_ENDCALL:
                case KeyEvent.KEYCODE_HEADSETHOOK:
                    return true;
                default:
                    return false;
            }
        }

        /** Returns {@code true} when {@link Configuration#uiMode} indicates night/dark mode. */
        public static boolean isDarkMode(int uiMode) {
            return (uiMode & Configuration.UI_MODE_NIGHT_MASK) == Configuration.UI_MODE_NIGHT_YES;
        }

        /** Returns {@code true} when the layout direction is right-to-left. */
        public static boolean isRtlLayoutDirection(int layoutDirection) {
            return layoutDirection == View.LAYOUT_DIRECTION_RTL;
        }

        /** Clamps invalid or non-positive display densities to {@code 1.0f}. */
        public static float normalizeDensity(float density) {
            if (!Float.isFinite(density) || density <= 0.0f) {
                return 1.0f;
            }
            return density;
        }

        /** Clamps surface dimensions to non-negative pixel values. */
        public static int clampSurfaceDimension(int dimPx) {
            return Math.max(0, dimPx);
        }

        /** Returns {@code [top, right, bottom, left, imeBottom]} clamped to non-negative pixels for API 30+. */
        public static int[] computeInsetsApi30(
                int barsTop,
                int barsRight,
                int barsBottom,
                int barsLeft,
                int imeBottom) {
            return new int[] {
                Math.max(0, barsTop),
                Math.max(0, barsRight),
                Math.max(0, barsBottom),
                Math.max(0, barsLeft),
                Math.max(0, imeBottom),
            };
        }

        /**
         * Resolves {@code [top, right, bottom, left, imeBottom]} in pixels for API 29, separating
         * stable navigation bar insets from IME height and merging display cutout safe insets.
         */
        public static int[] computeInsetsApi29(
                int sysTop,
                int sysRight,
                int sysBottom,
                int sysLeft,
                int stableBottom,
                int cutoutTop,
                int cutoutRight,
                int cutoutBottom,
                int cutoutLeft) {
            int top = Math.max(0, Math.max(sysTop, cutoutTop));
            int right = Math.max(0, Math.max(sysRight, cutoutRight));
            int left = Math.max(0, Math.max(sysLeft, cutoutLeft));
            int safeSysBottom = Math.max(0, sysBottom);
            int safeStableBottom = Math.max(0, stableBottom);
            int barsBottom = safeSysBottom > safeStableBottom ? safeStableBottom : safeSysBottom;
            int bottom = Math.max(barsBottom, Math.max(0, cutoutBottom));
            int imeBottom = safeSysBottom > safeStableBottom ? safeSysBottom : 0;
            return new int[] { top, right, bottom, left, imeBottom };
        }

        /** Returns {@code true} when {@code Window.setDecorFitsSystemWindows} and {@code WindowInsets.Type} exist. */
        public static boolean usesModernEdgeToEdge(int sdkInt) {
            return sdkInt >= 30;
        }

        /** Returns {@code true} when {@code OnBackInvokedCallback} is available. */
        public static boolean usesOnBackInvoked(int sdkInt) {
            return sdkInt >= 33;
        }

        /** Returns {@code true} when {@code OnBackAnimationCallback} is available. */
        public static boolean usesOnBackAnimation(int sdkInt) {
            return sdkInt >= 34;
        }

        /** Clamps predictive back gesture progress to {@code [0.0f, 1.0f]}. */
        public static float clampBackProgress(float progress) {
            if (!Float.isFinite(progress) || progress <= 0.0f) {
                return 0.0f;
            }
            return progress >= 1.0f ? 1.0f : progress;
        }

        /** Normalizes an Android swipe edge value to {@code BACK_EDGE_LEFT} or {@code BACK_EDGE_RIGHT}. */
        public static int normalizeBackEdge(int swipeEdge) {
            return swipeEdge == BACK_EDGE_RIGHT ? BACK_EDGE_RIGHT : BACK_EDGE_LEFT;
        }

        /** Returns {@code true} when {@code Window.setNavigationBarContrastEnforced} exists. */
        public static boolean hasNavigationBarContrastEnforcement(int sdkInt) {
            return sdkInt >= 29;
        }

        /** Returns the display cutout mode for {@code sdkInt} ({@code SHORT_EDGES} on API 30+). */
        public static int layoutInDisplayCutoutMode(int sdkInt) {
            return sdkInt >= 30
                    ? WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
                    : WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_DEFAULT;
        }

        /** Converts a {@link CharSequence} from IME callbacks into a non-null {@link String}. */
        public static String filterText(CharSequence text) {
            return text == null ? "" : text.toString();
        }

        /** Bounds IME surrounding-text delete counts to {@code [0, 1024]}. */
        public static int boundedDeleteCount(int count) {
            if (count <= 0) {
                return 0;
            }
            return Math.min(count, MAX_DELETE_BATCH);
        }

        /** Converts event timestamps in milliseconds to non-negative nanoseconds. */
        public static long millisToNanos(long millis) {
            return millis <= 0L ? 0L : millis * 1_000_000L;
        }
    }

    /** Android framework helpers isolated from {@link ZrowuiNative} bytecode verification on plain JDK. */
    private static final class Platform {
        private Platform() {}

        static boolean showSoftInput(View view) {
            if (view == null) {
                return false;
            }
            InputMethodManager imm =
                    (InputMethodManager) view.getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
            if (imm == null) {
                return false;
            }
            view.requestFocus();
            return imm.showSoftInput(view, InputMethodManager.SHOW_IMPLICIT);
        }

        static boolean hideSoftInput(View view) {
            if (view == null) {
                return false;
            }
            IBinder token = view.getWindowToken();
            if (token == null) {
                return false;
            }
            InputMethodManager imm =
                    (InputMethodManager) view.getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
            return imm != null && imm.hideSoftInputFromWindow(token, 0);
        }

        static String readClipboardText(Context context) {
            if (context == null) {
                return null;
            }
            ClipboardManager manager =
                    (ClipboardManager) context.getSystemService(Context.CLIPBOARD_SERVICE);
            if (manager == null) {
                return null;
            }
            ClipData clip = manager.getPrimaryClip();
            if (clip == null || clip.getItemCount() <= 0) {
                return null;
            }
            CharSequence text = clip.getItemAt(0).coerceToText(context);
            return text == null ? null : text.toString();
        }

        static boolean writeClipboardText(Context context, String text) {
            if (context == null) {
                return false;
            }
            ClipboardManager manager =
                    (ClipboardManager) context.getSystemService(Context.CLIPBOARD_SERVICE);
            if (manager == null) {
                return false;
            }
            manager.setPrimaryClip(ClipData.newPlainText("zrowui", text == null ? "" : text));
            return true;
        }

        static boolean openUrl(Context context, String url) {
            if (context == null || url == null || url.isEmpty()) {
                return false;
            }
            Intent intent = new Intent(Intent.ACTION_VIEW, Uri.parse(url));
            if (!(context instanceof Activity)) {
                intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            }
            try {
                context.startActivity(intent);
                return true;
            } catch (RuntimeException ignored) {
                return false;
            }
        }
    }
}
