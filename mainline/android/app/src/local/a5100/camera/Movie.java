package local.a5100.camera;

import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.media.MediaCodec;
import android.media.MediaFormat;
import android.media.MediaMuxer;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.net.Uri;
import android.os.Environment;
import android.os.ParcelFileDescriptor;
import android.os.StatFs;
import android.provider.MediaStore;
import android.util.Log;
import android.util.Size;
import android.view.View;

import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.text.SimpleDateFormat;
import java.util.Arrays;
import java.util.Date;
import java.util.Locale;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.atomic.AtomicInteger;

/**
 * The movie that is being made, and its red mark with the time over live view. The camera service encodes the pictures (mainline/android/camera/film.h says how to talk to it), and this writes them into an MP4 file
 * in Android's movie folder. Pictures wait in memory while the card is busy.
 */
final class Movie extends View {
    interface Owner {
        /** The movie ended by itself. */
        void movieStopped(String why);

        /** It is in Android's collection now. Another thread calls this. */
        void movieSaved(Uri uri, Bitmap small);
    }

    static final int WIDTH = 100, HEIGHT = 28;
    private static final int LONGEST = 29 * 60; // s, as Sony's software does it
    private static final long KEEP_FREE = 32 << 20; // bytes on the card, for the end of the file and for Android itself
    private static final int MOST_WAITING = 8 << 20; // bytes
    private static final Part END = new Part(null, 0);

    /** A picture, and when it was taken, in us from the first one on. */
    private static final class Part {
        final byte[] data;
        final int time;

        Part(byte[] data, int time) {
            this.data = data;
            this.time = time;
        }
    }

    private final Owner owner;
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private Film now;
    private long since;

    Movie(Context c, Owner owner) {
        super(c);
        this.owner = owner;
        paint.setTextSize(18);
        setVisibility(GONE);
    }

    boolean running() {
        return now != null;
    }

    /** megabits: for a second. Returns whether it began. */
    boolean start(int megabits) {
        if (free() < 2 * KEEP_FREE) return false;
        now = new Film(megabits);
        since = System.nanoTime();
        Log.i(CameraActivity.TAG, "movie begins");
        setVisibility(VISIBLE);
        tick();
        return true;
    }

    /** What was filmed until now becomes a file. */
    void stop() {
        if (now == null) return;
        Log.i(CameraActivity.TAG, "movie ends after " + (System.nanoTime() - since) / 1000000 + " ms");
        now.hangUp();
        now = null;
        setVisibility(GONE);
    }

    private int seconds() {
        return (int) ((System.nanoTime() - since) / 1000000000);
    }

    private void tick() {
        if (now == null) return;
        invalidate();
        if (seconds() >= LONGEST) stopped(now, "29 minutes");
        else if (free() < KEEP_FREE) stopped(now, "card full");
        else postDelayed(this::tick, 1000 - (System.nanoTime() - since) / 1000000 % 1000);
    }

    private void stopped(Film film, String why) {
        if (now != film) return;
        stop();
        owner.movieStopped(why);
    }

    private static long free() {
        return new StatFs(Environment.getExternalStorageDirectory().getPath()).getAvailableBytes();
    }

    @Override
    protected void onDraw(Canvas c) {
        int s = seconds();
        c.drawColor(0xa0000000);
        paint.setColor(Color.RED);
        c.drawCircle(16, HEIGHT / 2f, 7, paint);
        paint.setColor(Color.WHITE);
        c.drawText(String.format(Locale.US, "%d:%02d", s / 60, s % 60), 32, 20, paint);
    }

    /** One movie, from the button to the file. */
    private final class Film {
        private final LocalSocket service = new LocalSocket();
        private final LinkedBlockingQueue<Part> pictures = new LinkedBlockingQueue<>();
        private final AtomicInteger waiting = new AtomicInteger(); // bytes
        private volatile boolean ended;

        Film(int megabits) {
            new Thread(() -> listen(megabits), "film").start();
            new Thread(this::write, "film-file").start();
        }

        void hangUp() {
            ended = true;
            try {
                service.shutdownInput();
                service.shutdownOutput();
            } catch (IOException e) {
                Log.i(CameraActivity.TAG, "the movie had not begun yet");
            }
        }

        private void listen(int megabits) {
            try {
                service.connect(new LocalSocketAddress("a5100-film"));
                DataOutputStream to = new DataOutputStream(service.getOutputStream());
                to.writeInt(megabits * 1000000 / 8 / 25);
                to.writeInt(megabits > 5 ? 18 : 22);
                DataInputStream from = new DataInputStream(service.getInputStream());
                while (!ended) {
                    Part part = new Part(new byte[from.readInt()], from.readInt());
                    from.readFully(part.data);
                    pictures.add(part);
                    waiting.addAndGet(part.data.length);
                    while (waiting.get() > MOST_WAITING && !ended) Thread.sleep(20); // the service leaves pictures out meanwhile
                }
            } catch (IOException | InterruptedException e) {
                if (!ended) post(() -> stopped(this, "movie stopped"));
            }
            pictures.add(END);
            try {
                service.close();
            } catch (IOException e) {
                Log.w(CameraActivity.TAG, "film", e);
            }
        }

        private void write() {
            ContentResolver files = getContext().getContentResolver();
            Uri uri = null;
            int count = 0;
            try {
                Part head = pictures.take();
                if (head == END) return;
                ContentValues v = new ContentValues();
                v.put(MediaStore.Video.Media.DISPLAY_NAME, "A5100_" + new SimpleDateFormat("yyyyMMdd_HHmmss", Locale.US).format(new Date()) + ".mp4");
                v.put(MediaStore.Video.Media.MIME_TYPE, "video/mp4");
                v.put(MediaStore.Video.Media.RELATIVE_PATH, Environment.DIRECTORY_MOVIES);
                v.put(MediaStore.Video.Media.IS_PENDING, 1);
                uri = files.insert(MediaStore.Video.Media.EXTERNAL_CONTENT_URI, v);
                try (ParcelFileDescriptor file = files.openFileDescriptor(uri, "rw")) {
                    MediaMuxer muxer = new MediaMuxer(file.getFileDescriptor(), MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4);
                    MediaFormat about = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, CameraActivity.LIVE_WIDTH, CameraActivity.LIVE_HEIGHT);
                    about.setByteBuffer("csd-0", ByteBuffer.wrap(Arrays.copyOf(head.data, head.time)));
                    about.setByteBuffer("csd-1", ByteBuffer.wrap(Arrays.copyOfRange(head.data, head.time, head.data.length)));
                    int track = muxer.addTrack(about);
                    muxer.start();
                    MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
                    for (Part p; (p = pictures.take()) != END; count++) {
                        info.set(0, p.data.length, p.time, MediaCodec.BUFFER_FLAG_KEY_FRAME);
                        muxer.writeSampleData(track, ByteBuffer.wrap(p.data), info);
                        waiting.addAndGet(-p.data.length);
                    }
                    if (count > 0) muxer.stop();
                    muxer.release();
                }
                if (count > 0) {
                    ContentValues done = new ContentValues();
                    done.put(MediaStore.Video.Media.IS_PENDING, 0);
                    files.update(uri, done, null, null);
                    Log.i(CameraActivity.TAG, "saved a movie of " + count + " pictures as " + uri);
                    owner.movieSaved(uri, small(files, uri));
                    return;
                }
            } catch (IOException | RuntimeException | InterruptedException e) {
                Log.e(CameraActivity.TAG, "movie not saved", e);
                hangUp();
                post(() -> stopped(this, "not saved"));
            }
            if (uri != null) files.delete(uri, null, null);
        }

        private Bitmap small(ContentResolver files, Uri uri) {
            try {
                return files.loadThumbnail(uri, new Size(90, 90), null);
            } catch (IOException e) {
                Log.w(CameraActivity.TAG, "no small picture of the movie", e);
                return null;
            }
        }
    }
}
