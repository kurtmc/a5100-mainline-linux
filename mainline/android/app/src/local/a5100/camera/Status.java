package local.a5100.camera;

import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.os.BatteryManager;
import android.os.Handler;
import android.view.View;

/** The battery, how many photos still fit on the card, the focal length of the zoom, and whether the flash is ready, in the upper left corner of the picture. */
final class Status extends View {
    static final int WIDTH = 206, HEIGHT = 22;
    private static final long EVERY = 30000, APART = 100; // ms. APART: together with the small picture of the new photo Android would paint all that lies between them
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Settings settings;
    private final Handler main, background;
    private final Runnable ask = this::ask;
    private volatile boolean on;
    private volatile float real = 1; // how large the last photos were, compared with what is expected
    private final Path bolt = new Path();
    private int battery = -1, photos = -1, focal;
    private int flash; // Settings.SIGN_
    private String text = "";

    Status(Context c, Settings settings, Handler main, Handler background) {
        super(c);
        this.settings = settings;
        this.main = main;
        this.background = background;
        paint.setTextSize(15);
        for (float[] p : new float[][] {{6, 0}, {0, 8}, {4, 8}, {2, 14}, {9, 5}, {5, 5}, {9, 0}}) if (bolt.isEmpty()) bolt.moveTo(p[0], p[1]); else bolt.lineTo(p[0], p[1]);
        bolt.close();
    }

    /** From now on, and with every call at once. */
    void start() {
        stop();
        on = true;
        background.post(ask);
    }

    void stop() {
        on = false;
        background.removeCallbacks(ask);
    }

    /** A photo was saved. */
    void saved(long bytes) {
        real = (3 * real + bytes / expected()) / 4;
        if (!on) return;
        background.removeCallbacks(ask);
        background.postDelayed(ask, APART);
    }

    /** The size of a photo's files with the settings of now. The scene makes it half or twice as much. A raw picture has the JPEG file in it, too: Dng.java. */
    private float expected() {
        float jpeg = 24e6f * (settings.size.value() == 0 ? 1 : .25f) * (settings.shape.value() == 0 ? 1 : .84f) * (settings.quality.value() > 90 ? .4f : .2f);
        return settings.raw() == Settings.RAW_ALONE ? 22e6f : settings.raw() == Settings.RAW_AND_JPEG ? 20e6f + 2 * jpeg : jpeg;
    }

    private void ask() {
        Intent b = getContext().registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED)); // the last one stays there to be read
        int level = b == null || !b.getBooleanExtra(BatteryManager.EXTRA_PRESENT, true) ? -1 : b.getIntExtra(BatteryManager.EXTRA_LEVEL, -1) * 100 / Math.max(1, b.getIntExtra(BatteryManager.EXTRA_SCALE, 100));
        int left = (int) (Names.free() / (expected() * real));
        main.post(() -> {
            if (level == battery && left == photos) return;
            battery = level;
            photos = left;
            write();
        });
        if (on) background.postDelayed(ask, EVERY);
    }

    /** mm */
    void focal(int mm) {
        if (mm == focal) return;
        focal = mm;
        write();
    }

    /** A lightning: white when the flash is ready, grey when it has to be charged before the next photo, red when it has to be pushed up. */
    void flash(int sign) {
        if (sign == flash) return;
        flash = sign;
        invalidate();
    }

    /** For tests */
    String flash() {
        return new String[] {"none", "down", "empty", "ready"}[flash];
    }

    private void write() {
        text = (battery < 0 ? "" : battery + "%   ") + (photos < 0 ? "" : photos + "   ") + (focal == 0 ? "" : focal + " mm");
        invalidate();
    }

    @Override
    protected void onDraw(Canvas c) {
        c.drawColor(0xa0000000);
        int x = 8;
        if (battery >= 0) {
            paint.setColor(battery < 15 ? 0xffff5030 : Color.WHITE);
            paint.setStyle(Paint.Style.STROKE);
            c.drawRect(x, 6, x + 20, 16, paint);
            paint.setStyle(Paint.Style.FILL);
            c.drawRect(x + 21, 9, x + 23, 13, paint);
            c.drawRect(x + 2, 8, x + 2 + 17 * battery / 100f, 15, paint);
            x += 30;
        }
        paint.setColor(Color.WHITE);
        c.drawText(text, x, 16, paint);
        if (flash == Settings.SIGN_NONE) return;
        paint.setColor(flash == Settings.SIGN_DOWN ? 0xffff5030 : flash == Settings.SIGN_EMPTY ? 0xff808080 : Color.WHITE);
        c.save();
        c.translate(x + (text.isEmpty() ? 0 : paint.measureText(text) + 6), 4);
        c.drawPath(bolt, paint);
        c.restore();
    }
}
