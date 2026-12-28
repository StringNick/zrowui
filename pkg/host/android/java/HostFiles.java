package dev.zrowui.host;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import android.webkit.MimeTypeMap;
import java.io.File;
import java.io.FileNotFoundException;
import java.io.IOException;
import java.util.Locale;
import java.util.Set;
import java.util.concurrent.ConcurrentHashMap;

/** Lends files of the app to the one the person shares them with, to read and only while that lasts. */
public final class HostFiles extends ContentProvider {
    /** The one file that another app writes now: what the camera is asked for. */
    static volatile File wanted;
    /** Canonical paths explicitly minted by {@link #uri(Context, File)} so private app files are never exposed. */
    private static final Set<String> sharedPaths = ConcurrentHashMap.newKeySet();

    static Uri uri(Context c, File f) {
        try {
            File canon = f.getCanonicalFile();
            sharedPaths.add(canon.getPath());
            return new Uri.Builder().scheme("content").authority(c.getPackageName() + ".files").path(canon.getPath()).build();
        } catch (IOException e) {
            return new Uri.Builder().scheme("content").authority(c.getPackageName() + ".files").path(f.getAbsolutePath()).build();
        }
    }

    static String mime(String path) {
        if (path == null) return "application/octet-stream";
        int dot = path.lastIndexOf('.');
        if (dot < 0 || dot + 1 >= path.length()) return "application/octet-stream";
        String m = MimeTypeMap.getSingleton().getMimeTypeFromExtension(path.substring(dot + 1).toLowerCase(Locale.ROOT));
        return m == null ? "application/octet-stream" : m;
    }

    /** Only explicitly shared files or files under cacheDir/shared/ are accessible; private app files remain isolated. */
    private File allowed(Uri u) throws FileNotFoundException {
        String raw = u == null ? null : u.getPath();
        if (raw == null || raw.isEmpty()) throw new FileNotFoundException("missing file path");
        try {
            String p = new File(raw).getCanonicalPath();
            File sharedDir = new File(getContext().getCacheDir(), "shared");
            String sharedPrefix = sharedDir.getCanonicalPath() + File.separator;
            if (p.startsWith(sharedPrefix) || sharedPaths.contains(p)) return new File(p);
        } catch (IOException e) {
            throw new FileNotFoundException(e.getMessage());
        }
        throw new FileNotFoundException("only explicitly shared files can be accessed");
    }

    @Override public boolean onCreate() { return true; }
    @Override public String getType(Uri u) { return mime(u == null ? null : u.getPath()); }

    @Override
    public ParcelFileDescriptor openFile(Uri u, String mode) throws FileNotFoundException {
        File f = allowed(u);
        if (mode == null) throw new FileNotFoundException("missing mode");
        if (mode.equals("r")) {
            return ParcelFileDescriptor.open(f, ParcelFileDescriptor.MODE_READ_ONLY);
        }
        if (mode.equals("w") || mode.equals("wt") || mode.equals("rw") || mode.equals("rwt")) {
            File target = wanted;
            try {
                if (target != null && f.equals(target.getCanonicalFile())) {
                    return ParcelFileDescriptor.open(f, ParcelFileDescriptor.parseMode(mode));
                }
            } catch (IOException e) {
                throw new FileNotFoundException(e.getMessage());
            }
        }
        throw new FileNotFoundException("only to read");
    }

    @Override
    public Cursor query(Uri u, String[] want, String where, String[] with, String order) {
        MatrixCursor c = new MatrixCursor(new String[] {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE});
        try {
            File f = allowed(u);
            c.addRow(new Object[] {f.getName(), f.length()});
        } catch (FileNotFoundException e) {
            return c;
        }
        return c;
    }

    @Override public Uri insert(Uri u, ContentValues v) { throw new UnsupportedOperationException(); }
    @Override public int delete(Uri u, String where, String[] with) { throw new UnsupportedOperationException(); }
    @Override public int update(Uri u, ContentValues v, String where, String[] with) { throw new UnsupportedOperationException(); }
}
