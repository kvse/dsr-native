package com.dsrnative.app;
import android.app.Activity;
import android.os.*;
import android.view.*;
import java.util.*;
public final class T extends Activity {
    final Handler h = new Handler(Looper.getMainLooper());
    final TreeMap<Integer, float[]> fingers = new TreeMap<>();
    long downAt; int failed;
    View view() { try { java.lang.reflect.Field f = TouchControls.class.getDeclaredField("sView"); f.setAccessible(true); return (View) f.get(null); } catch (Exception e) { throw new RuntimeException(e); } }
    void send(int action, int id) {
        int n = fingers.size(), i = 0, index = 0;
        MotionEvent.PointerProperties[] p = new MotionEvent.PointerProperties[n]; MotionEvent.PointerCoords[] c = new MotionEvent.PointerCoords[n];
        for (Map.Entry<Integer, float[]> e : fingers.entrySet()) {
            p[i] = new MotionEvent.PointerProperties(); p[i].id = e.getKey(); p[i].toolType = MotionEvent.TOOL_TYPE_FINGER;
            c[i] = new MotionEvent.PointerCoords(); c[i].x = e.getValue()[0]; c[i].y = e.getValue()[1]; c[i].pressure = c[i].size = 1;
            if (e.getKey() == id) index = i; i++;
        }
        long now = SystemClock.uptimeMillis(); if (action == 0) downAt = now;
        MotionEvent e = MotionEvent.obtain(downAt, now, action | (action == 5 || action == 6 ? index << 8 : 0), n, p, c, 0, 0, 1, 1, 0, 0, InputDevice.SOURCE_TOUCHSCREEN, 0);
        view().dispatchTouchEvent(e); e.recycle();
    }
    // Steps: "time d|m|u id x y;..." in ms and pixels; "time menu" = the settings menu opens.
    void step(String s) {
        String[] a = s.trim().split(" ");
        if (a[1].equals("menu")) { TouchControls.releaseForMenu(); fingers.clear(); return; }
        int id = Integer.parseInt(a[2]);
        if (a[1].equals("u")) { send(fingers.size() > 1 ? 6 : 1, id); fingers.remove(id); return; }
        fingers.put(id, new float[] {Float.parseFloat(a[3]), Float.parseFloat(a[4])});
        send(a[1].equals("m") ? 2 : fingers.size() > 1 ? 5 : 0, id);
    }
    int at = 1500;
    void run(String name, boolean on, String steps, String want, String extra) {
        h.postDelayed(() -> { TouchControls.setTapAttack(on); Fake.out.setLength(0); Fake.maxR = 0; Fake.at = SystemClock.uptimeMillis(); }, at);
        int last = 0;
        for (String s : steps.split(";")) { int t = Integer.parseInt(s.trim().split(" ")[0]); last = Math.max(last, t); h.postDelayed(() -> step(s), at + t); }
        final float[] mid = new float[1];
        h.postDelayed(() -> mid[0] = Fake.lx, at + 250);
        at += last + 1200;
        h.postDelayed(() -> {
            String got = Fake.out.toString().replaceAll("@[0-9]+", "").trim();
            boolean ok = got.equals(want) && (!extra.contains("camera") || Fake.maxR > 0.3f) && (!extra.contains("walk") || mid[0] > 0.9f);
            if (!ok) failed++;
            android.util.Log.i("CTEST", (ok ? "ok " : "FAILED ") + name + ": " + Fake.out + "(wanted " + want + ") camera " + Fake.maxR + " walk " + mid[0]);
        }, at - 100);
    }
    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        TouchControls.applySettings(this, true, 0.7f, 1f);
        String tap = "0 d 0 1500 480;60 u 0", two = tap + ";150 d 0 1510 490;210 u 0";
        run("off, one tap", false, tap, "", "");
        run("off, two taps", false, two, "", "");
        run("one tap", true, tap, "R up", "");
        run("two taps", true, two, "ZR up", "");
        run("three slow taps", true, tap + ";450 d 0 1500 480;510 u 0;900 d 0 1500 480;960 u 0", "R up R up R up", "");
        run("camera swipe", true, "0 d 0 1500 480;16 m 0 1560 480;32 m 0 1640 480;48 m 0 1740 480;64 m 0 1840 480;80 u 0", "", "camera");
        run("tap, then camera", true, tap + ";140 d 0 1500 480;156 m 0 1560 480;172 m 0 1640 480;188 m 0 1740 480;260 u 0", "R up", "camera");
        run("walking and one tap", true, "0 d 0 400 700;30 m 0 700 700;150 d 1 1500 480;210 u 1;700 u 0", "R up", "walk");
        run("walking and two taps", true, "0 d 0 400 700;30 m 0 700 700;100 d 1 1500 480;160 u 1;260 d 1 1500 480;320 u 1;900 u 0", "ZR up", "walk");
        run("on the A button", true, "0 d 0 " + (0) + " 0;1 u 0", "", "");
        h.postDelayed(() -> { android.graphics.Point p = new android.graphics.Point(view().getWidth(), view().getHeight()); android.util.Log.i("CTEST", "view " + p); }, 500);
        // Buttons are looked up in the view itself, so this holds on any screen.
        h.postDelayed(() -> {
            float[] a = button("A");
            run2(a);
        }, at);
    }
    float[] button(String l) {
        try {
            java.lang.reflect.Field f = TouchControls.class.getDeclaredField("mButtons"); f.setAccessible(true);
            for (Object o : (List<?>) f.get(view())) {
                java.lang.reflect.Field n = o.getClass().getDeclaredField("label"), x = o.getClass().getDeclaredField("cx"), y = o.getClass().getDeclaredField("cy"), w = o.getClass().getDeclaredField("w");
                n.setAccessible(true); x.setAccessible(true); y.setAccessible(true); w.setAccessible(true);
                if (l.equals(n.get(o))) return new float[] {x.getFloat(o), y.getFloat(o), w.getFloat(o)};
            }
        } catch (Exception e) { throw new RuntimeException(e); }
        return null;
    }
    void run2(float[] a) {
        at = 200;
        run("A button", true, "0 d 0 " + a[0] + " " + a[1] + ";60 u 0", "A up", "");
        run("just beside A", true, "0 d 0 " + a[0] + " " + (a[1] - a[2] / 2 - 30) + ";60 u 0", "", "");
        run("menu opens while a tap waits", true, "0 d 0 1500 480;60 u 0;120 menu", "", "");
        run("menu opens during the attack", true, "0 d 0 1500 480;60 u 0;300 menu", "R up", "");
        h.postDelayed(() -> android.util.Log.i("CTEST", "DONE, " + failed + " failed"), at + 200);
    }
}
