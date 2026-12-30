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
    private static final int QUIET = 450000; // us from the button on: its click and the beep are not a part of the movie
    static final byte[] HEAD = {0x11, (byte) 0x90}; // what a decoder needs to know: AAC-LC, 48000 Hz, two channels

    private final Consumer<Movie.Part> to;
    private final long begin = System.nanoTime() / 1000;
    private volatile boolean ended;
    private volatile AudioRecord from;
    private MediaCodec encoder;

    /** Everything takes place in a thread of its own, also what "to" does. */
    MovieSound(Consumer<Movie.Part> to) {
        this.to = to;
        new Thread(this::record, "film-sound").start();
    }

    /** Also ends a read that waits for a microphone that is not there. */
    void stop() {
        ended = true;
        AudioRecord f = from;
        try {
            if (f != null) f.stop();
        } catch (IllegalStateException e) {
            Log.i(CameraActivity.TAG, "there was no sound to stop");
        }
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
            from = new AudioRecord(MediaRecorder.AudioSource.CAMCORDER, RATE, AudioFormat.CHANNEL_IN_STEREO, AudioFormat.ENCODING_PCM_16BIT, RATE * 4); // it keeps 1 s while the processor is busy
            encoder = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_AUDIO_AAC);
            encoder.configure(format(), null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
            encoder.start();
            from.startRecording();
            AudioTimestamp known = new AudioTimestamp();
            byte[] block = new byte[BLOCK * 4], silence = new byte[BLOCK * 4];
            long next = 0; // when the block begins that comes now
            for (long read = 0; read(block); read += BLOCK) {
                boolean exact = from.getTimestamp(known, AudioTimestamp.TIMEBASE_MONOTONIC) == AudioRecord.SUCCESS;
                long time = exact ? known.nanoTime / 1000 + (read - known.framePosition) * 1000 / (RATE / 1000) : System.nanoTime() / 1000 - BLOCK_US;
                if (next == 0) next = time;
                for (; time - next > HOLE_US && !ended; next += BLOCK_US) encode(silence, next); // some of it was lost. A player would let the rest begin too early
                if (Math.abs(time - next) < HOLE_US) next += (time - next) / 16; // the two clocks are not equally fast
                encode(time < begin + QUIET ? silence : block, next);
                next += BLOCK_US;
            }
        } catch (Exception e) { // whatever it is, the movie goes on
            Log.w(CameraActivity.TAG, "no sound in the movie", e);
        }
        if (from != null) from.release();
        if (encoder != null) encoder.release();
    }

    /** Returns whether there was a whole block before the end. */
    private boolean read(byte[] block) {
        for (int n = 0, more; n < block.length; n += more) {
            if (ended) return false;
            more = from.read(block, n, block.length - n);
            if (more < 0 || more == 0 && !ended) throw new IllegalStateException("the microphone says " + more);
        }
        return true;
    }

    private void encode(byte[] block, long time) {
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        for (int i = -1; i < 0 && !ended; ) {
            i = encoder.dequeueInputBuffer(20000);
            if (i >= 0) {
                encoder.getInputBuffer(i).put(block);
                encoder.queueInputBuffer(i, 0, block.length, time, 0);
            }
            for (int o; (o = encoder.dequeueOutputBuffer(info, 0)) != MediaCodec.INFO_TRY_AGAIN_LATER; ) {
                if (o < 0) continue; // only the format, which is known
                if ((info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0) {
                    byte[] data = new byte[info.size];
                    ByteBuffer b = encoder.getOutputBuffer(o);
                    b.position(info.offset);
                    b.get(data);
                    to.accept(new Movie.Part(data, (int) info.presentationTimeUs, true));
                }
                encoder.releaseOutputBuffer(o, false);
            }
        }
    }
}
