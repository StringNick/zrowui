package com.zrowui.android;

import android.text.Editable;
import android.view.KeyEvent;
import android.view.View;
import android.view.inputmethod.BaseInputConnection;

/**
 * {@link BaseInputConnection} forwarding IME text commits, composing text updates, surrounding-text
 * deletions, and soft/hardware key events directly to {@link ZrowuiNative}.
 */
public final class ZrowuiInputConnection extends BaseInputConnection {
    public ZrowuiInputConnection(View targetView, boolean fullEditor) {
        super(targetView, fullEditor);
    }

    @Override
    public boolean commitText(CharSequence text, int newCursorPosition) {
        String committed = ZrowuiNative.Logic.filterText(text);
        ZrowuiNative.nativeCommitText(committed);
        return super.commitText(committed, newCursorPosition);
    }

    @Override
    public boolean setComposingText(CharSequence text, int newCursorPosition) {
        String composing = ZrowuiNative.Logic.filterText(text);
        ZrowuiNative.nativeSetComposingText(composing);
        return super.setComposingText(composing, newCursorPosition);
    }

    @Override
    public boolean finishComposingText() {
        Editable editable = getEditable();
        String activeComposing = "";
        if (editable != null) {
            int start = getComposingSpanStart(editable);
            int end = getComposingSpanEnd(editable);
            if (start >= 0 && end >= 0 && start != end) {
                int lo = Math.min(start, end);
                int hi = Math.max(start, end);
                activeComposing = editable.subSequence(lo, hi).toString();
            }
        }
        if (!activeComposing.isEmpty()) {
            ZrowuiNative.nativeCommitText(activeComposing);
        } else {
            ZrowuiNative.nativeSetComposingText("");
        }
        return super.finishComposingText();
    }

    @Override
    public boolean deleteSurroundingText(int beforeLength, int afterLength) {
        int before = ZrowuiNative.Logic.boundedDeleteCount(beforeLength);
        for (int i = 0; i < before; i++) {
            ZrowuiNative.nativeKey(ZrowuiNative.KEY_ACTION_DOWN, KeyEvent.KEYCODE_DEL, 0, 0);
            ZrowuiNative.nativeKey(ZrowuiNative.KEY_ACTION_UP, KeyEvent.KEYCODE_DEL, 0, 0);
        }
        int after = ZrowuiNative.Logic.boundedDeleteCount(afterLength);
        for (int i = 0; i < after; i++) {
            ZrowuiNative.nativeKey(ZrowuiNative.KEY_ACTION_DOWN, KeyEvent.KEYCODE_FORWARD_DEL, 0, 0);
            ZrowuiNative.nativeKey(ZrowuiNative.KEY_ACTION_UP, KeyEvent.KEYCODE_FORWARD_DEL, 0, 0);
        }
        return super.deleteSurroundingText(beforeLength, afterLength);
    }

    @Override
    public boolean sendKeyEvent(KeyEvent event) {
        if (event == null) {
            return false;
        }
        if (ZrowuiNative.Logic.isSystemPassthroughKey(event.getKeyCode())) {
            return super.sendKeyEvent(event);
        }
        int action = ZrowuiNative.Logic.normalizeKeyAction(event.getAction());
        if (action != ZrowuiNative.KEY_ACTION_UNKNOWN) {
            ZrowuiNative.nativeKey(
                    action,
                    event.getKeyCode(),
                    event.getUnicodeChar(),
                    event.getMetaState());
            return true;
        }
        String multipleChars = legacyMultipleCharacters(event);
        if (multipleChars != null) {
            ZrowuiNative.nativeCommitText(multipleChars);
            return true;
        }
        return super.sendKeyEvent(event);
    }

    @SuppressWarnings("deprecation")
    private static String legacyMultipleCharacters(KeyEvent event) {
        if (event.getAction() == KeyEvent.ACTION_MULTIPLE) {
            return event.getCharacters();
        }
        return null;
    }
}
