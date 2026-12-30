package com.dsrnative.app;

import android.app.Activity;
import android.content.Intent;
import android.content.IntentFilter;
import android.graphics.PixelFormat;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.BatteryManager;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.PowerManager;
import android.os.SystemClock;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.TextView;

import java.util.Locale;

/**
 * The FPS counter (settings menu, fps_counter): a small label at the top centre of the screen, in its own
 * transparent window that Android's compositor puts over the game. It counts the frames the game presents (native
 * code) and updates twice a second, so the game's rendering does no extra work for it. The battery temperature
 * (battery_temp) is a second label next to it, inside the detailed box, or alone: a tap on it switches between °C
 * and °F.
 */
public final class FpsCounter {
    private FpsCounter() {}

    /** settings.txt fps_counter: 0 off, 1 simple (the label), 2 detailed (the label, temperatures, GPU load and a frame-time graph). */
    static int mode(String v) {
        if ("2".equals(v)) return 2;
        return "1".equals(v) ? 1 : 0;
    }

    private static final Handler sHandler = new Handler(Looper.getMainLooper());
    private static View sRoot;
    private static TextView sView;
    private static Graph sGraph;
    private static long sLastFrames, sLastNs;
    private static int sWanted;

    private static final Runnable sTick = new Runnable() {
        @Override
        public void run() {
            if (sView == null) return;
            long frames = 0;
            try {
                frames = SettingsMenu.nativeFrames();
            } catch (Throwable ignored) {
            }
            long now = SystemClock.elapsedRealtimeNanos();
            if (sLastNs != 0 && now > sLastNs) {
                double fps = (frames - sLastFrames) * 1e9 / (now - sLastNs);
                sView.setText(sGraph != null ? sGraph.label(fps) : String.format(Locale.ROOT, "%.0f FPS", fps));
            }
            if (sStats != null) showStats(now);
            sLastFrames = frames;
            sLastNs = now;
            fitGraph();
            sHandler.postDelayed(this, 500);
        }
    };

    // The battery temperature, in a window of its own: only the reading takes touches, the FPS counter lets them through.
    private static boolean sBattery, sFahrenheit;
    private static TextView sTemp;
    private static final int GAP_DP = 4, TOP_DP = 4;

    // The detailed counter's second line: battery temperature (sTemp, laid over its left end) · CPU and GPU
    // temperatures · GPU load; heat instead of the two where the phone closes its sensors to apps.
    private static TextView sStats;
    private static float sHeat = Float.NaN;
    private static long sSlowAskedNs, sHeatNs;
    private static volatile int sCpuTenths, sGpuTenths;  // 0 = not known
    // Reading the sensors' files can take a while on some phones: not on the UI thread.
    private static final java.util.concurrent.ExecutorService sReader =
            java.util.concurrent.Executors.newSingleThreadExecutor(r -> {
                Thread t = new Thread(r, "dsr-temps");
                t.setDaemon(true);
                return t;
            });

    /**
     * Heat is Android's thermal headroom: how far the phone's skin sensor is on the last 30 °C before severe
     * slow-downs (100% = there, 1% = 0.3 °C); Android itself gives no degrees to apps. Android 11 and up, and only
     * where the phone reports it.
     */
    private static void showStats(long now) {
        if (now - sSlowAskedNs >= 2_000_000_000L) {  // the headroom answers NaN when asked more often
            sSlowAskedNs = now;
            sReader.execute(() -> {
                int[] v = {0, 0};
                try {
                    SettingsMenu.nativeChipTemps(v);
                } catch (Throwable ignored) {
                    // not known
                }
                sCpuTenths = v[0];
                sGpuTenths = v[1];
            });
            if (Build.VERSION.SDK_INT >= 30) {
                try {
                    PowerManager pm = (PowerManager) sStats.getContext().getSystemService(android.content.Context.POWER_SERVICE);
                    float h = pm == null ? Float.NaN : pm.getThermalHeadroom(0);
                    if (!Float.isNaN(h) && !Float.isInfinite(h) && h >= 0) {
                        sHeat = h;
                        sHeatNs = now;
                    }
                } catch (Throwable ignored) {
                    // not on this phone
                }
            }
        }
        int gpu = -1;
        try {
            gpu = SettingsMenu.nativeGpuLoad();
        } catch (Throwable ignored) {
            // shown as unknown
        }
        final boolean heat = sHeatNs != 0 && now - sHeatNs < 20_000_000_000L && !Float.isNaN(sHeat);
        sStats.setText((sTemp != null ? "· " : "")
                + statsLabel(sCpuTenths, sGpuTenths, gpu, heat ? sHeat : Float.NaN, sFahrenheit));
    }

    /** The second line without the battery. Tenths of °C, 0 = not known; load in percent, -1 = not known. */
    static String statsLabel(int cpuTenths, int gpuTenths, int gpuLoad, float heat, boolean fahrenheit) {
        String s = cpuTenths > 0 ? "CPU " + degrees(cpuTenths, fahrenheit) + " · " : "";
        s += "GPU " + (gpuTenths > 0 ? degrees(gpuTenths, fahrenheit) + " " : "") + (gpuLoad < 0 ? "—" : gpuLoad + "%");
        if (cpuTenths <= 0 && gpuTenths <= 0 && !Float.isNaN(heat))
            s += String.format(Locale.ROOT, " · Heat %.0f%%", heat * 100);
        return s;
    }

    /** Whole degrees: these change by several from one reading to the next. */
    private static String degrees(int tenths, boolean fahrenheit) {
        final double c = tenths / 10.0;
        return String.format(Locale.ROOT, "%.0f %s", fahrenheit ? c * 9 / 5 + 32 : c, fahrenheit ? "°F" : "°C");
    }

    private static final Runnable sTempTick = new Runnable() {
        @Override
        public void run() {
            if (sTemp == null) return;
            showTemp();
            sHandler.postDelayed(this, 5000);  // Android itself updates it every few seconds at most
        }
    };

    private static void showTemp() {
        int tenths = Integer.MIN_VALUE;
        try {
            // The last battery broadcast, kept by Android: no receiver stays registered and no permission is needed.
            Intent b = sTemp.getContext().registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
            if (b != null) tenths = b.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, Integer.MIN_VALUE);
        } catch (Exception ignored) {
            // shown as unknown
        }
        // Next to the CPU and GPU ones it says which it is.
        sTemp.setText((sStats != null ? "Bat " : "") + tempLabel(tenths, sFahrenheit));
    }

    /** `tenths`: tenths of a degree Celsius, as Android reports them (MIN_VALUE = not known). */
    static String tempLabel(int tenths, boolean fahrenheit) {
        final String unit = fahrenheit ? "°F" : "°C";
        if (tenths == Integer.MIN_VALUE) return "— " + unit;
        final double c = tenths / 10.0;
        return String.format(Locale.ROOT, "%.1f %s", fahrenheit ? c * 9 / 5 + 32 : c, unit);
    }

    /** Shows or removes the battery temperature. `unit` is settings.txt battery_temp_unit: "f", else Celsius. */
    public static void applyBattery(final Activity activity, final boolean on, final String unit) {
        activity.runOnUiThread(() -> {
            sBattery = on;
            sFahrenheit = "f".equalsIgnoreCase(unit);
            if (!on) {
                removeTemp(activity);
                place(activity);
            } else if (sTemp != null) {
                showTemp();
            } else {
                addTemp(activity, 0);
            }
        });
    }

    private static void addTemp(final Activity activity, final int attempt) {
        if (sTemp != null || !sBattery) return;
        final View decor = activity.getWindow().getDecorView();
        if (decor.getWindowToken() == null) {
            if (attempt < 50) sHandler.postDelayed(() -> addTemp(activity, attempt + 1), 100);
            return;
        }
        final float dp = activity.getResources().getDisplayMetrics().density;
        TextView t = label(activity, dp);
        t.setBackground(background(dp));
        t.setOnClickListener(v -> {
            sFahrenheit = !sFahrenheit;
            showTemp();
            if (sStats != null) showStats(SystemClock.elapsedRealtimeNanos());
            SettingsMenu.writeSetting("battery_temp_unit", sFahrenheit ? "f" : "c");
        });
        WindowManager.LayoutParams lp = params(decor, dp);
        lp.flags &= ~WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE;
        try {
            activity.getWindowManager().addView(t, lp);
            sTemp = t;
            t.setBackground(sGraph != null ? null : background(dp));
            t.addOnLayoutChangeListener((v, l, tp, r, b, ol, ot, or, ob) -> {
                if (r - l != or - ol || b - tp != ob - ot) v.post(() -> place(activity));
            });
            sHandler.removeCallbacks(sTempTick);
            sTempTick.run();
        } catch (Exception e) {
            android.util.Log.w("DSRNative", "battery temperature: could not add the overlay", e);
        }
    }

    private static void removeTemp(Activity activity) {
        sHandler.removeCallbacks(sTempTick);
        if (sTemp == null) return;
        try {
            activity.getWindowManager().removeViewImmediate(sTemp);
        } catch (Exception ignored) {
            // the window is already gone
        }
        sTemp = null;
    }

    /**
     * Where the two labels go: side by side in the middle with the simple counter, the temperature at the left of the
     * detailed box's second line, each alone at the top centre without the other. The temperature is always its own
     * window (it takes taps, the counter does not): the line leaves room for it.
     */
    private static void place(Activity activity) {
        final float dp = activity.getResources().getDisplayMetrics().density;
        final int gap = Math.round(GAP_DP * dp), top = Math.round(TOP_DP * dp);
        final int fw = sRoot == null ? 0 : sRoot.getWidth(), tw = sTemp == null ? 0 : sTemp.getWidth();
        int fx = 0, tx = 0, ty = top;
        if (sStats != null) {
            // The room for the temperature is part of the line, so the two are centred together.
            final int l = tw > 0 ? tw : Math.round(8 * dp);
            if (sStats.getPaddingLeft() != l)
                sStats.setPadding(l, sStats.getPaddingTop(), sStats.getPaddingRight(), sStats.getPaddingBottom());
            if (sLastNs != 0) fitGraph();  // before that the lines are not filled in
        }
        if (sTemp != null) sideways(sTemp, 8, sStats != null ? 4 : 8, dp);  // before the "·" of the box's line
        if (sTemp != null) sTemp.setBackground(sGraph != null ? null : background(dp));
        if (fw > 0 && tw > 0) {
            if (sGraph != null) {
                tx = -(fw - tw) / 2 + sStats.getLeft();
                ty = top + sStats.getTop();
            } else {
                fx = -(tw + gap) / 2;
                tx = (fw + gap) / 2;
            }
        }
        move(activity, sRoot, fx, top);
        move(activity, sTemp, tx, ty);
    }

    /**
     * The graph, and so the detailed box, is as wide as the longer of the two lines. It grows at once but only shrinks
     * for a clear difference: numbers gaining and losing a digit would make the box twitch.
     */
    private static void fitGraph() {
        if (sGraph == null || sStats == null) return;
        final int want = Math.max(lineWidth(sView), lineWidth(sStats));
        final ViewGroup.LayoutParams lp = sGraph.getLayoutParams();
        final float slack = 16 * sGraph.getResources().getDisplayMetrics().density;
        if (want <= lp.width && want >= lp.width - slack) return;
        lp.width = want;
        sGraph.setLayoutParams(lp);
    }

    private static int lineWidth(TextView t) {
        return (int) Math.ceil(t.getPaint().measureText(t.getText().toString())) + t.getPaddingLeft() + t.getPaddingRight();
    }

    private static void sideways(View v, int leftDp, int rightDp, float dp) {
        final int l = Math.round(leftDp * dp), r = Math.round(rightDp * dp);
        if (v.getPaddingLeft() != l || v.getPaddingRight() != r) v.setPadding(l, v.getPaddingTop(), r, v.getPaddingBottom());
    }

    private static void move(Activity activity, View v, int x, int y) {
        if (v == null || !(v.getLayoutParams() instanceof WindowManager.LayoutParams)) return;
        WindowManager.LayoutParams lp = (WindowManager.LayoutParams) v.getLayoutParams();
        if (lp.x == x && lp.y == y) return;
        lp.x = x;
        lp.y = y;
        send(activity, v);
        // Android sometimes loses a move right after a window is added (the labels then overlapped): asked again.
        for (int ms : new int[] {300, 1000, 2500}) sHandler.postDelayed(() -> send(activity, v), ms);
    }

    private static void send(Activity activity, View v) {
        if (v != sRoot && v != sTemp) return;  // removed since
        try {
            activity.getWindowManager().updateViewLayout(v, v.getLayoutParams());
        } catch (Exception ignored) {
            // the window is already gone
        }
    }

    private static TextView label(Activity activity, float dp) {
        TextView t = new TextView(activity);
        t.setTextSize(12);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setTextColor(0xFFF2E3B6);
        t.setGravity(Gravity.CENTER);
        // Not setSingleLine: a single-line, centred label that is a whole window of its own showed no text.
        t.setMaxLines(1);
        t.setPadding(Math.round(8 * dp), Math.round(2 * dp), Math.round(8 * dp), Math.round(2 * dp));
        return t;
    }

    private static GradientDrawable background(float dp) {
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0x99000000);
        bg.setCornerRadius(6 * dp);
        return bg;
    }

    /** A window over the game that takes neither keys nor touches, at the top centre. */
    private static WindowManager.LayoutParams params(View decor, float dp) {
        WindowManager.LayoutParams lp = new WindowManager.LayoutParams(
                WindowManager.LayoutParams.WRAP_CONTENT, WindowManager.LayoutParams.WRAP_CONTENT,
                WindowManager.LayoutParams.TYPE_APPLICATION_PANEL,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE
                        | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS,
                PixelFormat.TRANSLUCENT);
        lp.token = decor.getWindowToken();
        // Top centre, between the on-screen - and + buttons (and clear of the game's HUD).
        lp.gravity = Gravity.TOP | Gravity.CENTER_HORIZONTAL;
        lp.y = Math.round(TOP_DP * dp);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P)
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        return lp;
    }

    private static final Runnable sGraphTick = new Runnable() {
        @Override
        public void run() {
            if (sGraph == null) return;
            sGraph.refresh();
            sHandler.postDelayed(this, 100);
        }
    };

    /** Shows the counter in `mode` (0 removes it). */
    public static void apply(final Activity activity, final int mode) {
        activity.runOnUiThread(() -> {
            if (mode != sWanted || mode == 0) remove(activity);
            sWanted = mode;
            if (mode > 0) add(activity, 0);
            if (sTemp != null) showTemp();
            place(activity);
        });
    }

    private static void add(final Activity activity, final int attempt) {
        if (sView != null || sWanted == 0) return;
        final View decor = activity.getWindow().getDecorView();
        if (decor.getWindowToken() == null) {  // the game's window is not attached yet
            if (attempt < 50) sHandler.postDelayed(() -> add(activity, attempt + 1), 100);
            return;
        }
        final float dp = activity.getResources().getDisplayMetrics().density;
        TextView t = label(activity, dp);
        t.setText("— FPS");
        GradientDrawable bg = background(dp);
        View root = t;
        Graph graph = null;
        TextView stats = null;
        if (sWanted == 2) {
            android.widget.LinearLayout box = new android.widget.LinearLayout(activity);
            box.setOrientation(android.widget.LinearLayout.VERTICAL);
            box.setGravity(Gravity.CENTER_HORIZONTAL);
            box.setPadding(Math.round(6 * dp), Math.round(2 * dp), Math.round(6 * dp), Math.round(4 * dp));
            box.setBackground(bg);
            final android.widget.LinearLayout.LayoutParams line = new android.widget.LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            line.gravity = Gravity.CENTER_HORIZONTAL;
            box.addView(t, line);
            stats = label(activity, dp);
            stats.setPadding(Math.round(8 * dp), stats.getPaddingTop(), stats.getPaddingRight(), stats.getPaddingBottom());
            box.addView(stats, new android.widget.LinearLayout.LayoutParams(line));
            graph = new Graph(activity, dp);
            box.addView(graph, new android.widget.LinearLayout.LayoutParams(Math.round(180 * dp), Math.round(56 * dp)));
            root = box;
        } else {
            t.setBackground(bg);
        }
        WindowManager.LayoutParams lp = params(decor, dp);
        try {
            activity.getWindowManager().addView(root, lp);
            sRoot = root;
            sView = t;
            sGraph = graph;
            sStats = stats;
            if (sTemp != null) {  // windows stack in the order they are added: the temperature belongs on top
                removeTemp(activity);
                addTemp(activity, 0);
            }
            place(activity);
            // Its size and the second line's place change with the numbers: the temperature follows.
            if (stats != null)
                stats.addOnLayoutChangeListener((v, l, tp, r, b, ol, ot, or, ob) -> {
                    if (sTemp != null && (l != ol || tp != ot)) v.post(() -> place(activity));
                });
            root.addOnLayoutChangeListener((v, l, tp, r, b, ol, ot, or, ob) -> {
                if (sTemp != null && (r - l != or - ol || b - tp != ob - ot)) v.post(() -> place(activity));
            });
            sLastNs = 0;
            sHandler.removeCallbacks(sTick);
            sHandler.post(sTick);
            sHandler.removeCallbacks(sGraphTick);
            if (graph != null) sHandler.post(sGraphTick);
        } catch (Exception e) {
            android.util.Log.w("DSRNative", "fps counter: could not add the overlay", e);
        }
    }

    /** The activity is going away (the game keeps running): the next activity's configure() adds the counter again. */
    static void activityDestroyed(Activity activity) {
        removeTemp(activity);
        sHandler.removeCallbacks(sTick);
        sHandler.removeCallbacks(sGraphTick);
        if (sRoot != null) {
            try {
                activity.getWindowManager().removeViewImmediate(sRoot);
            } catch (Exception ignored) {
                // the window is already gone
            }
        }
        sRoot = null;
        sView = null;
        sGraph = null;
        sStats = null;
    }

    private static void remove(Activity activity) {
        sHandler.removeCallbacks(sTick);
        sHandler.removeCallbacks(sGraphTick);
        if (sRoot == null) return;
        try {
            activity.getWindowManager().removeView(sRoot);
        } catch (Exception e) {
            android.util.Log.w("DSRNative", "fps counter: could not remove the overlay", e);
        }
        sRoot = null;
        sView = null;
        sGraph = null;
        sStats = null;
    }

    /**
     * The frame-time graph (fps_counter 2): the last ~4 s of frames, newest at the right. White: the game's frames
     * (present to present). Gold: when frames reached the screen (display timing; only where the driver reports
     * it), which also shows the drops and repeats that happen after the game (the compositor). The dim lines mark
     * one and two times the steady on-screen frame time; a spike over 1.5 times it is a stutter.
     */
    private static final class Graph extends View {
        private static final int N = 240;
        private final float[] mGame = new float[N], mScreen = new float[N];
        private int mGameN, mScreenN;
        private final android.graphics.Paint mLine = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG);
        private final android.graphics.Paint mGrid = new android.graphics.Paint();
        private final android.graphics.Path mPath = new android.graphics.Path();
        private final float mDp;
        private float mTarget = 16.67f;  // ms: the steady frame time (median of the frames)

        Graph(Activity a, float dp) {
            super(a);
            mDp = dp;
            mLine.setStyle(android.graphics.Paint.Style.STROKE);
            mLine.setStrokeWidth(1.5f * dp);
            mLine.setStrokeJoin(android.graphics.Paint.Join.ROUND);
            mGrid.setColor(0x50FFFFFF);
            mGrid.setStrokeWidth(Math.max(1f, dp * 0.75f));
        }

        void refresh() {
            try {
                mGameN = SettingsMenu.nativeFrameGraph(0, mGame);
                mScreenN = SettingsMenu.nativeFrameGraph(1, mScreen);
            } catch (Throwable t) {
                mGameN = mScreenN = 0;
            }
            // The steady frame time: the median of the frames on screen (16.7 ms at 60 FPS, 33.3 at 30), or of the
            // game's own frames where the driver does not say when frames were shown. Not the game's frames when it
            // runs faster than the screen: unlocked at ~115 FPS on 60 Hz every on-screen gap (16.7 ms) was over
            // 1.5x the game's 8.7 ms, and all 240 frames of the graph counted as stutters.
            final float[] src = mScreenN > 10 ? mScreen : mGame;
            final int n = mScreenN > 10 ? mScreenN : mGameN;
            if (n > 10) {
                float[] c = java.util.Arrays.copyOf(src, n);
                java.util.Arrays.sort(c);
                mTarget = Math.max(4f, c[n / 2]);
            }
            invalidate();
        }

        /** The label: FPS, the steady frame time, and the stutters in the graph (frames 1.5x the steady time). */
        String label(double fps) {
            final float[] s = mScreenN > 0 ? mScreen : mGame;
            final int n = mScreenN > 0 ? mScreenN : mGameN;
            int spikes = 0;
            for (int i = 0; i < n; i++)
                if (s[i] > 1.5f * mTarget) spikes++;
            return String.format(Locale.ROOT, "%.0f FPS · %.1f ms · %d stutter%s", fps, mTarget,
                    spikes, spikes == 1 ? "" : "s");
        }

        @Override
        protected void onDraw(android.graphics.Canvas c) {
            final float w = getWidth(), h = getHeight();
            final float top = Math.max(50f, mTarget * 3f);  // ms at the top edge
            for (int k = 1; k <= 2; k++) {
                float y = h - h * (mTarget * k) / top;
                c.drawLine(0, y, w, y, mGrid);
            }
            plot(c, mGame, mGameN, 0xE0FFFFFF, w, h, top);
            plot(c, mScreen, mScreenN, 0xFFE8B84A, w, h, top);
        }

        private void plot(android.graphics.Canvas c, float[] v, int n, int color, float w, float h, float top) {
            if (n < 2) return;
            mLine.setColor(color);
            mPath.reset();
            final float dx = w / (N - 1);
            final int first = Math.max(0, n - N);
            for (int i = first; i < n; i++) {
                float x = w - (n - 1 - i) * dx;
                float y = h - h * Math.min(v[i], top) / top;
                if (i == first) mPath.moveTo(x, y);
                else mPath.lineTo(x, y);
            }
            c.drawPath(mPath, mLine);
        }
    }
}
