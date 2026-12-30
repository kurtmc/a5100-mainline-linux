package local.a5100.camera;

import android.graphics.Bitmap;
import android.graphics.Matrix;
import android.graphics.Rect;

/**
 * Rotates a photo by the note in its file that says which side is up. The photo itself is not written again, only 12 bytes of the file, so nothing can get lost and it takes no time.
 */
final class Turn {
    static final int HEAD = 4096; // the note is within so many first bytes
    private static final int SIDE_UP = 0x112, PROGRAM = 0x131;

    /**
     * Puts the note into the first bytes of a JPEG file. degrees: clockwise until the top is up. Returns where the 12 changed bytes begin, or -1 if there is no place.
     * Our camera's files come without the note (exif.h). In these it takes the place of the program's name: the list has to stay in order, and nothing in the file may move.
     */
    static int put(byte[] b, int size, int degrees) {
        int at = 2;
        while (at + 18 < size && whole(b, at, 2, false) != 0xffe1) {
            if (whole(b, at, 2, false) >> 4 != 0xffe) return -1;
            at += 2 + whole(b, at + 2, 2, false);
        }
        if (at + 18 >= size || whole(b, 0, 2, false) != 0xffd8 || whole(b, at + 4, 4, false) != 0x45786966) return -1; // "Exif"
        int start = at + 10;
        boolean little = b[start] == 'I';
        int list = start + whole(b, start + 4, 4, little);
        if (list < start || list + 2 > size) return -1;
        for (int i = 0, n = whole(b, list, 2, little); i < n && list + 14 + 12 * i <= size; i++) {
            int e = list + 2 + 12 * i, what = whole(b, e, 2, little);
            if (what < SIDE_UP) continue;
            if (what != SIDE_UP && what != PROGRAM) return -1;
            set(b, e, 2, little, SIDE_UP);
            set(b, e + 2, 2, little, 3);
            set(b, e + 4, 4, little, 1);
            set(b, e + 8, 2, little, degrees == 90 ? 6 : degrees == 180 ? 3 : degrees == 270 ? 8 : 1);
            set(b, e + 10, 2, little, 0);
            return e;
        }
        return -1;
    }

    private static int whole(byte[] b, int at, int bytes, boolean little) {
        int v = 0;
        for (int i = 0; i < bytes; i++) v |= (b[at + i] & 255) << 8 * (little ? i : bytes - 1 - i);
        return v;
    }

    private static void set(byte[] b, int at, int bytes, boolean little, int v) {
        for (int i = 0; i < bytes; i++) b[at + i] = (byte) (v >> 8 * (little ? i : bytes - 1 - i));
    }

    static Bitmap turned(Bitmap b, int degrees) {
        if (degrees == 0) return b;
        Matrix m = new Matrix();
        m.setRotate(degrees);
        return Bitmap.createBitmap(b, 0, 0, b.getWidth(), b.getHeight(), m, false);
    }

    /** Where a part of the photo, as it is shown, lies in the file. width, height: of the photo in the file */
    static Rect inFile(Rect r, int width, int height, int degrees) {
        switch (degrees) {
            case 90: return new Rect(r.top, height - r.right, r.bottom, height - r.left);
            case 180: return new Rect(width - r.right, height - r.bottom, width - r.left, height - r.top);
            case 270: return new Rect(width - r.bottom, r.left, width - r.top, r.right);
            default: return r;
        }
    }
}
