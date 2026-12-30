import android.content.Context;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioRecord;
import android.media.AudioTimestamp;
import android.media.AudioTrack;
import android.media.MediaPlayer;
import android.media.MediaRecorder;
import android.os.Looper;

import java.io.FileOutputStream;

/**
 * What another app would do with Android's sound: record, or play a file. sound_test.py starts it as Android's shell user.
 * record SECONDS CHANNELS RATE FILE [WIND]    16 bit numbers without a head. WIND 1: with Wind Noise Reduct.
 * play FILE SECONDS
 * noise SECONDS RATE LOUDNESS          numbers in stereo, written while they play
 * beeps SECONDS                        one each second, as the camera app does it
 */
public class Sound {
    public static void main(String[] a) {
        try {
            run(a);
        } catch (Throwable e) {
            e.printStackTrace();
        }
        System.exit(0);
    }

    private static void run(String[] a) throws Exception {
        Looper.prepareMainLooper();
        Class<?> c = Class.forName("android.app.ActivityThread");
        Context system = (Context) c.getMethod("getSystemContext").invoke(c.getMethod("systemMain").invoke(null));
        Context shell = system.createPackageContext("com.android.shell", 0); // Android asks who records
        if (a[0].equals("record")) shell.getSystemService(AudioManager.class).setParameters("a5100.wind=" + (a.length > 5 ? a[5] : "0"));
        if (a[0].equals("record")) record(shell, Integer.parseInt(a[1]), Integer.parseInt(a[2]), Integer.parseInt(a[3]), a[4]);
        else if (a[0].equals("play")) play(shell, a[1], Integer.parseInt(a[2]));
        else if (a[0].equals("noise")) noise(Integer.parseInt(a[1]), Integer.parseInt(a[2]), Integer.parseInt(a[3]));
        else beeps(Integer.parseInt(a[1]));
    }

    private static void record(Context c, int seconds, int channels, int rate, String file) throws Exception {
        int mask = channels == 2 ? AudioFormat.CHANNEL_IN_STEREO : AudioFormat.CHANNEL_IN_MONO, least = AudioRecord.getMinBufferSize(rate, mask, AudioFormat.ENCODING_PCM_16BIT);
        AudioRecord r = new AudioRecord.Builder().setContext(c).setAudioSource(MediaRecorder.AudioSource.CAMCORDER).setBufferSizeInBytes(Math.max(least, rate * channels * 2 / 2))
                .setAudioFormat(new AudioFormat.Builder().setEncoding(AudioFormat.ENCODING_PCM_16BIT).setSampleRate(rate).setChannelMask(mask).build()).build();
        byte[] block = new byte[rate / 50 * channels * 2];
        long before = System.nanoTime();
        r.startRecording();
        AudioTimestamp t = new AudioTimestamp();
        try (FileOutputStream out = new FileOutputStream(file)) {
            for (int i = 0; i < seconds * 50; i++) {
                int n = r.read(block, 0, block.length);
                if (n != block.length) throw new Exception("read: " + n);
                out.write(block);
                if (i == 10) System.out.println("time of a frame: " + r.getTimestamp(t, AudioTimestamp.TIMEBASE_MONOTONIC) + ", the first one was recorded " + (t.nanoTime - t.framePosition * 1000000000 / rate - before) / 1000000 + " ms after the start");
            }
        }
        r.stop();
        System.out.println("recorded, least buffer " + least);
        r.release();
    }

    private static AudioTrack track(int rate, int mask, int mode, int bytes) {
        return new AudioTrack.Builder().setTransferMode(mode).setBufferSizeInBytes(bytes).setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).build())
                .setAudioFormat(new AudioFormat.Builder().setEncoding(AudioFormat.ENCODING_PCM_16BIT).setSampleRate(rate).setChannelMask(mask).build()).build();
    }

    private static void noise(int seconds, int rate, int loud) {
        AudioTrack t = track(rate, AudioFormat.CHANNEL_OUT_STEREO, AudioTrack.MODE_STREAM, rate * 2);
        short[] block = new short[rate / 2];
        for (int i = 0; i < block.length; i++) block[i] = (short) (Math.random() * loud);
        t.play();
        for (int i = 0; i < seconds * 4; i++) t.write(block, 0, block.length);
        t.release();
    }

    private static void beeps(int seconds) throws Exception {
        short[] beep = new short[5000];
        for (int i = 0; i < beep.length; i++) beep[i] = (short) (Math.sin(i * .4) * 9000);
        AudioTrack t = track(48000, AudioFormat.CHANNEL_OUT_MONO, AudioTrack.MODE_STATIC, beep.length * 2);
        t.write(beep, 0, beep.length);
        for (int i = 0; i < seconds; i++) {
            t.stop();
            t.reloadStaticData();
            t.play();
            Thread.sleep(1000);
        }
        t.release();
    }

    private static void play(Context c, String file, int seconds) throws Exception {
        MediaPlayer m = new MediaPlayer();
        m.setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).build());
        m.setDataSource(file);
        m.prepare();
        m.start();
        System.out.println("plays");
        Thread.sleep(seconds * 1000L);
        System.out.println("at " + m.getCurrentPosition());
        m.release();
    }
}
