package local.a5100.camera;

import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.os.BatteryManager;
import android.os.Environment;
import android.os.Handler;
import android.os.StatFs;
import android.view.View;

/** The battery, how many photos still fit on the card, and the focal length of the zoom, in the upper left corner of the picture. */
final class Status extends View {
    static final int WIDTH = 190, HEIGHT = 22;
    private static final long EVERY = 30000; // ms
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Settings settings;
    private final Handler main, background;
    private final Runnable ask = this::ask;
    private volatile boolean on;
    private volatile float real = 1; // how large the last photos were, compared with what is expected
    private int battery = -1, photos = -1, focal;
    private String text = "";

    Status(Context c, Settings settings, Handler main, Handler background) {
        super(c);
        this.settings = settings;
        this.main = main;
        this.background = background;
        paint.setTextSize(15);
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
        if (on) start();
    }

    /** The size of a photo's files with the settings of now. The scene makes it half or twice as much. A raw picture has the JPEG file in it, too: Dng.java. */
    private float expected() {
        float jpeg = 24e6f * (settings.size.value() == 0 ? 1 : .25f) * (settings.shape.value() == 0 ? 1 : .84f) * (settings.quality.value() > 90 ? .4f : .2f);
        return settings.raw() == Settings.RAW_ALONE ? 22e6f : settings.raw() == Settings.RAW_AND_JPEG ? 20e6f + 2 * jpeg : jpeg;
    }

    private void ask() {
        Intent b = getContext().registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED)); // the last one stays there to be read
        int level = b == null || !b.getBooleanExtra(BatteryManager.EXTRA_PRESENT, true) ? -1 : b.getIntExtra(BatteryManager.EXTRA_LEVEL, -1) * 100 / Math.max(1, b.getIntExtra(BatteryManager.EXTRA_SCALE, 100));
        int left = (int) (new StatFs(Environment.getDataDirectory().getPath()).getAvailableBytes() / (expected() * real)); // the photos lie there, too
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
    }
}
