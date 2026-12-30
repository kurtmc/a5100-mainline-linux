package local.a5100.camera;

import android.content.Context;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioTrack;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Message;
import android.os.Process;
import android.util.Log;

/**
 * The camera's beeps (Audio signals). They are computed once. One track waits at Android's mixer for all of them, so that they are heard at once, and a new one cuts off the one before. A thread of its own starts them: neither the
 * screen nor a photo waits for a sound.
 * The rate is the one that the speaker has, because converting would cost this processor time. Their volume is that of Android's media.
 */
final class Sounds {
    private static final int RATE = 48000, LOUD = 16000, EDGE = RATE / 400; // the first and the last 2.5 ms get louder and quieter, otherwise it clicks
    private static final int LENGTH = RATE / 5; // of the track. What a beep does not need is silence
    private static final int PLAY = 0, STOP = 1, VOLUME = 2;
    private static Sounds only;

    /** ms and Hz, one part after the other. 0 Hz is silence. */
    enum Tone {
        FOCUS(1, 35, 2960, 35, 0, 35, 2960),
        SECOND(1, 55, 2093), // the self-timer counts
        LAST_SECONDS(10, 55, 2093, 145, 0), // two of them
        MOVIE_STARTS(1, 90, 2349),
        MOVIE_ENDS(1, 70, 2349, 60, 0, 70, 2349),
        CANNOT(1, 60, 988, 40, 0, 80, 988),
        SELECT(1, 20, 1568, 30, 2093),
        BACK(1, 20, 2093, 30, 1568),
        MENU(1, 15, 1319, 15, 1568, 25, 2093),
        UP(1, 14, 1760),
        DOWN(1, 14, 1480),
        SILENCE(1, 10, 0);

        private final int times;
        private final int[] parts;

        Tone(int times, int... parts) {
            this.times = times;
            this.parts = parts;
        }

        private short[] compute() {
            short[] all = new short[LENGTH];
            for (int i = 0, from = 0; i < parts.length; i += 2) {
                int length = parts[i] * (RATE / 1000);
                double step = 2 * Math.PI * parts[i + 1] / RATE;
                if (step > 0) for (int k = 0; k < length; k++) all[from + k] = (short) (Math.sin(step * k) * LOUD * Math.min(EDGE, Math.min(k, length - k)) / EDGE);
                from += length;
            }
            return all;
        }
    }

    private final AudioManager android;
    private final short[][] tones = new short[Tone.values().length][];
    private final Handler thread;
    private AudioTrack track; // this and what it plays: only for the thread
    private Tone playing;
    private volatile boolean on;
    private int volume;
    private String last = ""; // for tests

    /** The one for all screens of the app. */
    static synchronized Sounds of(Context c) {
        if (only == null) only = new Sounds(c.getApplicationContext());
        return only;
    }

    private Sounds(Context c) {
        android = c.getSystemService(AudioManager.class);
        on = c.getSharedPreferences("settings", Context.MODE_PRIVATE).getInt("signals", 1) != 0;
        volume = android.getStreamVolume(AudioManager.STREAM_MUSIC);
        HandlerThread t = new HandlerThread("sounds", Process.THREAD_PRIORITY_AUDIO);
        t.start();
        thread = new Handler(t.getLooper(), this::handle);
        if (on) thread.post(this::prepare);
    }

    private void prepare() {
        for (Tone t : Tone.values()) tones[t.ordinal()] = t.compute();
        track = new AudioTrack.Builder().setTransferMode(AudioTrack.MODE_STATIC).setBufferSizeInBytes(LENGTH * 2)
                .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build())
                .setAudioFormat(new AudioFormat.Builder().setEncoding(AudioFormat.ENCODING_PCM_16BIT).setSampleRate(RATE).setChannelMask(AudioFormat.CHANNEL_OUT_MONO).build()).build();
    }

    /** Android's own volume: other apps and its settings change it, too. */
    int volume() {
        return volume = android.getStreamVolume(AudioManager.STREAM_MUSIC);
    }

    void follow(boolean signals, int volume) {
        on = signals;
        if (this.volume == volume) return;
        this.volume = volume;
        thread.obtainMessage(VOLUME, volume, 0).sendToTarget();
    }

    void play(Tone t) {
        if (!on || volume == 0) return;
        last = t + " " + System.nanoTime() / 1000;
        thread.removeMessages(PLAY, t); // it is late already
        thread.obtainMessage(PLAY, t).sendToTarget();
    }

    /** A sound comes soon. The speaker needs 0.2 s to wake up, and it stays awake for 3 s (ro.audio.flinger_standbytime_ms). */
    void wake() {
        if (on && volume != 0) thread.obtainMessage(PLAY, Tone.SILENCE).sendToTarget();
    }

    void stop(Tone t) {
        thread.removeMessages(PLAY, t);
        thread.obtainMessage(STOP, t).sendToTarget();
    }

    /** The last sound that was asked for, and when, in us on the clock of the kernel. */
    @Override
    public String toString() {
        return last;
    }

    private boolean handle(Message m) {
        try {
            if (m.what == VOLUME) android.setStreamVolume(AudioManager.STREAM_MUSIC, m.arg1, 0);
            else {
                Tone t = (Tone) m.obj;
                if (m.what == STOP && t != playing) return true;
                if (track == null) prepare();
                if (track.getPlayState() == AudioTrack.PLAYSTATE_PLAYING) track.stop(); // also after its end
                playing = null;
                if (m.what == STOP) return true;
                track.write(tones[t.ordinal()], 0, LENGTH);
                track.reloadStaticData();
                track.setLoopPoints(0, t.times > 1 ? LENGTH : 0, t.times - 1);
                track.play();
                playing = t;
            }
        } catch (RuntimeException e) {
            Log.w(CameraActivity.TAG, "no sound", e);
        }
        return true;
    }
}
