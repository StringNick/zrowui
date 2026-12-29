package dev.zrowui.host;

import android.content.Context;
import android.os.Build;
import android.text.Editable;
import android.text.InputType;
import android.text.Selection;
import android.text.SpannableStringBuilder;
import android.view.KeyEvent;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.ExtractedText;
import android.view.inputmethod.ExtractedTextRequest;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;

/**
 * The text of the focused field as the keyboard sees it. The keyboard changes this copy and reads it back at once; what changed goes to the app as
 * {@code EV_FIELD} with a number, and the copy the app sends back counts only when the app has seen the last number.
 *
 * <p>Keyboards here work on a word until the next space also in Latin letters. The app gets each step as typed text, so what stands in the field is
 * always what the person sees.
 */
final class HostField {
    private static final int MULTILINE = 1, SECURE = 2, LITERAL = 4;
    private static final int PLAIN = 0, HIDDEN = 3;

    private final Editable text = new SpannableStringBuilder();
    private boolean on;
    private int kind, enter, traits, sent;
    /** The number under which the app was told that the person put the keyboard away. */
    private int gone;
    /** As the app knows it. */
    private String told = "";
    private int toldFrom, toldTo;

    HostField() { Selection.setSelection(text, 0); }

    boolean active() { return on; }

    private static InputMethodManager keyboard(HostView v) { return (InputMethodManager) v.getContext().getSystemService(Context.INPUT_METHOD_SERVICE); }

    private int from() { return Math.max(0, Math.min(Selection.getSelectionStart(text), Selection.getSelectionEnd(text))); }
    private int to() { return Math.max(0, Math.max(Selection.getSelectionStart(text), Selection.getSelectionEnd(text))); }

    /** {@code u} = [active, seen, kind, enter, traits, selection from, selection to]. */
    void take(int[] u, String now, HostView v) {
        if (u[0] == 0) {
            if (!on) return;
            on = false;
            HostAsks.touched();
            BaseInputConnection.removeComposingSpans(text);
            if (v != null) {
                keyboard(v).hideSoftInputFromWindow(v.getWindowToken(), 0);
                // A keyboard that is still to be seen would turn into another one on its way down: `hidden` does it then.
                if (!v.keyboardUp()) keyboard(v).restartInput(v);
            }
            return;
        }
        // Said before the app heard of that: taken for a new focus, it would bring the keyboard up again.
        if (!on && u[1] < gone) return;
        boolean fresh = !on || kind != u[2] || enter != u[3] || traits != u[4];
        kind = u[2];
        enter = u[3];
        traits = u[4];
        if (u[1] == sent || !on) {
            int a = Math.min(u[5], now.length()), b = Math.min(u[6], now.length());
            if (!now.contentEquals(text)) {
                BaseInputConnection.removeComposingSpans(text);
                text.replace(0, text.length(), now);
                Selection.setSelection(text, a, b);
                fresh = true;
            } else if (a != from() || b != to()) {
                BaseInputConnection.removeComposingSpans(text);
                Selection.setSelection(text, a, b);
                if (v != null && !fresh) tellKeyboard(v);
            }
            told = now;
            toldFrom = a;
            toldTo = b;
        }
        boolean shows = !on;
        on = true;
        if (v == null) return;
        if (fresh) keyboard(v).restartInput(v);
        if (shows) { v.requestFocus(); keyboard(v).showSoftInput(v, 0); }
    }

    /** The window is in front again, and the field still has the focus. */
    void back(HostView v) { if (on) { v.requestFocus(); keyboard(v).showSoftInput(v, 0); } }

    /** The keyboard is down. When the person put it away, the field has the focus no more. */
    void hidden(HostView v) {
        if (on && !v.hasWindowFocus()) return;
        if (on) { on = false; say(0, 0, "", HIDDEN); gone = sent; }
        keyboard(v).restartInput(v);
    }

    private void say(int a, int b, String put, int what) {
        HostAsks.touched();
        Host.words(Host.EV_FIELD, new int[] {a, b, from(), to(), ++sent, what}, Host.utf8(put));
    }

    private void tellKeyboard(HostView v) {
        keyboard(v).updateSelection(v, from(), to(), BaseInputConnection.getComposingSpanStart(text), BaseInputConnection.getComposingSpanEnd(text));
    }

    /** Sends on what is not as the app knows it: the part between what is the same before and behind. */
    private void tell(HostView v) {
        if (!on) return;   // the keyboard can still write until it is down
        String now = text.toString();
        int a = 0, end = Math.min(now.length(), told.length());
        while (a < end && now.charAt(a) == told.charAt(a)) a++;
        if (a > 0 && Character.isHighSurrogate(now.charAt(a - 1))) a--;
        int tail = 0;
        while (tail < end - a && now.charAt(now.length() - 1 - tail) == told.charAt(told.length() - 1 - tail)) tail++;
        if (tail > 0 && Character.isLowSurrogate(now.charAt(now.length() - tail))) tail--;
        boolean same = now.equals(told);
        if (same && from() == toldFrom && to() == toldTo) return;
        if (same) say(from(), from(), "", PLAIN);
        else say(a, told.length() - tail, now.substring(a, now.length() - tail), PLAIN);
        told = now;
        toldFrom = from();
        toldTo = to();
        tellKeyboard(v);
    }

    // ---- Keys of a keyboard on a desk ----

    boolean type(String s, HostView v) {
        BaseInputConnection.removeComposingSpans(text);
        text.replace(from(), to(), s);
        tell(v);
        return true;
    }

    boolean deleteBack(HostView v) {
        int a = from(), b = to();
        if (b == 0) { Host.press("Backspace"); return true; }
        if (a == b) {
            android.icu.text.BreakIterator i = android.icu.text.BreakIterator.getCharacterInstance();
            i.setText(text.toString());
            a = Math.max(i.preceding(b), 0);
        }
        BaseInputConnection.removeComposingSpans(text);
        text.delete(a, b);
        tell(v);
        return true;
    }

    // ---- The keyboard on the screen ----

    InputConnection connect(HostView v, EditorInfo info) {
        if (!on) return null;
        boolean secure = (traits & SECURE) != 0, literal = (traits & LITERAL) != 0;
        int type;
        switch (kind) {
            case 1: type = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI; break;
            case 2: type = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_EMAIL_ADDRESS; break;
            case 3: type = InputType.TYPE_CLASS_NUMBER; break;
            case 4: type = InputType.TYPE_CLASS_PHONE; break;
            case 5: type = InputType.TYPE_CLASS_NUMBER | InputType.TYPE_NUMBER_FLAG_DECIMAL; break;
            default:
                type = InputType.TYPE_CLASS_TEXT;
                if (secure) type |= InputType.TYPE_TEXT_VARIATION_PASSWORD;
                else if (literal) type |= InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS;
                else type |= InputType.TYPE_TEXT_FLAG_CAP_SENTENCES | InputType.TYPE_TEXT_FLAG_AUTO_CORRECT;
                break;
        }
        int[] actions = {EditorInfo.IME_ACTION_UNSPECIFIED, EditorInfo.IME_ACTION_SEND, EditorInfo.IME_ACTION_SEARCH, EditorInfo.IME_ACTION_GO, EditorInfo.IME_ACTION_DONE, EditorInfo.IME_ACTION_NEXT};
        int action = actions[enter < actions.length ? enter : 0];
        // A keyboard has one key for a new line and for sending: with a word of its own on it, it sends.
        if ((traits & MULTILINE) != 0 && action == EditorInfo.IME_ACTION_UNSPECIFIED && (type & InputType.TYPE_MASK_CLASS) == InputType.TYPE_CLASS_TEXT) type |= InputType.TYPE_TEXT_FLAG_MULTI_LINE;
        info.inputType = type;
        info.imeOptions = action | EditorInfo.IME_FLAG_NO_FULLSCREEN | EditorInfo.IME_FLAG_NO_EXTRACT_UI;
        info.initialSelStart = from();
        info.initialSelEnd = to();
        info.packageName = v.getContext().getPackageName();
        if (Build.VERSION.SDK_INT >= 30) info.setInitialSurroundingText(text.toString());
        return new Connection(v);
    }

    private final class Connection extends BaseInputConnection {
        private final HostView v;
        private int depth;

        Connection(HostView v) { super(v, true); this.v = v; }

        @Override public Editable getEditable() { return text; }
        @Override public boolean beginBatchEdit() { depth++; return true; }
        @Override public boolean endBatchEdit() { if (depth > 0) depth--; if (depth == 0) tell(v); return depth > 0; }

        private boolean done(boolean ok) { if (depth == 0) tell(v); return ok; }

        @Override
        public boolean commitText(CharSequence s, int cursor) {
            // What Enter does is for the field to say: a new line, or `on_submit`.
            if (on && "\n".contentEquals(s)) { finishComposingText(); Host.press("Enter"); return true; }
            return done(super.commitText(s, cursor));
        }

        @Override public boolean setComposingText(CharSequence s, int cursor) { return done(super.setComposingText(s, cursor)); }
        @Override public boolean setComposingRegion(int a, int b) { return done(super.setComposingRegion(a, b)); }
        @Override public boolean finishComposingText() { return done(super.finishComposingText()); }
        @Override public boolean deleteSurroundingText(int before, int after) { return done(super.deleteSurroundingText(before, after)); }
        @Override public boolean deleteSurroundingTextInCodePoints(int before, int after) { return done(super.deleteSurroundingTextInCodePoints(before, after)); }
        @Override public boolean setSelection(int a, int b) { return done(super.setSelection(a, b)); }
        @Override public boolean performEditorAction(int action) { if (on) Host.press("Enter"); return true; }

        @Override
        public boolean performContextMenuAction(int id) {
            String name = id == android.R.id.cut ? "x" : id == android.R.id.copy ? "c" : id == android.R.id.paste ? "v" : id == android.R.id.selectAll ? "a" : null;
            if (name == null) return false;
            Host.key(name, Host.CONTROL, false, true);
            Host.key(name, Host.CONTROL, false, false);
            return true;
        }

        @Override
        public boolean sendKeyEvent(KeyEvent e) {
            // Some keyboards send Backspace and digits as keys.
            return e.getAction() == KeyEvent.ACTION_DOWN ? v.onKeyDown(e.getKeyCode(), e) : e.getAction() == KeyEvent.ACTION_UP && v.onKeyUp(e.getKeyCode(), e);
        }

        @Override
        public ExtractedText getExtractedText(ExtractedTextRequest r, int flags) {
            ExtractedText t = new ExtractedText();
            t.text = text.toString();
            t.partialStartOffset = -1;
            t.partialEndOffset = -1;
            t.selectionStart = from();
            t.selectionEnd = to();
            return t;
        }
    }
}
