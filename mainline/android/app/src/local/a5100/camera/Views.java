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
        private boolean busy;
        private Bitmap last;

        Column(Context c, Settings settings, Pick pick, Runnable take, Runnable look) {
            super(c);
            this.settings = settings;
            this.pick = pick;
            this.take = take;
            this.look = look;
            rows = new Setting[] {settings.time, settings.aperture, settings.brighter, settings.iso};
        }

        /** What a photo would get now, in the order of the rows. */
        void show(String... values) {
            boolean same = true;
            for (int i = 0; i < shown.length; i++) {
                same &= values[i].equals(shown[i]);
                shown[i] = values[i];
            }
            if (!same) invalidate(0, 0, getWidth(), BUTTON - 40);
        }

        // Another thread calls these, too.
        void say(String m) {
            if (m.equals(message)) return;
            message = m;
            postInvalidate();
        }

        void busy(boolean b) {
            if (busy == b) return;
            busy = b;
            postInvalidate();
        }

        void last(Bitmap b) {
            last = b;
            postInvalidate();
        }

        @Override
        protected void onDraw(Canvas c) {
            c.drawColor(SHADE);
            float x = getWidth() / 2f;
            String mode = settings.mode.name() + (settings.shift == 0 ? "" : "*");
            big.setColor(ORANGE);
            c.drawText(mode, x, 32, big);
            for (int i = 0; i < rows.length; i++) {
                text.setColor(settings.counts(rows[i]) && !(rows[i] == settings.iso && settings.iso.value() == 0) ? Color.WHITE : 0xffa0a0a0);
                c.drawText(shown[i], x, TOP + ROW * i + 22, text);
            }
            text.setColor(Color.WHITE);
            text.setStyle(Paint.Style.STROKE);
            text.setStrokeWidth(4);
            c.drawCircle(x, BUTTON, 34, text);
            text.setStyle(Paint.Style.FILL);
            text.setColor(busy ? 0xff804000 : 0xffe07000);
            c.drawCircle(x, BUTTON, 27, text);
            c.drawText("", 0, 0, text);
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

    /** What is set apart from the exposure, above live view. A touch changes it. */
    static final class Strip extends View {
        static final int HEIGHT = 34;
        private final Paint text = paint(15, Paint.Align.CENTER);
        private final Setting[] all;
        private final Settings settings;
        private final Pick pick;
        private List<Setting> now = new ArrayList<>();

        Strip(Context c, Settings settings, Pick pick) {
            super(c);
            this.settings = settings;
            this.pick = pick;
            all = new Setting[] {settings.drive, settings.focus, settings.area, settings.distance, settings.flash, settings.metering, settings.white, settings.kelvin};
        }

        @Override
        protected void onDraw(Canvas c) {
            now = new ArrayList<>();
            for (Setting s : all) if (settings.counts(s) && !(s == settings.white && settings.counts(settings.kelvin))) now.add(s);
            c.drawColor(SHADE);
            float w = getWidth() / (float) now.size();
            for (int i = 0; i < now.size(); i++) {
                Setting s = now.get(i);
                String name = s == settings.area ? s.name().replace("Flexible ", "") : s == settings.flash ? "Flash " + s.name().toLowerCase() : s == settings.metering ? "\u25c9 " + s.name() : s.name();
                c.drawText(name, w * (i + .5f), 22, text);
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
            setVisibility(s == null ? GONE : VISIBLE);
            step = LEAST_STEP;
            for (int i = 0; s != null && i < s.size(); i++) step = Math.max(step, text.measureText(s.name(i)) + 24);
            invalidate();
        }

        Setting of() {
            return of;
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
        private int colour, windows, seconds;
        private int[] bars, faces = {0}, locked = {0, 0, 0, 0};

        Marks(Context c, Settings settings) {
            super(c);
            this.settings = settings;
        }

        /** The colour of the focus frame, 0 for none, and what is sharp in it. */
        void frame(int colour, int windows) {
            if (this.colour == colour && this.windows == windows) return;
            this.colour = colour;
            this.windows = windows;
            invalidate();
        }

        /** See faces() in service.cc. */
        void faces(int[] f) {
            faces = f;
            invalidate();
        }

        /** See Settings.LOCKED. */
        void locked(int[] l) {
            locked = l;
            invalidate();
        }

        void seconds(int s) {
            seconds = s;
            invalidate();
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

        /** A square with this middle and width, in thousandths. */
        private Rect around(int x, int y, int size) {
            int down = size * getWidth() / getHeight() / 2;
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
                for (int i = 1; i < parts; i++) c.drawLine(w * i / (float) parts, 0, w * i / (float) parts, h, line);
                float high = settings.shape.value() == 0 ? w * 2 / 3f : h; // of the photo: more than live view shows, if it is 3:2
                for (int i = 1, n = parts == 3 ? 3 : 4; i < n; i++) {
                    float y = h / 2f + (i / (float) n - .5f) * high;
                    c.drawLine(0, y, w, y, line);
                }
            }
            int one = colour == SHARP && windows == FocusArea.ON_ONE ? SHARP : IDLE;
            for (int i = 1; i <= faces.length / 3; i++) corners(c, around(faces[3 * i - 2], faces[3 * i - 1], faces[3 * i]), i != faces[0] || locked[0] != 0 ? OTHER : one);
            if (settings.locks()) { // two frames, one inside the other, where the camera will lock on or has done so
                boolean on = locked[0] != 0;
                for (int size = 100; size >= 80; size -= 20) corners(c, around(on ? locked[1] : 500, on ? locked[2] : 500, size), on ? one : OTHER);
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

    /** All settings in a list, for the Menu button. The arrows walk through it and change values, and so do fingers. */
    static final class Menu extends View {
        private static final int ROW = 40;
        private final Paint left = paint(18, Paint.Align.LEFT), right = paint(18, Paint.Align.RIGHT), fill = new Paint();
        private final Settings settings;
        private final Runnable changed;
        private final String[] ways;
        private final Runnable[] go;
        private List<Setting> now = new ArrayList<>();
        private int at, top;
        private float from, start;
        private boolean moved;

        /** ways: more lines, at the end, that lead somewhere else. */
        Menu(Context c, Settings settings, Runnable changed, String[] ways, Runnable... go) {
            super(c);
            this.settings = settings;
            this.changed = changed;
            this.ways = ways;
            this.go = go;
            fill.setColor(0xff303030);
        }

        void open(boolean yes) {
            setVisibility(yes ? VISIBLE : GONE);
            list();
        }

        boolean isOpen() {
            return getVisibility() == VISIBLE;
        }

        private void list() {
            now = new ArrayList<>();
            for (Setting s : settings.all) if (settings.counts(s)) now.add(s);
            at = Math.max(0, Math.min(at, now.size() + ways.length - 1));
            invalidate();
        }

        void walk(int by) {
            int n = now.size() + ways.length;
            at = (at + by + n) % n;
            scroll(Math.max(at * ROW + ROW - getHeight(), Math.min(at * ROW, top)));
        }

        private void scroll(int to) {
            top = Math.max(0, Math.min((now.size() + ways.length) * ROW - getHeight(), to));
            invalidate();
        }

        void turn(int by) {
            if (at >= now.size()) return;
            Setting s = now.get(at);
            s.go(s.at() + by);
            changed.run();
            list();
        }

        void press() {
            if (at >= now.size()) go[at - now.size()].run();
            else {
                Setting s = now.get(at);
                s.go((s.at() + 1) % s.size());
                changed.run();
                list();
            }
        }

        @Override
        protected void onDraw(Canvas c) {
            c.drawColor(0xe0000000);
            int w = getWidth();
            for (int i = top / ROW; i < now.size() + ways.length && i * ROW - top < getHeight(); i++) {
                int y = i * ROW - top;
                if (i == at) c.drawRect(0, y, w, y + ROW, fill);
                left.setColor(Color.WHITE);
                c.drawText(i < now.size() ? now.get(i).title : ways[i - now.size()], 16, y + 26, left);
                if (i >= now.size()) continue;
                Setting s = now.get(i);
                right.setColor(ORANGE);
                c.drawText(s.name(), w - 48, y + 26, right);
                right.setColor(i == at ? Color.WHITE : 0xff606060);
                c.drawText("\u25b6", w - 16, y + 26, right);
                c.drawText("\u25c0", w - 190, y + 26, right);
            }
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            switch (e.getAction()) {
                case MotionEvent.ACTION_DOWN:
                    from = e.getY();
                    start = top;
                    moved = false;
                    break;
                case MotionEvent.ACTION_MOVE:
                    moved |= Math.abs(e.getY() - from) > 12;
                    if (moved) scroll((int) (start + from - e.getY()));
                    break;
                case MotionEvent.ACTION_UP:
                    int i = (int) (e.getY() + top) / ROW;
                    if (moved || i >= now.size() + ways.length) break;
                    at = i;
                    if (i >= now.size()) press();
                    else if (e.getX() > getWidth() - 110) turn(1);
                    else if (e.getX() > getWidth() - 240) turn(-1);
                    else invalidate();
                    break;
            }
            return true;
        }
    }
}
