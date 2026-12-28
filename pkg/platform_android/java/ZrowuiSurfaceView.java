package com.zrowui.android;

import android.content.Context;
import android.graphics.Rect;
import android.text.InputType;
import android.util.AttributeSet;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;

/**
 * {@link SurfaceView} forwarding {@code ANativeWindow} surface lifecycle, multi-pointer touch,
 * hardware keys, and IME {@link InputConnection} events directly to {@link ZrowuiNative}.
 */
public final class ZrowuiSurfaceView extends SurfaceView implements SurfaceHolder.Callback2 {
    private boolean editorActive;

    public ZrowuiSurfaceView(Context context) {
        super(context);
        init();
    }

    public ZrowuiSurfaceView(Context context, AttributeSet attrs) {
        super(context, attrs);
        init();
    }

    private void init() {
        getHolder().addCallback(this);
        setFocusable(true);
        setFocusableInTouchMode(true);
    }

    @Override
    protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        requestApplyInsets();
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        Rect frame = holder.getSurfaceFrame();
        int rawWidth = frame != null && frame.width() > 0 ? frame.width() : getWidth();
        int rawHeight = frame != null && frame.height() > 0 ? frame.height() : getHeight();
        ZrowuiNative.nativeSurfaceCreated(
                holder.getSurface(),
                ZrowuiNative.Logic.clampSurfaceDimension(rawWidth),
                ZrowuiNative.Logic.clampSurfaceDimension(rawHeight));
        requestApplyInsets();
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        ZrowuiNative.nativeSurfaceChanged(
                ZrowuiNative.Logic.clampSurfaceDimension(width),
                ZrowuiNative.Logic.clampSurfaceDimension(height));
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        ZrowuiNative.nativeSurfaceDestroyed();
    }

    @Override
    public void surfaceRedrawNeeded(SurfaceHolder holder) {
        // Rendering is driven by the native loop's AChoreographer frame callbacks.
    }

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        if (event == null) {
            return false;
        }
        int masked = event.getActionMasked();
        int action = ZrowuiNative.Logic.normalizeTouchAction(masked);
        if (action == ZrowuiNative.ACTION_UNKNOWN) {
            return super.onTouchEvent(event);
        }
        if (masked == MotionEvent.ACTION_DOWN && !hasFocus()) {
            requestFocus();
        } else if (masked == MotionEvent.ACTION_UP) {
            performClick();
        }
        long timeNs = ZrowuiNative.Logic.millisToNanos(event.getEventTime());
        if (action == ZrowuiNative.ACTION_MOVE || action == ZrowuiNative.ACTION_CANCEL) {
            int count = event.getPointerCount();
            for (int i = 0; i < count; i++) {
                ZrowuiNative.nativeTouch(
                        action,
                        event.getPointerId(i),
                        event.getX(i),
                        event.getY(i),
                        timeNs);
            }
        } else {
            int index = event.getActionIndex();
            ZrowuiNative.nativeTouch(
                    action,
                    event.getPointerId(index),
                    event.getX(index),
                    event.getY(index),
                    timeNs);
        }
        return true;
    }

    @Override
    public boolean performClick() {
        return super.performClick();
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event) {
        if (ZrowuiNative.Logic.isSystemPassthroughKey(keyCode)) {
            return super.onKeyDown(keyCode, event);
        }
        int unicode = event != null ? event.getUnicodeChar() : 0;
        int metaState = event != null ? event.getMetaState() : 0;
        ZrowuiNative.nativeKey(ZrowuiNative.KEY_ACTION_DOWN, keyCode, unicode, metaState);
        return true;
    }

    @Override
    public boolean onKeyUp(int keyCode, KeyEvent event) {
        if (ZrowuiNative.Logic.isSystemPassthroughKey(keyCode)) {
            return super.onKeyUp(keyCode, event);
        }
        int unicode = event != null ? event.getUnicodeChar() : 0;
        int metaState = event != null ? event.getMetaState() : 0;
        ZrowuiNative.nativeKey(ZrowuiNative.KEY_ACTION_UP, keyCode, unicode, metaState);
        return true;
    }

    void setEditorActive(boolean active) {
        editorActive = active;
        if (!active) {
            ZrowuiNative.hideSoftInput(this);
        }
        InputMethodManager imm = getContext().getSystemService(InputMethodManager.class);
        if (imm != null) {
            imm.restartInput(this);
        }
        if (active) {
            ZrowuiNative.showSoftInput(this);
        }
    }

    @Override
    public boolean onCheckIsTextEditor() {
        return editorActive;
    }

    @Override
    public InputConnection onCreateInputConnection(EditorInfo outAttrs) {
        if (!editorActive) {
            return null;
        }
        outAttrs.inputType = InputType.TYPE_CLASS_TEXT;
        outAttrs.imeOptions = EditorInfo.IME_FLAG_NO_EXTRACT_UI
                | EditorInfo.IME_FLAG_NO_FULLSCREEN
                | EditorInfo.IME_ACTION_DONE;
        return new ZrowuiInputConnection(this, true);
    }
}
