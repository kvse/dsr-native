package com.dsrnative.app;

import java.util.Random;

/** Drives TapAttack the way TouchControls does: tick at nextTick, then the finger's event. */
public final class TapAttackTest {
    private static final long WINDOW = 200;
    private static final float SLOP = 30;
    private static int sFailed = 0;

    private TapAttack mTaps = new TapAttack();
    private final StringBuilder mOut = new StringBuilder();
    private long mNow = 1000;

    private void fired(int what) {
        if (what == TapAttack.LIGHT) mOut.append('L');
        if (what == TapAttack.HEAVY) mOut.append('H');
    }

    private void at(long t) {
        t += 1000;
        for (long n = mTaps.nextTick(); n >= 0 && n <= t; n = mTaps.nextTick()) fired(mTaps.tick(n));
        mNow = t;
    }

    private TapAttackTest down(long t, int id, float x) { at(t); fired(mTaps.down(id, x, 100, mNow)); return this; }
    private TapAttackTest move(long t, int id, float x) { at(t); fired(mTaps.move(id, x, 100, SLOP)); return this; }
    private TapAttackTest up(long t, int id) { at(t); fired(mTaps.up(id, mNow, WINDOW)); return this; }
    private TapAttackTest tap(long t, int id) { return down(t, id, 500).up(t + 60, id); }

    private void expect(String name, String want) {
        String soon = mOut.toString();
        at(mNow - 1000 + 5000);
        String got = mOut.toString();
        if (!got.equals(want) || mTaps.nextTick() >= 0) {
            sFailed++;
            System.out.println("FAILED " + name + ": wanted " + want + ", got " + got + " (before the wait: " + soon + ")");
        }
    }

    private void now(String name, String want) {
        if (!mOut.toString().equals(want)) {
            sFailed++;
            System.out.println("FAILED " + name + ": wanted " + want + " by now, got " + mOut);
        }
    }

    private static TapAttackTest t() { return new TapAttackTest(); }

    public static void main(String[] args) {
        t().tap(0, 0).expect("one tap", "L");
        TapAttackTest a = t().tap(0, 0);
        a.at(259); a.now("not before the wait is over", "");
        a.at(260); a.now("as soon as it is over", "L");
        t().tap(0, 0).tap(150, 0).expect("two taps", "H");
        a = t().tap(0, 0).tap(150, 0); a.now("heavy at the second lift", "H");
        t().tap(0, 0).tap(259, 0).expect("second tap just in time", "H");
        t().tap(0, 0).tap(260, 0).expect("second tap just too late", "LL");
        t().tap(0, 0).tap(150, 0).tap(300, 0).expect("three taps", "HL");
        t().tap(0, 0).tap(150, 0).tap(300, 0).tap(450, 0).expect("four taps", "HH");
        t().tap(0, 0).tap(500, 0).tap(1000, 0).expect("a light combo", "LLL");
        t().down(0, 0, 500).move(50, 0, 700).up(90, 0).expect("a flick of the camera", "");
        t().down(0, 0, 500).move(30, 0, 700).move(60, 0, 500).up(90, 0).expect("out and back", "");
        t().down(0, 0, 500).move(50, 0, 520).up(90, 0).expect("a tap that trembles", "L");
        t().down(0, 0, 500).up(201, 0).expect("held", "");
        a = t().tap(0, 0).down(120, 0, 500).move(140, 0, 600); a.now("tap, then turn: light at once", "L");
        a.up(900, 0).expect("tap, then turn", "L");
        t().tap(0, 0).down(120, 0, 500).up(900, 0).expect("tap, then hold", "L");
        t().down(0, 0, 500).move(50, 0, 700).tap(300, 1).move(500, 0, 900).up(600, 0)
                .expect("tap while another finger turns the camera", "L");
        t().down(0, 0, 500).move(50, 0, 700).tap(300, 1).tap(420, 1).up(600, 0)
                .expect("double tap while another finger turns the camera", "H");
        t().down(0, 0, 500).down(20, 1, 800).up(70, 0).up(90, 1).expect("two fingers together", "H");
        a = t().tap(0, 0).down(120, 1, 900);
        a.mTaps.forget(1);
        a.fired(a.mTaps.down(1, 500, 100, a.mNow));
        a.up(180, 1).expect("a second finger placed again", "H");
        a = t().tap(0, 0);
        a.mTaps.reset();
        a.expect("everything released", "");
        a = t().down(0, 0, 500);
        a.fired(a.mTaps.cancel(0));
        a.up(50, 0).expect("Android cancelled the finger", "");

        // Whatever the fingers do, nothing waits for ever, and no more attacks come than taps were made.
        Random r = new Random(7);
        for (int run = 0; run < 20000; run++) {
            TapAttackTest f = t();
            boolean[] on = new boolean[3];
            long time = 0;
            int ups = 0;
            for (int i = 0; i < 30; i++) {
                time += r.nextInt(180);
                int id = r.nextInt(3);
                if (!on[id]) {
                    f.down(time, id, 500);
                    on[id] = true;
                } else if (r.nextInt(4) == 0) {
                    f.move(time, id, 500 + r.nextInt(80));
                } else {
                    f.up(time, id);
                    on[id] = false;
                    ups++;
                }
            }
            f.at(time + 5000);
            int used = 0;
            for (char c : f.mOut.toString().toCharArray()) used += c == 'H' ? 2 : 1;
            if (f.mTaps.nextTick() >= 0 || used > ups) {
                sFailed++;
                System.out.println("FAILED random run " + run + ": " + f.mOut + " from " + ups + " lifts");
                break;
            }
        }
        System.out.println("tap attack: " + sFailed + " failure(s)");
        if (sFailed > 0) System.exit(1);
    }
}
