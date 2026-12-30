package local.a5100.camera;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.hardware.camera2.CaptureResult;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;

/**
 * The fine tuning of the white balance: a point in a field from blue to amber and from magenta to green, which the arrows and a finger move. The centre button in the dial of the white balance opens it.
 * With "Custom Setup" it is a circle in the middle of the picture instead, and the centre button or the shutter button measures what is in it.
 */
final class WhiteField extends View {
    private static final int LEFT = 14, TOP = 58, STEP = 10, SIZE = STEP * (2 * WhiteBalance.MOST + 1), X = CameraActivity.LIVE_WIDTH / 2, Y = CameraActivity.LIVE_HEIGHT / 2, CIRCLE = 62;
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Settings settings;
    private final Runnable changed;
    private boolean measuring;
    private String message;

    WhiteField(Context c, Settings settings, Runnable changed) {
        super(c);
        this.settings = settings;
        this.changed = changed;
        paint.setTextSize(17);
        close();
    }

    void open() {
        message = "Point at something white, then \u25cf";
        measuring = false;
        setVisibility(VISIBLE);
        invalidate();
    }

    void close() {
        setVisibility(GONE);
    }

    private boolean isCard() {
        return settings.white.value() == WhiteBalance.SETUP;
    }

    boolean isOpen() {
        return getVisibility() == VISIBLE;
    }

    /** Whether the centre button opens this field while the dial has that setting. */
    boolean isFor(Setting dial) {
        return dial == settings.white || dial == settings.amber || dial == settings.green;
    }

    /** The centre button: measure, or back to the dial. */
    void press() {
        if (isCard()) measure();
        else close();
    }

    /** With "Custom Setup" the shutter button measures, as on Sony's. Returns whether this is so now. */
    boolean shutter(int key, boolean first) {
        if (!isOpen() || !isCard() || key != KeyEvent.KEYCODE_FOCUS && key != KeyEvent.KEYCODE_CAMERA && key != KeyEvent.KEYCODE_VOLUME_DOWN) return false;
        if (first && key != KeyEvent.KEYCODE_FOCUS) measure();
        return true;
    }

    void move(int amber, int green) {
        if (isCard()) return;
        settings.amber.go(settings.amber.at() + amber);
        settings.green.go(settings.green.at() + green);
        changed.run();
        invalidate();
    }

    private void measure() {
        if (measuring) return;
        measuring = true;
        message = "Measuring";
        settings.balance.measure();
        changed.run();
        invalidate();
    }

    /** Draws again, if it is seen: its white balance may be another one. */
    void look() {
        if (isOpen()) invalidate();
    }

    /** The camera has taken another picture. */
    void taken(CaptureResult result) {
        if (!measuring || !settings.balance.isMeasured(result)) return;
        measuring = false;
        if (isCard()) { // else it is "Custom" now
            message = "Not possible: too dark, too bright or too colourful";
            invalidate();
            return;
        }
        close();
        changed.run();
    }

    @Override
    protected void onDraw(Canvas c) {
        paint.setTextAlign(Paint.Align.CENTER);
        paint.setColor(Color.WHITE);
        paint.setStrokeWidth(2);
        if (isCard()) {
            paint.setStyle(Paint.Style.STROKE);
            c.drawCircle(X, Y, CIRCLE, paint);
            paint.setStyle(Paint.Style.FILL);
            float half = paint.measureText(message) / 2 + 10;
            paint.setColor(0xa0000000);
            c.drawRect(X - half, Y + CIRCLE + 8, X + half, Y + CIRCLE + 36, paint);
            paint.setColor(Color.WHITE);
            c.drawText(message, X, Y + CIRCLE + 28, paint);
            return;
        }
        float middle = SIZE / 2f, x = LEFT + (settings.amber.at() + .5f) * STEP, y = TOP + SIZE - (settings.green.at() + .5f) * STEP;
        paint.setColor(0xc0000000);
        c.drawRect(LEFT, TOP, LEFT + SIZE, TOP + SIZE, paint);
        paint.setColor(0xff606060);
        for (int i = 0; i <= SIZE; i += SIZE / 2) {
            c.drawLine(LEFT + i, TOP, LEFT + i, TOP + SIZE, paint);
            c.drawLine(LEFT, TOP + i, LEFT + SIZE, TOP + i, paint);
        }
        paint.setColor(0xff40e040);
        c.drawText("G", LEFT + middle + 14, TOP + 18, paint);
        paint.setColor(0xffff50ff);
        c.drawText("M", LEFT + middle + 14, TOP + SIZE - 6, paint);
        paint.setColor(0xff6090ff);
        c.drawText("B", LEFT + 12, TOP + middle - 8, paint);
        paint.setColor(0xffffb030);
        c.drawText("A", LEFT + SIZE - 12, TOP + middle - 8, paint);
        paint.setColor(Color.WHITE);
        c.drawRect(x - 5, y - 5, x + 5, y + 5, paint);
        paint.setTextAlign(Paint.Align.LEFT);
        c.drawText(settings.white.name() + (settings.balance.tuning().isEmpty() ? " 0" : settings.balance.tuning()), LEFT + SIZE + 12, TOP + 18, paint);
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (isCard()) {
            if (e.getAction() == MotionEvent.ACTION_DOWN) measure();
            return true;
        }
        int amber = (int) Math.floor((e.getX() - LEFT) / STEP), green = (int) Math.floor((TOP + SIZE - e.getY()) / STEP);
        if (e.getAction() != MotionEvent.ACTION_DOWN && e.getAction() != MotionEvent.ACTION_MOVE) return true;
        if (amber < 0 || green < 0 || amber > 2 * WhiteBalance.MOST || green > 2 * WhiteBalance.MOST) {
            if (e.getAction() == MotionEvent.ACTION_DOWN) close();
        } else move(amber - settings.amber.at(), green - settings.green.at());
        return true;
    }
}
