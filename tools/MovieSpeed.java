import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.media.MediaFormat;
import android.os.Process;
import android.os.SystemClock;

import java.nio.ByteBuffer;

/** How many pictures of 640x360 a second do Android's own encoders make? movie_speed.py starts it. Arguments: how many seconds each may take, then names of encoders, or none for all of them. */
public class MovieSpeed {
    static final int W = 640, H = 360, PICTURES = 8, RATE = 25;

    public static void main(String[] a) {
        long most = Integer.parseInt(a[0]) * 1000;
        for (MediaCodecInfo about : new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos())
            for (String type : about.getSupportedTypes()) {
                if (!about.isEncoder() || !type.startsWith("video/") || about.isAlias() || a.length > 1 && !String.join(" ", a).contains(about.getName())) continue;
                MediaCodecInfo.VideoCapabilities can = about.getCapabilitiesForType(type).getVideoCapabilities();
                String name = "Android: " + about.getName() + " (" + type + ")";
                if (!can.isSizeSupported(W, H)) System.out.println(name + ": not in this size, at most " + can.getSupportedWidths().getUpper() + "x" + can.getSupportedHeights().getUpper());
                else
                    try {
                        System.out.println(name + ": " + measure(about.getName(), type, most));
                    } catch (Exception e) {
                        System.out.println(name + ": " + e);
                    }
            }
        if (a.length == 1)
            try {
                System.out.println("Android: sound as AAC, 48000 Hz in stereo: " + sound(most));
            } catch (Exception e) {
                System.out.println("Android: sound as AAC: " + e);
            }
        System.exit(0);
    }

    static String sound(long most) throws Exception {
        MediaFormat f = MediaFormat.createAudioFormat(MediaFormat.MIMETYPE_AUDIO_AAC, 48000, 2);
        f.setInteger(MediaFormat.KEY_BIT_RATE, 128000);
        f.setInteger(MediaFormat.KEY_AAC_PROFILE, MediaCodecInfo.CodecProfileLevel.AACObjectLC);
        MediaCodec c = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_AUDIO_AAC);
        c.configure(f, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
        c.start();
        byte[][] blocks = new byte[8][4096];
        int r = 1;
        for (int k = 0; k < 8 * 2048; k++) { // two tones and some noise
            r = r * 1103515245 + 12345;
            int v = (int) (8000 * Math.sin((k / 2) * ((k & 1) == 0 ? .06 : .11))) + (r >> 21);
            blocks[k / 2048][k % 2048 * 2] = (byte) v;
            blocks[k / 2048][k % 2048 * 2 + 1] = (byte) (v >> 8);
        }
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        long begin = SystemClock.uptimeMillis();
        int in = 0, out = 0;
        while (SystemClock.uptimeMillis() - begin < most) {
            int i = c.dequeueInputBuffer(5000);
            if (i >= 0) {
                c.getInputBuffer(i).put(blocks[in % 8]);
                c.queueInputBuffer(i, 0, 4096, in++ * 1024000L / 48, 0);
            }
            for (int o; (o = c.dequeueOutputBuffer(info, 0)) != MediaCodec.INFO_TRY_AGAIN_LATER; ) if (o >= 0) {
                out++;
                c.releaseOutputBuffer(o, false);
            }
        }
        c.release();
        return String.format("%.1f times as fast as needed", out * 1024 / 48.0 / (SystemClock.uptimeMillis() - begin));
    }

    static byte[] picture(int at) {
        byte[] p = new byte[W * H * 3 / 2];
        int r = at + 1;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) { // the same as in mainline/initramfs/moviespeed.c
                int v = 60 + (x >> 2) + (y >> 3), wave = (x + at * 3 + y / 2) & 63;
                boolean big = (((x + at * 5) >> 5 ^ y >> 5) & 1) != 0;
                r ^= r << 13;
                r ^= r >>> 17;
                r ^= r << 5;
                if (x > 400 && y < 180) v = big ? 40 : 200;
                else if (x < 200 && y > 200) v += ((x + at ^ y) & 4) != 0 ? 24 : 0;
                else v += wave < 32 ? wave : 64 - wave;
                p[y * W + x] = (byte) Math.max(0, Math.min(255, v + (r & 7) - 4 + (r >> 8 & 3)));
                if ((x & y & 1) != 0) p[W * H + (y >> 1) * W + (x & ~1)] = p[W * H + (y >> 1) * W + x] = (byte) (128 + (y >> 4) + (big ? 12 : 0));
            }
        return p;
    }

    static String measure(String name, String type, long most) throws Exception {
        MediaFormat f = MediaFormat.createVideoFormat(type, W, H);
        f.setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatYUV420SemiPlanar);
        f.setInteger(MediaFormat.KEY_BIT_RATE, 6000000);
        f.setInteger(MediaFormat.KEY_FRAME_RATE, RATE);
        f.setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1);
        byte[][] pictures = new byte[PICTURES][];
        for (int i = 0; i < PICTURES; i++) pictures[i] = picture(i);
        MediaCodec c = MediaCodec.createByCodecName(name);
        c.configure(f, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
        c.start();
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        long begin = SystemClock.uptimeMillis(), first = 0, last = begin;
        int in = 0, out = 0, bytes = 0;
        while (SystemClock.uptimeMillis() - begin < most) {
            int i = c.dequeueInputBuffer(5000);
            if (i >= 0) {
                ByteBuffer b = c.getInputBuffer(i);
                b.clear();
                b.put(pictures[in % PICTURES]);
                c.queueInputBuffer(i, 0, W * H * 3 / 2, in++ * 1000000L / RATE, 0);
            }
            for (int o; (o = c.dequeueOutputBuffer(info, 5000)) >= 0; c.releaseOutputBuffer(o, false))
                if ((info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0) {
                    last = SystemClock.uptimeMillis();
                    if (out++ == 0) first = last;
                    bytes += info.size;
                }
        }
        c.stop();
        c.release();
        if (out < 2) return out + " pictures in " + most + " ms";
        return String.format("%.1f pictures a second, %d KB each", (out - 1) * 1000.0 / (last - first), bytes / out / 1024);
    }
}
