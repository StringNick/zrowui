package dev.zrowui.host;

import android.animation.ValueAnimator;
import android.app.UiModeManager;
import android.content.Context;
import android.content.res.Configuration;
import android.database.ContentObserver;
import android.os.Build;
import android.provider.Settings;
import android.view.Choreographer;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.RoundedCorner;
import android.view.SurfaceHolder;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsAnimation;
import android.view.accessibility.AccessibilityManager;
import android.view.accessibility.AccessibilityNodeProvider;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;

/** The surface the app draws on, and all that comes in over it: fingers, keys, words, insets, frames. */
final class HostView extends View implements SurfaceHolder.Callback2, Choreographer.FrameCallback {
    final HostTree tree;
    private final AccessibilityManager ax;
    private SurfaceHolder holder;
    private int w, h;
    private boolean ticking, given;
    private WindowInsets insets;
    boolean asked;           // something reads the accessible tree
    private boolean keyboardUp;
    private boolean rides;   // the keyboard is on its way
    private final ContentObserver motion = new ContentObserver(Host.MAIN) { @Override public void onChange(boolean self) { putScreen(); } };

    HostView(Context c) {
        super(c);
        tree = new HostTree(this);
        ax = (AccessibilityManager) c.getSystemService(Context.ACCESSIBILITY_SERVICE);
        setFocusable(true);
        setFocusableInTouchMode(true);
        setDefaultFocusHighlightEnabled(false);
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_YES);
        ax.addAccessibilityStateChangeListener(on -> putScreen());
        if (Build.VERSION.SDK_INT >= 30) setWindowInsetsAnimationCallback(new Ride());
    }

    /** The insets go to their end at once. This tells when the keyboard is there too. */
    private final class Ride extends WindowInsetsAnimation.Callback {
        private WindowInsetsAnimation of;

        Ride() { super(DISPATCH_MODE_STOP); }

        private boolean isKeyboard(WindowInsetsAnimation a) { return (a.getTypeMask() & WindowInsets.Type.ime()) != 0; }

        @Override public void onPrepare(WindowInsetsAnimation a) {
            if (!isKeyboard(a)) return;
            of = a;
            rides = true;
        }

        @Override public WindowInsets onProgress(WindowInsets i, java.util.List<WindowInsetsAnimation> running) { return i; }

        @Override public void onEnd(WindowInsetsAnimation a) {
            if (a != of) return;
            of = null;
            rides = false;
            putScreen();
        }
    }

    boolean keyboardUp() { return keyboardUp; }

    float density() { return getResources().getDisplayMetrics().density; }

    @Override protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        getContext().getContentResolver().registerContentObserver(Settings.Global.getUriFor(Settings.Global.ANIMATOR_DURATION_SCALE), false, motion);
        requestApplyInsets();
    }

    @Override protected void onDetachedFromWindow() {
        getContext().getContentResolver().unregisterContentObserver(motion);
        rides = false;
        super.onDetachedFromWindow();
    }

    // ---- The surface ----

    @Override public void surfaceCreated(SurfaceHolder holder) { this.holder = holder; }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        this.holder = holder;
        boolean fresh = w == 0;
        w = width;
        h = height;
        putScreen();
        // The app starts when it can know how much room it has.
        Host.ensure(getContext());
        if (fresh) { Host.drawing = this; given = false; if (Host.opened) giveSurface(); }
    }

    void giveSurface() {
        if (given) { Host.surfaceAgain(); return; }
        if (holder == null) return;
        given = true;
        Host.surface(holder.getSurface());
    }

    @Override public void surfaceDestroyed(SurfaceHolder holder) {
        this.holder = null;
        w = h = 0;
        if (Host.drawing == this) { Host.drawing = null; Host.surface(null); }
    }

    @Override public void surfaceRedrawNeeded(SurfaceHolder holder) { Host.shown(w, h, 120); }

    /** The window stays as it was until the app has drawn in the new size. */
    @Override
    public void surfaceRedrawNeededAsync(SurfaceHolder holder, Runnable drawn) {
        int width = w, height = h;
        new Thread(() -> { Host.shown(width, height, 1500); drawn.run(); }, "zrowui.redraw").start();
    }

    // ---- What the screen is like ----

    @Override
    public WindowInsets onApplyWindowInsets(WindowInsets i) {
        insets = i;
        putScreen();
        return i;
    }

    void putScreen() {
        if (w == 0 || Host.window == null || Host.window.view != this) return;
        float d = density();
        float top = 0, right = 0, bottom = 0, left = 0, keyboard = 0, corner = 0;
        if (insets != null && Build.VERSION.SDK_INT >= 30) {
            android.graphics.Insets s = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            top = s.top; right = s.right; bottom = s.bottom; left = s.left;
            keyboard = insets.isVisible(WindowInsets.Type.ime()) ? insets.getInsets(WindowInsets.Type.ime()).bottom : 0;
            if (Build.VERSION.SDK_INT >= 31) {
                RoundedCorner r = insets.getRoundedCorner(RoundedCorner.POSITION_TOP_LEFT);
                if (r != null) corner = r.getRadius();
            }
        } else if (insets != null) {
            oldInsets(insets);
            top = old[0]; right = old[1]; bottom = old[2]; left = old[3]; keyboard = old[4];
        }
        // It also goes for a moment when windows and keyboards change.
        // Not on its way down either: the field that lets go then makes the system show it once more.
        if (!rides) {
            if (keyboardUp && keyboard == 0) Host.MAIN.postDelayed(() -> { if (!keyboardUp && !rides) Host.field.hidden(this); }, 200);
            keyboardUp = keyboard > 0;
        }
        Configuration c = getResources().getConfiguration();
        int flags = Host.TOUCH;
        if ((c.uiMode & Configuration.UI_MODE_NIGHT_MASK) == Configuration.UI_MODE_NIGHT_YES) flags |= Host.DARK;
        if (!ValueAnimator.areAnimatorsEnabled()) flags |= Host.REDUCED_MOTION;
        if (Build.VERSION.SDK_INT >= 31 && c.fontWeightAdjustment >= 300 && c.fontWeightAdjustment != Configuration.FONT_WEIGHT_ADJUSTMENT_UNDEFINED) flags |= Host.BOLD_TEXT;
        if (Build.VERSION.SDK_INT >= 34 && ((UiModeManager) getContext().getSystemService(Context.UI_MODE_SERVICE)).getContrast() >= 0.5f) flags |= Host.CONTRAST;
        if (asked || ax.isEnabled()) flags |= Host.AX_ON;
        if (c.getLayoutDirection() == View.LAYOUT_DIRECTION_RTL) flags |= Host.RTL;
        Host.screen(w, h, new float[] {d, top / d, right / d, bottom / d, left / d, keyboard / d, c.fontScale, corner / d}, flags);
    }

    private final float[] old = new float[5];

    /** Android 10 says only how much is covered in all, and how much without the keyboard. */
    @SuppressWarnings("deprecation")
    private void oldInsets(WindowInsets i) {
        old[0] = i.getStableInsetTop();
        old[1] = i.getSystemWindowInsetRight();
        old[2] = i.getStableInsetBottom();
        old[3] = i.getSystemWindowInsetLeft();
        old[4] = i.getSystemWindowInsetBottom() > i.getStableInsetBottom() ? i.getSystemWindowInsetBottom() : 0;
    }

    // ---- Frames ----

    void tick(boolean on) {
        if (on && !ticking) Choreographer.getInstance().postFrameCallback(this);
        ticking = on;
    }

    @Override
    public void doFrame(long ns) {
        if (!ticking) return;
        Host.frame(1000f / Math.max(getDisplay() == null ? 60 : getDisplay().getRefreshRate(), 30));
        Choreographer.getInstance().postFrameCallback(this);
    }

    // ---- Fingers ----

    private void give(MotionEvent e, int i, int what) {
        float d = density();
        Host.touch(what, e.getPointerId(i) + 1, e.getX(i) / d, e.getY(i) / d, e.getPressure(i), e.getEventTime() * 1_000_000L);
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN: HostAsks.touched(); requestFocus(); give(e, 0, Host.TOUCH_DOWN); return true;
            case MotionEvent.ACTION_POINTER_DOWN: give(e, e.getActionIndex(), Host.TOUCH_DOWN); return true;
            case MotionEvent.ACTION_MOVE: for (int i = 0; i < e.getPointerCount(); i++) give(e, i, Host.TOUCH_MOVE); return true;
            case MotionEvent.ACTION_POINTER_UP: case MotionEvent.ACTION_UP: give(e, e.getActionIndex(), Host.TOUCH_UP); return true;
            case MotionEvent.ACTION_CANCEL: for (int i = 0; i < e.getPointerCount(); i++) give(e, i, Host.TOUCH_CANCEL); return true;
            default: return super.onTouchEvent(e);
        }
    }

    // ---- Keys ----

    private static String nameOf(int code) {
        switch (code) {
            case KeyEvent.KEYCODE_ENTER: case KeyEvent.KEYCODE_NUMPAD_ENTER: return "Enter";
            case KeyEvent.KEYCODE_ESCAPE: return "Escape";
            case KeyEvent.KEYCODE_DEL: return "Backspace";
            case KeyEvent.KEYCODE_FORWARD_DEL: return "Delete";
            case KeyEvent.KEYCODE_TAB: return "Tab";
            case KeyEvent.KEYCODE_DPAD_LEFT: return "ArrowLeft";
            case KeyEvent.KEYCODE_DPAD_RIGHT: return "ArrowRight";
            case KeyEvent.KEYCODE_DPAD_UP: return "ArrowUp";
            case KeyEvent.KEYCODE_DPAD_DOWN: return "ArrowDown";
            case KeyEvent.KEYCODE_MOVE_HOME: return "Home";
            case KeyEvent.KEYCODE_MOVE_END: return "End";
            case KeyEvent.KEYCODE_PAGE_UP: return "PageUp";
            case KeyEvent.KEYCODE_PAGE_DOWN: return "PageDown";
            default: return null;
        }
    }

    private boolean key(KeyEvent e, boolean down) {
        if (e.isSystem()) return false;
        int letter = e.getUnicodeChar(e.getMetaState() & ~(KeyEvent.META_CTRL_MASK | KeyEvent.META_META_MASK));
        boolean chord = e.isCtrlPressed() || e.isMetaPressed();
        String name = nameOf(e.getKeyCode());
        if (Host.field.active() && !chord) {
            // The field here is what the keyboard on the screen sees too, so both go the same way.
            if ("Backspace".equals(name)) return !down || Host.field.deleteBack(this);
            if (name == null && letter > 31 && (letter & 0x80000000) == 0) return !down || Host.field.type(new String(Character.toChars(letter)), this);
        }
        if (name == null && letter > 31) name = new String(Character.toChars(e.getUnicodeChar(0))).toLowerCase(java.util.Locale.ROOT);
        if (name == null) return false;
        int mods = (e.isShiftPressed() ? Host.SHIFT : 0) | (e.isCtrlPressed() ? Host.CONTROL : 0) | (e.isAltPressed() ? Host.ALT : 0) | (e.isMetaPressed() ? Host.META : 0);
        Host.key(name, mods, e.getRepeatCount() > 0, down);
        return true;
    }

    @Override public boolean onKeyDown(int code, KeyEvent e) { return key(e, true) || super.onKeyDown(code, e); }
    @Override public boolean onKeyUp(int code, KeyEvent e) { return key(e, false) || super.onKeyUp(code, e); }

    @Override public boolean onCheckIsTextEditor() { return Host.field.active(); }
    @Override public InputConnection onCreateInputConnection(EditorInfo info) { return Host.field.connect(this, info); }

    // ---- TalkBack ----

    @Override public AccessibilityNodeProvider getAccessibilityNodeProvider() { return tree; }
    @Override public boolean dispatchHoverEvent(MotionEvent e) { return tree.hover(e) || super.dispatchHoverEvent(e); }
}
