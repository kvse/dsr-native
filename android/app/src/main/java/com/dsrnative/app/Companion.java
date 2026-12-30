package com.dsrnative.app;

import android.app.Activity;
import android.app.Presentation;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.ColorMatrix;
import android.graphics.ColorMatrixColorFilter;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RadialGradient;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.hardware.display.DisplayManager;
import android.os.BatteryManager;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.Display;
import android.view.MotionEvent;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;

import java.text.NumberFormat;
import java.util.Calendar;
import java.util.Locale;
import java.util.Map;

/**
 * The second screen of dual-screen handhelds (AYN Thor, Retroid Pocket Duo, AYANEO Pocket DS, Retroid Dual Screen
 * Add-on): a companion page on the screen the game is not on, shown with Android's Presentation API.
 *
 * It shows the player's HP, stamina, humanity, souls and Estus Flask (native code reads them once a game frame:
 * runtime/builtin_cheats.cpp GetStatus), the time, the battery and the frame rate, and has buttons to open the
 * settings menu on that screen or to turn the screen black. It is drawn on the CPU like the other overlays and
 * only redrawn when something on it changes, a few times a second at most outside short animations.
 *
 * settings.txt: second_screen = companion (default) | black (kept black) | off (left to Android);
 * second_screen_fps = 1 (default) | 0; hide_hud = all (on, default) | off; second_screen_bg = 1 (default) | 0. The game runs on the screen the
 * player opened the app on; the page goes on the other one.
 *
 * Controller: a tap on this screen can make Android move the input focus here, and the game's window would stop
 * getting the controller (buttons held at that moment stayed held). The page takes the focus itself and forwards
 * every controller key and stick event to the game (SettingsMenu.nativeInjectKey / nativeInjectMotion), so the
 * controller works whichever screen has the focus.
 */
final class Companion {
    private Companion() {}

    static final String MODE_COMPANION = "companion", MODE_BLACK = "black", MODE_OFF = "off";

    private static final Handler sHandler = new Handler(Looper.getMainLooper());
    private static Activity sActivity;
    private static Screen sScreen;
    private static String sMode = MODE_COMPANION;
    private static boolean sFps = true, sStarted = true, sListening;
    // settings.txt hide_hud: all (default) | off: the game's whole HUD hidden while the companion page is on screen
    // (the page shows all of it; only then, so a single-screen device keeps it). "companion" (an earlier, partial
    // choice) counts as on.
    private static int sHideLevel = 2, sHudSent = -1;
    // settings.txt second_screen_bg: 1 (default) | 0: the area backgrounds behind the in-game page.
    static boolean sBackgrounds = true;

    static int hideLevel(String v) {
        return "off".equals(v) ? 0 : 2;
    }

    static String mode(String v) {
        return MODE_BLACK.equals(v) ? MODE_BLACK : MODE_OFF.equals(v) ? MODE_OFF : MODE_COMPANION;
    }

    /** From SettingsMenu.configure (game start, and each new activity). */
    static void configure(final Activity a, Map<String, String> v) {
        sMode = mode(v.get("second_screen"));
        sFps = !"0".equals(v.get("second_screen_fps"));
        sHideLevel = hideLevel(v.get("hide_hud"));
        sBackgrounds = !"0".equals(v.get("second_screen_bg"));
        sHudSent = -1;  // a new game start: send it again
        // The game's own HUD pieces and Estus icon, from the player's game files (GameArt); redrawn once they are in.
        GameArt.load(SettingsMenu.gameDir(), () -> sHandler.post(() -> {
            if (sScreen != null && sScreen.mPage != null) sScreen.mPage.invalidate();
        }));
        // The game's own bonfire model, for the title and loading screens (Bonfire3D).
        // Item names and icon numbers, for the equipment cross.
        GameItems.load(SettingsMenu.gameDir(), () -> sHandler.post(() -> {
            if (sScreen != null && sScreen.mPage != null) sScreen.mPage.invalidate();
        }));
        Bonfire3D.load(SettingsMenu.gameDir(), () -> sHandler.post(() -> {
            if (sScreen != null && sScreen.mPage != null) sScreen.mPage.invalidate();
        }));
        a.runOnUiThread(() -> {
            sActivity = a;
            sStarted = true;  // configured from a running activity
            listen(a);
            update();
        });
    }

    /** A second-screen setting changed in the menu. */
    static void apply(Activity a, String key, String value) {
        if (key.equals("second_screen")) sMode = mode(value);
        else if (key.equals("second_screen_fps")) sFps = !"0".equals(value);
        else if (key.equals("hide_hud")) sHideLevel = hideLevel(value);
        else if (key.equals("second_screen_bg")) {
            sBackgrounds = !"0".equals(value);
            if (sScreen != null && sScreen.mPage != null) sScreen.mPage.invalidate();
        }
        sActivity = a;
        update();
    }

    /** The activity was stopped (home screen, another app) or started again. */
    static void setStarted(Activity a, boolean started) {
        if (sActivity != null && a != sActivity) return;
        sStarted = started;
        update();
    }

    static void activityDestroyed(Activity a) {
        if (a != sActivity) return;
        dismiss();
        sActivity = null;
    }

    /** The screen the game is not on, if there is one (preferably one Android offers for presentations). */
    static Display target(Activity a) {
        if (a == null) return null;
        DisplayManager dm = (DisplayManager) a.getSystemService(Context.DISPLAY_SERVICE);
        if (dm == null) return null;
        final int game = gameDisplay(a);
        for (String category : new String[] {DisplayManager.DISPLAY_CATEGORY_PRESENTATION, null}) {
            Display[] list = category == null ? dm.getDisplays() : dm.getDisplays(category);
            for (Display d : list)
                if (d.getDisplayId() != game && d.isValid() && (d.getFlags() & Display.FLAG_PRIVATE) == 0
                        && d.getState() != Display.STATE_OFF)
                    return d;
        }
        return null;
    }

    /** The screen the game (the activity) is on. */
    static int gameDisplay(Activity a) {
        Display d = null;
        if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.R) {
            try {
                d = a.getDisplay();
            } catch (Exception ignored) {
                // not attached yet
            }
        }
        if (d == null) d = a.getWindowManager().getDefaultDisplay();
        return d.getDisplayId();
    }

    /** The activity's configuration changed (it may have moved to the other screen). */
    static void refresh(Activity a) {
        if (a == sActivity) update();
    }

    /** Opens the settings menu on the second screen (the page's Menu button). */
    private static void openMenu() {
        if (sActivity == null || sScreen == null) return;
        SettingsMenu.showOnDisplay(sActivity, sScreen.getDisplay());
    }

    private static void listen(Activity a) {
        if (sListening) return;
        DisplayManager dm = (DisplayManager) a.getApplicationContext().getSystemService(Context.DISPLAY_SERVICE);
        if (dm == null) return;
        dm.registerDisplayListener(new DisplayManager.DisplayListener() {
            @Override
            public void onDisplayAdded(int id) {
                update();
            }

            @Override
            public void onDisplayRemoved(int id) {
                update();
            }

            @Override
            public void onDisplayChanged(int id) {
                update();
            }
        }, sHandler);
        sListening = true;
    }

    private static void dismiss() {
        Screen s = sScreen;
        sScreen = null;
        if (s == null) return;
        SettingsMenu.closeOnSecondScreen();  // a menu opened from the page would be left behind, holding the game
        try {
            s.dismiss();
        } catch (Exception ignored) {
            // the display or the activity is already gone
        }
        updateHud();  // no page: the game's HUD back
    }

    private static void update() {
        final Activity a = sActivity;
        Display d = a == null || a.isFinishing() || !sStarted || MODE_OFF.equals(sMode) ? null : target(a);
        if (sScreen != null && (d == null || sScreen.getDisplay().getDisplayId() != d.getDisplayId()
                || sScreen.mOwner != a))
            dismiss();
        if (d == null) {
            updateHud();
            return;
        }
        if (sScreen == null) {
            Screen s = new Screen(a, d);
            try {
                s.show();
                sScreen = s;
                android.util.Log.i("DSRNative", "second screen: companion on display " + d.getDisplayId() + " ("
                        + d.getName() + "), the game on display " + gameDisplay(a));
            } catch (Exception e) {  // WindowManager.InvalidDisplayException and the like
                android.util.Log.w("DSRNative", "second screen: could not show the companion", e);
                return;
            }
        }
        sScreen.mPage.setMode(sMode, sFps);
        updateHud();
    }

    /** The game's HUD: hidden (per hide_hud) only while the companion page is showing its numbers. */
    static void updateHud() {
        Screen s = sScreen;
        boolean showing = s != null && s.mPage != null && MODE_COMPANION.equals(sMode) && !s.mPage.mSleeping;
        int level = showing ? sHideLevel : 0;
        if (level == sHudSent) return;
        try {
            SettingsMenu.nativeSetHudLevel(level);
            sHudSent = level;
        } catch (Throwable ignored) {
            // not registered yet (before the game starts): sent at the next update
        }
    }

    // ---- the window -------------------------------------------------------------------------------------------

    private static final class Screen extends Presentation {
        final Activity mOwner;
        Page mPage;

        Screen(Activity owner, Display display) {
            super(owner, display);
            mOwner = owner;
        }

        @Override
        protected void onCreate(Bundle savedInstanceState) {
            super.onCreate(savedInstanceState);
            mPage = new Page(getContext());
            setContentView(mPage);
            Window w = getWindow();
            if (w != null) {
                w.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON
                        | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN | WindowManager.LayoutParams.FLAG_FULLSCREEN);
                w.setBackgroundDrawable(new android.graphics.drawable.ColorDrawable(0xFF000000));
                GameActivity.hideBars(w, true);
            }
            setOnDismissListener(x -> {
                if (sScreen == this) sScreen = null;
            });
        }

        private static boolean fromController(int source) {
            return (source & android.view.InputDevice.SOURCE_GAMEPAD) == android.view.InputDevice.SOURCE_GAMEPAD
                    || (source & android.view.InputDevice.SOURCE_JOYSTICK) == android.view.InputDevice.SOURCE_JOYSTICK
                    || (source & android.view.InputDevice.SOURCE_DPAD) == android.view.InputDevice.SOURCE_DPAD;
        }

        /** Keys that reach this screen go to the game (volume and the like stay with Android). */
        @Override
        public boolean dispatchKeyEvent(android.view.KeyEvent e) {
            final int code = e.getKeyCode();
            if (code == android.view.KeyEvent.KEYCODE_VOLUME_UP || code == android.view.KeyEvent.KEYCODE_VOLUME_DOWN
                    || code == android.view.KeyEvent.KEYCODE_VOLUME_MUTE || code == android.view.KeyEvent.KEYCODE_POWER)
                return super.dispatchKeyEvent(e);
            if (!fromController(e.getSource()) && code != android.view.KeyEvent.KEYCODE_BACK)
                return super.dispatchKeyEvent(e);
            if (e.getAction() == android.view.KeyEvent.ACTION_MULTIPLE) return true;
            try {
                if (SettingsMenu.nativeInjectKey(e.getDeviceId(), e.getSource(), code, e.getAction()) != 0) return true;
            } catch (Throwable ignored) {
                // before the game starts
            }
            return super.dispatchKeyEvent(e);
        }

        private final float[] mAxes = new float[48];

        /** Sticks, triggers and hat d-pads that reach this screen go to the game. */
        @Override
        public boolean dispatchGenericMotionEvent(MotionEvent e) {
            if ((e.getSource() & android.view.InputDevice.SOURCE_JOYSTICK) != android.view.InputDevice.SOURCE_JOYSTICK)
                return super.dispatchGenericMotionEvent(e);
            for (int a = 0; a < mAxes.length; a++) mAxes[a] = e.getAxisValue(a);
            try {
                if (SettingsMenu.nativeInjectMotion(e.getDeviceId(), e.getSource(), mAxes) != 0) return true;
            } catch (Throwable ignored) {
                // before the game starts
            }
            return super.dispatchGenericMotionEvent(e);
        }
    }

    // ---- the page ---------------------------------------------------------------------------------------------

    /**
     * Laid out in a 1240 x 1080 design space (the Thor's lower screen), scaled to fit and centred; the background
     * fills the whole screen. Colours follow the settings menu (gold on near-black) and the game's own HUD (red
     * HP, green stamina).
     */
    private static final class Page extends View {
        private static final float W = 1240f, H = 1080f;
        private static final int GOLD = 0xFFC9A55C, GOLD_DIM = 0xFF6B5A36, PARCHMENT = 0xFFE9DFC7, DIM = 0xFF8E846F,
                HP_LO = 0xFF7A1710, HP_HI = 0xFFC23A22, SP_LO = 0xFF35602A, SP_HI = 0xFF6FA24D, BLOOD = 0xFFA3170F;

        private final Paint mText = new Paint(Paint.ANTI_ALIAS_FLAG), mFill = new Paint(Paint.ANTI_ALIAS_FLAG),
                mStroke = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Typeface mSerif = Typeface.create("serif", Typeface.NORMAL),
                mSerifBold = Typeface.create("serif", Typeface.BOLD);
        private final RectF mR = new RectF();
        private final Paint mArt = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG | Paint.DITHER_FLAG);
        private final android.graphics.Rect mSrc = new android.graphics.Rect();
        // The HUD fills are drawn brighter by the game than their texture: a little gain brings them close.
        private final ColorMatrixColorFilter mHpGain = gain(1.45f), mSpGain = gain(1.3f), mDimGain = gain(0.55f),
                mAilGain = gain(1.35f), mHollowGain = gain(0.62f);
        private final Path mPath = new Path();
        private final NumberFormat mNumbers = NumberFormat.getIntegerInstance(Locale.getDefault());
        private Bitmap mBackground;
        private final AreaBackground mArea = new AreaBackground();
        private float mScale = 1f, mOffX, mOffY;

        private String mMode = MODE_COMPANION;
        private boolean mFps = true;
        boolean mSleeping;  // "Screen off": the game's HUD comes back meanwhile
        // nativeStatus: 16 numbers, then the effect icons (count + 19) and the ailment bars (count + 4 x 3).
        private final int[] mSt = new int[16 + 20 + 13];
        private static final int ST_EFFECTS = 16, ST_GAUGES = 36, MAX_EFFECTS = 19, MAX_GAUGES = 4;
        // The buff and status icons (the HUD's row under the stamina gauge) and the poison / toxin / bleeding / curse
        // bars (the HUD's ailment bars): icon ids, and for each bar its mode (0 build-up, 1 time left) and fill.
        private final int[] mEffects = new int[MAX_EFFECTS];
        private int mEffectCount;
        private final int[] mGaugeIcon = new int[MAX_GAUGES], mGaugeMode = new int[MAX_GAUGES];
        private final float[] mGaugeFill = new float[MAX_GAUGES];
        private int mGaugeCount;
        private boolean mHollow = true;  // ChrType 8: the counter's digits are grey, as in the HUD
        // What the page shows: the title screen and other screens before play get an unlit bonfire on black, a
        // loading screen a lit one, and play (the HUD running and the character loaded) the numbers.
        static final int VIEW_UNLIT = 0, VIEW_LIT = 1, VIEW_PLAY = 2;
        private int mView = VIEW_UNLIT;
        private long mViewAt;  // when mView last changed (the numbers fade in)
        private final BonfireCycle mFire = new BonfireCycle();
        private static final int PHASE_TITLE = 3;
        private TitleSparks mSparks;
        private boolean mSparking;
        private boolean mInGame;
        private int mHp, mMaxHp = 1, mSp, mMaxSp = 1, mSouls, mHumanity, mEstus = -1, mEstusLevel = -1;
        // Equipment (param ids, -1 none): weapon in each hand, the quick item and spell selected, their counts.
        private int mLeft = -1, mRight = -1, mItem = -1, mItemCount = -1, mSpell = -1, mSpellUses = -1;
        private float mTrail;           // HP a moment ago: the pale part of the bar that follows damage
        private long mHitAt;            // when HP last dropped
        private int mSoulDelta;         // souls gained (+) or lost / spent (-) lately, shown above the counter
        private long mSoulDeltaAt;
        private String mClock = "", mFpsText = "", mBattery = "";
        private int mBatteryPct = -1;
        private boolean mCharging;
        private long mLastFramesAt, mLastBatteryAt;
        private final long[] mFrameT = new long[48], mFrameN = new long[48];  // poll samples: time, frame count
        private int mFrameHead, mFrameCount, mShownFps = -1;
        private int mPressed = -1;      // button held down: 0 menu, 1 screen off

        // Buttons in design space.
        private final RectF mMenuBtn = new RectF(812, 942, 940, 1022), mSleepBtn = new RectF(952, 942, 1175, 1022);

        Page(Context c) {
            super(c);
            mStroke.setStyle(Paint.Style.STROKE);
            mText.setTypeface(mSerif);
        }

        void setMode(String mode, boolean fps) {
            boolean changed = !mode.equals(mMode) || fps != mFps;
            mMode = mode;
            mFps = fps;
            if (changed) {
                mSleeping = false;
                invalidate();
            }
            updateHud();
        }

        private final Runnable mTick = new Runnable() {
            @Override
            public void run() {
                poll();
                sHandler.postDelayed(this, mAnimating ? 50 : 100);  // smoother while something moves
            }
        };

        @Override
        protected void onAttachedToWindow() {
            super.onAttachedToWindow();
            sHandler.removeCallbacks(mTick);
            mLastFramesAt = 0;
            mLastBatteryAt = 0;
            mFrameCount = 0;
            mShownFps = -1;
            sHandler.post(mTick);
        }

        @Override
        protected void onDetachedFromWindow() {
            sHandler.removeCallbacks(mTick);
            mSparks = null;
            mSparking = false;
            mArea.clear();
            super.onDetachedFromWindow();
        }

        @Override
        protected void onSizeChanged(int w, int h, int ow, int oh) {
            mScale = Math.min(w / W, h / H);
            mOffX = (w - W * mScale) / 2f;
            mOffY = (h - H * mScale) / 2f;
            mBackground = null;  // drawn again at the new size
        }

        // ---- data ---------------------------------------------------------------------------------------------

        private boolean dark() {
            return MODE_BLACK.equals(mMode) || mSleeping;
        }

        private void poll() {
            if (dark()) return;  // nothing to show: no work
            final long now = SystemClock.uptimeMillis();
            boolean dirty = false;
            int got = 0;
            try {
                got = SettingsMenu.nativeStatus(mSt);
            } catch (Throwable ignored) {
                // not registered yet (before the game starts)
            }
            final boolean inGame = got == 1;
            int phase = 2;
            try {
                phase = SettingsMenu.nativePhase();
            } catch (Throwable ignored) {
                // not registered yet: before the game starts
                phase = 0;
            }
            int view = phase == 1 ? VIEW_LIT : phase == 2 && inGame ? VIEW_PLAY
                    : phase == 2 && mView == VIEW_PLAY ? VIEW_PLAY : VIEW_UNLIT;
            if (phase != PHASE_TITLE && mSparks != null) {
                dirty = true;
                mSparks = null;
                mSparking = false;
            }
            if (view == VIEW_PLAY && inGame && sBackgrounds) mArea.select(this, mSt[15]);
            if (view != mView) {
                // Leaving a death (the page faded to black) for the loading or title screen: fade back in quickly.
                if (view != VIEW_PLAY && mView == VIEW_PLAY && mDiedAt != 0) mFromBlackAt = now;
                if (view != VIEW_PLAY) mFire.transition(now, view == VIEW_LIT, mView == VIEW_PLAY);
                mView = view;
                mViewAt = now;
                dirty = true;
            }
            boolean fresh = false;  // a character just came in: its numbers are not changes
            if (inGame != mInGame) {
                mInGame = inGame;
                mSoulDelta = 0;
                fresh = true;
                dirty = true;
            }
            if (inGame) {
                final int hp = mSt[0], souls = mSt[4];
                if (fresh) {
                    mHp = hp;
                    mTrail = hp;
                    mSouls = souls;
                }
                if (hp <= 0 && mDiedAt == 0) {
                    // Died: the page fades to black (already black if it first shows on a dead player).
                    mDiedAt = fresh || mHp <= 0 ? now - DIE_FADE_MS : now;
                    dirty = true;
                } else if (hp > 0 && mDiedAt != 0) {
                    mDiedAt = 0;
                    dirty = true;
                }
                if (hp < mHp && mHp > 0) {
                    if (mTrail < mHp) mTrail = mHp;  // the trail starts where the bar was
                    mHitAt = now;
                }
                if (souls != mSouls) {
                    // A big jump is a character loaded or a save restored, not souls earned: no counter for it.
                    int d = souls - mSouls;
                    if (Math.abs(d) < 5_000_000) {
                        mSoulDelta = (now - mSoulDeltaAt < 2500 && Integer.signum(d) == Integer.signum(mSoulDelta))
                                ? mSoulDelta + d : d;
                        mSoulDeltaAt = now;
                    }
                }
                if (hp != mHp || mSt[1] != mMaxHp || mSt[2] != mSp || mSt[3] != mMaxSp || souls != mSouls
                        || mSt[5] != mHumanity || mSt[6] != mEstus || mSt[7] != mEstusLevel)
                    dirty = true;
                mHp = hp;
                mMaxHp = Math.max(1, mSt[1]);
                mSp = mSt[2];
                mMaxSp = Math.max(1, mSt[3]);
                mSouls = souls;
                mHumanity = mSt[5];
                mEstus = mSt[6];
                mEstusLevel = mSt[7];
                if (mSt[9] != mLeft || mSt[10] != mRight || mSt[11] != mItem || mSt[12] != mItemCount
                        || mSt[13] != mSpell || mSt[14] != mSpellUses)
                    dirty = true;
                mLeft = mSt[9];
                mRight = mSt[10];
                mItem = mSt[11];
                mItemCount = mSt[12];
                mSpell = mSt[13];
                mSpellUses = mSt[14];
                if (readEffects()) dirty = true;
                boolean hollow = mSt[8] == 8;
                if (hollow != mHollow) {
                    mHollow = hollow;
                    dirty = true;
                }
                if (mTrail < mHp) mTrail = mHp;
            }
            // Frame rate: frames counted over the last 2 seconds (a sample each poll), so a steady 60 does not
            // flicker between 59 and 61 from where a short window happens to cut; the number only changes when the
            // rate moves a whole frame per second away from what is shown.
            long frames = -1;
            try {
                frames = SettingsMenu.nativeFrames();
            } catch (Throwable ignored) {
            }
            if (frames >= 0) {
                if (mFrameCount > 0 && frames < mFrameN[(mFrameHead + mFrameN.length - 1) % mFrameN.length])
                    mFrameCount = 0;  // the counter started over (renderer restart)
                mFrameT[mFrameHead] = now;
                mFrameN[mFrameHead] = frames;
                mFrameHead = (mFrameHead + 1) % mFrameN.length;
                mFrameCount = Math.min(mFrameCount + 1, mFrameN.length);
            }
            if (now - mLastFramesAt >= 500) {
                mLastFramesAt = now;
                String f = "";
                int newest = (mFrameHead + mFrameN.length - 1) % mFrameN.length, oldest = -1;
                for (int k = mFrameCount - 1; k >= 1; k--) {  // the oldest sample no more than 2 s old
                    int idx = (mFrameHead + mFrameN.length - 1 - k) % mFrameN.length;
                    if (now - mFrameT[idx] <= 2050) {
                        oldest = idx;
                        break;
                    }
                }
                if (oldest >= 0 && mFrameT[newest] - mFrameT[oldest] >= 900) {
                    double fps = (mFrameN[newest] - mFrameN[oldest]) * 1000.0 / (mFrameT[newest] - mFrameT[oldest]);
                    if (mShownFps < 0 || Math.abs(fps - mShownFps) >= 1.0) mShownFps = (int) Math.round(fps);
                    f = mShownFps + " FPS";
                } else if (mShownFps >= 0) {
                    f = mShownFps + " FPS";
                }
                if (mFps && !f.equals(mFpsText)) dirty = true;
                mFpsText = f;
            }
            // Clock and battery.
            Calendar cal = Calendar.getInstance();
            String clock = android.text.format.DateFormat.is24HourFormat(getContext())
                    ? String.format(Locale.ROOT, "%02d:%02d", cal.get(Calendar.HOUR_OF_DAY), cal.get(Calendar.MINUTE))
                    : String.format(Locale.ROOT, "%d:%02d %s", (cal.get(Calendar.HOUR) + 11) % 12 + 1,
                            cal.get(Calendar.MINUTE), cal.get(Calendar.AM_PM) == Calendar.AM ? "AM" : "PM");
            if (!clock.equals(mClock)) {
                mClock = clock;
                dirty = true;
            }
            if (now - mLastBatteryAt >= 5000 || mLastBatteryAt == 0) {
                mLastBatteryAt = now;
                BatteryManager bm = (BatteryManager) getContext().getSystemService(Context.BATTERY_SERVICE);
                if (bm != null) {
                    int pct = bm.getIntProperty(BatteryManager.BATTERY_PROPERTY_CAPACITY);
                    if (pct < 0 || pct > 100) pct = -1;
                    boolean charging = pluggedIn(bm);
                    if (pct != mBatteryPct || charging != mCharging) dirty = true;
                    mBatteryPct = pct;
                    mCharging = charging;
                    mBattery = pct < 0 ? "" : pct + "%";
                }
            }
            mAnimating = animating(now);
            if (dirty || mAnimating) invalidate();
        }

        /**
         * A charger is connected. Not BatteryManager.isCharging(): under 90 % that stays false until the level has gone
         * up and 15 more minutes have passed, and turns false again when the game uses more than the charger gives.
         */
        private boolean pluggedIn(BatteryManager bm) {
            try {
                // The last battery broadcast, kept by Android: no receiver stays registered.
                Intent b = getContext().registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
                if (b != null) return b.getIntExtra(BatteryManager.EXTRA_PLUGGED, 0) != 0;
            } catch (Exception ignored) {
                // asked the other way
            }
            return bm.isCharging();
        }

        private boolean mAnimating;

        /** Something moves: the damage trail, the souls counter fading, low HP pulsing, the idle flame. */
        private static final long DIE_FADE_MS = 3000;  // the page's slow fade to black on death
        private long mDiedAt;  // when the player died (0: alive)
        private static final long BACK_IN_MS = 600;  // the quick fade back in on the loading screen after a death
        private long mFromBlackAt = -BACK_IN_MS;

        private boolean animating(long now) {
            if (mView != VIEW_PLAY && now - mFromBlackAt < BACK_IN_MS) return true;
            if (mView == VIEW_PLAY && mInGame && mDiedAt != 0 && now - mDiedAt < DIE_FADE_MS) return true;
            if (mView == VIEW_LIT) return true;  // the fire
            if (mView == VIEW_UNLIT) return mFire.active(now);
            if (now - mViewAt < 450) return true;  // fading in
            if (mTrail > mHp) return true;
            if (mSoulDelta != 0 && now - mSoulDeltaAt < 3000) return true;
            if (mGaugeCount > 0) return true;  // an ailment bar moves
            return mHp > 0 && mHp < mMaxHp * 0.3f;
        }

        /** The effect icons and ailment bars out of mSt; true if anything shown changed. */
        private boolean readEffects() {
            boolean changed = false;
            int n = Math.max(0, Math.min(MAX_EFFECTS, mSt[ST_EFFECTS]));
            if (n != mEffectCount) changed = true;
            mEffectCount = n;
            for (int i = 0; i < n; i++) {
                int id = mSt[ST_EFFECTS + 1 + i];
                if (id != mEffects[i]) changed = true;
                mEffects[i] = id;
            }
            int g = Math.max(0, Math.min(MAX_GAUGES, mSt[ST_GAUGES]));
            if (g != mGaugeCount) changed = true;
            mGaugeCount = g;
            for (int i = 0; i < g; i++) {
                int o = ST_GAUGES + 1 + 3 * i;
                float fill = Math.max(0, Math.min(1000, mSt[o + 2])) / 1000f;
                if (mSt[o] != mGaugeIcon[i] || mSt[o + 1] != mGaugeMode[i] || Math.abs(fill - mGaugeFill[i]) > 0.002f)
                    changed = true;
                mGaugeIcon[i] = mSt[o];
                mGaugeMode[i] = mSt[o + 1];
                mGaugeFill[i] = fill;
            }
            return changed;
        }

        // ---- drawing ------------------------------------------------------------------------------------------

        @Override
        protected void onDraw(Canvas c) {
            if (dark()) {
                c.drawColor(0xFF000000);
                return;
            }
            final long now = SystemClock.uptimeMillis();
            if (mBackground == null && getWidth() > 0 && getHeight() > 0) mBackground = background(getWidth(), getHeight());
            c.drawColor(0xFF000000);
            if (mView == VIEW_PLAY && mInGame && sBackgrounds) mArea.draw(c, this, now);
            if (mBackground != null) c.drawBitmap(mBackground, 0, 0, null);

            // The damage trail shrinks to the HP after a short hold.
            if (mTrail > mHp) {
                long since = now - mHitAt;
                if (since > 450) mTrail = Math.max(mHp, mTrail - mMaxHp * 0.045f);
            }

            if (mView != VIEW_PLAY) {  // title / loading: black, one bonfire, nothing else
                c.drawColor(0xFF000000);
                c.save();
                c.translate(mOffX, mOffY);
                c.scale(mScale, mScale);
                drawBonfire(c, now, mView == VIEW_LIT);
                if (mView == VIEW_UNLIT && mSparking && mSparks != null) {
                    c.save();
                    c.clipRect(0, 115, W, H);
                    mSparking = titleReady(now) && mSparks.draw(c, now);
                    c.restore();
                    if (mSparking) postInvalidateOnAnimation();
                }
                drawTopBar(c, false);
                c.restore();
                if (now - mFromBlackAt < BACK_IN_MS) {  // back from a death: out of the black
                    float x = (now - mFromBlackAt) / (float) BACK_IN_MS;
                    c.drawColor(Math.round((1f - x * x * (3 - 2 * x)) * 255) << 24);
                }
                return;
            }
            final float fade = Math.min(1f, (now - mViewAt) / 450f);
            if (fade < 1f) c.saveLayerAlpha(0, 0, getWidth(), getHeight(), Math.round(fade * 255));
            c.save();
            c.translate(mOffX, mOffY);
            c.scale(mScale, mScale);
            drawTopBar(c, true);
            if (mInGame) {
                drawGauges(c, now);
                drawEffects(c);
                drawAilments(c);
                drawEquipment(c);
                drawSoulsPlaque(c, now);  // (the Estus count is on the quick item slot)
            } else {
                drawBonfire(c, now, false);
            }
            // Both labels at one size: the largest (up to 34) at which each fits its button.
            final float bs = Math.min(buttonTextSize(mMenuBtn, Strings.t("cmp_menu")),
                    buttonTextSize(mSleepBtn, Strings.t("cmp_sleep")));
            drawButton(c, mMenuBtn, Strings.t("cmp_menu"), mPressed == 0, bs);
            drawButton(c, mSleepBtn, Strings.t("cmp_sleep"), mPressed == 1, bs);
            c.restore();
            if (mInGame && mHp > 0 && mHp < mMaxHp * 0.3f) lowHpEdges(c, now);
            if (mInGame && mDiedAt != 0) {
                // Death: everything slowly fades to black, and stays black until the player is back.
                float x = Math.min(1f, (now - mDiedAt) / (float) DIE_FADE_MS);
                c.drawColor(Math.round(x * x * (3 - 2 * x) * 255) << 24);
            }
            if (fade < 1f) c.restore();
        }

        /** What is drawn over the area scenery once per size: nothing for now (the frame was removed). */
        private Bitmap background(int w, int h) {
            Bitmap b = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
            Canvas c = new Canvas(b);
            // A thin inset frame, like the game's menus.
            c.translate(mOffX, mOffY);
            c.scale(mScale, mScale);
            // (No frame: the gold border was taken off at the user's request.)
            return b;
        }

        private void text(Canvas c, String s, float x, float y, float size, int color, Paint.Align align, boolean bold,
                float spacing) {
            mText.setTypeface(bold ? mSerifBold : mSerif);
            mText.setTextSize(size);
            mText.setColor(color);
            mText.setTextAlign(align);
            mText.setLetterSpacing(spacing);
            mText.setShadowLayer(size * 0.12f, 0, size * 0.05f, 0xC0000000);
            c.drawText(s, x, y, mText);
            mText.clearShadowLayer();
        }

        private String upper(String s) {
            return s.toUpperCase(Locale.getDefault());
        }

        /** A gold hairline fading out at both ends, with a small diamond in the middle. */
        private void divider(Canvas c, float y) {
            mFill.setShader(new LinearGradient(120, 0, W - 120, 0, new int[] {0x00C9A55C, 0x99C9A55C, 0x00C9A55C},
                    null, Shader.TileMode.CLAMP));
            c.drawRect(120, y - 1f, W - 120, y + 1f, mFill);
            mFill.setShader(null);
            mPath.reset();
            mPath.moveTo(W / 2, y - 9);
            mPath.lineTo(W / 2 + 9, y);
            mPath.lineTo(W / 2, y + 9);
            mPath.lineTo(W / 2 - 9, y);
            mPath.close();
            mFill.setColor(GOLD);
            c.drawPath(mPath, mFill);
        }

        /** The time and battery; with `full`, also the frame rate and the divider under them. */
        private void drawTopBar(Canvas c, boolean full) {
            text(c, mClock, 70, 84, 40, PARCHMENT, Paint.Align.LEFT, false, 0.02f);
            if (full && mFps && !mFpsText.isEmpty()) text(c, mFpsText, W / 2, 84, 32, GOLD, Paint.Align.CENTER, false, 0.08f);
            if (!mBattery.isEmpty()) {
                // Battery outline, fill and percentage, right-aligned.
                float right = W - 70, top = 56, bw = 54, bh = 28;
                float left = right - bw;
                mStroke.setStrokeWidth(3f);
                mStroke.setColor(DIM);
                mR.set(left, top, right - 6, top + bh);
                c.drawRoundRect(mR, 5, 5, mStroke);
                mFill.setColor(DIM);
                c.drawRect(right - 6, top + 8, right, top + bh - 8, mFill);
                int col = mCharging ? SP_HI : mBatteryPct <= 15 ? HP_HI : PARCHMENT;
                mFill.setColor(col);
                float inner = (bw - 6 - 8) * Math.max(0, Math.min(100, mBatteryPct)) / 100f;
                c.drawRect(left + 4, top + 4, left + 4 + inner, top + bh - 4, mFill);
                if (mCharging) {
                    // A small lightning bolt in the middle of the battery, outlined so it shows on any fill.
                    float bx = left + (bw - 6) / 2f, by = top + bh / 2f, s = bh * 0.42f;
                    mPath.reset();
                    mPath.moveTo(bx + s * 0.15f, by - s);
                    mPath.lineTo(bx - s * 0.55f, by + s * 0.12f);
                    mPath.lineTo(bx - s * 0.02f, by + s * 0.12f);
                    mPath.lineTo(bx - s * 0.18f, by + s);
                    mPath.lineTo(bx + s * 0.55f, by - s * 0.15f);
                    mPath.lineTo(bx + s * 0.02f, by - s * 0.15f);
                    mPath.close();
                    mStroke.setStrokeWidth(3f);
                    mStroke.setStrokeJoin(Paint.Join.ROUND);
                    mStroke.setColor(0xFF0B0B0B);
                    c.drawPath(mPath, mStroke);
                    mFill.setColor(0xFFFFF4D6);
                    c.drawPath(mPath, mFill);
                }
                text(c, mBattery, left - 14, 84, 36, PARCHMENT, Paint.Align.RIGHT, false, 0.02f);
            }
            if (full) divider(c, 118);
        }

        // ---- the in-game page (the layout of the user's mockup) --------------------------------------------------

        /** Humanity counter at the top left; HP and stamina gauges to its right. */
        private void drawGauges(Canvas c, long now) {
            final float cx = 200, cy = 300;
            final boolean low = mHp > 0 && mHp < mMaxHp * 0.3f;
            final float pulse = low ? 0.5f + 0.5f * (float) Math.sin(now / 160.0) : 0f;
            final float l = 366, r = W - 62;
            if (GameArt.ready()) {
                humanityArt(c, cx, cy, 124);
                gauge(c, l, 206, r, 296, mHp / (float) mMaxHp, mTrail / mMaxHp, GameArt.sRed, mHpGain, pulse);
                gauge(c, l, 352, r, 424, mSp / (float) mMaxSp, 0f, GameArt.sGreen, mSpGain, 0f);
                gaugeNumbers(l, r, c);
                return;
            }
            // Before the game's art is read (or without it): our own orb and bars.
            mFill.setShader(new RadialGradient(cx - 40, cy - 44, 168, new int[] {0xFF4A4238, 0xFF1A1612, 0xFF060505},
                    new float[] {0f, 0.55f, 1f}, Shader.TileMode.CLAMP));
            c.drawCircle(cx, cy, 112, mFill);
            mFill.setShader(null);
            mStroke.setStrokeWidth(3f);
            mStroke.setColor(GOLD_DIM);
            c.drawCircle(cx, cy, 112, mStroke);
            text(c, String.valueOf(mHumanity), cx, cy + 36, 104, mHollow ? DIM : PARCHMENT, Paint.Align.CENTER, false, 0f);
            bar(c, l + 8, 228, r - 8, 274, mHp / (float) mMaxHp, mTrail / mMaxHp, HP_LO, HP_HI, pulse);
            bar(c, l + 8, 370, r - 8, 406, mSp / (float) mMaxSp, 0f, SP_LO, SP_HI, 0f);
            gaugeNumbers(l, r, c);
        }

        /** HP and stamina under their gauges: the name at the left, current / maximum at the right. */
        private void gaugeNumbers(float l, float r, Canvas c) {
            text(c, Strings.t("cmp_hp"), l + 14, 326, 28, GOLD, Paint.Align.LEFT, true, 0.06f);
            text(c, mNumbers.format(mHp) + " / " + mNumbers.format(mMaxHp), r - 10, 326, 30, PARCHMENT,
                    Paint.Align.RIGHT, false, 0.02f);
            text(c, Strings.t("cmp_stamina"), l + 14, 456, 28, GOLD, Paint.Align.LEFT, true, 0.06f);
            text(c, mNumbers.format(mSp) + " / " + mNumbers.format(mMaxSp), r - 10, 456, 30, PARCHMENT,
                    Paint.Align.RIGHT, false, 0.02f);
        }

        // The buff and status icons: one row under the stamina gauge's numbers, as the HUD puts them under its gauge.
        private static final float EFFECT_X = 374, EFFECT_Y = 474, EFFECT_SIZE = 52, EFFECT_PITCH = 58,
                EFFECT_RIGHT = 1178;

        private void drawEffects(Canvas c) {
            if (!GameArt.ready()) return;
            float x = EFFECT_X;
            for (int i = 0; i < mEffectCount && x + EFFECT_SIZE <= EFFECT_RIGHT; i++) {
                android.graphics.Bitmap b = GameArt.effectIcon(mEffects[i]);
                if (b == null || b.getWidth() <= 1) continue;
                art(c, b, x, EFFECT_Y, x + EFFECT_SIZE, EFFECT_Y + EFFECT_SIZE, null, 255);
                x += EFFECT_PITCH;
            }
        }

        // The ailment bars (poison, toxin, bleeding, curse), right above the souls box, stacked upwards from it in
        // that order (rarely more than one), each as the HUD draws one: the ailment's icon, then a short gauge of the game's
        // pieces (its grey well, the yellow fill, the ticked frame and its two end pieces).
        private static final float AIL_LEFT = 812, AIL_RIGHT = 1175, AIL_BOTTOM = 744, AIL_ICON = 60, AIL_PITCH = 68;

        private void drawAilments(Canvas c) {
            if (!GameArt.ready() || GameArt.sAbFrame == null) return;
            for (int i = 0; i < mGaugeCount; i++) {
                final float t = AIL_BOTTOM - AIL_ICON - (mGaugeCount - 1 - i) * AIL_PITCH;
                android.graphics.Bitmap icon = GameArt.effectIcon(mGaugeIcon[i]);
                if (icon != null) art(c, icon, AIL_LEFT, t, AIL_LEFT + AIL_ICON, t + AIL_ICON, null, 255);
                ailmentGauge(c, AIL_LEFT + AIL_ICON, t, AIL_RIGHT, t + AIL_ICON, mGaugeFill[i]);
            }
        }

        /**
         * One ailment gauge in (l, t, r, b), laid out as the HUD's "F20_state_abnormal_bar" (its units: icon 0-29,
         * end pieces 31-38 and 248-255 high 6-25, frame 37-249 high 5-25, fill 39-247 high 8-21, of a 28-high row).
         */
        private void ailmentGauge(Canvas c, float l, float t, float r, float b, float frac) {
            final float u = (b - t) / 28f;  // one HUD unit
            final float x0 = l + 2 * u, x1 = r;  // the row from the left end piece (31) to the right one's end (255)
            final float span = (x1 - x0) / 224f;  // horizontal units, stretched to the width
            final float fx0 = x0 + 8 * span, fx1 = x0 + 216 * span;
            art(c, GameArt.sAbWell, fx0, t + 8 * u, fx1, t + 21 * u, mDimGain, 200);
            if (frac > 0f) art(c, GameArt.sYellow, fx0, t + 8 * u, fx0 + (fx1 - fx0) * frac, t + 21 * u, mAilGain, 255);
            art(c, GameArt.sAbFrame, x0 + 6 * span, t + 5 * u, x0 + 218 * span, t + 25 * u, null, 255);
            // The end pieces: the right one as cut, the left one mirrored.
            final float cw = 7 * span;
            c.save();
            c.scale(-1f, 1f, x0 + cw / 2f, 0);
            art(c, GameArt.sAbCap, x0, t + 6 * u, x0 + cw, t + 25 * u, null, 255);
            c.restore();
            art(c, GameArt.sAbCap, x1 - cw, t + 6 * u, x1, t + 25 * u, null, 255);
        }

        // The equipment cross (as the game's HUD lays it out): left hand, spell (top), right hand, quick item
        // (bottom). Each slot's rectangle in design space.
        private static final RectF SLOT_LEFT = new RectF(75, 688, 235, 878), SLOT_TOP = new RectF(238, 595, 393, 780),
                SLOT_RIGHT = new RectF(400, 690, 550, 878), SLOT_BOTTOM = new RectF(238, 790, 393, 975);

        private void drawEquipment(Canvas c) {
            slot(c, SLOT_LEFT, GameArt.sSlotLeft, GameItems.weaponIcon(mLeft), -1);
            slot(c, SLOT_RIGHT, GameArt.sSlotRight, GameItems.weaponIcon(mRight), -1);
            slot(c, SLOT_TOP, GameArt.sSlotTop, mSpell >= 0 ? GameItems.spellIcon(mSpell) : -1, mSpell >= 0 ? mSpellUses : -1);
            slot(c, SLOT_BOTTOM, GameArt.sSlotBottom, mItem >= 0 ? GameItems.goodsIcon(mItem) : -1,
                    mItem >= 0 ? mItemCount : -1);
            if (!GameItems.ready()) return;
            // Titles, placed in the free space around the cross like the game's HUD names its spell and item.
            final int col = PARCHMENT;
            if (mSpell >= 0) title(c, GameItems.spellName(mSpell), 408, 642, 452, 30, col, Paint.Align.LEFT);
            if (mRight >= 0) sideTitle(c, GameItems.weaponName(mRight), 566, 796, col);
            if (mItem >= 0) sideTitle(c, GameItems.goodsName(mItem), 408, 938, col);
            if (mLeft >= 0) {
                // Above the left slot, centred on it: two lines if the name is long.
                String n = GameItems.weaponName(mLeft);
                if (n != null) {
                    String[] lines = wrap(n, 158, 26);
                    float y = SLOT_LEFT.top - 16 - (lines.length - 1) * 30;
                    for (String line : lines) {
                        title(c, line, SLOT_LEFT.centerX(), y, 158, 26, col, Paint.Align.CENTER);
                        y += 30;
                    }
                }
            }
        }

        /** One slot: the game's frame, the item's icon in it, and a count at its lower right (if count >= 0). */
        private void slot(Canvas c, RectF r, android.graphics.Bitmap frame, int iconNumber, int count) {
            if (frame != null) {
                art(c, frame, r.left, r.top, r.right, r.bottom, null, 255);
            } else {
                mR.set(r.left + 8, r.top + 8, r.right - 8, r.bottom - 8);
                mFill.setColor(0xFF111317);
                c.drawRoundRect(mR, 10, 10, mFill);
            }
            android.graphics.Bitmap icon = iconNumber >= 0 && GameArt.ready() ? GameArt.icon(iconNumber) : null;
            if (icon != null && icon.getWidth() > 1) {
                float ih = r.height() * 0.80f, iw = ih * icon.getWidth() / icon.getHeight();
                float x = r.centerX() - iw / 2f, y = r.centerY() - ih / 2f;
                art(c, icon, x, y, x + iw, y + ih, null, 255);
            }
            if (count >= 0) text(c, String.valueOf(count), r.right - 18, r.bottom - 22, 34, PARCHMENT, Paint.Align.RIGHT, false, 0f);
        }

        /**
         * A title right of its slot, clear of the souls box and the Menu button (both start at SOULS_PLAQUE.left): one
         * line at baseline y, or two around it if the name is long. A line still too wide is drawn smaller.
         */
        private void sideTitle(Canvas c, String s, float x, float y, int color) {
            if (s == null || s.isEmpty()) return;
            final float max = SOULS_PLAQUE.left - 14 - x, gap = 34;
            String[] lines = wrap(s, max, 30);
            y -= (lines.length - 1) * gap / 2f;
            for (String line : lines) {
                float size = 30;
                mText.setTypeface(mSerif);
                mText.setLetterSpacing(0.02f);
                mText.setTextSize(size);
                while (size > 22 && mText.measureText(line) > max) mText.setTextSize(--size);
                title(c, line, x, y, max, size, color, Paint.Align.LEFT);
                y += gap;
            }
        }

        /** A one-line title, shortened with "…" to fit maxWidth. */
        private void title(Canvas c, String s, float x, float y, float maxWidth, float size, int color, Paint.Align align) {
            if (s == null || s.isEmpty()) return;
            mText.setTypeface(mSerif);
            mText.setTextSize(size);
            mText.setLetterSpacing(0.02f);
            if (mText.measureText(s) > maxWidth) {
                while (s.length() > 1 && mText.measureText(s + "…") > maxWidth) s = s.substring(0, s.length() - 1).trim();
                s = s + "…";
            }
            text(c, s, x, y, size, color, align, false, 0.02f);
        }

        /** Words into at most two lines of maxWidth (the second shortened by title()). */
        private String[] wrap(String s, float maxWidth, float size) {
            mText.setTypeface(mSerif);
            mText.setTextSize(size);
            mText.setLetterSpacing(0.02f);
            if (mText.measureText(s) <= maxWidth) return new String[] {s};
            if (s.indexOf(' ') < 0 && s.charAt(0) >= 0x2E80) {  // Japanese, Chinese: no spaces, any character ends a line
                int n = Math.max(1, mText.breakText(s, true, maxWidth, null));
                return n >= s.length() ? new String[] {s} : new String[] {s.substring(0, n), s.substring(n)};
            }
            String[] words = s.split(" ");
            StringBuilder first = new StringBuilder();
            int i = 0;
            for (; i < words.length; i++) {
                String next = first.length() == 0 ? words[i] : first + " " + words[i];
                if (first.length() > 0 && mText.measureText(next) > maxWidth) break;
                first.setLength(0);
                first.append(next);
            }
            if (i >= words.length) return new String[] {first.toString()};
            StringBuilder rest = new StringBuilder();
            for (; i < words.length; i++) rest.append(rest.length() == 0 ? "" : " ").append(words[i]);
            return new String[] {first.toString(), rest.toString()};
        }

        private static final RectF ESTUS_PLAQUE = new RectF(877, 640, 1175, 750), SOULS_PLAQUE = new RectF(812, 790, 1175, 897);

        /** A dark rounded plaque with a thin grey edge. */
        private void plaqueBox(Canvas c, RectF r) {
            mFill.setShader(new LinearGradient(0, r.top, 0, r.bottom, 0xFF1B1B1B, 0xFF0F0F0F, Shader.TileMode.CLAMP));
            c.drawRoundRect(r, 22, 22, mFill);
            mFill.setShader(null);
            mStroke.setStrokeWidth(2f);
            mStroke.setColor(0xFF3A3A3A);
            c.drawRoundRect(r, 22, 22, mStroke);
        }

        private void drawEstusPlaque(Canvas c) {
            final RectF r = ESTUS_PLAQUE;
            plaqueBox(c, r);
            final boolean has = mEstus > 0;
            if (GameArt.ready()) {
                android.graphics.Bitmap icon = has ? GameArt.sEstusFull : GameArt.sEstusEmpty;
                float ih = 98, iw = ih * icon.getWidth() / icon.getHeight();
                float x = r.left + 62 - iw / 2f, y = r.centerY() - ih / 2f;
                art(c, icon, x, y, x + iw, y + ih, null, 255);
            }
            if (mEstusLevel > 0) text(c, "+" + mEstusLevel, r.left + 112, r.bottom - 22, 28, GOLD, Paint.Align.LEFT, false, 0f);
            String count = mEstus < 0 ? "–" : String.valueOf(mEstus);
            text(c, count, r.right - 34, r.centerY() + 26, 74, mEstus == 0 ? DIM : PARCHMENT, Paint.Align.RIGHT, false, 0f);
        }

        private android.graphics.Bitmap mSoulIcon;

        private void drawSoulsPlaque(Canvas c, long now) {
            final RectF r = SOULS_PLAQUE;
            if (GameArt.sLeather != null) {
                // As the game's menus: a piece of dark leather, its edges ripped (no outline).
                art(c, GameArt.sLeather, r.left - 10, r.top - 10, r.right + 10, r.bottom + 10, null, 255);
            } else {
                plaqueBox(c, r);
            }
            if (mSoulIcon == null && GameArt.ready()) {
                android.graphics.Bitmap cell = GameArt.icon(GameArt.SOUL_ICON);
                if (cell != null && cell.getWidth() > 1) mSoulIcon = GameArt.trimmed(cell);  // the wisp alone
            }
            if (mSoulIcon != null) {
                // The wisp fitted into the plaque's height (it fills little of its icon cell), centred where the
                // Estus flask sits above it, a little larger than the flask.
                float ih = 70, iw = ih * mSoulIcon.getWidth() / mSoulIcon.getHeight();
                float x = r.left + 66 - iw / 2f, y = r.centerY() - ih / 2f;
                art(c, mSoulIcon, x, y, x + iw, y + ih, null, 255);
            }
            String n = mNumbers.format(mSouls);
            float size = n.length() > 9 ? 44 : n.length() > 7 ? 52 : 62;
            text(c, n, r.right - 40, r.centerY() + size * 0.35f, size, PARCHMENT, Paint.Align.RIGHT, false, 0.01f);
            final long since = now - mSoulDeltaAt;
            if (mSoulDelta != 0 && since < 3000) {  // souls gained or spent: a small figure rising off the plaque
                float a = since < 2000 ? 1f : 1f - (since - 2000) / 1000f;
                int base = mSoulDelta > 0 ? GOLD : 0xFFB0574A;
                int col = (Math.round(a * 255) << 24) | (base & 0xFFFFFF);
                String s = (mSoulDelta > 0 ? "+" : "−") + mNumbers.format(Math.abs(mSoulDelta));
                text(c, s, r.right - 40, r.top - 16 - Math.min(1f, since / 2000f) * 10, 28, col, Paint.Align.RIGHT, false, 0.02f);
            }
        }

        private void drawStatus(Canvas c, long now) {
            if (GameArt.ready()) {
                drawStatusArt(c, now);
                return;
            }
            // Humanity: a dark orb with a soft glow, the number in the middle.
            final float cx = 200, cy = 300, r = 112;
            mFill.setShader(new RadialGradient(cx, cy, r * 1.5f, new int[] {mHumanity > 0 ? 0x40E9DFC7 : 0x18E9DFC7, 0x00000000},
                    null, Shader.TileMode.CLAMP));
            c.drawCircle(cx, cy, r * 1.5f, mFill);
            mFill.setShader(new RadialGradient(cx - r * 0.35f, cy - r * 0.4f, r * 1.4f,
                    new int[] {0xFF4A4238, 0xFF1A1612, 0xFF060505}, new float[] {0f, 0.55f, 1f}, Shader.TileMode.CLAMP));
            c.drawCircle(cx, cy, r, mFill);
            mFill.setShader(null);
            mStroke.setStrokeWidth(3f);
            mStroke.setColor(GOLD_DIM);
            c.drawCircle(cx, cy, r, mStroke);
            mStroke.setStrokeWidth(1.5f);
            mStroke.setColor(0x55C9A55C);
            c.drawCircle(cx, cy, r - 10, mStroke);
            text(c, String.valueOf(mHumanity), cx, cy + 36, 104, PARCHMENT, Paint.Align.CENTER, false, 0f);
            text(c, upper(Strings.t("cmp_humanity")), cx, cy + r + 54, 26, DIM, Paint.Align.CENTER, false, 0.14f);

            // HP and stamina bars.
            final float left = 380, right = W - 70;
            text(c, Strings.t("cmp_hp"), left, 206, 32, GOLD, Paint.Align.LEFT, true, 0.06f);
            text(c, mNumbers.format(mHp) + " / " + mNumbers.format(mMaxHp), right, 206, 34, PARCHMENT, Paint.Align.RIGHT,
                    false, 0.02f);
            final boolean low = mHp > 0 && mHp < mMaxHp * 0.3f;
            float pulse = low ? 0.5f + 0.5f * (float) Math.sin(now / 160.0) : 0f;
            bar(c, left, 226, right, 280, mHp / (float) mMaxHp, mTrail / mMaxHp, HP_LO, HP_HI, pulse);
            text(c, Strings.t("cmp_stamina"), left, 346, 28, GOLD, Paint.Align.LEFT, true, 0.06f);
            text(c, mNumbers.format(mSp) + " / " + mNumbers.format(mMaxSp), right, 346, 30, PARCHMENT, Paint.Align.RIGHT,
                    false, 0.02f);
            bar(c, left, 364, right, 402, mSp / (float) mMaxSp, 0f, SP_LO, SP_HI, 0f);
        }

        /** drawStatus with the game's own HUD pieces (GameArt). */
        private void drawStatusArt(Canvas c, long now) {
            final float cx = 200, cy = 300, r = 124;
            humanityArt(c, cx, cy, r);
            text(c, upper(Strings.t("cmp_humanity")), cx, cy + r + 50, 26, DIM, Paint.Align.CENTER, false, 0.14f);
            final float left = 370, right = W - 62;
            text(c, Strings.t("cmp_hp"), left + 12, 200, 32, GOLD, Paint.Align.LEFT, true, 0.06f);
            text(c, mNumbers.format(mHp) + " / " + mNumbers.format(mMaxHp), right - 8, 200, 34, PARCHMENT,
                    Paint.Align.RIGHT, false, 0.02f);
            final boolean low = mHp > 0 && mHp < mMaxHp * 0.3f;
            float pulse = low ? 0.5f + 0.5f * (float) Math.sin(now / 160.0) : 0f;
            gauge(c, left, 206, right, 290, mHp / (float) mMaxHp, mTrail / mMaxHp, GameArt.sRed, mHpGain, pulse);
            text(c, Strings.t("cmp_stamina"), left + 12, 352, 28, GOLD, Paint.Align.LEFT, true, 0.06f);
            text(c, mNumbers.format(mSp) + " / " + mNumbers.format(mMaxSp), right - 8, 352, 30, PARCHMENT,
                    Paint.Align.RIGHT, false, 0.02f);
            gauge(c, left, 358, right, 428, mSp / (float) mMaxSp, 0f, GameArt.sGreen, mSpGain, 0f);
        }

        /** A HUD bar: dark well, coloured fill, pale damage trail, thin gold frame. */
        private void bar(Canvas c, float l, float t, float r, float b, float frac, float trail, int lo, int hi, float glow) {
            frac = Math.max(0f, Math.min(1f, frac));
            trail = Math.max(frac, Math.min(1f, trail));
            final float rad = (b - t) * 0.22f;
            mR.set(l, t, r, b);
            mFill.setColor(0xFF0C0A08);
            c.drawRoundRect(mR, rad, rad, mFill);
            final float w = r - l - 8;
            if (trail > frac) {
                mFill.setColor(0xCCD9B27A);
                mR.set(l + 4 + w * frac, t + 4, l + 4 + w * trail, b - 4);
                c.drawRect(mR, mFill);
            }
            if (frac > 0f) {
                mFill.setShader(new LinearGradient(0, t, 0, b, new int[] {hi, lo, lo}, new float[] {0f, 0.6f, 1f},
                        Shader.TileMode.CLAMP));
                mR.set(l + 4, t + 4, l + 4 + w * frac, b - 4);
                c.drawRoundRect(mR, rad * 0.6f, rad * 0.6f, mFill);
                mFill.setShader(null);
                // Shine along the top edge.
                mFill.setColor(0x30FFFFFF);
                c.drawRect(l + 6, t + 6, l + 4 + w * frac - 2, t + 6 + (b - t) * 0.16f, mFill);
            }
            mR.set(l, t, r, b);
            mStroke.setStrokeWidth(2.5f);
            mStroke.setColor(glow > 0f ? blend(GOLD_DIM, 0xFFFF5A3C, glow) : GOLD_DIM);
            c.drawRoundRect(mR, rad, rad, mStroke);
        }

        private static ColorMatrixColorFilter gain(float g) {
            ColorMatrix m = new ColorMatrix();
            m.setScale(g, g, g, 1f);
            return new ColorMatrixColorFilter(m);
        }

        /** A bitmap into a rectangle, with an optional colour filter and alpha. */
        private void art(Canvas c, android.graphics.Bitmap b, float l, float t, float r, float bt,
                ColorMatrixColorFilter f, int alpha) {
            if (b == null || r <= l || bt <= t) return;
            mSrc.set(0, 0, b.getWidth(), b.getHeight());
            mR.set(l, t, r, bt);
            mArt.setColorFilter(f);
            mArt.setAlpha(alpha);
            c.drawBitmap(b, mSrc, mR, mArt);
            mArt.setColorFilter(null);
            mArt.setAlpha(255);
        }

        /**
         * A HUD gauge from the game's pieces: the grey well, the fill (stretched to the value), the yellow damage
         * trail, and the game's frame with its ticks over them. (l, t, r, b) is the frame's rectangle.
         */
        private void gauge(Canvas c, float l, float t, float r, float b, float frac, float trail,
                android.graphics.Bitmap fill, ColorMatrixColorFilter gain, float glow) {
            frac = Math.max(0f, Math.min(1f, frac));
            trail = Math.max(frac, Math.min(1f, trail));
            final float h = b - t, it = t + h * GameArt.FRAME_TOP, ib = t + h * GameArt.FRAME_BOTTOM;
            final float x0 = l + h * 0.05f, x1 = r - h * 0.03f, w = x1 - x0;
            art(c, GameArt.sGrey, x0, it, x1, ib, mDimGain, 200);
            if (trail > frac) art(c, GameArt.sYellow, x0 + w * frac, it, x0 + w * trail, ib, null, 230);
            if (frac > 0f) art(c, fill, x0, it, x0 + w * frac, ib, gain, 255);
            if (glow > 0f) {  // low HP: the fill flares
                mFill.setColor((Math.round(glow * 90) << 24) | 0xFF5A3C);
                c.drawRect(x0, it, x0 + w * frac, ib, mFill);
            }
            art(c, GameArt.sFrame, l, t, r, b, null, 255);
        }

        /** The HUD's humanity counter: stone disc, dark ring, pale ring, two glowing digits. */
        private void humanityArt(Canvas c, float cx, float cy, float r) {
            art(c, GameArt.sDisc, cx - r * 0.9f, cy - r * 0.84f, cx + r * 0.9f, cy + r * 0.84f, null, 255);
            art(c, GameArt.sRingBlack, cx - r, cy - r, cx + r, cy + r, null, 255);
            art(c, GameArt.sRingWhite, cx - r, cy - r, cx + r, cy + r, null, 160);
            String n = String.format(Locale.ROOT, "%02d", Math.max(0, Math.min(99, mHumanity)));
            final float gh = r * 1.34f;  // glyph height (the glow above the digit included): as big as the HUD's
            float total = 0;
            float[] ws = new float[n.length()];
            for (int i = 0; i < n.length(); i++) {
                android.graphics.Bitmap g = GameArt.sDigits[n.charAt(i) - '0'];
                ws[i] = g.getWidth() * gh / g.getHeight();
                total += ws[i] * 0.84f;
            }
            float x = cx - total / 2f - ws[ws.length - 1] * 0.08f;
            // Grey while hollow, white once human, like the HUD.
            ColorMatrixColorFilter tint = mHollow ? mHollowGain : null;
            for (int i = 0; i < n.length(); i++) {
                art(c, GameArt.sDigits[n.charAt(i) - '0'], x, cy - gh * 0.58f, x + ws[i], cy + gh * 0.42f, tint, 255);
                x += ws[i] * 0.84f;
            }
        }

        private static int blend(int a, int b, float t) {
            int ar = a >> 16 & 255, ag = a >> 8 & 255, ab = a & 255, br = b >> 16 & 255, bg = b >> 8 & 255, bb = b & 255;
            return 0xFF000000 | Math.round(ar + (br - ar) * t) << 16 | Math.round(ag + (bg - ag) * t) << 8
                    | Math.round(ab + (bb - ab) * t);
        }

        private void plaque(Canvas c, float l, float t, float r, float b, String label) {
            mR.set(l, t, r, b);
            mFill.setShader(new LinearGradient(0, t, 0, b, 0xFF1A1A1A, 0xFF101010, Shader.TileMode.CLAMP));
            c.drawRoundRect(mR, 20, 20, mFill);
            mFill.setShader(null);
            mStroke.setStrokeWidth(2f);
            mStroke.setColor(0xFF3C3C3C);
            c.drawRoundRect(mR, 20, 20, mStroke);
            text(c, upper(label), l + 30, t + 50, 26, DIM, Paint.Align.LEFT, false, 0.14f);
        }

        private void drawEstus(Canvas c) {
            final float l = 70, t = 540, r = 590, b = 830;
            plaque(c, l, t, r, b, Strings.t("cmp_estus"));
            final float fx = l + 110, fy = t + 170;
            final boolean has = mEstus > 0;
            if (GameArt.ready()) {
                // The game's own icon: the filled flask, or the empty one at 0 (or before it is found).
                android.graphics.Bitmap icon = has ? GameArt.sEstusFull : GameArt.sEstusEmpty;
                float ih = 184, iw = ih * icon.getWidth() / icon.getHeight();
                art(c, icon, fx - iw / 2f, t + 84, fx + iw / 2f, t + 84 + ih, null, 255);
            } else {
                drawFlask(c, fx, fy, has);
            }
            String count = mEstus < 0 ? "–" : String.valueOf(mEstus);
            text(c, count, l + 250, t + 205, 120, mEstus == 0 ? DIM : PARCHMENT, Paint.Align.LEFT, false, 0f);
            if (mEstusLevel > 0) {
                mText.setTextSize(120);
                mText.setTypeface(mSerif);
                float cw = mText.measureText(count);
                text(c, "+" + mEstusLevel, l + 250 + cw + 18, t + 205, 44, GOLD, Paint.Align.LEFT, false, 0f);
            }
        }

        /** Our own flask drawing (before the game's icon is loaded, or without it). */
        private void drawFlask(Canvas c, float fx, float fy, boolean has) {
            // Glow behind a filled flask.
            if (has) {
                mFill.setShader(new RadialGradient(fx, fy + 20, 120, new int[] {0x55F2A43A, 0x00F2A43A}, null,
                        Shader.TileMode.CLAMP));
                c.drawCircle(fx, fy + 20, 120, mFill);
                mFill.setShader(null);
            }
            // The flask: round body, neck, lip.
            mPath.reset();
            mPath.addCircle(fx, fy + 30, 58, Path.Direction.CW);
            mPath.addRect(fx - 17, fy - 58, fx + 17, fy - 10, Path.Direction.CW);
            if (has) {
                c.save();
                c.clipPath(mPath);
                mFill.setShader(new LinearGradient(0, fy - 20, 0, fy + 90, new int[] {0xFFF6C35A, 0xFFD27A22, 0xFF8A3E12},
                        null, Shader.TileMode.CLAMP));
                c.drawRect(fx - 60, fy - 2, fx + 60, fy + 90, mFill);
                mFill.setShader(null);
                c.restore();
            }
            mStroke.setStrokeWidth(4f);
            mStroke.setColor(0xFF7C8A63);
            c.drawCircle(fx, fy + 30, 58, mStroke);
            c.drawRect(fx - 17, fy - 58, fx + 17, fy - 26, mStroke);
            mFill.setColor(0xFF5E4630);  // cork
            c.drawRoundRect(new RectF(fx - 22, fy - 76, fx + 22, fy - 56), 6, 6, mFill);
        }

        private void drawSouls(Canvas c, long now) {
            final float l = 630, t = 540, r = W - 70, b = 830;
            plaque(c, l, t, r, b, Strings.t("cmp_souls"));
            // A soul's wisp beside the label.
            mFill.setShader(new RadialGradient(r - 60, t + 40, 26, new int[] {0xCCF4EEDC, 0x00F4EEDC}, null,
                    Shader.TileMode.CLAMP));
            c.drawCircle(r - 60, t + 40, 26, mFill);
            mFill.setShader(null);
            text(c, mNumbers.format(mSouls), r - 34, t + 225, mSouls >= 10_000_000 ? 84 : 104, PARCHMENT,
                    Paint.Align.RIGHT, false, 0.01f);
            final long since = now - mSoulDeltaAt;
            if (mSoulDelta != 0 && since < 3000) {
                float a = since < 2000 ? 1f : 1f - (since - 2000) / 1000f;
                int base = mSoulDelta > 0 ? GOLD : 0xFFB0574A;
                int col = (Math.round(a * 255) << 24) | (base & 0xFFFFFF);
                String s = (mSoulDelta > 0 ? "+" : "−") + mNumbers.format(Math.abs(mSoulDelta));
                text(c, s, r - 34, t + 112 - Math.min(1f, since / 2000f) * 14, 40, col, Paint.Align.RIGHT, false, 0.02f);
            }
        }

        // ---- the bonfire (title and loading screens) ------------------------------------------------------------

        private final Path mBlade = new Path();
        private static final float[][] STONES = {  // ash and stones of the mound: x, y (from the base), r, shade
                {-150, -6, 15, 0.55f}, {-120, -22, 13, 0.7f}, {-92, -8, 17, 0.5f}, {-70, -34, 12, 0.8f},
                {-44, -18, 16, 0.62f}, {-18, -44, 13, 0.75f}, {10, -24, 18, 0.55f}, {36, -46, 12, 0.85f},
                {58, -14, 16, 0.6f}, {84, -32, 14, 0.72f}, {110, -10, 15, 0.52f}, {134, -24, 12, 0.66f},
                {158, -6, 13, 0.58f}, {-136, -30, 9, 0.9f}, {-30, -56, 10, 0.95f}, {70, -52, 9, 0.9f},
                {-176, -4, 10, 0.5f}, {176, -4, 11, 0.5f}};
        private static final float[][] BONES = {  // x, y, length, angle
                {-104, -30, 52, -14}, {96, -38, 46, 22}};

        /**
         * A bonfire: a coiled sword thrust into a mound of ash, stones and bones. Unlit: cold greys. Lit: flames
         * around the blade, a warm glow and rising embers. Our own drawing, centred on the page.
         */
        private void drawBonfire(Canvas c, long now, boolean lit) {
            // The game's own model when it could be read from the game files; this drawing otherwise.
            if (Bonfire3D.started() && Bonfire3D.state() != Bonfire3D.FAILED) {
                Bonfire3D.draw(getResources().getAssets(), c, BONFIRE_BOX, Math.round(BONFIRE_BOX.width() * mScale), now, mFire);
                if (mFire.active(now)) postInvalidateDelayed(33);
                return;
            }
            drawBonfire2d(c, now, lit);
        }

        private static final RectF BONFIRE_BOX = new RectF(W / 2f - 280, 250, W / 2f + 280, 810);  // smaller than the page

        /** Our own drawing, when the model is not available. */
        private void drawBonfire2d(Canvas c, long now, boolean lit) {
            final float cx = W / 2f, base = 700f;
            final double t = now / 1000.0;
            if (lit) {  // warm light on the ground and in the air
                float flick = 0.92f + 0.08f * (float) Math.sin(t * 7.1) * (float) Math.sin(t * 3.3 + 1);
                mFill.setShader(new RadialGradient(cx, base - 80, 420 * flick, new int[] {0x66E0762A, 0x22B04A18,
                        0x00000000}, new float[] {0f, 0.45f, 1f}, Shader.TileMode.CLAMP));
                c.drawCircle(cx, base - 80, 420 * flick, mFill);
                mFill.setShader(null);
            }
            // The sword, behind the front of the mound: blade into the ash, slightly leaning.
            c.save();
            c.rotate(-5f, cx, base - 30);
            final float top = base - 320, bottom = base - 20;
            mBlade.reset();
            final int steps = 24;
            for (int i = 0; i <= steps; i++) {  // left edge, twisted
                float y = top + (bottom - top) * i / steps;
                float wv = 13f - 4f * i / steps;
                float x = cx - wv + 2.2f * (float) Math.sin((y - top) / 22f);
                if (i == 0) mBlade.moveTo(x, y);
                else mBlade.lineTo(x, y);
            }
            for (int i = steps; i >= 0; i--) {  // right edge
                float y = top + (bottom - top) * i / steps;
                float wv = 13f - 4f * i / steps;
                mBlade.lineTo(cx + wv + 2.2f * (float) Math.sin((y - top) / 22f + (float) Math.PI), y);
            }
            mBlade.close();
            int b0 = lit ? 0xFF8A6A50 : 0xFF57524C, b1 = lit ? 0xFF3A2A20 : 0xFF2C2926;
            mFill.setShader(new LinearGradient(cx - 14, 0, cx + 14, 0, new int[] {b1, b0, b1}, null, Shader.TileMode.CLAMP));
            c.drawPath(mBlade, mFill);
            mFill.setShader(null);
            // The twist: short highlights across the blade.
            mStroke.setStrokeWidth(2.2f);
            mStroke.setColor(lit ? 0x90FFC98A : 0x50A8A29A);
            for (float y = top + 14; y < bottom - 10; y += 26) {
                float x = cx + 2.2f * (float) Math.sin((y - top) / 22f);
                c.drawLine(x - 9, y + 6, x + 9, y - 6, mStroke);
            }
            // Guard, grip and pommel.
            int hilt = lit ? 0xFF4A3426 : 0xFF34302C;
            mFill.setColor(hilt);
            c.drawRoundRect(new RectF(cx - 62, top - 14, cx + 62, top + 4), 6, 6, mFill);
            mFill.setColor(lit ? 0xFF3A281C : 0xFF2A2622);
            c.drawRoundRect(new RectF(cx - 9, top - 92, cx + 9, top - 12), 4, 4, mFill);
            mStroke.setStrokeWidth(2f);
            mStroke.setColor(lit ? 0x70000000 : 0x60000000);
            for (float y = top - 86; y < top - 16; y += 10) c.drawLine(cx - 9, y, cx + 9, y + 5, mStroke);
            mFill.setColor(hilt);
            c.drawCircle(cx, top - 102, 14, mFill);
            c.restore();
            if (lit) drawFire(c, cx, base, t);
            // The mound of ash.
            mPath.reset();
            mPath.moveTo(cx - 200, base);
            mPath.cubicTo(cx - 170, base - 48, cx - 80, base - 78, cx, base - 74);
            mPath.cubicTo(cx + 80, base - 78, cx + 170, base - 48, cx + 200, base);
            mPath.cubicTo(cx + 120, base + 18, cx - 120, base + 18, cx - 200, base);
            mPath.close();
            mFill.setShader(new LinearGradient(0, base - 78, 0, base + 16, lit ? new int[] {0xFF4A3A30, 0xFF1C1612}
                    : new int[] {0xFF3A3734, 0xFF151413}, null, Shader.TileMode.CLAMP));
            c.drawPath(mPath, mFill);
            mFill.setShader(null);
            for (float[] st : STONES) {
                int g = Math.round(st[3] * (lit ? 92 : 78));
                int col = lit ? (0xFF000000 | Math.min(255, g + 26) << 16 | (g + 6) << 8 | Math.max(0, g - 12))
                        : (0xFF000000 | g << 16 | g << 8 | g);
                mFill.setColor(col);
                c.drawOval(new RectF(cx + st[0] - st[2], base + st[1] - st[2] * 0.62f, cx + st[0] + st[2],
                        base + st[1] + st[2] * 0.62f), mFill);
            }
            mFill.setColor(lit ? 0xC0A08C74 : 0xA0706A62);
            for (float[] bo : BONES) {
                c.save();
                c.rotate(bo[3], cx + bo[0], base + bo[1]);
                c.drawRoundRect(new RectF(cx + bo[0] - bo[2] / 2, base + bo[1] - 3, cx + bo[0] + bo[2] / 2,
                        base + bo[1] + 3), 3, 3, mFill);
                c.drawCircle(cx + bo[0] - bo[2] / 2, base + bo[1], 4.5f, mFill);
                c.drawCircle(cx + bo[0] + bo[2] / 2, base + bo[1], 4.5f, mFill);
                c.restore();
            }
            if (lit) {  // embers in the ash glow
                for (int i = 0; i < STONES.length; i += 3) {
                    float a = 0.35f + 0.35f * (float) Math.sin(t * (2.0 + i * 0.37) + i);
                    mFill.setColor((Math.round(a * 200) << 24) | 0xFF7A2A);
                    c.drawCircle(cx + STONES[i][0] * 0.8f, base + STONES[i][1] - 6, 4f, mFill);
                }
            }
        }

        // Tongues of the fire: x offset, height, half width, seed (each sways on its own).
        private static final float[][] TONGUES = {{-58, 150, 34, 0}, {-30, 230, 40, 1}, {-6, 300, 46, 2},
                {20, 255, 42, 3}, {46, 190, 36, 4}, {70, 130, 28, 5}, {-80, 100, 24, 6}};
        // Layers from the outside in: colour at the base, height and width factors.
        private static final int[] FIRE_COLOURS = {0xF09A2A14, 0xF0D9601F, 0xF0FFA640, 0xE8FFE3A0};
        private static final float[] FIRE_H = {1f, 0.8f, 0.58f, 0.34f}, FIRE_W = {1f, 0.78f, 0.55f, 0.32f};

        /** Flames of several tongues and layers around the blade, and embers drifting up. */
        private void drawFire(Canvas c, float cx, float base, double t) {
            final float yb = base - 36;
            for (int li = 0; li < FIRE_COLOURS.length; li++) {
                final float spread = li == 0 ? 0.9f : (float) Math.pow(0.75, li);
                for (float[] tg : TONGUES) {
                    final float seed = tg[3];
                    float h = tg[1] * FIRE_H[li] * (1f + 0.12f * (float) Math.sin(t * (3.1 + seed * 0.43) + seed * 1.7));
                    float w = tg[2] * FIRE_W[li] * (1f + 0.08f * (float) Math.sin(t * 2.3 + seed));
                    float sway = (float) Math.sin(t * (1.9 + seed * 0.31) + seed) * (10 + (seed % 3) * 4) * FIRE_H[li];
                    float x0 = cx + tg[0] * spread;
                    mPath.reset();
                    mPath.moveTo(x0 - w, yb);
                    mPath.cubicTo(x0 - w * 1.1f, yb - h * 0.38f, x0 + sway * 0.4f - w * 0.45f, yb - h * 0.7f, x0 + sway, yb - h);
                    mPath.cubicTo(x0 + sway * 0.4f + w * 0.45f, yb - h * 0.7f, x0 + w * 1.1f, yb - h * 0.38f, x0 + w, yb);
                    mPath.close();
                    mFill.setShader(new LinearGradient(0, yb, 0, yb - h, FIRE_COLOURS[li], FIRE_COLOURS[li] & 0x00FFFFFF,
                            Shader.TileMode.CLAMP));
                    c.drawPath(mPath, mFill);
                }
            }
            mFill.setShader(null);
            // Embers: each rises, sways and fades over its own cycle.
            for (int i = 0; i < 18; i++) {
                double period = 2.0 + (i % 5) * 0.41;
                double ph = ((t + i * 0.53) % period) / period;
                float y = base - 90 - (float) ph * 440;
                float x = cx + (float) Math.sin(i * 12.9898) * 90 + (float) Math.sin(t * 1.7 + i) * 26 * (float) ph;
                float a = (float) (ph < 0.12 ? ph / 0.12 : 1 - (ph - 0.12) / 0.88);
                mFill.setColor((Math.round(a * 230) << 24) | (i % 3 == 0 ? 0xFFD890 : 0xFF7A32));
                c.drawCircle(x, y, i % 4 == 0 ? 3.2f : 2.2f, mFill);
            }
        }

        private float buttonTextSize(RectF r, String label) {
            mText.setTypeface(mSerif);
            mText.setLetterSpacing(0.04f);
            mText.setTextSize(34);
            float w = mText.measureText(label);
            return w > r.width() - 30 ? 34 * (r.width() - 30) / w : 34;
        }

        private void drawButton(Canvas c, RectF r, String label, boolean pressed, float size) {
            mFill.setColor(pressed ? 0xFF2E2E2E : 0xFF151515);
            c.drawRoundRect(r, 24, 24, mFill);  // no border
            text(c, label, r.centerX(), r.centerY() + size * 0.36f, size, pressed ? GOLD : PARCHMENT, Paint.Align.CENTER,
                    false, 0.04f);
        }

        /** Low HP: a slow red pulse around the screen edges. */
        private void lowHpEdges(Canvas c, long now) {
            float a = 0.35f + 0.25f * (float) Math.sin(now / 220.0);
            int edge = (Math.round(a * 255) << 24) | 0x8A0F08;
            float w = getWidth(), h = getHeight(), d = Math.min(w, h) * 0.12f;
            mFill.setShader(new LinearGradient(0, 0, 0, d, edge, 0x008A0F08, Shader.TileMode.CLAMP));
            c.drawRect(0, 0, w, d, mFill);
            mFill.setShader(new LinearGradient(0, h, 0, h - d, edge, 0x008A0F08, Shader.TileMode.CLAMP));
            c.drawRect(0, h - d, w, h, mFill);
            mFill.setShader(new LinearGradient(0, 0, d, 0, edge, 0x008A0F08, Shader.TileMode.CLAMP));
            c.drawRect(0, 0, d, h, mFill);
            mFill.setShader(new LinearGradient(w, 0, w - d, 0, edge, 0x008A0F08, Shader.TileMode.CLAMP));
            c.drawRect(w - d, 0, w, h, mFill);
            mFill.setShader(null);
        }

        // ---- touch --------------------------------------------------------------------------------------------

        // The unlit view is also used during boot and pre-game menus. Recheck the
        // live phase between polls, and leave extinguishing and its smoke alone.
        private boolean titleReady(long now) {
            if (mView != VIEW_UNLIT || mFire.active(now)) return false;
            try {
                return SettingsMenu.nativePhase() == PHASE_TITLE;
            } catch (UnsatisfiedLinkError unavailable) {
                return false;
            }
        }

        private int hit(MotionEvent e) {
            float x = (e.getX() - mOffX) / mScale, y = (e.getY() - mOffY) / mScale;
            if (inflate(mMenuBtn).contains(x, y)) return 0;
            if (inflate(mSleepBtn).contains(x, y)) return 1;
            return -1;
        }

        private final RectF mHit = new RectF();

        private RectF inflate(RectF r) {
            mHit.set(r.left - 16, r.top - 16, r.right + 16, r.bottom + 16);
            return mHit;
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            if (MODE_BLACK.equals(mMode)) return true;  // kept black: touches do nothing
            if (mView != VIEW_PLAY && !mSleeping) {
                int action = e.getActionMasked();
                if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
                    long now = SystemClock.uptimeMillis();
                    if (titleReady(now)) {
                        int i = e.getActionIndex();
                        if (mSparks == null) mSparks = new TitleSparks();
                        if (mSparks.strike((e.getX(i) - mOffX) / mScale, (e.getY(i) - mOffY) / mScale, now)) {
                            mSparking = true;
                            invalidate();
                        }
                    }
                }
                return true;
            }
            if (mSleeping) {
                if (e.getActionMasked() == MotionEvent.ACTION_UP) {
                    mSleeping = false;  // a tap wakes the page
                    mLastBatteryAt = 0;
                    invalidate();
                    updateHud();
                }
                return true;
            }
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    mPressed = hit(e);
                    invalidate();
                    return true;
                case MotionEvent.ACTION_MOVE: {
                    int h = hit(e);
                    if (h != mPressed && mPressed >= 0) {
                        mPressed = -1;
                        invalidate();
                    }
                    return true;
                }
                case MotionEvent.ACTION_UP: {
                    int h = hit(e), was = mPressed;
                    mPressed = -1;
                    invalidate();
                    if (h >= 0 && h == was) {
                        performClick();
                        if (h == 0) openMenu();
                        else {
                            mSleeping = true;
                            invalidate();
                            updateHud();
                        }
                    }
                    return true;
                }
                case MotionEvent.ACTION_CANCEL:
                    mPressed = -1;
                    invalidate();
                    return true;
                default:
                    return true;
            }
        }

        @Override
        public boolean performClick() {
            return super.performClick();
        }
    }
}
