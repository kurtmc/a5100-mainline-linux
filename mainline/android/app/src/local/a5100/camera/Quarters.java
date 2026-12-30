package local.a5100.camera;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.BitmapRegionDecoder;
import android.graphics.Canvas;
import android.graphics.Rect;

import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Future;

/**
 * A photo as our camera writes it, in four parts of a quarter of the lines each (picture_jpeg in mainline/initramfs/still.h). Each part can be decoded without the others, so every core takes one,
 * and of an enlarged photo only the parts that are in sight are decoded.
 */
final class Quarters {
    private static final int CORES = 4;
    final int width, height;
    private final byte[] file;
    private final int[] starts; // of the parts, and the end
    private final int data, high, each; // where the picture begins, where the file says how many lines it has, the lines of a part

    private Quarters(byte[] file, int[] starts, int data, int high, int each, int width, int height) {
        this.file = file;
        this.starts = starts;
        this.data = data;
        this.high = high;
        this.each = each;
        this.width = width;
        this.height = height;
    }

    private static int two(byte[] b, int at) {
        return (b[at] & 255) << 8 | b[at + 1] & 255;
    }

    /** Null if the photo has no such parts. */
    static Quarters of(byte[] b, ExecutorService cores) throws IOException {
        int high = 0, width = 0, height = 0, wide = 0, tall = 0, interval = 0, at = 2;
        for (; at + 20 < b.length && two(b, at) != 0xffda; at += 2 + two(b, at + 2)) {
            int mark = two(b, at);
            if (mark >> 8 != 255) return null;
            if (mark == 0xffdd) interval = two(b, at + 4);
            if (mark != 0xffc0) continue;
            high = at + 5;
            height = two(b, high);
            width = two(b, high + 2);
            wide = 8 * (b[high + 6] >> 4); // points of one block of all colours
            tall = 8 * (b[high + 6] & 15);
        }
        if (at + 20 >= b.length || wide <= 0 || tall <= 0 || interval == 0) return null;
        int across = (width + wide - 1) / wide, each = interval / across * tall;
        if (interval % across != 0 || (height - 1) / each > 7 || each >= height) return null;
        int[] starts = new int[(height - 1) / each + 2];
        int data = at + 2 + two(b, at + 2), n = 1;
        starts[0] = data;
        List<Future<int[]>> found = new ArrayList<>(); // every core looks through a part of the file
        for (int i = 0, from = data, to; i < CORES; i++, from = to) {
            int begin = from, end = to = data + (int) ((b.length - 1L - data) * (i + 1) / CORES);
            found.add(cores.submit(() -> marks(b, begin, end, starts.length - 2)));
        }
        try {
            for (Future<int[]> f : found) for (int i : f.get()) if (n < starts.length - 1) starts[n++] = i + 2;
        } catch (ExecutionException | InterruptedException e) {
            throw new IOException("cannot look for the parts", e);
        }
        starts[n] = b.length + 2; // the last part has the end of the file in place of a mark
        return n == starts.length - 1 ? new Quarters(b, starts, data, high, each, width, height) : null;
    }

    /** The first marks between two parts that begin at from or later, but before to. */
    private static int[] marks(byte[] b, int from, int to, int most) {
        int[] at = new int[most];
        int n = 0;
        for (int i = from + 1; i <= to && n < most; i += 2) { // a mark has two bytes, so one of them is here
            byte v = b[i];
            if (v >= -40 && v != -1) continue; // 0xd8 to 0xfe, and all that is no mark
            if (v == -1 && i < to && (b[i + 1] & 0xf8) == 0xd0) at[n++] = i;
            else if ((v & 0xf8) == 0xd0 && b[i - 1] == -1) at[n++] = i - 1;
        }
        return Arrays.copyOf(at, n);
    }

    /** A part of the photo as a file of its own. */
    private byte[] part(int n) {
        int size = starts[n + 1] - 2 - starts[n], lines = Math.min(each, height - n * each);
        byte[] b = new byte[data + size + 2];
        System.arraycopy(file, 0, b, 0, data);
        System.arraycopy(file, starts[n], b, data, size);
        b[high] = (byte) (lines >> 8);
        b[high + 1] = (byte) lines;
        b[b.length - 2] = -1;
        b[b.length - 1] = (byte) 0xd9;
        return b;
    }

    /** in: what to decode. sample: 1, 2, 4 or 8, only every so many points */
    Bitmap decode(Rect in, int sample, ExecutorService cores) throws IOException {
        List<Future<Bitmap>> parts = new ArrayList<>();
        int first = in.top / each;
        for (int n = first; n * each < in.bottom; n++) {
            Rect here = new Rect(in.left, Math.max(in.top, n * each), in.right, Math.min(in.bottom, (n + 1) * each));
            int k = n;
            here.offset(0, -n * each);
            parts.add(cores.submit(() -> {
                BitmapFactory.Options o = new BitmapFactory.Options();
                o.inSampleSize = sample;
                byte[] b = part(k);
                if (here.width() == width && here.height() == Math.min(each, height - k * each)) return BitmapFactory.decodeByteArray(b, 0, b.length, o);
                BitmapRegionDecoder d = BitmapRegionDecoder.newInstance(b, 0, b.length, false);
                try {
                    return d.decodeRegion(here, o);
                } finally {
                    d.recycle();
                }
            }));
        }
        Bitmap all = Bitmap.createBitmap((in.width() + sample - 1) / sample, (in.height() + sample - 1) / sample, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(all);
        try {
            for (int i = 0; i < parts.size(); i++) c.drawBitmap(parts.get(i).get(), 0, (Math.max(in.top, (first + i) * each) - in.top) / sample, null);
        } catch (ExecutionException | InterruptedException | RuntimeException e) {
            throw new IOException("cannot decode a part", e);
        }
        return all;
    }
}
