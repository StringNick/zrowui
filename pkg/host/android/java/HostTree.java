package dev.zrowui.host;

import android.graphics.Rect;
import android.os.Bundle;
import android.view.MotionEvent;
import android.view.accessibility.AccessibilityEvent;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction;
import android.view.accessibility.AccessibilityNodeProvider;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;

/** What TalkBack walks over: one flat list of what is read as one, from the tree the app packs (`AppSession.ax_pack`). */
final class HostTree extends AccessibilityNodeProvider {
    private static final class Item {
        int index, generation, element, parent, valueKind, flags;
        double number;
        float x, y, w, h;
        String role, label, value;
        boolean group, text, field, acts;
        int id;
    }

    private final HostView view;
    private byte[] read;
    private final ArrayList<Item> items = new ArrayList<>();
    /** An element keeps its number while it is there, or TalkBack would lose its place. */
    private final HashMap<Integer, Integer> ids = new HashMap<>();
    private int nextId = 1, focused = -1, hovered = -1;

    HostTree(HostView v) { view = v; }

    void changed() {
        AccessibilityEvent e = AccessibilityEvent.obtain(AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED);
        e.setContentChangeTypes(AccessibilityEvent.CONTENT_CHANGE_TYPE_SUBTREE);
        send(e, HOST_VIEW_ID);
    }

    private void send(AccessibilityEvent e, int id) {
        if (view.getParent() == null || !((android.view.accessibility.AccessibilityManager) view.getContext().getSystemService(android.content.Context.ACCESSIBILITY_SERVICE)).isEnabled()) return;
        e.setPackageName(view.getContext().getPackageName());
        e.setSource(view, id);
        view.getParent().requestSendAccessibilityEvent(view, e);
    }

    private static String words(ByteBuffer b) {
        if (b.remaining() < 4) return null;
        int n = b.getInt();
        if (n < 0 || n > b.remaining()) return null;
        String s = new String(b.array(), b.position(), n, StandardCharsets.UTF_8);
        b.position(b.position() + n);
        return s;
    }

    /** A u32 count, then 80 bytes and five strings for each node, parents first; the fifth is a list of numbers. */
    private void parse() {
        if (read == Host.tree) return;
        read = Host.tree;
        items.clear();
        if (read == null || read.length < 4) return;
        ByteBuffer b = ByteBuffer.wrap(read).order(ByteOrder.LITTLE_ENDIAN);
        int count = b.getInt();
        if (count < 0 || count > 65536) return;
        ArrayList<Item> all = new ArrayList<>();
        HashMap<Integer, Item> by = new HashMap<>();
        for (int i = 0; i < count; i++) {
            if (b.remaining() < 80) return;
            int at = b.position();
            Item it = new Item();
            it.index = b.getInt(at); it.generation = b.getInt(at + 4); it.element = b.getInt(at + 8); it.parent = b.getInt(at + 12);
            it.valueKind = b.getInt(at + 16); it.flags = b.getInt(at + 20); it.number = b.getDouble(at + 28);
            it.x = b.getFloat(at + 36); it.y = b.getFloat(at + 40); it.w = b.getFloat(at + 44); it.h = b.getFloat(at + 48);
            b.position(at + 80);
            it.role = words(b);
            String hint = words(b);
            it.label = words(b);
            it.value = words(b);
            if (it.role == null || hint == null || it.label == null || it.value == null) return;
            if (b.remaining() < 4) return;
            int numCount = b.getInt();
            if (numCount < 0 || (long) numCount * 4L > b.remaining()) return;
            b.position(b.position() + numCount * 4);
            it.field = it.role.equals("AXTextField") || it.role.equals("AXTextArea");
            it.group = it.role.equals("AXGroup") || it.role.equals("AXScrollArea") || it.role.equals("AXList") || it.role.equals("AXSheet");
            it.text = it.role.equals("AXStaticText");
            it.acts = !it.group && !it.text;
            all.add(it);
            by.put(it.element, it);
        }
        // Children come after their parents: from the end up, each tells the one around it that there is something to do inside.
        for (int i = all.size() - 1; i >= 0; i--) {
            Item up = all.get(i).acts ? by.get(all.get(i).parent) : null;
            if (up != null) up.acts = true;
        }
        HashSet<Integer> whole = new HashSet<>();
        HashMap<Integer, Integer> kept = new HashMap<>();
        float d = view.density(), w = view.getWidth() / d, h = view.getHeight() / d;
        for (Item it : all) {
            if (whole.contains(it.parent)) { whole.add(it.element); continue; }
            if (it.group && (it.acts || it.label.isEmpty())) continue;
            whole.add(it.element);
            boolean seen = it.x < w && it.y < h && it.x + it.w > 0 && it.y + it.h > 0;
            if (!seen || (it.label.isEmpty() && it.value.isEmpty() && !it.field)) continue;
            Integer id = ids.get(it.element);
            it.id = id != null ? id : nextId++;
            kept.put(it.element, it.id);
            items.add(it);
        }
        ids.clear();
        ids.putAll(kept);
    }

    private Item find(int id) {
        parse();
        for (Item it : items) if (it.id == id) return it;
        return null;
    }

    private static String className(Item it) {
        switch (it.role) {
            case "AXButton": case "AXMenuItem": return "android.widget.Button";
            case "AXCheckBox": return "android.widget.CheckBox";
            case "AXRadioButton": return "android.widget.RadioButton";
            case "AXPopUpButton": return "android.widget.Spinner";
            case "AXImage": return "android.widget.ImageView";
            case "AXSlider": return "android.widget.SeekBar";
            case "AXTextField": case "AXTextArea": return "android.widget.EditText";
            case "AXStaticText": case "AXHeading": return "android.widget.TextView";
            default: return "android.view.View";
        }
    }

    @Override
    public AccessibilityNodeInfo createAccessibilityNodeInfo(int id) {
        // Nobody walks the tree for nothing: from the first question on the app keeps it up to date.
        if (!view.asked) { view.asked = true; view.putScreen(); }
        parse();
        if (id == HOST_VIEW_ID) {
            AccessibilityNodeInfo n = AccessibilityNodeInfo.obtain(view);
            view.onInitializeAccessibilityNodeInfo(n);
            n.setClassName("android.view.ViewGroup");
            n.setScrollable(true);
            n.addAction(AccessibilityAction.ACTION_SCROLL_FORWARD);
            n.addAction(AccessibilityAction.ACTION_SCROLL_BACKWARD);
            for (Item it : items) n.addChild(view, it.id);
            return n;
        }
        Item it = find(id);
        if (it == null) return null;
        AccessibilityNodeInfo n = AccessibilityNodeInfo.obtain(view, id);
        n.setPackageName(view.getContext().getPackageName());
        n.setParent(view);
        n.setClassName(className(it));
        String value = it.valueKind == 2 ? String.valueOf(it.number) : it.value;
        if (it.field) { n.setText(value); n.setHintText(it.label); n.setEditable(true); }
        else if (it.text) n.setText(it.label.isEmpty() ? value : it.label);
        else n.setContentDescription(it.valueKind == 1 && !value.isEmpty() ? it.label + ", " + value : it.label);
        if (it.role.equals("AXCheckBox") || it.role.equals("AXRadioButton")) { n.setCheckable(true); n.setChecked(it.valueKind == 2 && it.number > 0); }
        n.setHeading(it.role.equals("AXHeading"));
        n.setEnabled((it.flags & 8) != 0);
        n.setSelected((it.flags & 16) != 0);
        n.setVisibleToUser(true);
        n.setImportantForAccessibility(true);
        boolean pressed = it.acts && !it.role.equals("AXHeading");
        n.setFocusable(pressed);
        n.setClickable(pressed);
        if (pressed) n.addAction(AccessibilityAction.ACTION_CLICK);
        n.setAccessibilityFocused(id == focused);
        n.addAction(id == focused ? AccessibilityAction.ACTION_CLEAR_ACCESSIBILITY_FOCUS : AccessibilityAction.ACTION_ACCESSIBILITY_FOCUS);
        float d = view.density();
        int[] at = new int[2];
        view.getLocationOnScreen(at);
        n.setBoundsInScreen(new Rect(at[0] + Math.round(it.x * d), at[1] + Math.round(it.y * d), at[0] + Math.round((it.x + it.w) * d), at[1] + Math.round((it.y + it.h) * d)));
        return n;
    }

    @Override
    public boolean performAction(int id, int action, Bundle args) {
        if (id == HOST_VIEW_ID) {
            boolean down = action == AccessibilityNodeInfo.ACTION_SCROLL_FORWARD;
            if (!down && action != AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD) return view.performAccessibilityAction(action, args);
            Item from = find(focused);
            if (from == null && !items.isEmpty()) from = items.get(items.size() / 2);
            if (from == null) return false;
            Host.axAction(from.index, from.generation, down ? Host.AX_SCROLL_DOWN : Host.AX_SCROLL_UP);
            return true;
        }
        Item it = find(id);
        if (it == null) return false;
        switch (action) {
            case AccessibilityNodeInfo.ACTION_CLICK:
                if (!it.acts) return false;
                Host.axAction(it.index, it.generation, Host.AX_PRESS);
                send(AccessibilityEvent.obtain(AccessibilityEvent.TYPE_VIEW_CLICKED), id);
                return true;
            case AccessibilityNodeInfo.ACTION_ACCESSIBILITY_FOCUS:
                if (focused == id) return false;
                focused = id;
                Host.axAction(it.index, it.generation, Host.AX_SHOW);
                view.invalidate();
                send(AccessibilityEvent.obtain(AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUSED), id);
                return true;
            case AccessibilityNodeInfo.ACTION_CLEAR_ACCESSIBILITY_FOCUS:
                if (focused != id) return false;
                focused = -1;
                view.invalidate();
                send(AccessibilityEvent.obtain(AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUS_CLEARED), id);
                return true;
            default: return false;
        }
    }

    /** While somebody feels over the screen for what is there, the finger comes here and not as a touch. */
    boolean hover(MotionEvent e) {
        parse();
        float d = view.density(), x = e.getX() / d, y = e.getY() / d;
        int now = -1;
        if (e.getAction() != MotionEvent.ACTION_HOVER_EXIT) for (Item it : items) if (x >= it.x && y >= it.y && x < it.x + it.w && y < it.y + it.h) now = it.id;
        if (now == hovered) return now != -1;
        if (now != -1) send(AccessibilityEvent.obtain(AccessibilityEvent.TYPE_VIEW_HOVER_ENTER), now);
        if (hovered != -1) send(AccessibilityEvent.obtain(AccessibilityEvent.TYPE_VIEW_HOVER_EXIT), hovered);
        hovered = now;
        return true;
    }
}
