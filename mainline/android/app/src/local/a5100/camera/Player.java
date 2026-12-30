package local.a5100.camera;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.media.AudioManager;
import android.media.MediaMetadataRetriever;
import android.media.MediaPlayer;
import android.util.Log;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.widget.FrameLayout;

import java.io.IOException;

/** Plays a movie on the whole screen. ended runs when it is over, or when it cannot be played. */
final class Player extends FrameLayout implements SurfaceHolder.Callback {
    private static final int JUMP = 5000, BAR = 26; // ms, pixels
    private final MediaPlayer movie = new MediaPlayer();
    private final Shot shot;
    private final Runnable ended;
    private final AudioManager sound;
    private final SurfaceView picture;
    private final View bar;
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Runnable tick = this::tick;
    private boolean ready, seeking, closed;
    private volatile double frame = 40; // how long one picture stays, in ms
    private double at = -1; // the place of the picture that is shown, when it was chosen picture by picture
    private int wanted = -1; // where to go when the movie has arrived where it is going now

    Player(Context c, Shot shot, Runnable ended) {
        super(c);
        this.shot = shot;
        this.ended = ended;
        sound = c.getSystemService(AudioManager.class);
        text.setTextSize(15);
        text.setColor(Color.WHITE);
        setBackgroundColor(Color.BLACK);
        setKeepScreenOn(true);
        new Thread(this::frame).start();
        picture = new SurfaceView(c);
        picture.setZOrderMediaOverlay(true); // over live view, which may be below
        picture.getHolder().addCallback(this);
        addView(picture, new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT, Gravity.CENTER));
        bar = new View(c) {
            @Override
            protected void onDraw(Canvas canvas) {
                bar(canvas);
            }
        };
        addView(bar, new LayoutParams(LayoutParams.MATCH_PARENT, BAR, Gravity.BOTTOM));
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        if (closed) return;
        try {
            movie.setDisplay(holder);
            if (ready) return;
            movie.setOnPreparedListener(m -> {
                int w = m.getVideoWidth(), h = m.getVideoHeight();
                if (w > 0 && h > 0) {
                    LayoutParams p = (LayoutParams) picture.getLayoutParams();
                    p.width = Math.min(getWidth(), getHeight() * w / h);
                    p.height = Math.min(getHeight(), getWidth() * h / w);
                    picture.setLayoutParams(p);
                }
                ready = true;
                m.start();
                tick();
            });
            movie.setOnSeekCompleteListener(m -> {
                seeking = false;
                if (wanted >= 0) go(wanted);
                bar.invalidate();
            });
            movie.setOnCompletionListener(m -> end());
            movie.setOnErrorListener((m, what, more) -> {
                Log.w(CameraActivity.TAG, "cannot play " + shot.name + ": " + what + " " + more);
                end();
                return true;
            });
            movie.setDataSource(getContext(), shot.uri);
            movie.prepareAsync();
        } catch (IOException | RuntimeException e) {
            Log.w(CameraActivity.TAG, "cannot play " + shot.name, e);
            post(this::end);
        }
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {}

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        if (!closed) movie.setDisplay(null);
    }

    private void end() {
        if (!closed) ended.run();
    }

    void close() {
        closed = true;
        removeCallbacks(tick);
        movie.release();
    }

    void toggle() {
        if (!ready || closed) return;
        if (movie.isPlaying()) {
            movie.pause();
            rest(0); // the picture on the screen can be the next one already, and then the first step would show nothing new
        } else {
            at = -1;
            movie.start();
        }
        tick();
    }

    private void go(int ms) {
        if (seeking) {
            wanted = ms;
            return;
        }
        wanted = -1;
        seeking = true;
        movie.seekTo(ms, MediaPlayer.SEEK_CLOSEST);
        bar.invalidate();
    }

    /** Back or forward by some seconds. */
    void jump(int by) {
        if (!ready || closed) return;
        int now = wanted >= 0 ? wanted : at >= 0 ? (int) Math.round(at) : movie.getCurrentPosition(), to = Math.max(0, Math.min(movie.getDuration() - 100, now + by * JUMP));
        if (!movie.isPlaying()) at = to;
        go(to);
    }

    /** One step of Volume Settings, up or down. */
    void louder(int by) {
        sound.adjustStreamVolume(AudioManager.STREAM_MUSIC, by, 0);
        bar.invalidate();
    }

    /** The next or the previous picture, while the movie rests. */
    void step(int by) {
        if (ready && !closed && !movie.isPlaying()) rest(by);
    }

    private void rest(int by) {
        double each = frame, now = Math.floor((at >= 0 ? at : movie.getCurrentPosition()) / each + .3) * each;
        at = Math.max(0, Math.min(movie.getDuration() - each, now + by * each));
        go((int) Math.ceil(at));
    }

    private void frame() {
        try (MediaMetadataRetriever about = new MediaMetadataRetriever()) {
            about.setDataSource(getContext(), shot.uri);
            frame = Double.parseDouble(about.extractMetadata(MediaMetadataRetriever.METADATA_KEY_DURATION)) / Integer.parseInt(about.extractMetadata(MediaMetadataRetriever.METADATA_KEY_VIDEO_FRAME_COUNT));
        } catch (IOException | RuntimeException e) {
            Log.i(CameraActivity.TAG, "no number of pictures in " + shot.name + ": " + e);
        }
    }

    private void tick() {
        removeCallbacks(tick);
        if (closed) return;
        bar.invalidate();
        if (movie.isPlaying()) postDelayed(tick, 500);
    }

    private void bar(Canvas c) {
        c.drawColor(0xa0000000);
        if (!ready || closed) return;
        int all = Math.max(1, movie.getDuration()), now = at >= 0 ? (int) at : movie.getCurrentPosition(), w = c.getWidth() - 270;
        boolean plays = movie.isPlaying();
        c.drawText((plays ? "\u25b6  " : "\u2759\u2759  ") + time(now) + (plays ? "" : "." + now % 1000 / 100) + " / " + time(all), 10, 18, text);
        c.drawRect(180, 12, 180 + w, 14, text);
        c.drawRect(180, 9, 180 + (float) w * now / all, 17, text);
        c.drawText("Vol " + sound.getStreamVolume(AudioManager.STREAM_MUSIC), 195 + w, 18, text);
    }

    static String time(int ms) {
        int s = ms / 1000;
        return s / 60 + ":" + s % 60 / 10 + s % 60 % 10;
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (e.getAction() == MotionEvent.ACTION_UP) toggle();
        return true;
    }
}
