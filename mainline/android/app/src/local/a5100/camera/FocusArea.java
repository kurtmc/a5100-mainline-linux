package local.a5100.camera;

import android.graphics.Rect;
import android.hardware.camera2.params.MeteringRectangle;

/** Where the camera looks for the focus, as Sony's "Focus Area" has it. Places and sizes are thousandths of live view's width and height. */
final class FocusArea {
    static final int WIDE = 0, ZONE = 333, CENTRE = 180, SPOT_S = 60, SPOT_M = 100, SPOT_L = 150; // the values of the setting: how wide the area is
    private static final int ALL = 400; // what the camera program takes for "Wide", shared.h
    private static final int[] SPOTS = {SPOT_S, SPOT_M, SPOT_L};

    int x = 500, y = 500; // the middle of the flexible spot
    int zone = 4; // 0 to 8, line by line

    static boolean isSpot(int area) {
        return area == SPOT_S || area == SPOT_M || area == SPOT_L;
    }

    static boolean canMove(int area) {
        return area == ZONE || isSpot(area);
    }

    /** The next larger or smaller spot. */
    static int resized(int area, int by) {
        int i = 0;
        while (SPOTS[i] != area) i++;
        return SPOTS[Math.max(0, Math.min(SPOTS.length - 1, i + by))];
    }

    private static int high(int area) {
        return area == WIDE ? ALL : area == ZONE ? ZONE : area * CameraActivity.LIVE_WIDTH / CameraActivity.LIVE_HEIGHT; // spots and centre are squares
    }

    /** What the camera looks at with this area. */
    Rect place(int area) {
        int w = area == WIDE ? ALL : area, h = high(area), cx = isSpot(area) ? x : area == ZONE ? 167 + 333 * (zone % 3) : 500, cy = isSpot(area) ? y : area == ZONE ? 167 + 333 * (zone / 3) : 500;
        int left = Math.max(0, Math.min(1000 - w, cx - w / 2)), top = Math.max(0, Math.min(1000 - h, cy - h / 2));
        return new Rect(left, top, left + w, top + h);
    }

    /** The arrows: one step, or one zone. */
    void move(int area, int dx, int dy) {
        if (area == ZONE) zone = Math.max(0, Math.min(2, zone % 3 + dx)) + 3 * Math.max(0, Math.min(2, zone / 3 + dy));
        else put(area, x + dx * 25, y + dy * 38);
    }

    /** The spot comes to this place, or as near as it gets with all of it in the picture. */
    void put(int area, int toX, int toY) {
        int w = area / 2, h = high(area) / 2;
        x = Math.max(w, Math.min(1000 - w, toX));
        y = Math.max(h, Math.min(1000 - h, toY));
    }

    /** In Android's words: pixels of a photo with this size. Live view shows all of its width and the middle of its height. */
    MeteringRectangle region(int area, int width, int height) {
        if (area == WIDE) return new MeteringRectangle(0, 0, width, height, 0); // the camera decides
        Rect p = place(area);
        int live = width * CameraActivity.LIVE_HEIGHT / CameraActivity.LIVE_WIDTH, above = (height - live) / 2;
        return new MeteringRectangle(width * p.left / 1000, above + live * p.top / 1000, width * p.width() / 1000, live * p.height() / 1000, 1000);
    }
}
