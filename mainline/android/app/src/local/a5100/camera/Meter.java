package local.a5100.camera;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Rect;
import android.os.Debug;
import android.os.Handler;
import android.os.SystemClock;
import android.util.Log;
import android.view.KeyEvent;

/**
 * How long the app takes from a press until its answer is drawn, and how many objects that makes. For measuring on the camera: "setprop log.tag.a5100-keys DEBUG", start the app again, press, and read "logcat -s a5100-keys".
 * A line has the ms since the press reached Android, then what the app's main thread worked for it: until the picture was drawn, for drawing alone, and with what comes after that, such as telling the camera. At the end the part of the screen that was drawn again.
 */
final class Meter extends Layers {
    static final String TAG = "a5100-keys";
    static final boolean ON = Log.isLoggable(TAG, Log.DEBUG);
    private String key;
    private long pressed, before, drawn, late, drawing;
    private int objects;
    private final Rect part = new Rect();

    Meter(Context c) {
        super(c);
        Debug.startAllocCounting();
    }

    void press(KeyEvent e) {
        if (e.getAction() != KeyEvent.ACTION_DOWN || key != null) return; // several presses may get one picture
        key = KeyEvent.keyCodeToString(e.getKeyCode()).substring(8);
        pressed = e.getEventTime();
        before = Debug.threadCpuTimeNanos();
        drawn = 0;
    }

    /** Call this after the press was handled. What is posted now comes after the drawing. */
    void handled(Handler main) {
        if (key == null) return;
        main.post(() -> main.post(() -> {
            if (key == null) return;
            long all = Debug.threadCpuTimeNanos() - before;
            Log.d(TAG, drawn == 0 ? key + ": nothing drawn, worked " + all / 1000 + " us" : key + ": " + late + " ms, worked " + drawn / 1000 + " us, drawing " + drawing / 1000 + " us and " + objects + " objects, in all " + all / 1000 + " us, " + part.width() + "x" + part.height());
            key = null;
        }));
    }

    @Override
    protected void dispatchDraw(Canvas c) {
        long start = Debug.threadCpuTimeNanos();
        int had = Debug.getThreadAllocCount();
        if (drawn == 0) c.getClipBounds(part);
        super.dispatchDraw(c);
        if (key == null || drawn != 0) return;
        objects = Debug.getThreadAllocCount() - had;
        long now = Debug.threadCpuTimeNanos();
        drawing = now - start;
        drawn = now - before;
        late = SystemClock.uptimeMillis() - pressed;
    }
}
