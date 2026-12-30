package local.a5100.camera;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Rect;
import android.view.MotionEvent;
import android.view.View;

import java.util.ArrayList;
import java.util.List;

/** What lies over live view and beside it. Each part is a view of its own, because this processor draws them and only a part that changes should be drawn again. */
final class Views {
    private static final int ORANGE = 0xffff8c1a, SHADE = 0xa0000000;

    private Views() {}

    private static Paint paint(float size, Paint.Align align) {
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        p.setTextSize(size);
        p.setTextAlign(align);
        p.setColor(Color.WHITE);
        return p;
    }

    interface Pick {
        void pick(Setting s);
    }

    /** The mode, the exposure, the shutter button and the last photo, on the right of live view. */
    static final class Column extends View {
        private static final int ROW = 31, TOP = 48, BUTTON = 219;
        private final Paint big = paint(26, Paint.Align.CENTER), text = paint(19, Paint.Align.CENTER), small = paint(14, Paint.Align.CENTER);
        private final Settings settings;
        private final Setting[] rows;
        private final String[] shown = {"", "", "", ""};
        private final Pick pick;
        private final Runnable take, look;
        private String message = "";
        private int busy;
        private Bitmap last;
        private int looked = -1;
        private boolean held;

        Column(Context c, Settings settings, Pick pick, Runnable take, Runnable look) {
            super(c);
            this.settings = settings;
            this.pick = pick;
            this.take = take;
            this.look = look;
            rows = new Setting[] {settings.time, settings.aperture, settings.brighter, settings.iso};
        }

        /** Draws again, if a setting changed what it shows. */
        void look() {
            int now = settings.mode.at() * 100 + settings.shift;
            for (Setting r : rows) now = now * 2 + (settings.counts(r) ? 1 : 0);
            now = now * 2 + (settings.iso.value() == 0 ? 1 : 0);
            if (now != looked) invalidate();
            looked = now;
        }

        /** The exposure stays as it is (AEL). */
        void hold(boolean h) {
            if (h == held) return;
            held = h;
            invalidate();
        }

        /** What a photo would get now, in the order of the rows. */
        void show(String... values) {
            for (int i = 0; i < shown.length; i++) {
                if (!values[i].equals(shown[i])) invalidate(0, TOP + ROW * i, getWidth(), TOP + ROW * (i + 1));
                shown[i] = values[i];
            }
        }

        // Another thread calls these, too.
        void say(String m) {
            if (m.equals(message)) return;
            message = m;
            postInvalidate(0, BUTTON + 36, getWidth(), BUTTON + 58);
        }

        /** So many photos are not saved yet. */
        void busy(int photos) {
            if (busy == photos) return;
            busy = photos;
            postInvalidate(0, BUTTON - 37, getWidth(), BUTTON + 37);
        }

        void last(Bitmap b) {
            int high = Math.max(b.getHeight(), last == null ? 0 : last.getHeight());
            last = b;
            postInvalidate(0, getHeight() - 6 - high, getWidth(), getHeight());
        }

        @Override
        protected void onDraw(Canvas c) {
            c.drawColor(SHADE);
            float x = getWidth() / 2f;
            String mode = settings.mode.name() + (settings.shift == 0 ? "" : "*");
            big.setColor(ORANGE);
            c.drawText(mode, x, 32, big);
            if (held) c.drawText("AEL", x, 47, small);
            for (int i = 0; i < rows.length; i++) {
                text.setColor(settings.counts(rows[i]) && !(rows[i] == settings.iso && settings.iso.value() == 0) ? Color.WHITE : 0xffa0a0a0);
                c.drawText(shown[i], x, TOP + ROW * i + 22, text);
            }
            text.setColor(Color.WHITE);
            text.setStyle(Paint.Style.STROKE);
            text.setStrokeWidth(4);
            c.drawCircle(x, BUTTON, 34, text);
            text.setStyle(Paint.Style.FILL);
            text.setColor(busy > 0 ? 0xff804000 : 0xffe07000);
            c.drawCircle(x, BUTTON, 27, text);
            text.setColor(Color.WHITE);
            if (busy > 0) c.drawText(Integer.toString(busy), x, BUTTON + 7, text);
            small.setColor(Color.LTGRAY);
            c.drawText(message, x, BUTTON + 51, small);
            Bitmap b = last;
            if (b != null) c.drawBitmap(b, x - b.getWidth() / 2f, getHeight() - 6 - b.getHeight(), small);
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            if (e.getAction() != MotionEvent.ACTION_DOWN) return true;
            float y = e.getY();
            if (y < TOP - 4) pick.pick(settings.mode);
            else if (y < TOP + ROW * rows.length) pick.pick(rows[(int) Math.max(0, y - TOP) / ROW]);
            else if (y < BUTTON + 42) take.run();
            else look.run();
            return true;
        }
    }

    /** What is set apart from the exposure, above live view. A touch changes it, and so do the buttons while it is the "Function Menu". */
    static final class Strip extends View {
        static final int HEIGHT = 34;
        private final Paint text = paint(15, Paint.Align.CENTER);
        private final Setting[] all;
        private final Settings settings;
        private final Pick pick;
        private final List<Setting> now = new ArrayList<>();
        private List<String> names = new ArrayList<>();
        private Setting at; // the one that the buttons change. Null: they do something else

        Strip(Context c, Settings settings, Pick pick) {
            super(c);
            this.settings = settings;
            this.pick = pick;
            all = new Setting[] {settings.scene, settings.drive, settings.focus, settings.area, settings.distance, settings.flash, settings.metering,
                    settings.looks.effect, settings.looks.style,
                    settings.white, settings.kelvin};
        }

        /** Draws again, if a setting changed what it shows. */
        void look() {
            List<String> before = names;
            names = new ArrayList<>();
            now.clear();
            for (Setting s : all) {
                if (!settings.counts(s) && !(at == null && s.isHeld()) || s == settings.white && at == null && settings.counts(settings.kelvin)) continue;
                if (at == null && settings.looks.plain(s)) continue;
                now.add(s);
                names.add(s == settings.looks.effect && s.value() == 0 ? "Effect off" : s == settings.area ? s.name().replace("Flexible ", "") : s == settings.drive ? Drive.name(settings) : s == settings.flash ? s.name() + (settings.counts(settings.flashMore) && settings.flashMore.value() != 0 ? " " + settings.flashMore.name() : "") : s == settings.metering ? "\u25c9 " + s.name() : s == settings.white || s == settings.kelvin ? s.name() + settings.balance.tuning() : s.name());
            }
            if (!names.equals(before)) invalidate();
        }

        /** The buttons change it from now on, or not any more. */
        void open(boolean yes) {
            if (yes == (at != null)) return;
            at = yes ? settings.drive : null;
            look();
            if (yes && !now.contains(at)) at = now.get(0); // a scene has chosen it
            invalidate();
        }

        /** The setting that the buttons change, null if they do something else. */
        Setting of() {
            return at;
        }

        void walk(int by) {
            at = now.get(Math.floorMod(Math.max(0, now.indexOf(at)) + by, now.size()));
            invalidate();
        }

        @Override
        protected void onDraw(Canvas c) {
            c.drawColor(at == null ? SHADE : 0xff000000);
            float w = getWidth() / (float) now.size();
            for (int i = 0; i < now.size(); i++) {
                boolean here = now.get(i) == at;
                text.setColor(ORANGE);
                if (here) c.drawRect(w * i + 2, 3, w * (i + 1) - 2, HEIGHT - 3, text);
                text.setColor(here ? Color.BLACK : Color.WHITE);
                text.setTextScaleX(1);
                text.setTextScaleX(Math.min(1, (w - 6) / text.measureText(names.get(i)))); // a long name gets narrow letters
                c.drawText(names.get(i), w * (i + .5f), 22, text);
            }
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            if (e.getAction() == MotionEvent.ACTION_DOWN && !now.isEmpty()) pick.pick(now.get((int) Math.max(0, Math.min(now.size() - 1, e.getX() * now.size() / getWidth()))));
            return true;
        }
    }

    /** The values of one setting in a row, the chosen one in the middle. The wheel, the arrows and a finger turn it. */
    static final class Dial extends View {
        static final int HEIGHT = 76;
        private static final int LEAST_STEP = 78;
        private final Paint title = paint(14, Paint.Align.LEFT), text = paint(19, Paint.Align.CENTER);
        private final Runnable changed;
        private Setting of;
        private float from, step;
        private boolean moved;

        Dial(Context c, Runnable changed) {
            super(c);
            this.changed = changed;
        }

        void open(Setting s) {
            of = s;
            Layers.show(this, s != null);
            if (s == null) return;
            for (int i = 0; s.wide == 0 && i < s.size(); i++) step = Math.max(i == 0 ? LEAST_STEP : step, text.measureText(s.name(i)) + 24);
            s.wide = step = s.wide == 0 ? step : s.wide;
            invalidate();
        }

        Setting of() {
            return of;
        }

        int length() {
            return of == null ? 0 : of.size();
        }

        void turn(int by) {
            int before = of.at();
            of.go(before + by);
            if (of.at() == before) return;
            invalidate();
            changed.run();
        }

        @Override
        protected void onDraw(Canvas c) {
            c.drawColor(SHADE);
            c.drawText(of.title, 12, 19, title);
            float x = getWidth() / 2f;
            for (int i = Math.max(0, of.at() - 3); i < Math.min(of.size(), of.at() + 4); i++) {
                text.setColor(i == of.at() ? ORANGE : Color.LTGRAY);
                text.setFakeBoldText(i == of.at());
                c.drawText(of.name(i), x + (i - of.at()) * step, 52, text);
            }
            text.setColor(ORANGE);
            c.drawRect(x - 24, 62, x + 24, 65, text);
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            switch (e.getAction()) {
                case MotionEvent.ACTION_DOWN:
                    from = e.getX();
                    moved = false;
                    break;
                case MotionEvent.ACTION_MOVE:
                    int steps = (int) ((from - e.getX()) / 40);
                    if (steps == 0) break;
                    moved = true;
                    from -= steps * 40;
                    turn(steps);
                    break;
                case MotionEvent.ACTION_UP:
                    if (!moved) turn(Math.round((e.getX() - getWidth() / 2f) / step));
                    break;
            }
            return true;
        }
    }

    /** Lines and marks on the picture: the grid, the focus frame, the histogram, the seconds of the self-timer. */
    static final class Marks extends View {
        private static final int OTHER = 0xffa0a0a0; // a face that does not count
        static final int IDLE = Color.WHITE, SHARP = 0xff40ff40, NOT_FOUND = 0xffff5030, MOVED = ORANGE;
        private static final int BARS_W = 130, BARS_H = 64, BARS_RIGHT = CameraActivity.FREE_WIDTH - 8;
        private final Paint line = paint(90, Paint.Align.CENTER);
        private final Settings settings;
        private int colour, windows, seconds, info;
        private int[] bars, faces = {0}, locked = {0, 0, 0, 0};
        private long looked;
        private Rect drawn = new Rect(); // around all frames

        Marks(Context c, Settings settings) {
            super(c);
            this.settings = settings;
        }

        /** Draws again, if a setting changed what it shows: it lies over all of live view, so nothing costs more. */
        void look() {
            long now = settings.grid.at() * 31L + settings.shape.at();
            now = now * 31 + (settings.mode.value() == Settings.AUTO && settings.recognised != null ? settings.recognised.name.hashCode() : 0);
            now = ((now * 11 + settings.closer) * 1001 + settings.closerX) * 1001 + settings.closerY;
            if (now != looked) invalidate();
            looked = now;
            if (info != settings.info.at()) bars(bars); // comes or goes
            info = settings.info.at();
            framesChanged();
        }

        /** Draws the parts again where a frame was or is. */
        private void framesChanged() {
            Rect now = new Rect(), r;
            for (int i = 1; i <= faces.length / 3; i++) now.union(around(faces[3 * i - 2], faces[3 * i - 1], faces[3 * i]));
            if (settings.locks()) now.union(lockFrame(100));
            if (colour != 0) now.union(settings.place.place(settings.area.value()));
            r = new Rect(drawn);
            r.union(now);
            drawn = now;
            if (!r.isEmpty()) invalidate(r.left * getWidth() / 1000 - 4, r.top * getHeight() / 1000 - 4, r.right * getWidth() / 1000 + 4, r.bottom * getHeight() / 1000 + 4);
        }

        /** The colour of the focus frame, 0 for none, and what is sharp in it. */
        void frame(int colour, int windows) {
            if (this.colour == colour && this.windows == windows) return;
            this.colour = colour;
            this.windows = windows;
            framesChanged();
        }

        /** See faces() in service.cc. */
        void faces(int[] f) {
            faces = f;
            framesChanged();
        }

        /** See Settings.LOCKED. */
        void locked(int[] l) {
            locked = l;
            framesChanged();
        }

        /** Where the camera will lock on, or has done so. */
        private Rect lockFrame(int size) {
            return around(locked[0] != 0 ? locked[1] : 500, locked[0] != 0 ? locked[2] : 500, size);
        }

        void seconds(int s) {
            if (s == seconds) return;
            seconds = s;
            invalidate(getWidth() / 2 - 60, getHeight() / 2 - 60, getWidth() / 2 + 60, getHeight() / 2 + 50);
        }

        void bars(int[] b) {
            bars = b;
            invalidate(BARS_RIGHT - BARS_W - 4, getHeight() - BARS_H - 90, BARS_RIGHT + 4, getHeight() - 80);
        }

        /** The corners of a frame around this part of the picture, in thousandths. The lines are inside of it. */
        private void corners(Canvas c, Rect p, int colour) {
            float left = p.left * getWidth() / 1000f + 1.5f, right = p.right * getWidth() / 1000f - 1.5f, top = p.top * getHeight() / 1000f + 1.5f, bottom = p.bottom * getHeight() / 1000f - 1.5f, arm = Math.max(8, (bottom - top) / 6);
            line.setStrokeWidth(3);
            line.setColor(colour);
            for (int i = 0; i < 4; i++) {
                float x = i % 2 == 0 ? left : right, y = i < 2 ? top : bottom;
                c.drawLine(x, y, x + (i % 2 == 0 ? arm : -arm), y, line);
                c.drawLine(x, y, x, y + (i < 2 ? arm : -arm), line);
            }
        }

        /** A square with this middle and width, in thousandths. The view may not have its size yet. */
        private Rect around(int x, int y, int size) {
            int down = size * CameraActivity.LIVE_WIDTH / CameraActivity.LIVE_HEIGHT / 2;
            return new Rect(x - size / 2, y - down, x + size / 2, y + down);
        }

        @Override
        protected void onDraw(Canvas c) {
            int w = getWidth(), h = getHeight(), parts = settings.grid.value() == 1 ? 3 : 6;
            line.setStyle(Paint.Style.STROKE);
            line.setStrokeWidth(1);
            line.setColor(0x90ffffff);
            if (settings.closer > 1) { // where in the picture this is
                float left = 10, top = Strip.HEIGHT + 10, wide = 64, high = 36, x = left + wide * settings.closerX / 1000, y = top + high * settings.closerY / 1000;
                c.drawRect(left, top, left + wide, top + high, line);
                line.setColor(ORANGE);
                line.setStrokeWidth(2);
                c.drawRect(x - wide / 2 / settings.closer, y - high / 2 / settings.closer, x + wide / 2 / settings.closer, y + high / 2 / settings.closer, line);
                line.setStyle(Paint.Style.FILL);
                return;
            }
            if (settings.grid.value() > 0) {
                if (settings.grid.value() == 3) { // the photo's corners
                    float half = settings.shape.value() == 0 ? w / 3f : h / 2f;
                    c.drawLine(0, h / 2f - half, w, h / 2f + half, line);
                    c.drawLine(0, h / 2f + half, w, h / 2f - half, line);
                }
                for (int i = 1; i < parts; i++) c.drawLine(w * i / (float) parts, 0, w * i / (float) parts, h, line);
                float high = settings.shape.value() == 0 ? w * 2 / 3f : h; // of the photo: more than live view shows, if it is 3:2
                for (int i = 1, n = parts == 3 ? 3 : 4; i < n; i++) {
                    float y = h / 2f + (i / (float) n - .5f) * high;
                    c.drawLine(0, y, w, y, line);
                }
            }
            if (settings.mode.value() == Settings.AUTO && settings.recognised != null) {
                line.setStyle(Paint.Style.FILL);
                line.setTextSize(17);
                line.setColor(Color.WHITE);
                c.drawText(settings.recognised.name, CameraActivity.FREE_WIDTH - 50, Strip.HEIGHT + 22, line);
                line.setTextSize(90);
                line.setStyle(Paint.Style.STROKE);
            }
            int one = colour == SHARP && windows == FocusArea.ON_ONE ? SHARP : IDLE;
            for (int i = 1; i <= faces.length / 3; i++) corners(c, around(faces[3 * i - 2], faces[3 * i - 1], faces[3 * i]), i != faces[0] || locked[0] != 0 ? OTHER : one);
            if (settings.locks()) { // two frames, one inside the other
                for (int size = 100; size >= 80; size -= 20) corners(c, lockFrame(size), locked[0] != 0 ? one : OTHER);
            }
            if (colour == SHARP) for (Rect r : settings.place.parts(settings.area.value(), windows)) corners(c, r, colour);
            else if (colour != 0) corners(c, settings.place.place(settings.area.value()), colour);
            line.setStyle(Paint.Style.FILL);
            if (seconds > 0) {
                line.setColor(Color.WHITE);
                c.drawText(Integer.toString(seconds), w / 2f, h / 2f + 32, line);
            }
            int[] b = bars;
            if (b == null || settings.info.value() != Settings.HISTOGRAM) return;
            int left = BARS_RIGHT - BARS_W, bottom = h - 84, most = 1;
            for (int n : b) most = Math.max(most, n);
            line.setColor(SHADE);
            c.drawRect(left, bottom - BARS_H, left + BARS_W, bottom, line);
            line.setColor(Color.LTGRAY);
            for (int i = 0; i < b.length; i++) {
                float x = left + 1 + i * (BARS_W - 2) / (float) b.length;
                c.drawRect(x, bottom - (float) Math.sqrt(b[i] / (double) most) * (BARS_H - 4), x + (BARS_W - 2) / (float) b.length, bottom, line);
            }
        }
    }
}
