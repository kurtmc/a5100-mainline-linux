package local.a5100.camera;

import android.graphics.Bitmap;
import android.graphics.Color;

/**
 * How bright a photo is: the bars of its histogram, and marks for what is lost, black in the light and white in the dark. Drawn over the photo in turn they make these parts blink.
 * All from the small picture out of the file, 38400 points and about 25 instructions for each. The whole photo would take seconds.
 */
final class Tones {
    private static final int LIGHT = 251, DARK = 3; // of 255. A point of the small picture is the mean of many, so parts that are really lost reach these
    final int[][] bars = new int[4][64]; // all, red, green, blue
    final Bitmap marks; // null if nothing is lost

    Tones(Bitmap b) {
        int w = b.getWidth(), h = b.getHeight();
        int[] p = new int[w * h], all = bars[0], red = bars[1], green = bars[2], blue = bars[3];
        b.getPixels(p, 0, w, 0, 0, w, h);
        boolean lost = false;
        for (int i = 0; i < p.length; i++) {
            int c = p[i], r = c >> 16 & 255, g = c >> 8 & 255, l = c & 255, y = (77 * r + 150 * g + 29 * l) >> 8;
            all[y >> 2]++;
            red[r >> 2]++;
            green[g >> 2]++;
            blue[l >> 2]++;
            p[i] = y >= LIGHT ? Color.BLACK : y <= DARK ? Color.WHITE : 0;
            lost |= p[i] != 0;
        }
        marks = lost ? Bitmap.createBitmap(p, w, h, Bitmap.Config.ARGB_8888) : null;
    }
}
