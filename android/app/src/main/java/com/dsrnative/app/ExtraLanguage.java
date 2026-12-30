package com.dsrnative.app;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.os.Build;
import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.zip.CRC32;

/**
 * Languages the game does not have (issue #185). The game runs in English and reads these files instead of its English
 * ones (runtime/archive_overlay.h). They are made once on the phone from the player's own game files: the app only
 * brings the translation (assets/languages/&lt;code&gt;.txt) and a font for its letters (Vazirmatn Bold, SIL Open Font License,
 * assets/fonts; Android's own fonts for letters it does not have). A file
 * languages/&lt;code&gt;.txt in the app's folder (Download/DSRNative) is used instead of the app's own translation. Made
 * again when the translation, the game files, Android's fonts (a system update) or this code change.
 */
final class ExtraLanguage {
    private ExtraLanguage() {}

    private static final String TAG = "dsr";
    /** Raise when LanguagePack or this class change what the files hold. */
    private static final int VERSION = 4;
    private static final String[] TEXTS = {"/msg/ENGLISH/item.msgbnd.dcx", "/msg/ENGLISH/menu.msgbnd.dcx"};
    /** Each font's letters table and sheets, for handheld and docked (_H) mode. */
    private static final String[] FONTS = {"/font/ENGLISH/DSFont24", "/font/ENGLISH/TalkFont24"};
    private static final String[] SIZES = {"", "_H"};

    /**
     * The folder with the files of language `code`, made if needed; "!" and the reason if that failed (the game then
     * stays English). Takes a few seconds the first time: not on the UI thread.
     */
    static String prepare(Context context, String code, String gameDir, String cacheDir) {
        final long t0 = System.nanoTime();
        final File dir = new File(cacheDir, "lang/" + code), work = new File(cacheDir, "lang/" + code + ".new");
        try {
            byte[] translation;
            final File own = new File(new File(cacheDir).getParentFile(), "languages/" + code + ".txt");
            final boolean useOwn = own.isFile() && own.length() > 0;
            try (InputStream in = useOwn ? new FileInputStream(own) : context.getAssets().open("languages/" + code + ".txt")) {
                translation = readAll(in);
            }
            Log.i(TAG, "language " + code + ": translation " + (useOwn ? own.getPath() : "of the app") + ", "
                    + translation.length + " bytes");
            final File index = new File(gameDir, "dvdbnd1.bhd5"), data = new File(gameDir, "dvdbnd1.bdt");
            CRC32 crc = new CRC32();
            crc.update(translation);
            try (InputStream in = new FileInputStream(index)) {
                crc.update(readAll(in));
            }
            final String stamp = VERSION + " " + Long.toHexString(crc.getValue()) + " " + data.length() + " "
                    + Build.FINGERPRINT;
            final File stampFile = new File(dir, "stamp");
            if (stampFile.isFile()) {
                try (InputStream in = new FileInputStream(stampFile)) {
                    if (stamp.equals(new String(readAll(in), StandardCharsets.UTF_8))) return dir.getPath();
                }
            }
            delete(work);
            build(context, new String(translation, StandardCharsets.UTF_8).replace("\uFEFF", ""), index, data, work);
            write(new File(work, "stamp"), stamp.getBytes(StandardCharsets.UTF_8));
            delete(dir);
            if (!work.renameTo(dir)) throw new IOException("cannot rename " + work);
            Log.i(TAG, "language " + code + ": files made in " + (System.nanoTime() - t0) / 1000000 + " ms");
            return dir.getPath();
        } catch (IOException | RuntimeException | OutOfMemoryError e) {
            Log.e(TAG, "language " + code, e);
            delete(work);
            return "!" + e;
        }
    }

    private static void build(Context context, String translation, File index, File data, File out) throws IOException {
        Map<String, Map<Integer, String>> texts = LanguagePack.parse(translation);
        List<String> all = new ArrayList<>();
        for (Map<Integer, String> table : texts.values())
            for (Map.Entry<Integer, String> e : table.entrySet()) {
                e.setValue(LanguagePack.display(e.getValue()));
                all.add(e.getValue());
            }
        for (String path : TEXTS) {
            byte[] packed = read(index, data, path);
            int[] count = {0};
            byte[] made = LanguagePack.patchTexts(BonfireModel.dcx(packed), texts, count);
            write(new File(out, path), LanguagePack.pack(packed, made));
            Log.i(TAG, "language: " + path + ": " + count[0] + " texts replaced");
        }
        char[] chars = LanguagePack.characters(all);
        for (String font : FONTS) {
            LanguagePack.Font f = null;
            for (String size : SIZES) {
                byte[] packedTable = read(index, data, font + size + ".ccm.dcx");
                byte[] packedSheets = read(index, data, font + size + ".tpf.dcx");
                byte[] sheets = BonfireModel.dcx(packedSheets);
                // Both sizes have the same table in the game: the letters get the same places on both.
                if (f == null) f = LanguagePack.addLetters(BonfireModel.dcx(packedTable), sheets, chars, new AndroidPen(context));
                LanguagePack.drawLetters(sheets, f);
                write(new File(out, font + size + ".tpf.dcx"), LanguagePack.pack(packedSheets, sheets));
                write(new File(out, font + size + ".ccm.dcx"), LanguagePack.pack(packedTable, f.ccm));
            }
            Log.i(TAG, "language: " + font + ": " + f.added + " letters added to sheet " + f.sheet + ", size "
                    + f.letterSize + ", baseline " + f.baseline + " of " + f.height
                    + (f.missing.isEmpty() ? "" : ", no letter for" + f.missing));
        }
    }

    /** Draws letters with the app's font, or Android's for letters it does not have. */
    private static final class AndroidPen implements LanguagePack.Pen {
        private final Paint mPaint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.SUBPIXEL_TEXT_FLAG | Paint.LINEAR_TEXT_FLAG);

        AndroidPen(Context context) {
            try {
                mPaint.setTypeface(Typeface.createFromAsset(context.getAssets(), "fonts/Vazirmatn-Bold.ttf"));
            } catch (RuntimeException e) {
                Log.w(TAG, "language: the app's font did not load, Android's is used", e);
            }
            mPaint.setColor(0xFFFFFFFF);
            mPaint.setHinting(Paint.HINTING_OFF);
            mPaint.setElegantTextHeight(true);  // the full letter shapes, not the ones flattened for menus
        }

        /** The letters with invisible joiners where a neighbour connects, so the font gives the joined form. */
        private static String text(char c) {
            LanguagePack.Shape s = LanguagePack.shapeOf(c);
            if (s == null) return String.valueOf(c);
            return (s.joinsBefore ? "\u200D" : "") + s.letters + (s.joinsAfter ? "\u200D" : "");
        }

        @Override public boolean has(char c) {
            LanguagePack.Shape s = LanguagePack.shapeOf(c);
            String t = s == null ? String.valueOf(c) : s.letters;
            for (int i = 0; i < t.length(); i++)
                if (!mPaint.hasGlyph(t.substring(i, i + 1))) return false;
            return true;
        }

        @Override public void size(float px) { mPaint.setTextSize(px); }

        @Override public float[] measure(char c) {
            String t = text(c);
            Path path = new Path();
            mPaint.getTextPath(t, 0, t.length(), 0, 0, path);
            RectF r = new RectF();
            path.computeBounds(r, true);
            return new float[] {mPaint.measureText(t), r.left, r.top, r.right, r.bottom};
        }

        @Override public void draw(byte[] alpha, int w, int h, float scale, char c, float stretch, float x,
                float baseline, float clipL, float clipT, float clipR, float clipB) {
            int l = Math.max(0, (int) Math.floor(clipL * scale)), t = Math.max(0, (int) Math.floor(clipT * scale));
            int r = Math.min(w, (int) Math.ceil(clipR * scale)), b = Math.min(h, (int) Math.ceil(clipB * scale));
            if (r <= l || b <= t) return;
            Bitmap image = Bitmap.createBitmap(r - l, b - t, Bitmap.Config.ARGB_8888);
            Canvas canvas = new Canvas(image);
            canvas.translate(-l, -t);
            canvas.scale(scale, scale);
            canvas.clipRect(clipL, clipT, clipR, clipB);
            canvas.translate(x, baseline);
            canvas.scale(stretch, 1);
            // As an outline: placed and scaled exactly, with none of the text renderer's own rounding.
            String s = text(c);
            Path path = new Path();
            mPaint.getTextPath(s, 0, s.length(), 0, 0, path);
            canvas.drawPath(path, mPaint);
            int[] px = new int[(r - l) * (b - t)];
            image.getPixels(px, 0, r - l, 0, 0, r - l, b - t);
            image.recycle();
            for (int i = 0; i < px.length; i++) {
                int at = (t + i / (r - l)) * w + l + i % (r - l), a = px[i] >>> 24;
                if (a > (alpha[at] & 0xFF)) alpha[at] = (byte) a;
            }
        }
    }

    /** One file of the game's archive, as stored. */
    private static byte[] read(File index, File data, String path) throws IOException {
        long[] where = BonfireModel.findInIndex(index, BonfireModel.hash(path));
        if (where == null) throw new IOException(path + " not in dvdbnd1");
        byte[] out = new byte[(int) where[1]];
        try (RandomAccessFile r = new RandomAccessFile(data, "r")) {
            r.seek(where[0]);
            r.readFully(out);
        }
        return out;
    }

    private static void write(File f, byte[] d) throws IOException {
        File dir = f.getParentFile();
        if (dir != null && !dir.isDirectory() && !dir.mkdirs()) throw new IOException("cannot create " + dir);
        try (FileOutputStream o = new FileOutputStream(f)) {
            o.write(d);
        }
    }

    private static byte[] readAll(InputStream in) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buf = new byte[1 << 16];
        for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
        return out.toByteArray();
    }

    private static void delete(File f) {
        File[] list = f.listFiles();
        if (list != null)
            for (File c : list) delete(c);
        f.delete();
    }
}
