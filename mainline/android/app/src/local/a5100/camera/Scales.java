package local.a5100.camera;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.view.View;

/** Graphic Display: the shutter speed and the aperture of the next photo on two scales, a line for each third of a stop. The scales move, and what counts is in the middle. */
final class Scales extends View {
    static final int HEIGHT = 72;
    private static final int THIRD = 21, SIDE = 13; // SIDE: so many thirds are seen on each side
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private int time = -1, aperture = -1;

    Scales(Context c) {
        super(c);
        paint.setTextAlign(Paint.Align.CENTER);
        paint.setTextSize(15);
    }

    /** Their places in Settings.TIMES and APERTURES. */
    void show(int time, int aperture) {
        if (time == this.time && aperture == this.aperture) return;
        this.time = time;
        this.aperture = aperture;
        invalidate();
    }

    private void scale(Canvas c, String[] names, int at, int y) {
        float middle = getWidth() / 2f;
        for (int i = Math.max(0, at - SIDE); i <= Math.min(names.length - 1, at + SIDE); i++) {
            float x = middle + (i - at) * THIRD;
            boolean stop = i % 3 == 0;
            paint.setColor(stop ? Color.WHITE : Color.GRAY);
            c.drawRect(x - 1, y - (stop ? 8 : 5), x + 1, y, paint);
            if (stop && Math.abs(i - at) > 1) c.drawText(names[i], x, y + 16, paint); // else it would touch the one in the middle
        }
        paint.setColor(0xffff8c1a);
        c.drawRect(middle - 2, y - 10, middle + 2, y, paint);
        paint.setFakeBoldText(true);
        c.drawText(names[at], middle, y + 16, paint);
        paint.setFakeBoldText(false);
    }

    @Override
    protected void onDraw(Canvas c) {
        c.drawColor(0xa0000000);
        if (time < 0) return;
        scale(c, Settings.TIMES, time, 15);
        scale(c, Settings.APERTURES, aperture, 49);
    }
}
