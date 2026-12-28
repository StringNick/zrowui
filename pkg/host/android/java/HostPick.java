package dev.zrowui.host;

import android.app.Activity;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.ClipData;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.provider.MediaStore;
import android.provider.OpenableColumns;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.UUID;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** What the person chooses in a window of the system: where to send something, a photo, a file. */
final class HostPick {
    private HostPick() {}

    static void share(long id, JSONObject a) throws JSONException {
        String words = a.getString("text"), url = a.getString("url");
        if (!url.isEmpty()) words = words.isEmpty() ? url : words + "\n" + url;
        JSONArray files = a.getJSONArray("files");
        if (words.isEmpty() && files.length() == 0) { HostAsks.fail(id, new Exception("nothing to share")); return; }
        ArrayList<Uri> uris = new ArrayList<>();
        for (int i = 0; i < files.length(); i++) uris.add(HostFiles.uri(Host.app, new File(files.getString(i))));
        Intent i = new Intent(uris.size() > 1 ? Intent.ACTION_SEND_MULTIPLE : Intent.ACTION_SEND).setType(uris.isEmpty() ? "text/plain" : uris.size() == 1 ? HostFiles.mime(files.getString(0)) : "*/*");
        if (!words.isEmpty()) i.putExtra(Intent.EXTRA_TEXT, words);
        if (uris.size() == 1) i.putExtra(Intent.EXTRA_STREAM, uris.get(0));
        if (uris.size() > 1) i.putParcelableArrayListExtra(Intent.EXTRA_STREAM, uris);
        if (!uris.isEmpty()) {
            ClipData d = ClipData.newRawUri("", uris.get(0));
            for (int k = 1; k < uris.size(); k++) d.addItem(new ClipData.Item(uris.get(k)));
            i.setClipData(d);
            i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        }
        // The window of choices never says how it ended, but it tells who was chosen.
        boolean[] chosen = {false};
        String name = Host.app.getPackageName() + ".SHARED";
        BroadcastReceiver heard = new BroadcastReceiver() { @Override public void onReceive(Context c, Intent x) { chosen[0] = true; } };
        if (Build.VERSION.SDK_INT >= 33) Host.app.registerReceiver(heard, new IntentFilter(name), Context.RECEIVER_NOT_EXPORTED);
        else Host.app.registerReceiver(heard, new IntentFilter(name));
        PendingIntent tell = PendingIntent.getBroadcast(Host.app, 0, new Intent(name).setPackage(Host.app.getPackageName()), PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        HostAsks.startFor(id, Intent.createChooser(i, null, tell.getIntentSender()), (result, data) -> Host.MAIN.postDelayed(() -> {
            Host.app.unregisterReceiver(heard);
            if (chosen[0]) HostAsks.done(id);
            else HostAsks.fail(id, Host.CANCELLED);
        }, 300));
    }

    static void photo(long id, boolean many) {
        Intent any = new Intent(Intent.ACTION_GET_CONTENT).setType("image/*").addCategory(Intent.CATEGORY_OPENABLE).putExtra(Intent.EXTRA_ALLOW_MULTIPLE, many);
        HostAsks.Result r = (result, data) -> take(id, data);
        if (Build.VERSION.SDK_INT < 33) { HostAsks.startFor(id, any, r); return; }
        Intent own = new Intent(MediaStore.ACTION_PICK_IMAGES).setType("image/*");
        if (many) own.putExtra(MediaStore.EXTRA_PICK_IMAGES_MAX, MediaStore.getPickImagesMaxLimit());
        HostAsks.startFor(id, own, any, r);
    }

    static void file(long id, JSONArray types, boolean many) throws JSONException {
        String[] t = new String[types.length()];
        for (int k = 0; k < t.length; k++) t[k] = types.getString(k);
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType(t.length == 1 ? t[0] : "*/*").putExtra(Intent.EXTRA_ALLOW_MULTIPLE, many);
        if (t.length > 1) i.putExtra(Intent.EXTRA_MIME_TYPES, t);
        HostAsks.startFor(id, i, (result, data) -> take(id, data));
    }

    /** The camera app of the device writes into a file of this app, which is lent to it for as long. */
    static void take(long id, boolean video, double maxS) {
        HostPermission.when(id, "Camera", () -> {
            File to;
            try {
                to = place(video ? "video.mp4" : "photo.jpg").getCanonicalFile();
            } catch (IOException e) {
                HostAsks.fail(id, e);
                return;
            }
            Uri u = HostFiles.uri(Host.app, to);
            Intent i = new Intent(video ? MediaStore.ACTION_VIDEO_CAPTURE : MediaStore.ACTION_IMAGE_CAPTURE).putExtra(MediaStore.EXTRA_OUTPUT, u);
            if (video && maxS > 0) i.putExtra(MediaStore.EXTRA_DURATION_LIMIT, (int) Math.ceil(maxS));
            i.setClipData(ClipData.newRawUri("", u));
            i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
            HostFiles.wanted = to;
            HostAsks.startFor(id, i, (result, data) -> {
                if (to.equals(HostFiles.wanted)) HostFiles.wanted = null;
                if (result != Activity.RESULT_OK) { to.delete(); HostAsks.fail(id, Host.CANCELLED); return; }
                if (to.length() == 0) { HostAsks.fail(id, new IOException("the camera wrote no file")); return; }
                answer(id, to);
            });
        });
    }

    static void answer(long id, File f) {
        try {
            HostAsks.reply(id, "Files", "files", new JSONArray().put(file(f, HostFiles.mime(f.getName()))));
        } catch (JSONException e) {
            HostAsks.fail(id, e);
        }
    }

    static JSONObject file(File f, String mime) throws JSONException { return new JSONObject().put("path", f.getPath()).put("name", f.getName()).put("mime", mime); }

    /** A place for a file the app gets, in a folder of its own, so that it keeps its name. */
    static File place(String name) throws IOException {
        File dir = new File(Host.app.getCacheDir(), "picked/" + UUID.randomUUID());
        if (!dir.mkdirs()) throw new IOException("no folder for the file");
        return new File(dir, name);
    }

    /** Copies what was chosen: the leave to read it ends with the window. */
    private static void take(long id, Intent data) {
        List<Uri> uris = new ArrayList<>();
        ClipData d = data == null ? null : data.getClipData();
        if (d != null) for (int i = 0; i < d.getItemCount(); i++) uris.add(d.getItemAt(i).getUri());
        else if (data != null && data.getData() != null) uris.add(data.getData());
        if (uris.isEmpty()) { HostAsks.fail(id, Host.CANCELLED); return; }
        new Thread(() -> {
            try {
                JSONArray files = new JSONArray();
                for (Uri u : uris) files.put(copy(u));
                HostAsks.reply(id, "Files", "files", files);
            } catch (IOException | JSONException | RuntimeException e) {
                HostAsks.fail(id, e);
            }
        }, "zrowui.copy").start();
    }

    private static JSONObject copy(Uri u) throws IOException, JSONException {
        String name = null, mime = Host.app.getContentResolver().getType(u);
        try (Cursor c = Host.app.getContentResolver().query(u, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) name = c.getString(0);
        }
        // The name comes from another app: only its last part, and never a way out of the folder.
        name = name == null ? "file" : name.substring(name.lastIndexOf('/') + 1);
        if (name.isEmpty() || name.equals(".") || name.equals("..")) name = "file";
        File to = place(name);
        try (InputStream in = Host.app.getContentResolver().openInputStream(u)) {
            if (in == null) throw new IOException("the file is gone");
            Files.copy(in, to.toPath());
        }
        return file(to, mime == null ? "application/octet-stream" : mime);
    }
}
