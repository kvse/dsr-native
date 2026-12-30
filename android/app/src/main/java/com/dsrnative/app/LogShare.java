package com.dsrnative.app;

import android.app.Activity;
import android.content.ClipData;
import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Intent;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.regex.Pattern;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/**
 * Settings > Issues > Share logs: zips this session's run log and logcat file with the three runs before it (from
 * Download/DSRNative/logs) and opens Android's share sheet with the zip. The zip is made in the app's cache and
 * served to the app the player picks by the small provider below (content://com.dsrnative.app.logs/<name>).
 * Save logs as zip: the same zip, copied into the Downloads folder (MediaStore, no permission needed) instead.
 */
final class LogShare {
    private LogShare() {}

    static final String AUTHORITY = "com.dsrnative.app.logs";
    private static final int RUNS = 4;  // this session and the three before it
    private static final Pattern RUN_LOG = Pattern.compile("dsr_\\d{8}_\\d{6}\\.txt");

    private static final Pattern REFLECTION = Pattern.compile(
            "_r3d_(a083e92aa5b4c639|b4279ed4401fd029|3d9395ce1628a935)_[0-9a-f]{16}\\.spv");

    interface Done {
        void result(boolean ok, String message);
    }

    /** On a worker thread; `done` runs on the UI thread (false: nothing to share or it failed, with why). */
    static void share(final Activity a, final String logsDir, final Done done) {
        make(a, logsDir, false, done);
    }

    /** As share, but the zip goes into Downloads; `done` gets true with the message to show. */
    static void save(final Activity a, final String logsDir, final Done done) {
        make(a, logsDir, true, done);
    }

    private static void make(final Activity a, final String logsDir, final boolean toDownloads, final Done done) {
        new Thread(() -> {
            String error = null;
            File zip = null;
            int runs = 0;
            try {
                File dir = new File(logsDir);
                String[] names = dir.list();
                List<String> logs = new ArrayList<>();
                if (names != null)
                    for (String n : names)
                        if (RUN_LOG.matcher(n).matches()) logs.add(n);
                // Newest first: the names hold the start time (dsr_<date>_<time>.txt).
                java.util.Collections.sort(logs, java.util.Collections.reverseOrder());
                if (logs.isEmpty()) {
                    error = Strings.t("share_none", logsDir);
                } else {
                    File out = new File(a.getCacheDir(), "share");
                    out.mkdirs();
                    File[] old = out.listFiles();
                    if (old != null) for (File f : old) f.delete();  // the last share's zip
                    String stamp = new SimpleDateFormat("yyyyMMdd_HHmmss", Locale.ROOT).format(new Date());
                    zip = new File(out, "dsr_logs_" + stamp + ".zip");
                    byte[] buf = new byte[1 << 16];
                    try (ZipOutputStream z = new ZipOutputStream(new FileOutputStream(zip))) {
                        for (String log : logs.subList(0, Math.min(RUNS, logs.size()))) {
                            runs++;
                            String base = log.substring(0, log.length() - 4);
                            List<String> files = new ArrayList<>(Arrays.asList(log, base + "_logcat.txt"));
                            if (names != null) for (String n : names) {
                                if (files.size() >= 14) break; // two logs and up to four variants per shader
                                if (!n.startsWith(base) || !REFLECTION.matcher(n.substring(base.length())).matches()) continue;
                                long bytes = new File(dir, n).length();
                                if (bytes >= 20 && bytes <= 1048576 && bytes % 4 == 0) files.add(n);
                            }
                            for (String n : files) {
                                File f = new File(dir, n);
                                if (!f.isFile()) continue;
                                z.putNextEntry(new ZipEntry(n));
                                try (FileInputStream in = new FileInputStream(f)) {
                                    int r;
                                    while ((r = in.read(buf)) > 0) z.write(buf, 0, r);
                                }
                                z.closeEntry();
                            }
                        }
                    }
                }
            } catch (Exception e) {
                android.util.Log.w("DSRNative", "share logs: could not make the zip", e);
                error = Strings.t("share_failed", String.valueOf(e.getMessage()));
            }
            if (toDownloads) {
                String msg = error;
                boolean ok = false;
                if (error == null && zip != null) {
                    try {
                        copyToDownloads(a, zip);
                        android.util.Log.i("DSRNative", "save logs: " + zip.getName() + " in Downloads (" + runs
                                + " runs, " + zip.length() / 1024 + " KB)");
                        msg = Strings.t("save_logs_done", zip.getName());
                        ok = true;
                    } catch (Exception e) {
                        android.util.Log.w("DSRNative", "save logs: could not write to Downloads", e);
                        msg = Strings.t("save_logs_failed", String.valueOf(e.getMessage()));
                    }
                    zip.delete();
                }
                final boolean fok = ok;
                final String fmsg = msg;
                a.runOnUiThread(() -> done.result(fok, fmsg));
                return;
            }
            final String err = error;
            final File file = zip;
            final int count = runs;
            a.runOnUiThread(() -> {
                if (err != null || file == null) {
                    done.result(false, err);
                    return;
                }
                try {
                    Uri uri = Uri.parse("content://" + AUTHORITY + "/" + file.getName());
                    Intent send = new Intent(Intent.ACTION_SEND);
                    send.setType("application/zip");
                    send.putExtra(Intent.EXTRA_STREAM, uri);
                    send.putExtra(Intent.EXTRA_SUBJECT, "DSR Native logs " + file.getName());
                    send.setClipData(ClipData.newRawUri(file.getName(), uri));
                    send.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                    Intent chooser = Intent.createChooser(send, Strings.t("share_logs"));
                    chooser.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                    a.startActivity(chooser);
                    android.util.Log.i("DSRNative", "share logs: " + file.getName() + " (" + count + " runs, "
                            + file.length() / 1024 + " KB)");
                    done.result(true, null);
                } catch (Exception e) {
                    done.result(false, Strings.t("share_failed", String.valueOf(e.getMessage())));
                }
            });
        }, "dsr-share-logs").start();
    }

    /** Copies the zip into the shared Downloads folder (MediaStore: Android 10+, no storage permission). */
    private static void copyToDownloads(Activity a, File zip) throws Exception {
        android.content.ContentResolver cr = a.getContentResolver();
        ContentValues v = new ContentValues();
        v.put(android.provider.MediaStore.MediaColumns.DISPLAY_NAME, zip.getName());
        v.put(android.provider.MediaStore.MediaColumns.MIME_TYPE, "application/zip");
        v.put(android.provider.MediaStore.MediaColumns.RELATIVE_PATH, android.os.Environment.DIRECTORY_DOWNLOADS);
        v.put(android.provider.MediaStore.MediaColumns.IS_PENDING, 1);
        Uri uri = cr.insert(android.provider.MediaStore.Downloads.EXTERNAL_CONTENT_URI, v);
        if (uri == null) throw new java.io.IOException("the Downloads folder refused the file");
        try (java.io.OutputStream out = cr.openOutputStream(uri); FileInputStream in = new FileInputStream(zip)) {
            if (out == null) throw new java.io.IOException("cannot open the file in Downloads");
            byte[] buf = new byte[1 << 16];
            int r;
            while ((r = in.read(buf)) > 0) out.write(buf, 0, r);
        } catch (Exception e) {
            cr.delete(uri, null, null);
            throw e;
        }
        ContentValues done = new ContentValues();
        done.put(android.provider.MediaStore.MediaColumns.IS_PENDING, 0);
        cr.update(uri, done, null, null);
    }

    /** Serves the zips in cache/share, read-only, to the app the player shares them with. */
    public static final class Provider extends ContentProvider {
        private File fileFor(Uri uri) throws FileNotFoundException {
            String name = uri.getLastPathSegment();
            if (name == null || name.contains("/") || name.contains("..") || !name.endsWith(".zip"))
                throw new FileNotFoundException(String.valueOf(uri));
            File f = new File(new File(getContext().getCacheDir(), "share"), name);
            if (!f.isFile()) throw new FileNotFoundException(String.valueOf(uri));
            return f;
        }

        @Override public boolean onCreate() { return true; }

        @Override public String getType(Uri uri) { return "application/zip"; }

        @Override public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
            if (mode != null && mode.contains("w")) throw new FileNotFoundException("read-only");
            return ParcelFileDescriptor.open(fileFor(uri), ParcelFileDescriptor.MODE_READ_ONLY);
        }

        @Override public Cursor query(Uri uri, String[] projection, String selection, String[] args, String sort) {
            File f;
            try {
                f = fileFor(uri);
            } catch (FileNotFoundException e) {
                return null;
            }
            String[] cols = projection != null ? projection : new String[] {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE};
            MatrixCursor c = new MatrixCursor(cols, 1);
            Object[] row = new Object[cols.length];
            for (int i = 0; i < cols.length; i++) {
                if (OpenableColumns.DISPLAY_NAME.equals(cols[i])) row[i] = f.getName();
                else if (OpenableColumns.SIZE.equals(cols[i])) row[i] = f.length();
            }
            c.addRow(row);
            return c;
        }

        @Override public Uri insert(Uri uri, ContentValues values) { return null; }

        @Override public int delete(Uri uri, String selection, String[] args) { return 0; }

        @Override public int update(Uri uri, ContentValues values, String selection, String[] args) { return 0; }
    }
}
