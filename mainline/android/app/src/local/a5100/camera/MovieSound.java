package local.a5100.camera;

import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.AudioTimestamp;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaFormat;
import android.media.MediaRecorder;
import android.os.Process;
import android.util.Log;

import java.nio.ByteBuffer;
import java.util.function.Consumer;

/**
 * The sound of a movie: the camera's two microphones, encoded as AAC. Without a microphone, or without the permission for it, nothing comes, and the movie has no sound.
 * Its times are those of the kernel's clock that nobody sets, like those of the pictures.
 */
final class MovieSound {
    private static final int RATE = 48000, BLOCK = 1024, BITS = 128000; // BLOCK: what AAC encodes at once
    private static final int BLOCK_US = BLOCK * 1000 / (RATE / 1000), HOLE_US = 60000;
    private static final int REST = 2000, KEPT = 3; // ms, and s that Android keeps while the processor is busy or the encoder starts
    private static final int QUIET = 450000; // us from the button on: its click and the beep are not a part of the movie
    static final byte[] HEAD = {0x11, (byte) 0x90}; // what a decoder needs to know: AAC-LC, 48000 Hz, two channels

    private final Consumer<Movie.Part> to;
    private final long begin = System.nanoTime() / 1000;
    private final Thread thread = new Thread(this::record, "film-sound");
    private volatile boolean ended;
    private volatile long end; // us
    private AudioRecord from;
    private MediaCodec encoder;

    /** Everything takes place in a thread of its own, also what "to" does. */
    MovieSound(Consumer<Movie.Part> to) {
        this.to = to;
        thread.start();
    }

    void stop() {
        if (!ended) end = System.nanoTime() / 1000;
        ended = true;
    }

    /** Waits until everything that was heard before stop() is encoded: the processor may be busy, and then the sound is behind. */
    void rest() throws InterruptedException {
        stop();
        thread.join(REST);
    }

    private boolean late() {
        return ended && System.nanoTime() / 1000 > end + REST * 1000;
    }

    static MediaFormat format() {
        MediaFormat f = MediaFormat.createAudioFormat(MediaFormat.MIMETYPE_AUDIO_AAC, RATE, 2);
        f.setInteger(MediaFormat.KEY_BIT_RATE, BITS);
        f.setInteger(MediaFormat.KEY_AAC_PROFILE, MediaCodecInfo.CodecProfileLevel.AACObjectLC);
        return f;
    }

    @SuppressWarnings("MissingPermission") // then it fails as without a microphone
    private void record() {
        Process.setThreadPriority(Process.THREAD_PRIORITY_AUDIO);
        try {
            from = new AudioRecord(MediaRecorder.AudioSource.CAMCORDER, RATE, AudioFormat.CHANNEL_IN_STEREO, AudioFormat.ENCODING_PCM_16BIT, KEPT * RATE * 4);
            from.startRecording();
            encoder = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_AUDIO_AAC);
            encoder.configure(format(), null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
            encoder.start();
            AudioTimestamp known = new AudioTimestamp();
            byte[] block = new byte[BLOCK * 4], silence = new byte[BLOCK * 4];
            long next = 0; // when the block begins that comes now
            for (long read = 0; read(block); read += BLOCK) {
                boolean exact = from.getTimestamp(known, AudioTimestamp.TIMEBASE_MONOTONIC) == AudioRecord.SUCCESS;
                long time = exact ? known.nanoTime / 1000 + (read - known.framePosition) * 1000 / (RATE / 1000) : System.nanoTime() / 1000 - BLOCK_US;
                if (ended && time > end) break; // the microphone goes on, and this thread may be behind
                if (next == 0) next = time;
                for (; time - next > HOLE_US && !late(); next += BLOCK_US) encode(silence, next); // some of it was lost. A player would let the rest begin too early
                if (Math.abs(time - next) < HOLE_US) next += (time - next) / 16; // the two clocks are not equally fast
                encode(time < begin + QUIET ? silence : block, next);
                next += BLOCK_US;
            }
            int i = room();
            if (i >= 0) encoder.queueInputBuffer(i, 0, 0, next, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
            while (i >= 0 && !hand(10000) && !late()) ;
        } catch (Exception e) { // whatever it is, the movie goes on
            Log.w(CameraActivity.TAG, "no sound in the movie", e);
        }
        if (from != null) from.release();
        if (encoder != null) encoder.release();
    }

    /** Returns whether there was one more block before the end. It never waits inside of Android, where a microphone that does not answer would hold it for good. */
    private boolean read(byte[] block) throws InterruptedException {
        for (int n = 0, more; n < block.length; n += more) {
            boolean over = ended;
            more = from.read(block, n, block.length - n, AudioRecord.READ_NON_BLOCKING);
            if (more < 0) throw new IllegalStateException("the microphone says " + more);
            if (more == 0 && over || late()) return false;
            if (more < block.length - n) Thread.sleep(10);
        }
        return true;
    }

    private void encode(byte[] block, long time) {
        int i = room();
        if (i < 0) return;
        encoder.getInputBuffer(i).put(block);
        encoder.queueInputBuffer(i, 0, block.length, time, 0);
        hand(0);
    }

    /** A place for the encoder's next block, or -1 if it is too late. */
    private int room() {
        int i;
        while ((i = encoder.dequeueInputBuffer(10000)) < 0 && !late()) hand(0);
        return i;
    }

    /** Hands on what the encoder has made. Returns whether that was all there will ever be. */
    private boolean hand(int wait) {
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        for (int o; (o = encoder.dequeueOutputBuffer(info, wait)) != MediaCodec.INFO_TRY_AGAIN_LATER; ) {
            if (o < 0) continue; // only the format, which is known
            if ((info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0 && info.size > 0) {
                byte[] data = new byte[info.size];
                ByteBuffer b = encoder.getOutputBuffer(o);
                b.position(info.offset);
                b.get(data);
                to.accept(new Movie.Part(data, (int) info.presentationTimeUs, true));
            }
            encoder.releaseOutputBuffer(o, false);
            if ((info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) return true;
        }
        return false;
    }
}
