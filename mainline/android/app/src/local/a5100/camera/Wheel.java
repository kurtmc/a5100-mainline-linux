package local.a5100.camera;

import java.util.Arrays;

/** Tells a quick turn of the wheel from single clicks: the last clicks, all to the same side, came within a quarter of a second. */
final class Wheel {
    private static final int CLICKS = 5, WITHIN = 250; // ms
    private final long[] when = new long[CLICKS];
    private int n;
    private boolean on;

    /** by: how far it turned at this time in ms, below 0 to the left. */
    boolean quick(int by, long now) {
        if (by > 0 != on) Arrays.fill(when, 0);
        on = by > 0;
        for (int i = Math.abs(by); i > 0; i--) when[n++ % CLICKS] = now;
        return when[n % CLICKS] != 0 && now - when[n % CLICKS] < WITHIN;
    }
}
