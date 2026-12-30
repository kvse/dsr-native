package com.dsrnative.app;
/** Stand-in for the native side: remembers every change of the buttons. */
final class Fake {
    static int bits; static long at; static float lx, maxR; static StringBuilder out = new StringBuilder();
    static void state(int b, float x, float y, float rx, float ry) {
        long now = android.os.SystemClock.uptimeMillis();
        lx = x; maxR = Math.max(maxR, Math.abs(rx) + Math.abs(ry));
        if (b == bits) return;
        out.append(b == 0 ? "up" : b == 128 ? "R" : b == 512 ? "ZR" : b == 1 ? "A" : "?" + b).append("@").append(now - at).append(" ");
        bits = b;
    }
}
