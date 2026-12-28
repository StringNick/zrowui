package dev.zrowui.host;

import android.content.ContentResolver;
import android.content.ContentValues;
import android.net.Uri;
import android.provider.MediaStore;
import java.io.File;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.file.Files;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/** A picture or a video of the app into the photo library. An app may add its own without asking the person. */
final class HostSave {
    private HostSave() {}

    private static final ExecutorService LINE = Executors.newSingleThreadExecutor();

    static void run(long id, String path) {
        File f = new File(path);
        if (!f.canRead()) { HostAsks.missing(id); return; }
        String mime = HostFiles.mime(path);
        boolean video = mime.startsWith("video/");
        if (!video && !mime.startsWith("image/")) { HostAsks.fail(id, new Exception("neither a picture nor a video")); return; }
        LINE.execute(() -> {
            ContentResolver r = Host.app.getContentResolver();
            ContentValues v = new ContentValues();
            v.put(MediaStore.MediaColumns.DISPLAY_NAME, f.getName());
            v.put(MediaStore.MediaColumns.MIME_TYPE, mime);
            // Nobody sees half of it.
            v.put(MediaStore.MediaColumns.IS_PENDING, 1);
            Uri to = null;
            try {
                to = r.insert(video ? MediaStore.Video.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY) : MediaStore.Images.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY), v);
                if (to == null) throw new IOException("the library does not take it");
                try (OutputStream out = r.openOutputStream(to)) { Files.copy(f.toPath(), out); }
                ContentValues ready = new ContentValues();
                ready.put(MediaStore.MediaColumns.IS_PENDING, 0);
                r.update(to, ready, null, null);
                HostAsks.done(id);
            } catch (IOException | RuntimeException e) {
                if (to != null) r.delete(to, null, null);
                HostAsks.fail(id, e);
            }
        });
    }
}
