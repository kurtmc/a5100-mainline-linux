package local.a5100.camera;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.FileChannel;

/** The photo as a JPEG file inside a raw picture of our camera (mainline/initramfs/dng.h puts it there). Android can read these files, too, but it does not know that the JPEG file has four parts for four processors. */
final class Dng {
    private static final int LISTS = 0x14a, PLACE = 0x111, SIZE = 0x117, HEAD = 8192, MOST = 24 << 20;

    private Dng() {}

    /** Null if the file is from another camera. */
    static byte[] jpeg(FileChannel file) throws IOException {
        ByteBuffer b = ByteBuffer.allocate(HEAD).order(ByteOrder.LITTLE_ENDIAN);
        while (b.hasRemaining()) if (file.read(b, b.position()) <= 0) return null;
        try {
            int lists = b.getInt(0) == 0x2a4949 ? value(b, b.getInt(4), LISTS) : -1;
            if (lists < 0) return null;
            int list = b.getInt(lists + 4), at = value(b, list, PLACE), size = value(b, list, SIZE); // the second list, the first is the raw picture
            if (at < HEAD || size <= 0 || size > MOST) return null;
            ByteBuffer jpeg = ByteBuffer.allocate(size);
            while (jpeg.hasRemaining()) if (file.read(jpeg, at + jpeg.position()) <= 0) return null;
            return jpeg.array();
        } catch (IndexOutOfBoundsException e) {
            return null;
        }
    }

    /** What a list says about something: a number, or the place of several. */
    private static int value(ByteBuffer b, int list, int what) {
        for (int i = 0, n = b.getShort(list); i < n; i++) if (b.getShort(list + 2 + 12 * i) == what) return b.getInt(list + 10 + 12 * i);
        return -1;
    }
}
