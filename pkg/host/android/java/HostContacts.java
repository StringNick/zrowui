package dev.zrowui.host;

import android.app.Activity;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.content.res.Resources;
import android.database.ContentObserver;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.net.Uri;
import android.os.Build;
import android.provider.ContactsContract;
import android.provider.ContactsContract.CommonDataKinds.Email;
import android.provider.ContactsContract.CommonDataKinds.Organization;
import android.provider.ContactsContract.CommonDataKinds.Phone;
import android.provider.ContactsContract.CommonDataKinds.Photo;
import android.provider.ContactsContract.CommonDataKinds.StructuredName;
import android.provider.ContactsContract.Data;
import android.util.Log;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.lang.ref.SoftReference;
import java.nio.file.Files;
import java.text.Normalizer;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.UUID;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** The address book: the picker and the editor of the system, which need no permission, and a search in it. What reads it runs on a thread of its own, the rest on the UI thread. */
final class HostContacts {
    private HostContacts() {}

    static long caps(Context c) { return c.getPackageManager().resolveContentProvider(ContactsContract.AUTHORITY, 0) == null ? 0 : HostAsks.CONTACTS; }

    /** False for an ask that is not of this part. */
    static boolean serve(long id, String op, JSONObject a) throws JSONException {
        switch (op) {
            case "PickContact": pick(id, a.getBoolean("many")); return true;
            case "FindContacts":
                Look look = new Look(a.getString("text"));
                long limit = a.getLong("limit");
                HostPermission.when(id, "Contacts", () -> { watch(); read(id, () -> find(look, limit)); });
                return true;
            case "AddContact": add(id, a.getJSONObject("contact")); return true;
            default: return false;
        }
    }

    // ---- Beside the UI thread ----

    /** One after the other: an address book may have ten thousand people. */
    private static ExecutorService desk;

    private static void run(Runnable work) {
        if (desk == null) desk = Executors.newSingleThreadExecutor(r -> new Thread(r, "zrowui.contacts"));
        desk.execute(work);
    }

    private interface Reading { List<Person> all() throws IOException; }

    private static void read(long id, Reading r) {
        run(() -> {
            try {
                dropOldPictures();
                JSONArray out = new JSONArray();
                for (Person p : r.all()) out.put(p.json());
                HostAsks.reply(id, "Contacts", "contacts", out);
            } catch (IOException | JSONException | RuntimeException e) {
                HostAsks.fail(id, e);
            }
        });
    }

    // ---- Pictures ----

    private static File pictures() { return new File(Host.app.getCacheDir(), "contacts"); }

    /** Named by what is in it: the same picture is written once, and a new one has another path. */
    private static String keepPicture(byte[] d) throws IOException {
        if (d == null || d.length == 0) return "";
        File to = new File(pictures(), UUID.nameUUIDFromBytes(d).toString());
        // The date says when it was last given out.
        if (to.setLastModified(System.currentTimeMillis())) return to.getPath();
        pictures().mkdirs();
        Files.write(to.toPath(), d);
        return to.getPath();
    }

    private static void dropOldPictures() {
        File[] all = pictures().listFiles();
        if (all != null) for (File f : all) if (System.currentTimeMillis() - f.lastModified() > 24 * 3600000L) f.delete();
    }

    // ---- A person as a `Contact` ----

    private static final String[] KINDS = {StructuredName.CONTENT_ITEM_TYPE, Phone.CONTENT_ITEM_TYPE, Email.CONTENT_ITEM_TYPE, Organization.CONTENT_ITEM_TYPE};

    private static String at(Cursor c, String column) {
        int i = c.getColumnIndex(column);
        String s = i < 0 ? null : c.getString(i);
        return s == null ? "" : s;
    }

    /** Gathered from the rows of the system: each has one number, one address, or the parts of the name. */
    private static final class Person {
        final String key, name, plainName, thumb;
        String given = "", family = "", company = "";
        byte[] picture;
        final Map<String, String> phones = new LinkedHashMap<>(), emails = new LinkedHashMap<>();
        /** The digits of `phones`. */
        final List<String> numbers = new ArrayList<>();

        Person(Cursor c) { key = at(c, Data.LOOKUP_KEY); name = at(c, Data.DISPLAY_NAME_PRIMARY); plainName = plain(name); thumb = at(c, Data.PHOTO_THUMBNAIL_URI); }

        void take(Cursor c) {
            String value = at(c, Data.DATA1), kind = at(c, Data.DATA2), label = at(c, Data.DATA3);
            int type = Character.isDigit(kind.isEmpty() ? ' ' : kind.charAt(0)) ? Integer.parseInt(kind) : 0;
            Resources r = Host.app.getResources();
            switch (at(c, Data.MIMETYPE)) {
                // In a row of a name these two are its parts.
                case StructuredName.CONTENT_ITEM_TYPE: if (given.isEmpty() && family.isEmpty()) { given = kind; family = label; } break;
                case Organization.CONTENT_ITEM_TYPE: if (company.isEmpty()) company = value; break;
                case Email.CONTENT_ITEM_TYPE: if (!value.isEmpty()) emails.putIfAbsent(value, Email.getTypeLabel(r, type, label).toString()); break;
                case Phone.CONTENT_ITEM_TYPE:
                    // Of two accounts the same number comes twice, written in two ways.
                    if (value.isEmpty() || numbers.contains(digits(value))) break;
                    numbers.add(digits(value));
                    phones.put(value, Phone.getTypeLabel(r, type, label).toString());
                    break;
                case Photo.CONTENT_ITEM_TYPE:
                    int i = c.getColumnIndex(Photo.PHOTO);
                    if (i >= 0) picture = c.getBlob(i);
                    break;
                default: break;
            }
        }

        private static JSONArray labeled(Map<String, String> all) throws JSONException {
            JSONArray out = new JSONArray();
            for (Map.Entry<String, String> e : all.entrySet()) out.put(new JSONObject().put("label", e.getValue()).put("value", e.getKey()));
            return out;
        }

        JSONObject json() throws JSONException, IOException {
            byte[] picture = this.picture;
            if (picture == null && !thumb.isEmpty()) {
                try (InputStream in = Host.app.getContentResolver().openInputStream(Uri.parse(thumb))) {
                    if (in != null) picture = bytes(in);
                } catch (IOException | SecurityException e) {
                    Log.i(Host.TAG, "a picture is not lent");  // Of a picked person the system tells that there is one, and does not give it.
                }
            }
            return new JSONObject().put("id", key).put("name", name).put("given", given).put("family", family).put("company", company)
                    .put("phones", labeled(phones)).put("emails", labeled(emails)).put("picture", keepPicture(picture));
        }
    }

    private static byte[] bytes(InputStream in) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] part = new byte[8192];
        for (int n; (n = in.read(part)) > 0; ) out.write(part, 0, n);
        return out.toByteArray();
    }

    // ---- Search ----

    private static String plain(String s) { return Normalizer.normalize(s, Normalizer.Form.NFKD).replaceAll("\\p{Mn}+", "").toLowerCase(Locale.ROOT); }

    private static String digits(String s) {
        StringBuilder out = new StringBuilder();
        for (int i = 0; i < s.length(); i++) if (Character.isDigit(s.charAt(i))) out.append(Character.digit(s.charAt(i), 10));
        return out.toString();
    }

    /** Without the zeros that stand for a country or a town. */
    private static String bare(String digits) {
        int i = 0;
        while (i < digits.length() && digits.charAt(i) == '0') i++;
        return digits.substring(i);
    }

    /** The same number, or a part of it. Written with and without the code of the country, a number has the same end. */
    private static boolean sameNumber(String asked, String has) {
        if (has.contains(asked)) return true;
        String a = bare(asked), h = bare(has);
        if (a.length() >= 3 && h.contains(a)) return true;
        if (h.length() >= 7 && a.endsWith(h)) return true;
        return a.length() >= 10 && h.length() >= 10 && a.substring(a.length() - 10).equals(h.substring(h.length() - 10));
    }

    private static final class Look {
        final String text, number;
        final String[] words;

        Look(String said) {
            text = plain(said.trim());
            words = text.isEmpty() ? new String[0] : text.split("\\s+");
            number = text.codePoints().anyMatch(Character::isLetter) ? "" : digits(text);
        }

        boolean finds(Person p) {
            if (Arrays.stream(words).allMatch(p.plainName::contains)) return true;
            for (String m : p.emails.keySet()) if (plain(m).contains(text)) return true;
            if (!number.isEmpty()) for (String n : p.numbers) if (sameNumber(number, n)) return true;
            return false;
        }
    }

    /** Everybody, in the order of the system. To read ten thousand people takes long, so they are read again only after a change, or when the memory was needed. */
    private static SoftReference<List<Person>> known = new SoftReference<>(null);
    private static int since;

    private static List<Person> everybody() throws IOException {
        int now = change;
        List<Person> out = known.get();
        if (out != null && since == now) return out;
        out = new ArrayList<>();
        String[] columns = {Data.LOOKUP_KEY, Data.DISPLAY_NAME_PRIMARY, Data.PHOTO_THUMBNAIL_URI, Data.MIMETYPE, Data.DATA1, Data.DATA2, Data.DATA3};
        // The rows of a person come one after the other.
        try (Cursor c = Host.app.getContentResolver().query(Data.CONTENT_URI, columns, Data.MIMETYPE + " IN (?,?,?,?)", KINDS, Data.SORT_KEY_PRIMARY + "," + Data.CONTACT_ID + "," + Data._ID)) {
            if (c == null) throw new IOException("the address book cannot be read");
            Person p = null;
            while (c.moveToNext()) {
                if (p == null || !p.key.equals(at(c, Data.LOOKUP_KEY))) out.add(p = new Person(c));
                p.take(c);
            }
        }
        since = now;
        known = new SoftReference<>(out);
        return out;
    }

    private static List<Person> find(Look look, long limit) throws IOException {
        List<Person> out = new ArrayList<>();
        for (Person p : everybody()) {
            if (out.size() >= limit) break;
            if (look.finds(p)) out.add(p);
        }
        return out;
    }

    // ---- Changes ----

    private static ContentObserver ear;
    /** Grows with each change of the address book. */
    private static volatile int change;
    private static final Runnable changed = () -> Host.system(Host.utf8("\"ContactsChanged\""));

    /** A sync changes many people one after the other: the app hears of it when it has been quiet for a moment. */
    private static void watch() {
        if (ear != null) return;
        ear = new ContentObserver(Host.MAIN) {
            @Override public void onChange(boolean self) { change++; Host.MAIN.removeCallbacks(changed); Host.MAIN.postDelayed(changed, 500); }
        };
        Host.app.getContentResolver().registerContentObserver(ContactsContract.Contacts.CONTENT_URI, true, ear);
    }

    // ---- The screens of the system ----

    /** From Android 17 on the system gives all that is asked for of whom the person picks. Before it gives one row without the permission: that of a number has
     *  the most, the number and the name. */
    private static void pick(long id, boolean many) {
        boolean all = HostPermission.allows(HostPermission.state("Contacts"));
        Intent row = new Intent(Intent.ACTION_PICK).setType(all ? ContactsContract.Contacts.CONTENT_TYPE : Phone.CONTENT_TYPE);
        HostAsks.Result r = (result, data) -> {
            Uri u = data == null ? null : data.getData();
            if (result != Activity.RESULT_OK || u == null) { HostAsks.fail(id, Host.CANCELLED); return; }
            read(id, () -> picked(u));
        };
        if (Build.VERSION.SDK_INT < 37) { HostAsks.startFor(id, row, r); return; }
        // `ContactsPickerSessionContract`, by its words: the build may have an older platform.
        ArrayList<String> kinds = new ArrayList<>(Arrays.asList(KINDS));
        kinds.add(Photo.CONTENT_ITEM_TYPE);
        Intent own = new Intent("android.provider.action.PICK_CONTACTS").putStringArrayListExtra("android.provider.extra.PICK_CONTACTS_REQUESTED_DATA_FIELDS", kinds);
        // Without this it serves only an app that targets Android 17 too, and any other one gets an empty chooser: no error, so no way to `row`.
        own.putExtra("android.intent.extra.USE_SYSTEM_CONTACTS_PICKER", true);
        if (many) own.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true).putExtra("android.provider.extra.PICK_CONTACTS_SELECTION_LIMIT", 100);
        HostAsks.startFor(id, own, row, r);
    }

    private static List<Person> picked(Uri u) throws IOException {
        Uri from = u;
        // A whole person, which only an app that may read the address book picks.
        if (ContactsContract.AUTHORITY.equals(u.getAuthority()) && u.getPath().startsWith("/contacts/")) from = Uri.withAppendedPath(u, ContactsContract.Contacts.Data.CONTENT_DIRECTORY);
        Map<String, Person> out = new LinkedHashMap<>();
        try (Cursor c = Host.app.getContentResolver().query(from, null, null, null, null)) {
            if (c == null) throw new IOException("the address book cannot be read");
            while (c.moveToNext()) {
                String key = at(c, Data.LOOKUP_KEY);
                if (!out.containsKey(key)) out.put(key, new Person(c));
                out.get(key).take(c);
            }
        }
        return new ArrayList<>(out.values());
    }

    private static ContentValues row(String kind, String value, int type, String label) {
        ContentValues v = new ContentValues();
        v.put(Data.MIMETYPE, kind);
        v.put(Data.DATA1, value);
        if (type >= 0) v.put(Data.DATA2, type);
        if (type == 0) v.put(Data.DATA3, label);
        return v;
    }

    /** The one of the system that is called so, in English or in the language of the device; else one of its own. */
    private static int type(String label, String[] names, int[] types, int[] words) {
        for (int i = 0; i < names.length; i++) if (names[i].equalsIgnoreCase(label) || Host.app.getString(words[i]).equalsIgnoreCase(label)) return types[i];
        return 0;
    }

    private static final String[] NAMES = {"home", "work", "other", "mobile", "main"};
    private static final int[] LINES = {Phone.TYPE_HOME, Phone.TYPE_WORK, Phone.TYPE_OTHER, Phone.TYPE_MOBILE, Phone.TYPE_MAIN};
    private static final int[] BOXES = {Email.TYPE_HOME, Email.TYPE_WORK, Email.TYPE_OTHER, Email.TYPE_MOBILE};

    private static void add(long id, JSONObject a) {
        run(() -> {
            try {
                Intent i = new Intent(Intent.ACTION_INSERT).setType(ContactsContract.Contacts.CONTENT_TYPE).putExtra("finishActivityOnSaveCompleted", true);
                String name = (a.getString("given") + " " + a.getString("family")).trim();
                i.putExtra(ContactsContract.Intents.Insert.NAME, name.isEmpty() ? a.getString("name") : name);
                ArrayList<ContentValues> rows = new ArrayList<>();
                JSONArray phones = a.getJSONArray("phones"), emails = a.getJSONArray("emails");
                int[] lineWords = new int[LINES.length], boxWords = new int[BOXES.length];
                for (int k = 0; k < LINES.length; k++) lineWords[k] = Phone.getTypeLabelResource(LINES[k]);
                for (int k = 0; k < BOXES.length; k++) boxWords[k] = Email.getTypeLabelResource(BOXES[k]);
                for (int k = 0; k < phones.length(); k++) {
                    JSONObject p = phones.getJSONObject(k);
                    String label = p.getString("label");
                    rows.add(row(Phone.CONTENT_ITEM_TYPE, p.getString("value"), label.isEmpty() ? Phone.TYPE_MOBILE : type(label, NAMES, LINES, lineWords), label));
                }
                for (int k = 0; k < emails.length(); k++) {
                    JSONObject m = emails.getJSONObject(k);
                    String label = m.getString("label");
                    rows.add(row(Email.CONTENT_ITEM_TYPE, m.getString("value"), label.isEmpty() ? Email.TYPE_HOME : type(label, Arrays.copyOf(NAMES, BOXES.length), BOXES, boxWords), label));
                }
                if (!a.getString("company").isEmpty()) rows.add(row(Organization.CONTENT_ITEM_TYPE, a.getString("company"), -1, ""));
                byte[] picture = small(a.getString("picture"));
                if (picture != null) {
                    ContentValues v = new ContentValues();
                    v.put(Data.MIMETYPE, Photo.CONTENT_ITEM_TYPE);
                    v.put(Photo.PHOTO, picture);
                    rows.add(v);
                }
                i.putParcelableArrayListExtra(ContactsContract.Intents.Insert.DATA, rows);
                Host.MAIN.post(() -> HostAsks.startFor(id, i, (result, data) -> {
                    if (result == Activity.RESULT_OK) HostAsks.done(id);
                    else HostAsks.fail(id, Host.CANCELLED);
                }));
            } catch (JSONException | RuntimeException e) {
                HostAsks.fail(id, e);
            }
        });
    }

    /** What goes to another app has to be small. Null when there is no picture. */
    private static byte[] small(String path) {
        if (path.isEmpty()) return null;
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inJustDecodeBounds = true;
        BitmapFactory.decodeFile(path, o);
        o.inJustDecodeBounds = false;
        o.inSampleSize = 1;
        while (Math.max(o.outWidth, o.outHeight) / o.inSampleSize > 720) o.inSampleSize *= 2;
        Bitmap b = BitmapFactory.decodeFile(path, o);
        if (b == null) return null;
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        b.compress(Bitmap.CompressFormat.JPEG, 85, out);
        return out.toByteArray();
    }
}
