package dev.zrowui.host;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.nfc.FormatException;
import android.nfc.NdefMessage;
import android.nfc.NdefRecord;
import android.nfc.NfcAdapter;
import android.nfc.Tag;
import android.nfc.tech.Ndef;
import android.nfc.tech.NdefFormatable;
import android.nfc.tech.NfcV;
import android.nfc.tech.TagTechnology;
import android.provider.Settings;
import java.io.IOException;
import java.util.Arrays;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** NFC tags, one ask at a time. What the bytes of a record mean is told in nfc.blood. Everything here runs on the UI thread, but for a tag: it is read
 *  and written on the thread that the system tells of it on. */
final class HostNfc {
    /** The time that iOS gives. */
    private static final long PATIENCE_MS = 60000;
    /** So long a tag has to be gone before the system hands it to another app. */
    private static final int GONE_MS = 1000;

    private static HostNfc now;

    private final long id;
    /** What is to be written, null to read. */
    private final NdefMessage message;
    private Activity window;
    private volatile boolean over, lost;

    private HostNfc(long id, NdefMessage message) { this.id = id; this.message = message; }

    private static NfcAdapter radio(Context c) { return NfcAdapter.getDefaultAdapter(c); }

    static long caps(Context c) { return pretended() != null || radio(c) != null ? HostAsks.NFC : 0; }

    /** False for an ask that is not of this part. */
    static boolean serve(long id, String op, JSONObject a) throws JSONException {
        switch (op) {
            case "NfcRead": ask(id, null); return true;
            case "NfcWrite": ask(id, message(a.getJSONArray("records"))); return true;
            case "NfcStop": left(); HostAsks.done(id); return true;
            default: return false;
        }
    }

    /** The app is not on the screen any more, where it hears of no tag. */
    static void left() { if (now != null) now.end(() -> HostAsks.fail(now.id, Host.CANCELLED)); }

    private static boolean on() { return pretended() != null ? !pretended().equals("off") : radio(Host.app).isEnabled(); }

    private static void ask(long id, NdefMessage message) {
        if (on()) { new HostNfc(id, message).start(); return; }
        HostAsks.startFor(id, new Intent(Settings.Panel.ACTION_NFC), new Intent(Settings.ACTION_NFC_SETTINGS), (result, data) -> asked(id, message, 6));
    }

    /** The radio needs a moment to come up after the switch. */
    private static void asked(long id, NdefMessage message, int looks) {
        if (on()) new HostNfc(id, message).start();
        else if (looks == 0) HostAsks.fail(id, Host.DENIED);
        else Host.MAIN.postDelayed(() -> asked(id, message, looks - 1), 250);
    }

    private void start() {
        left();
        if (Host.window == null) { HostAsks.fail(id, Host.CANCELLED); return; }
        now = this;
        window = Host.window;
        if (pretended() != null) pretend();
        else radio(window).enableReaderMode(window, this::meet, NfcAdapter.FLAG_READER_NFC_A | NfcAdapter.FLAG_READER_NFC_B | NfcAdapter.FLAG_READER_NFC_F | NfcAdapter.FLAG_READER_NFC_V, null);
        Host.MAIN.postDelayed(() -> end(() -> {
            if (lost) HostAsks.fail(id, new Exception("the tag was taken away too soon"));
            else HostAsks.fail(id, Host.CANCELLED);
        }), PATIENCE_MS);
    }

    private void end(Runnable answer) {
        if (over) return;
        over = true;
        answer.run();
        now = null;
        if (pretended() == null && !window.isDestroyed()) radio(window).disableReaderMode(window);
    }

    // ---- The records ----

    private static byte[] bytes(JSONArray a) throws JSONException {
        byte[] out = new byte[a.length()];
        for (int i = 0; i < out.length; i++) out[i] = (byte) a.getInt(i);
        return out;
    }

    private static JSONArray numbers(byte[] bytes) {
        JSONArray out = new JSONArray();
        for (byte b : bytes) out.put(b & 255);
        return out;
    }

    private static NdefMessage message(JSONArray records) throws JSONException {
        // An empty tag has one record with nothing in it.
        if (records.length() == 0) return new NdefMessage(new NdefRecord(NdefRecord.TNF_EMPTY, null, null, null));
        NdefRecord[] out = new NdefRecord[records.length()];
        for (int i = 0; i < out.length; i++) {
            JSONObject r = records.getJSONObject(i);
            byte[] kind = bytes(r.getJSONArray("kind"));
            // Its length is one byte on the tag.
            if (kind.length > 255) throw new IllegalArgumentException("the type of a record is too long");
            out[i] = new NdefRecord((short) r.getInt("format"), kind, null, bytes(r.getJSONArray("payload")));
        }
        return new NdefMessage(out);
    }

    private static JSONArray records(NdefMessage m) throws JSONException {
        JSONArray out = new JSONArray();
        if (m == null) return out;
        for (NdefRecord r : m.getRecords()) {
            if (r.getTnf() != NdefRecord.TNF_EMPTY) out.put(new JSONObject().put("format", r.getTnf()).put("kind", numbers(r.getType())).put("payload", numbers(r.getPayload())));
        }
        return out;
    }

    // ---- A tag ----

    /** What there is to do with a tag that is held to the phone. */
    private interface Held {
        boolean holds();
        boolean writable();
        int room();
        /** Null when nothing was ever written. */
        NdefMessage read() throws IOException, FormatException;
        void write(NdefMessage m) throws IOException, FormatException;
    }

    private static final class Real implements Held {
        final Ndef ndef;
        /** For one that nobody has prepared for records. */
        final NdefFormatable blank;

        Real(Tag t) { ndef = Ndef.get(t); blank = ndef == null ? NdefFormatable.get(t) : null; }

        TagTechnology way() { return ndef != null ? ndef : blank; }
        @Override public boolean holds() { return way() != null; }
        @Override public boolean writable() { return ndef != null ? ndef.isWritable() : blank != null; }
        @Override public int room() { return ndef != null ? ndef.getMaxSize() : 0; }
        @Override public NdefMessage read() throws IOException, FormatException { return ndef != null ? ndef.getNdefMessage() : null; }
        @Override public void write(NdefMessage m) throws IOException, FormatException { if (ndef != null) ndef.writeNdefMessage(m); else blank.format(m); }
    }

    private void meet(Tag t) {
        Real held = new Real(t);
        try {
            if (held.way() != null) held.way().connect();
            byte[] uid = t.getId();
            // This kind gives its number from the end. iOS turns it as it is printed on the tag.
            if (Arrays.asList(t.getTechList()).contains(NfcV.class.getName())) for (int i = 0, k = uid.length - 1; i < k; i++, k--) { byte b = uid[i]; uid[i] = uid[k]; uid[k] = b; }
            talk(held, uid, t);
        } catch (IOException | RuntimeException e) {
            // Gone already; from Android 12 on the system says so with a SecurityException.
            lost = true;
        } finally {
            try { if (held.way() != null) held.way().close(); } catch (IOException | RuntimeException e) { /* it is gone */ }
        }
    }

    /** When the tag is taken away meanwhile, the ask waits on: it comes again. */
    private synchronized void talk(Held tag, byte[] uid, Tag real) {
        if (over) return;
        try {
            NdefMessage m = message;
            if (message == null) {
                // What stands there may be no message at all.
                try { m = tag.read(); } catch (FormatException e) { m = null; }
            } else {
                int size = message.getByteArrayLength();
                String why = !tag.holds() ? "this tag cannot hold records" : !tag.writable() ? "this tag is locked"
                        : tag.room() > 0 && size > tag.room() ? "this tag is too small: " + tag.room() + " bytes for " + size : null;
                if (why != null) { found(real, () -> HostAsks.fail(id, new Exception(why))); return; }
                try { tag.write(message); } catch (FormatException e) { found(real, () -> HostAsks.fail(id, new Exception("this tag does not take the records"))); return; }
            }
            StringBuilder hex = new StringBuilder();
            for (byte b : uid) hex.append(String.format("%02x", b & 255));
            JSONObject out = new JSONObject().put("id", hex.toString()).put("writable", tag.writable()).put("room", tag.room()).put("records", records(m));
            found(real, () -> HostAsks.reply(id, "Nfc", "tag", out));
        } catch (IOException e) {
            lost = true;
        } catch (JSONException e) {
            throw new IllegalStateException(e);
        }
    }

    private void found(Tag real, Runnable answer) {
        Host.MAIN.post(() -> {
            // The tag still lies there. Without this the system would open the link on it in the browser as soon as this app lets go.
            if (!over && real != null) radio(window).ignore(real, GONE_MS, null, null);
            end(answer);
        });
    }

    // ---- To try it without a radio ----

    /** The emulator has none. Started with {@code --es args "--test-nfc=1"}, a build for trying out meets a made-up tag instead. `locked`: nobody can write
     *  it; `lost`: it is taken away the first time; `none`: there is none; `off`: the radio is switched off. */
    private static String pretended() {
        for (String line : Host.launch.split("\n")) if (line.startsWith("--test-nfc=")) return line.substring(11);
        return null;
    }

    private static NdefMessage standing = new NdefMessage(NdefRecord.createTextRecord("en", "The agents of the studio"), NdefRecord.createUri("https://example.com/studio"));
    private static boolean takenAway;

    private static final class Pretended implements Held {
        @Override public boolean holds() { return true; }
        @Override public boolean writable() { return !pretended().equals("locked"); }
        @Override public int room() { return 137; }
        private void touch() throws IOException { if (pretended().equals("lost") && !takenAway) { takenAway = true; throw new IOException(); } }
        @Override public NdefMessage read() throws IOException { touch(); return standing; }
        @Override public void write(NdefMessage m) throws IOException { touch(); standing = m; }
    }

    private void pretend() {
        if (pretended().equals("none")) return;
        Host.MAIN.postDelayed(() -> new Thread(() -> {
            talk(new Pretended(), new byte[] {0x04, (byte) 0xa2, 0x5b, 0x1c, 0x6f, 0x61, (byte) 0x80}, null);
            if (!over) pretend();
        }).start(), 2000);
    }
}
