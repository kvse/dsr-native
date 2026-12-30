package com.dsrnative.app;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.text.Bidi;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import java.util.zip.Deflater;

/**
 * Adds a language the game does not have to the player's own English files (issue #185): text into the .msgbnd files,
 * letters into the fonts. Only the file formats and the text layout are here (no Android classes, so it can be tested
 * on a PC); ExtraLanguage draws the letters and stores the result.
 *
 * Fonts (Switch Dark Souls Remastered, checked byte by byte against DSFont24 and TalkFont24):
 *   .ccm  version 0x10001, size, u16 line height, u16 sheet width and height (1024), u16 0x20, u16 group count, u16
 *         glyph count, u32 group offset (0x20), u32 glyph offset, u8 1, 0, sheet count, 0. A group is (first, last code,
 *         index of its first glyph), sorted by code. A glyph is 24 bytes: u0 v0 u1 v1 (floats over the sheet), s16 space
 *         before, width, advance (counted from the start, the space included), sheet.
 *   .tpf  one BC3 sheet per texture, block-linear with mip levels, 1024 x 1024 in the _H files and 684 x 684 in the
 *         others: the letter is in the alpha, the colour is white (the added letters also have a dark edge). The two sizes share the same .ccm.
 *
 * The game draws characters left to right with no joining of its own. Arabic-script text is therefore stored as it
 * looks: every letter in its joined form (Arabic Presentation Forms) and every line in display order. The game's long
 * texts have their line breaks in the text, so lines keep their order.
 */
final class LanguagePack {
    private LanguagePack() {}

    // ---- text: joining and display order ---------------------------------------------------------------

    static final int ISOLATED = 0, FINAL = 1, INITIAL = 2, MEDIAL = 3;

    /** Letter, first presentation form (isolated, final, initial, medial follow), number of forms (2 or 4). */
    private static final int[][] LETTERS = {
            {0x0621, 0xFE80, 1}, {0x0622, 0xFE81, 2}, {0x0623, 0xFE83, 2}, {0x0624, 0xFE85, 2}, {0x0625, 0xFE87, 2},
            {0x0626, 0xFE89, 4}, {0x0627, 0xFE8D, 2}, {0x0628, 0xFE8F, 4}, {0x0629, 0xFE93, 2}, {0x062A, 0xFE95, 4},
            {0x062B, 0xFE99, 4}, {0x062C, 0xFE9D, 4}, {0x062D, 0xFEA1, 4}, {0x062E, 0xFEA5, 4}, {0x062F, 0xFEA9, 2},
            {0x0630, 0xFEAB, 2}, {0x0631, 0xFEAD, 2}, {0x0632, 0xFEAF, 2}, {0x0633, 0xFEB1, 4}, {0x0634, 0xFEB5, 4},
            {0x0635, 0xFEB9, 4}, {0x0636, 0xFEBD, 4}, {0x0637, 0xFEC1, 4}, {0x0638, 0xFEC5, 4}, {0x0639, 0xFEC9, 4},
            {0x063A, 0xFECD, 4}, {0x0641, 0xFED1, 4}, {0x0642, 0xFED5, 4}, {0x0643, 0xFED9, 4}, {0x0644, 0xFEDD, 4},
            {0x0645, 0xFEE1, 4}, {0x0646, 0xFEE5, 4}, {0x0647, 0xFEE9, 4}, {0x0648, 0xFEED, 2}, {0x0649, 0xFEEF, 2},
            {0x064A, 0xFEF1, 4}, {0x067E, 0xFB56, 4}, {0x0686, 0xFB7A, 4}, {0x0698, 0xFB8A, 2}, {0x06A9, 0xFB8E, 4},
            {0x06AF, 0xFB92, 4}, {0x06C0, 0xFBA4, 2}, {0x06CC, 0xFBFC, 4}};
    /** Lam followed by one of these is one glyph: alef, its isolated form (the final one follows). */
    private static final int[][] LAM_ALEF = {{0x0622, 0xFEF5}, {0x0623, 0xFEF7}, {0x0625, 0xFEF9}, {0x0627, 0xFEFB}};
    private static final int LAM = 0x0644, ZWNJ = 0x200C, TATWEEL = 0x0640;

    /** What a character we put into the game's text looks like: the letters to draw, and which sides join. */
    static final class Shape {
        final String letters;
        final boolean joinsBefore, joinsAfter;  // to the letter before (on its right) / after (on its left)

        Shape(String letters, boolean before, boolean after) {
            this.letters = letters;
            joinsBefore = before;
            joinsAfter = after;
        }
    }

    private static int[] letter(int c) {
        for (int[] l : LETTERS)
            if (l[0] == c) return l;
        return null;
    }

    private static boolean isMark(char c) { return c >= 0x064B && c <= 0x065F || c == 0x0670; }

    /** The shape of one of our characters; null for characters that need no joining (digits, punctuation, Latin). */
    static Shape shapeOf(char c) {
        for (int[] l : LETTERS) {
            int f = c - l[1];
            if (f >= 0 && f < l[2])
                return new Shape(String.valueOf((char) l[0]), f == FINAL || f == MEDIAL, f == INITIAL || f == MEDIAL);
        }
        for (int[] a : LAM_ALEF)
            if (c == a[1] || c == a[1] + 1)
                return new Shape("" + (char) LAM + (char) a[0], c == a[1] + 1, false);
        return c == TATWEEL ? new Shape("\u0640", true, true) : null;
    }

    /** Letters in their joined forms, still in reading order. Marks and joiners are dropped. */
    static String join(String s) {
        s = s.replace("\u0647\u0654", "\u06C0");  // heh with a hamza above is one letter
        StringBuilder in = new StringBuilder();
        for (int i = 0; i < s.length(); i++)
            if (!isMark(s.charAt(i))) in.append(s.charAt(i));
        StringBuilder out = new StringBuilder();
        boolean prevJoins = false;  // the letter before connects to this one
        for (int i = 0; i < in.length(); i++) {
            char c = in.charAt(i);
            int[] l = letter(c);
            if (l == null) {
                prevJoins = c == TATWEEL;
                if (c != ZWNJ && c != 0x200D) out.append(c);
                continue;
            }
            boolean before = prevJoins && l[2] >= 2;
            if (c == LAM && i + 1 < in.length()) {
                int form = 0;
                for (int[] a : LAM_ALEF)
                    if (a[0] == in.charAt(i + 1)) form = a[1];
                if (form != 0) {
                    out.append((char) (form + (before ? 1 : 0)));
                    prevJoins = false;
                    i++;
                    continue;
                }
            }
            int[] n = i + 1 < in.length() ? letter(in.charAt(i + 1)) : null;
            boolean after = l[2] == 4 && (n != null && n[2] >= 2 || i + 1 < in.length() && in.charAt(i + 1) == TATWEEL);
            out.append((char) (l[1] + (before ? after ? MEDIAL : FINAL : after ? INITIAL : ISOLATED)));
            prevJoins = after;
        }
        return out.toString();
    }

    private static final String MIRROR = "()[]{}<>«»";

    /**
     * A right-to-left text as the game must store it. The game's own codes (<?joinName?>, %d) stay whole and count as a
     * left-to-right word, which is what they are replaced with (names, numbers).
     */
    static String display(String text) {
        String[] lines = text.split("\n", -1);
        for (int i = 0; i < lines.length; i++) lines[i] = displayLine(lines[i]);
        return String.join("\n", lines);
    }

    private static String displayLine(String line) {
        List<String> codes = new ArrayList<>();
        StringBuilder plain = new StringBuilder();
        for (int i = 0; i < line.length(); i++) {
            int end = codeEnd(line, i);
            if (end > i) {
                plain.append((char) (0xE000 + codes.size()));
                codes.add(line.substring(i, end));
                i = end - 1;
            } else {
                plain.append(line.charAt(i));
            }
        }
        String s = join(plain.toString());
        if (s.isEmpty()) return "";
        Bidi bidi = new Bidi(s, Bidi.DIRECTION_RIGHT_TO_LEFT);
        int runs = bidi.getRunCount();
        byte[] levels = new byte[runs];
        String[] parts = new String[runs];
        for (int r = 0; r < runs; r++) {
            levels[r] = (byte) bidi.getRunLevel(r);
            String p = s.substring(bidi.getRunStart(r), bidi.getRunLimit(r));
            if ((levels[r] & 1) != 0) {
                StringBuilder b = new StringBuilder(p).reverse();
                for (int i = 0; i < b.length(); i++) {
                    int m = MIRROR.indexOf(b.charAt(i));
                    if (m >= 0) b.setCharAt(i, MIRROR.charAt(m ^ 1));
                }
                p = b.toString();
            }
            parts[r] = p;
        }
        Bidi.reorderVisually(levels, 0, parts, 0, runs);
        StringBuilder out = new StringBuilder();
        for (String p : parts)
            for (int i = 0; i < p.length(); i++) {
                char c = p.charAt(i);
                if (c >= 0xE000 && c < 0xE000 + codes.size()) out.append(codes.get(c - 0xE000));
                else out.append(c);
            }
        return out.toString();
    }

    /** End of the game code that starts at i ("<?...?>", "%d", "%02d"), or i if none does. */
    private static int codeEnd(String s, int i) {
        if (s.startsWith("<?", i)) {
            int e = s.indexOf("?>", i);
            return e < 0 ? i : e + 2;
        }
        if (s.charAt(i) != '%') return i;
        int e = i + 1;
        while (e < s.length() && (Character.isDigit(s.charAt(e)) || s.charAt(e) == '.')) e++;
        return e < s.length() && "dsuxfcl".indexOf(s.charAt(e)) >= 0 ? e + 1 : i;
    }

    /** The characters of these texts that the drawn letters must cover: ours, and what a font lacks. */
    static char[] characters(Iterable<String> texts) {
        TreeMap<Character, Boolean> set = new TreeMap<>();
        for (String t : texts)
            for (int i = 0; i < t.length(); i++) {
                int end = codeEnd(t, i);
                if (end > i) i = end - 1;
                else if (t.charAt(i) >= ' ') set.put(t.charAt(i), true);
            }
        char[] out = new char[set.size()];
        int n = 0;
        for (char c : set.keySet()) out[n++] = c;
        return out;
    }

    /**
     * A translation: lines "[Menu_others_.fmg]" name the game's text table, "130001 text" the entry ("\n" = line
     * break), "#" a comment. Table -> entry -> text in reading order.
     */
    static Map<String, Map<Integer, String>> parse(String file) throws IOException {
        Map<String, Map<Integer, String>> out = new LinkedHashMap<>();
        Map<Integer, String> cur = null;
        int n = 0;
        for (String raw : file.split("\r?\n")) {
            n++;
            String l = raw.trim();
            if (l.isEmpty() || l.startsWith("#")) continue;
            if (l.startsWith("[") && l.endsWith("]")) {
                String name = l.substring(1, l.length() - 1);
                cur = out.get(name);
                if (cur == null) out.put(name, cur = new HashMap<>());
                continue;
            }
            int sp = l.indexOf(' ');
            try {
                if (cur == null || sp < 0) throw new NumberFormatException();
                cur.put(Integer.parseInt(l.substring(0, sp)), l.substring(sp + 1).trim().replace("\\n", "\n"));
            } catch (NumberFormatException e) {
                throw new IOException("translation line " + n + " is not \"number text\"");
            }
        }
        return out;
    }

    // ---- text files ------------------------------------------------------------------------------------

    /** Puts `texts` (table -> entry -> text as the game stores it) into an inflated .msgbnd. `count[0]` += replaced. */
    static byte[] patchTexts(byte[] bnd, Map<String, Map<Integer, String>> texts, int[] count) throws IOException {
        if (bnd.length < 0x20 || bnd[0] != 'B' || bnd[1] != 'N' || bnd[2] != 'D' || bnd[3] != '3')
            throw new IOException("not BND3");
        final int n = u32(bnd, 0x10);
        if (n <= 0 || n > 10000 || 0x20 + n * 0x1C > bnd.length) throw new IOException("BND3 file count");
        Integer[] order = new Integer[n];
        for (int i = 0; i < n; i++) order[i] = i;
        Arrays.sort(order, (a, b) -> Integer.compare(u32(bnd, 0x28 + a * 0x1C), u32(bnd, 0x28 + b * 0x1C)));
        int first = u32(bnd, 0x28 + order[0] * 0x1C);
        if (first < 0x20 + n * 0x1C || first > bnd.length) throw new IOException("BND3 layout");
        byte[] head = Arrays.copyOf(bnd, first);
        ByteArrayOutputStream body = new ByteArrayOutputStream(bnd.length);
        for (int i : order) {
            int e = 0x20 + i * 0x1C, size = u32(bnd, e + 4), off = u32(bnd, e + 8), no = u32(bnd, e + 0x14);
            if (size < 0 || off < 0 || size > bnd.length - off || u32(bnd, e + 0x18) != size)
                throw new IOException("BND3 entry");
            byte[] f = Arrays.copyOfRange(bnd, off, off + size);
            int ne = no;
            while (ne < bnd.length && bnd[ne] != 0) ne++;
            String name = new String(bnd, no, ne - no, StandardCharsets.ISO_8859_1);
            name = name.substring(Math.max(name.lastIndexOf('\\'), name.lastIndexOf('/')) + 1);
            Map<Integer, String> t = texts.get(name);  // the update's copies carry the same name: both are replaced
            if (t != null) f = patchTable(f, t, count);
            while ((first + body.size()) % 16 != 0) body.write(0);
            w32(head, e + 4, f.length);
            w32(head, e + 8, first + body.size());
            w32(head, e + 0x18, f.length);
            body.write(f, 0, f.length);
        }
        byte[] out = Arrays.copyOf(head, first + body.size());
        System.arraycopy(body.toByteArray(), 0, out, first, body.size());
        return out;
    }

    /** One text table (FMG): entries that exist and have a text are replaced. */
    static byte[] patchTable(byte[] b, Map<Integer, String> texts, int[] count) throws IOException {
        if (b.length < 0x1C || u32(b, 4) != b.length) throw new IOException("text table size");
        int groups = u32(b, 0x0C), strings = u32(b, 0x10), offsets = u32(b, 0x14);
        if (groups < 0 || strings < 0 || offsets < 0 || (long) offsets + 4L * strings > b.length
                || 0x1C + 12L * groups > offsets) throw new IOException("text table layout");
        byte[][] text = new byte[strings][];
        for (int i = 0; i < strings; i++) {
            int o = u32(b, offsets + 4 * i);
            if (o == 0) continue;
            int e = o;
            while (e + 1 < b.length && (b[e] != 0 || b[e + 1] != 0)) e += 2;
            if (o < 0 || e + 1 >= b.length) throw new IOException("text table entry");
            text[i] = Arrays.copyOfRange(b, o, e + 2);
        }
        for (int g = 0; g < groups; g++) {
            int index = u32(b, 0x1C + g * 12), from = u32(b, 0x20 + g * 12), to = u32(b, 0x24 + g * 12);
            for (int id = from; id <= to; id++) {
                String s = texts.get(id);
                int i = index + id - from;
                if (s == null || i < 0 || i >= strings || text[i] == null || text[i].length <= 2) continue;
                text[i] = (s + "\0").getBytes(StandardCharsets.UTF_16LE);
                count[0]++;
            }
        }
        int start = offsets + 4 * strings, size = start;
        for (byte[] t : text) size += t == null ? 0 : t.length;
        byte[] out = Arrays.copyOf(Arrays.copyOf(b, start), (size + 3) / 4 * 4);
        int at = start;
        for (int i = 0; i < strings; i++) {
            w32(out, offsets + 4 * i, text[i] == null ? 0 : at);
            if (text[i] == null) continue;
            System.arraycopy(text[i], 0, out, at, text[i].length);
            at += text[i].length;
        }
        w32(out, 4, out.length);
        return out;
    }

    // ---- fonts -----------------------------------------------------------------------------------------

    /** Draws characters. Sizes are in sheet pixels of the 1024 sheet. */
    interface Pen {
        /** Sets the letter size; false if this pen cannot draw c at all. */
        boolean has(char c);
        void size(float px);
        /** {advance, ink left, ink top, ink right, ink bottom} from the start of the letter on the baseline (y down). */
        float[] measure(char c);
        /**
         * Draws c into an alpha image (w * h bytes) scaled by `scale`, stretched by `stretch` in x around its start,
         * with its start at (x, baseline) in sheet pixels, only inside [clipL, clipR) x [clipT, clipB).
         */
        void draw(byte[] alpha, int w, int h, float scale, char c, float stretch, float x, float baseline,
                float clipL, float clipT, float clipR, float clipB);
    }

    /**
     * The dark edge around the added letters, for busy backgrounds: its width in pixels of the 1024 sheet, and how
     * dark it is. The game's shader uses the sheet's colour (its button icons are coloured), so the edge is black in
     * the colour and part of the alpha. Letters keep 3 pixels between their ink and the next cell: 2 stay inside.
     */
    static final float EDGE = 2, EDGE_ALPHA = 0.75f;

    private static final class Placed {
        char c;
        int x, y, pre, w, adv;     // cell on the sheet, metrics
        float originX, stretch;    // where the letter starts inside the cell
        boolean joinL, joinR;
    }

    /** What was added to a font: the new .ccm and how to draw the letters onto either size of the sheets. */
    static final class Font {
        byte[] ccm;
        String missing = "";  // characters of the translation that neither the game's font nor the pen has
        int sheet, added, baseline, height;
        float letterSize;
        private final List<Placed> cells = new ArrayList<>();
        private Pen pen;
    }

    /** `sheets`: the inflated .tpf that belongs to this .ccm (either size), to find the baseline and the free space. */
    static Font addLetters(byte[] ccm, byte[] sheets, char[] chars, Pen pen) throws IOException {
        if (ccm.length < 0x20 || u32(ccm, 0) != 0x10001 || u32(ccm, 4) != ccm.length) throw new IOException("not a font");
        int sheetW = u16(ccm, 0x0A), sheetH = u16(ccm, 0x0C), groups = u16(ccm, 0x10), glyphs = u16(ccm, 0x12);
        int go = u32(ccm, 0x14), gl = u32(ccm, 0x18);
        if (go != 0x20 || gl != go + 12 * groups || ccm.length != gl + 24 * glyphs) throw new IOException("font layout");
        TreeMap<Integer, int[]> map = new TreeMap<>();  // first code -> {last, glyph}
        for (int g = 0; g < groups; g++)
            map.put(u32(ccm, go + g * 12), new int[] {u32(ccm, go + g * 12 + 4), u32(ccm, go + g * 12 + 8)});

        Font f = new Font();
        f.pen = pen;
        int H = glyphOf(map, 'H');
        if (H < 0) throw new IOException("font has no H");
        int top = Math.round(getF(ccm, gl + H * 24 + 4) * sheetH);
        f.height = Math.round(getF(ccm, gl + H * 24 + 12) * sheetH) - top;
        // Baseline and height of the capitals, from the H as drawn.
        Sheet hs = new Sheet(sheets, u16(ccm, gl + H * 24 + 22));
        int hl = Math.round(getF(ccm, gl + H * 24) * hs.w), hr = Math.round(getF(ccm, gl + H * 24 + 8) * hs.w);
        int ht = Math.round(getF(ccm, gl + H * 24 + 4) * hs.h), hb = Math.round(getF(ccm, gl + H * 24 + 12) * hs.h);
        int inkT = Integer.MAX_VALUE, inkB = -1;
        byte[] a = hs.alpha();
        for (int y = ht; y < hb; y++)
            for (int x = hl; x < hr; x++)
                if ((a[y * hs.stride + x] & 0xFF) >= 128) {
                    inkT = Math.min(inkT, y);
                    inkB = Math.max(inkB, y + 1);
                }
        if (inkB < 0) throw new IOException("the font's H is empty");
        float toCell = (float) sheetH / hs.h;
        float cap = (inkB - inkT) * toCell;
        f.baseline = Math.round((inkB - ht) * toCell);

        List<Character> add = new ArrayList<>();
        StringBuilder missing = new StringBuilder();
        for (char c : chars) {
            if (glyphOf(map, c) >= 0) continue;
            if (pen.has(c)) add.add(c);
            else missing.append(String.format(" U+%04X", (int) c));
        }
        f.missing = missing.toString();
        if (add.isEmpty()) {
            f.ccm = ccm.clone();
            return f;
        }
        // Size: letters as tall as the capitals, smaller if the deepest or tallest letter would leave the line. The
        // baseline may move up by a sixth of the capitals: Arabic letters go deeper below it than Latin ones.
        pen.size(100);
        float up = 0, down = 0, alef = 0;
        for (char c : add) {
            float[] m = pen.measure(c);
            up = Math.max(up, -m[2]);
            down = Math.max(down, m[4]);
            if (c == 0xFE8D || c == 0xFE8E) alef = Math.max(alef, -m[2]);
        }
        if (alef <= 0) alef = up;
        float size = 100 * cap * 1.05f / alef;
        size = Math.min(size, 100 * (f.height - 2) / (up + down));
        f.letterSize = size;
        f.baseline = Math.min(f.baseline, (int) Math.floor(f.height - 1 - down * size / 100));
        f.baseline = Math.max(f.baseline, (int) Math.ceil(up * size / 100 + 1));
        pen.size(size);

        // Free space: below the last letters of the last sheet that has room (the icon sheet is not a letter sheet).
        // Rows can sit closer than letters in a row: no letter has ink in the first and last pixel row of its cell.
        int gap = 4, rowGap = 2, count = add.size();
        int[] used = new int[sheetsOf(sheets)];
        for (int i = 0; i < glyphs; i++) {
            int s = u16(ccm, gl + i * 24 + 22);
            if (s < used.length) used[s] = Math.max(used[s], Math.round(getF(ccm, gl + i * 24 + 12) * sheetH));
        }
        for (char c : add) f.cells.add(cell(c, pen));
        boolean placed = false;
        for (int s = used.length - 1; s >= 0 && !placed; s--) {
            if (nameOf(sheets, s).contains("_1000")) continue;  // button icons: the app recognises this sheet's content
            int x = gap, y = used[s] + gap + 4;  // clear of the last row's compression blocks at either size
            placed = true;
            for (Placed p : f.cells) {
                if (x + p.w + gap > sheetW) {
                    x = gap;
                    y += f.height + rowGap;
                }
                if (y + f.height + rowGap > sheetH) {
                    placed = false;
                    break;
                }
                p.x = x;
                p.y = y;
                x += p.w + gap;
            }
            if (placed && !new Sheet(sheets, s).empty(used[s] + 3, sheetH)) placed = false;
            if (placed) f.sheet = s;
        }
        if (!placed) throw new IOException("no free space on the font's sheets for " + count + " letters");

        // New glyphs at the end of the list; one group per run of codes.
        List<int[]> all = new ArrayList<>();
        for (Map.Entry<Integer, int[]> g : map.entrySet())
            all.add(new int[] {g.getKey(), g.getValue()[0], g.getValue()[1]});
        for (int i = 0; i < count; i++) {
            int c = f.cells.get(i).c;
            int[] last = i > 0 ? all.get(all.size() - 1) : null;
            if (last != null && last[1] == c - 1 && last[2] + last[1] - last[0] == glyphs + i - 1) last[1] = c;
            else all.add(new int[] {c, c, glyphs + i});
        }
        all.sort((p, q) -> Integer.compare(p[0], q[0]));
        if (all.size() > 0xFFFF || glyphs + count > 0xFFFF) throw new IOException("font too large");
        int ngl = go + 12 * all.size();
        byte[] out = new byte[ngl + 24 * (glyphs + count)];
        System.arraycopy(ccm, 0, out, 0, go);
        w32(out, 4, out.length);
        w16(out, 0x10, all.size());
        w16(out, 0x12, glyphs + count);
        w32(out, 0x18, ngl);
        for (int i = 0; i < all.size(); i++)
            for (int k = 0; k < 3; k++) w32(out, go + i * 12 + k * 4, all.get(i)[k]);
        System.arraycopy(ccm, gl, out, ngl, 24 * glyphs);
        for (int i = 0; i < count; i++) {
            Placed p = f.cells.get(i);
            int at = ngl + 24 * (glyphs + i);
            w32(out, at, Float.floatToIntBits((float) p.x / sheetW));
            w32(out, at + 4, Float.floatToIntBits((float) p.y / sheetH));
            w32(out, at + 8, Float.floatToIntBits((float) (p.x + p.w) / sheetW));
            w32(out, at + 12, Float.floatToIntBits((float) (p.y + f.height) / sheetH));
            w16(out, at + 16, p.pre);
            w16(out, at + 18, p.w);
            w16(out, at + 20, p.adv);
            w16(out, at + 22, f.sheet);
        }
        f.ccm = out;
        f.added = count;
        return f;
    }

    /**
     * The cell of a letter. Letters touch where they join, so there the cell ends exactly at the letter's own edge and a
     * whole number of pixels wide (the letter is stretched by less than a pixel). At a free edge the cell holds all of
     * the ink. No space before is negative (none of the game's is): ink left of the start moves the letter right.
     */
    private static Placed cell(char c, Pen pen) {
        Shape s = shapeOf(c);
        Placed p = new Placed();
        p.c = c;
        p.joinR = s != null && s.joinsBefore;
        p.joinL = s != null && s.joinsAfter;
        float[] m = pen.measure(c);
        int adv = Math.max(1, Math.round(m[0]));
        p.stretch = m[0] > 0 ? adv / m[0] : 1;
        float inkL = m[1] * p.stretch, inkR = m[3] * p.stretch;
        int left = p.joinL ? 0 : Math.max(0, (int) Math.ceil(-inkL + EDGE));
        int right = p.joinR ? 0 : Math.max(0, (int) Math.ceil(inkR - adv + EDGE));
        p.pre = 0;
        p.originX = left;
        p.w = left + adv + right;
        p.adv = left + adv;
        return p;
    }

    /** Draws the added letters onto the sheets of an inflated .tpf (1024 or 684), in place, every mip level. */
    static void drawLetters(byte[] tpf, Font f) throws IOException {
        if (f.added == 0) return;
        Sheet s = new Sheet(tpf, f.sheet);
        byte[] plane = new byte[s.w * s.h];
        float k = s.w / 1024f;
        for (Placed p : f.cells)
            // Joined edges run a little into the gap: the neighbour's pixels are read there when the text is scaled.
            f.pen.draw(plane, s.w, s.h, k, p.c, p.stretch, p.x + p.originX, p.y + f.baseline,
                    p.joinL ? p.x - 2 : p.x, p.y, p.joinR ? p.x + p.w + 2 : p.x + p.w, p.y + f.height);
        byte[] edge = edge(plane, s.w, s.h, EDGE * k);
        for (int m = 0; m < s.levels; m++) s.add(m, plane, edge);
    }

    /** The letters grown by r pixels, with a soft rim, at EDGE_ALPHA. */
    private static byte[] edge(byte[] ink, int w, int h, float r) {
        final int n = (int) Math.ceil(r);
        final float[] near = new float[(2 * n + 1) * (2 * n + 1)];
        for (int y = -n; y <= n; y++)
            for (int x = -n; x <= n; x++)
                near[(y + n) * (2 * n + 1) + x + n] =
                        EDGE_ALPHA * (float) Math.max(0, Math.min(1, r + 0.5 - Math.sqrt(x * x + y * y)));
        byte[] out = new byte[w * h];
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                final int v = ink[y * w + x] & 0xFF;
                if (v == 0) continue;
                for (int j = Math.max(-n, -y); j <= n && y + j < h; j++)
                    for (int i = Math.max(-n, -x); i <= n && x + i < w; i++) {
                        final int e = Math.round(v * near[(j + n) * (2 * n + 1) + i + n]), at = (y + j) * w + x + i;
                        if (e > (out[at] & 0xFF)) out[at] = (byte) e;
                    }
            }
        return out;
    }

    private static int glyphOf(TreeMap<Integer, int[]> map, int c) {
        Map.Entry<Integer, int[]> e = map.floorEntry(c);
        return e != null && c <= e.getValue()[0] ? e.getValue()[1] + c - e.getKey() : -1;
    }

    static int sheetsOf(byte[] tpf) throws IOException {
        if (tpf.length < 16 || tpf[0] != 'T' || tpf[1] != 'P' || tpf[2] != 'F') throw new IOException("not TPF");
        return u32(tpf, 8);
    }

    private static String nameOf(byte[] tpf, int index) {
        int o = u32(tpf, 0x1C + index * 0x14), e = o;
        while (e >= 0 && e < tpf.length && tpf[e] != 0) e++;
        return o < 0 || o >= tpf.length ? "" : new String(tpf, o, e - o, StandardCharsets.ISO_8859_1);
    }

    /** One BC3 sheet of a .tpf: "DFvN", a texture block (size, mip offsets) and a data block. */
    static final class Sheet {
        final byte[] d;
        final int w, h, stride, levels, data;
        private final int[] at;

        Sheet(byte[] tpf, int index) throws IOException {
            d = tpf;
            if (index >= sheetsOf(tpf)) throw new IOException("sheet " + index + " missing");
            int o = u32(tpf, 0x10 + index * 0x14), size = u32(tpf, 0x14 + index * 0x14);
            if (o < 0 || size < 0x200 || size > tpf.length - o || u32(tpf, o) != 0x4E764644)
                throw new IOException("not a Switch texture");
            w = u32(tpf, o + 0x40);
            h = u32(tpf, o + 0x44);
            levels = u32(tpf, o + 0x54);
            int bytes = u32(tpf, o + 0x34);
            if (u32(tpf, o + 0x50) != 0x44 || w != h || w < 64 || w > 4096 || levels < 1 || levels > 15
                    || u32(tpf, o + 0xAC) != 0x4E764248 || u32(tpf, o + 0xB4) != bytes)
                throw new IOException("sheet format");
            data = o + 0xAC + u32(tpf, o + 0xBC);
            if (data < o || bytes < 0 || bytes > o + size - data) throw new IOException("sheet size");
            at = new int[levels];
            for (int m = 1; m < levels; m++) at[m] = u32(tpf, o + 0x5C + 4 * m);
            stride = (w + 3) / 4 * 4;
        }

        private int blocks(int m) { return (Math.max(1, w >> m) + 3) / 4; }

        /** Byte position of block (x, y) of level m: 512-byte tiles, 16 tiles high, less on small levels. */
        private int block(int m, int x, int y) {
            int n = blocks(m), high = 16;
            while (high > 1 && n <= high / 2 * 8) high /= 2;
            int across = (n * 16 + 63) / 64, bx = x * 16, tile = y / 8, yi = y % 8, xi = bx % 64;
            return data + at[m] + (tile / high * across + bx / 64) * 512 * high + tile % high * 512 + xi / 32 * 256
                    + yi / 2 * 64 + xi % 32 / 16 * 32 + yi % 2 * 16;
        }

        /** Alpha of level 0, `stride` wide. */
        byte[] alpha() throws IOException {
            byte[] out = new byte[stride * stride];
            int[] p = new int[16];
            for (int y = 0; y < stride / 4; y++)
                for (int x = 0; x < stride / 4; x++) {
                    decode(block(0, x, y), p);
                    for (int i = 0; i < 16; i++) out[(y * 4 + i / 4) * stride + x * 4 + i % 4] = (byte) p[i];
                }
            return out;
        }

        /** No ink between these rows (in rows of the 1024 sheet). */
        boolean empty(int from, int to) throws IOException {
            byte[] a = alpha();
            for (int y = from * h / 1024 + 1; y < Math.min(h, to * h / 1024); y++)
                for (int x = 0; x < w; x++)
                    if ((a[y * stride + x] & 0xFF) > 8) return false;
            return true;
        }

        private void decode(int b, int[] out) {
            int a0 = d[b] & 0xFF, a1 = d[b + 1] & 0xFF;
            long bits = 0;
            for (int i = 0; i < 6; i++) bits |= (long) (d[b + 2 + i] & 0xFF) << 8 * i;
            for (int i = 0; i < 16; i++, bits >>= 3) out[i] = level(a0, a1, (int) (bits & 7));
        }

        private static int level(int a0, int a1, int i) {
            if (i < 2) return i == 0 ? a0 : a1;
            if (a0 > a1) return ((8 - i) * a0 + (i - 1) * a1) / 7;
            return i == 6 ? 0 : i == 7 ? 255 : ((6 - i) * a0 + (i - 1) * a1) / 5;
        }

        /**
         * Lays letters (white) and their dark edge, images of level 0's size, over level m: blocks they do not touch
         * keep their bytes. What was there stays white.
         */
        void add(int m, byte[] plane, byte[] edge) {
            int lw = Math.max(1, w >> m), n = blocks(m);
            int[] img = m == 0 ? null : shrink(plane, w, lw), rim = m == 0 ? null : shrink(edge, w, lw);
            int[] old = new int[16], px = new int[16], grey = new int[16];
            for (int by = 0; by < n; by++)
                for (int bx = 0; bx < n; bx++) {
                    boolean any = false;
                    for (int i = 0; i < 16; i++) {
                        int x = bx * 4 + i % 4, y = by * 4 + i / 4;
                        final boolean in = x < lw && y < lw;
                        px[i] = !in ? 0 : m == 0 ? plane[y * w + x] & 0xFF : img[y * lw + x];
                        grey[i] = !in ? 0 : m == 0 ? edge[y * w + x] & 0xFF : rim[y * lw + x];  // the edge's alpha here
                        any |= px[i] != 0 || grey[i] != 0;
                    }
                    if (!any) continue;
                    int b = block(m, bx, by);
                    decode(b, old);
                    for (int i = 0; i < 16; i++) {
                        final int ink = Math.max(px[i], old[i]);  // white over black: ink + edge behind it
                        px[i] = Math.min(255, ink + Math.round((255 - ink) * grey[i] / 255f));
                        grey[i] = px[i] == 0 ? -1 : Math.round(255f * ink / px[i]);
                    }
                    encode(b, px);
                    colour(b, grey);
                }
        }

        private void encode(int b, int[] px) {
            int hi = 0, lo = 255;
            for (int v : px) {
                hi = Math.max(hi, v);
                lo = Math.min(lo, v);
            }
            long bits = 0;
            if (hi > lo)
                for (int i = 15; i >= 0; i--) {
                    int best = 0, err = 999;
                    for (int k = 0; k < 8; k++) {
                        int e = Math.abs(level(hi, lo, k) - px[i]);
                        if (e < err) {
                            err = e;
                            best = k;
                        }
                    }
                    bits = bits << 3 | best;
                }
            d[b] = (byte) hi;
            d[b + 1] = (byte) lo;
            for (int i = 0; i < 6; i++) d[b + 2 + i] = (byte) (bits >> 8 * i);
        }

        /** The block's colour: greys between the darkest and the lightest visible pixel (-1: not visible). */
        private void colour(int b, int[] grey) {
            int hi = 0, lo = 255;
            for (int g : grey)
                if (g >= 0) {
                    hi = Math.max(hi, g);
                    lo = Math.min(lo, g);
                }
            if (lo > hi) lo = hi = 0;
            final int c0 = grey565(hi), c1 = grey565(lo);
            int bits = 0;
            if (c0 > c1) {
                final int[] order = {0, 2, 3, 1};  // BC3 colour codes from the first end to the second
                for (int i = 15; i >= 0; i--) {
                    final int k = grey[i] < 0 ? 3 : Math.round(3f * (hi - grey[i]) / (hi - lo));
                    bits = bits << 2 | order[k];
                }
            }
            w16(d, b + 8, c0);
            w16(d, b + 10, c1);
            w32(d, b + 12, bits);
        }

        private static int grey565(int g) {
            final int five = Math.round(g * 31 / 255f), six = Math.round(g * 63 / 255f);
            return five << 11 | six << 5 | five;
        }

        /** Area average of a w x w image down to n x n (684 does not halve evenly). */
        private static int[] shrink(byte[] src, int w, int n) {
            int[] out = new int[n * n];
            float k = (float) w / n;
            float[] row = new float[n * w];
            for (int y = 0; y < w; y++)
                for (int x = 0; x < n; x++) {
                    float a = x * k, b = a + k, sum = 0;
                    for (int i = (int) a; i < b && i < w; i++)
                        sum += (src[y * w + i] & 0xFF) * (Math.min(b, i + 1) - Math.max(a, i));
                    row[y * n + x] = sum / k;
                }
            for (int y = 0; y < n; y++)
                for (int x = 0; x < n; x++) {
                    float a = y * k, b = a + k, sum = 0;
                    for (int i = (int) a; i < b && i < w; i++)
                        sum += row[i * n + x] * (Math.min(b, i + 1) - Math.max(a, i));
                    out[y * n + x] = Math.round(sum / k);
                }
            return out;
        }
    }

    // ---- DCX -------------------------------------------------------------------------------------------

    /** Packs `raw` the way the game's file `original` is packed (zlib): its header with the new sizes. */
    static byte[] pack(byte[] original, byte[] raw) throws IOException {
        if (original.length < 0x4C || original[0] != 'D' || original[1] != 'C' || original[2] != 'X')
            throw new IOException("not DCX");
        int start = 0x44 + be32(original, 0x48);
        if (start < 0x4C || start > original.length) throw new IOException("DCX header");
        Deflater z = new Deflater(1);
        ByteArrayOutputStream out = new ByteArrayOutputStream(raw.length / 3 + 1024);
        try {
            z.setInput(raw);
            z.finish();
            out.write(original, 0, start);
            byte[] buf = new byte[1 << 16];
            while (!z.finished()) out.write(buf, 0, z.deflate(buf));
        } finally {
            z.end();
        }
        byte[] d = out.toByteArray();
        wbe32(d, 0x1C, raw.length);
        wbe32(d, 0x20, d.length - start);
        return d;
    }

    static int u16(byte[] d, int o) { return (d[o] & 0xFF) | (d[o + 1] & 0xFF) << 8; }
    static int u32(byte[] d, int o) { return u16(d, o) | u16(d, o + 2) << 16; }
    private static float getF(byte[] d, int o) { return Float.intBitsToFloat(u32(d, o)); }
    private static int be32(byte[] d, int o) { return Integer.reverseBytes(u32(d, o)); }
    private static void wbe32(byte[] d, int o, int v) { w32(d, o, Integer.reverseBytes(v)); }
    private static void w16(byte[] d, int o, int v) {
        d[o] = (byte) v;
        d[o + 1] = (byte) (v >> 8);
    }
    private static void w32(byte[] d, int o, int v) {
        w16(d, o, v);
        w16(d, o + 2, v >> 16);
    }
}
