package com.dsrnative.app;

import java.util.Arrays;

/**
 * Tells single taps from double taps on the camera side of the screen (settings.txt touch_tap_attack): one tap is a
 * light attack, two are a heavy one. No Android in here: times are milliseconds, positions pixels, so it is tested on
 * the host (tests/tap_attack).
 *
 * A tap is a finger that comes down and lifts within TAP_MAX_MS without moving further than the slop; anything else
 * is the camera. A first tap waits `window` ms for a second finger to come down. That second one decides: lifted as a
 * tap it makes a heavy attack; if it moves off or stays down it is the camera (tap, then turn), and the light attack
 * that was waiting happens at once.
 */
final class TapAttack {
    static final int NONE = 0, LIGHT = 1, HEAVY = 2;
    static final long TAP_MAX_MS = 200;

    private static final int FINGERS = 16;
    private final boolean[] mDown = new boolean[FINGERS];  // still may become a tap
    private final float[] mX = new float[FINGERS], mY = new float[FINGERS];
    private final long[] mAt = new long[FINGERS];
    private boolean mWaiting;    // a first tap was made
    private long mWaitUntil;     // when it becomes a light attack
    private int mSecond = -1;    // the finger that came down in time after it

    /** A finger came down where taps count. Returns the attack this makes (a wait that had just run out). */
    int down(int id, float x, float y, long t) {
        if (id < 0 || id >= FINGERS) return NONE;
        int fired = tick(t);
        mDown[id] = true;
        mX[id] = x;
        mY[id] = y;
        mAt[id] = t;
        if (mWaiting && mSecond < 0) mSecond = id;
        return fired;
    }

    int move(int id, float x, float y, float slop) {
        if (id < 0 || id >= FINGERS || !mDown[id]) return NONE;
        float dx = x - mX[id], dy = y - mY[id];
        return dx * dx + dy * dy > slop * slop ? cancel(id) : NONE;
    }

    int up(int id, long t, long window) {
        if (id < 0 || id >= FINGERS || !mDown[id]) return tick(t);
        if (t - mAt[id] > TAP_MAX_MS) return cancel(id);  // held: the camera
        mDown[id] = false;
        if (mWaiting && (id == mSecond || mSecond < 0) && (id == mSecond || t < mWaitUntil)) {
            mWaiting = false;
            mSecond = -1;
            return HEAVY;
        }
        int fired = mWaiting && mSecond < 0 ? LIGHT : NONE;  // an earlier tap whose wait ran out
        if (mSecond >= 0) return NONE;  // a third finger while the second decides
        mWaiting = true;
        mWaitUntil = t + window;
        return fired;
    }

    /** The finger is not a tap. If it was the second one, the first tap was a light attack. */
    int cancel(int id) {
        if (id < 0 || id >= FINGERS || !mDown[id]) return NONE;
        mDown[id] = false;
        if (id != mSecond) return NONE;
        mSecond = -1;
        mWaiting = false;
        return LIGHT;
    }

    /** Forgets where a finger came down (Android had its place wrong); it is put down again with its old time. */
    void forget(int id) {
        if (id < 0 || id >= FINGERS) return;
        mDown[id] = false;
        if (id == mSecond) mSecond = -1;
    }

    /** Time passed. Returns the light attack once no second tap can come any more. */
    int tick(long t) {
        if (!mWaiting) return NONE;
        if (mSecond >= 0) return t - mAt[mSecond] > TAP_MAX_MS ? cancel(mSecond) : NONE;
        if (t < mWaitUntil) return NONE;
        mWaiting = false;
        return LIGHT;
    }

    /** When tick has to be called next; -1 = nothing waits. */
    long nextTick() {
        if (!mWaiting) return -1;
        return mSecond >= 0 ? mAt[mSecond] + TAP_MAX_MS + 1 : mWaitUntil;
    }

    void reset() {
        Arrays.fill(mDown, false);
        mWaiting = false;
        mSecond = -1;
    }
}
