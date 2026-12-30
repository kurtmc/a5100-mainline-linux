package local.a5100.camera;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.view.MotionEvent;
import android.view.View;

/** A title and some lines to choose from: a menu of playback, or a question. A line leads somewhere, or it is a setting that the arrows and the centre button change. */
final class Choice extends View {
    static final class Line {
        final String name;
        final Setting setting;
        final Runnable go;

        Line(String name, Runnable go) {
            this.name = name;
            this.go = go;
            setting = null;
        }

        Line(Setting s, Runnable changed) {
            name = s.title;
            setting = s;
            go = changed;
        }
    }

    private static final int ROW = 38, TOP = 36, WIDTH = 460, ORANGE = 0xffff8c1a;
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG), fill = new Paint();
    private String title = "";
    private Line[] lines = {};
    private int at;
    private boolean seen; // it is on the screen, and only then an answer counts

    Choice(Context c) {
        super(c);
        text.setTextSize(18);
        setVisibility(GONE);
    }

    void open(String title, int at, Line... lines) {
        this.title = title;
        this.lines = lines;
        this.at = at;
        seen = false;
        setVisibility(VISIBLE);
        invalidate();
    }

    void close() {
        seen = false;
        setVisibility(GONE);
    }

    boolean isOpen() {
        return getVisibility() == VISIBLE;
    }

    void walk(int by) {
        at = (at + by + lines.length) % lines.length;
        invalidate();
    }

    void turn(int by) {
        Setting s = lines[at].setting;
        if (s == null || !seen) return;
        s.go(s.at() + by);
        lines[at].go.run();
        invalidate();
    }

    /** What a line does may open other lines, so this one closes first. */
    void press() {
        if (!seen) return;
        Line l = lines[at];
        if (l.setting == null) {
            close();
            l.go.run();
        } else turn(l.setting.at() + 1 < l.setting.size() ? 1 : -l.setting.at());
    }

    private int top() {
        return getHeight() - TOP - ROW * lines.length;
    }

    private int left() {
        return (getWidth() - WIDTH) / 2;
    }

    @Override
    protected void onDraw(Canvas c) {
        int x = left(), right = x + WIDTH, y = top();
        fill.setColor(0xe8101010);
        c.drawRect(x, y, right, getHeight(), fill);
        text.setTextAlign(Paint.Align.LEFT);
        text.setColor(Color.LTGRAY);
        c.drawText(title, x + 16, y + 24, text);
        for (int i = 0; i < lines.length; i++) {
            int row = y + TOP + ROW * i;
            if (i == at) {
                fill.setColor(ORANGE);
                c.drawRect(x, row, x + 6, row + ROW, fill);
                fill.setColor(0xff404040);
                c.drawRect(x + 6, row, right, row + ROW, fill);
            }
            text.setTextAlign(Paint.Align.LEFT);
            text.setColor(Color.WHITE);
            c.drawText(lines[i].name, x + 24, row + 25, text);
            if (lines[i].setting == null) continue;
            text.setTextAlign(Paint.Align.RIGHT);
            text.setColor(ORANGE);
            c.drawText(lines[i].setting.name(), right - 20, row + 25, text);
        }
        seen = true;
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (e.getAction() != MotionEvent.ACTION_UP) return true;
        int i = Math.floorDiv((int) e.getY() - top() - TOP, ROW);
        if (i < 0 || Math.abs(e.getX() - getWidth() / 2f) > WIDTH / 2f) close(); // beside it
        else {
            at = i;
            press();
        }
        return true;
    }
}
