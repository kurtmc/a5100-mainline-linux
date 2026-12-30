package local.a5100.camera;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Rect;
import android.view.MotionEvent;
import android.view.View;

import java.util.ArrayList;
import java.util.List;

/**
 * The Menu button's menu, as Sony has it: pages of lines in three groups, and a list of values for a line.
 * This processor draws it, so nothing of live view shines through, which would have to be mixed, and a press draws only the lines that it changes.
 */
final class Menu extends View {
    static final String[] GROUPS = {"Camera Settings", "Custom Settings", "Setup"};
    private static final int WIDTH = CameraActivity.FREE_WIDTH, HEAD = 40, ROW = 45, ROWS = 7, LEFT = 262, VALUE = 40, VALUES = 8, TABS = 350, TAB = 26, GAP = 10, SWIPE = 60;
    private static final int BACK = 0xff161616, HERE = 0xff4a4a4a, LIST = 0xff262626, ORANGE = 0xffff8c1a, GREY = 0xff808080;

    private static final class Page {
        final int group, number;
        int x; // of its tab
        final String tab, head;
        final List<Setting> rows = new ArrayList<>();

        Page(int group, int number) {
            this.group = group;
            this.number = number;
            tab = Integer.toString(number);
            head = GROUPS[group] + " " + number;
        }
    }

    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG), fill = new Paint();
    private final Rect part = new Rect();
    private final Settings settings;
    private final Runnable changed;
    private final Views.Pick refuse;
    private final List<Page> pages = new ArrayList<>();
    private final int tab; // how wide one is
    private int page, at; // the line
    private Setting of; // whose values are open
    private int value, first; // the marked one, and the uppermost one that is seen
    private float downX, downY;
    private int from;
    private boolean moved;

    /** refuse: called with a setting that makes no difference now. ways: lines that are no settings of the camera. */
    Menu(Context c, Settings settings, Runnable changed, Views.Pick refuse, List<Setting> ways) {
        super(c);
        this.settings = settings;
        this.changed = changed;
        this.refuse = refuse;
        text.setTextSize(18);
        List<Setting> all = new ArrayList<>(settings.all);
        all.addAll(ways);
        all.sort((a, b) -> a.group != b.group ? a.group - b.group : a.page != b.page ? a.page - b.page : a.row - b.row); // keeps the order of those that say nothing
        Page p = null;
        int before = -1;
        for (Setting s : all) {
            boolean other = p == null || p.group != s.group;
            if (other || s.page != before || p.rows.size() == ROWS) {
                p = new Page(s.group, other ? 1 : p.number + 1);
                pages.add(p);
            }
            p.rows.add(s);
            before = s.page;
        }
        tab = Math.min(TAB, (TABS - GAP * (GROUPS.length + 1)) / pages.size()); // they stay beside the page's name
        for (int i = 0; i < pages.size(); i++) pages.get(i).x = GAP * (2 + pages.get(i).group) + tab * i;
    }

    void open(boolean yes) {
        of = null;
        Layers.show(this, yes);
        invalidate();
    }

    @Override
    public boolean isOpaque() {
        return true;
    }

    boolean isOpen() {
        return getVisibility() == VISIBLE;
    }

    boolean hasValues() {
        return of != null;
    }

    /** What is marked, for tests. */
    String where() {
        Page p = pages.get(page);
        return p.head + ", " + p.rows.get(at).title + (of == null ? "" : ", " + of.name(value));
    }

    /** Another line, or another value if they are open. */
    void walk(int by) {
        if (of != null) {
            int old = value;
            value = Math.max(0, Math.min(of.size() - 1, value + by));
            if (value < first || value >= first + VALUES) { // half a list further, because drawing all of it with each step is slow
                scroll(value - VALUES / 2);
            } else if (value != old) {
                invalidateValue(old);
                invalidateValue(value);
            }
            return;
        }
        int n = pages.get(page).rows.size();
        invalidateRow(at);
        at = Math.floorMod(at + by, n);
        invalidateRow(at);
    }

    int length() {
        return of == null ? 0 : of.size();
    }

    void turn(int by) {
        page = Math.floorMod(page + by, pages.size());
        at = 0;
        invalidate();
    }

    void press() {
        Setting s = of;
        if (s != null) {
            s.go(value);
            back();
            if (s.go == null) changed.run();
            else s.go.run();
            return;
        }
        s = pages.get(page).rows.get(at);
        if (!settings.canSet(s)) refuse.pick(s);
        else if (s.go != null && s.size() == 1) s.go.run();
        else {
            of = s;
            value = s.at();
            scroll(value - VALUES / 2);
        }
    }

    /** One step back. Returns whether that was possible. */
    boolean back() {
        if (of == null) return false;
        of = null;
        invalidate();
        return true;
    }

    private void scroll(int to) {
        first = Math.max(0, Math.min(of.size() - VALUES, to));
        invalidate(LEFT, 0, WIDTH, getHeight());
    }

    private void invalidateRow(int i) {
        invalidate(0, HEAD + i * ROW, WIDTH, HEAD + i * ROW + ROW);
    }

    private void invalidateValue(int i) {
        invalidate(LEFT, HEAD + (i - first) * VALUE, WIDTH, HEAD + (i - first) * VALUE + VALUE);
    }

    private void box(Canvas c, int x, int y, int w, int h, int colour) {
        fill.setColor(colour);
        c.drawRect(x, y, x + w, y + h, fill);
    }

    private void write(Canvas c, String s, float x, float y, Paint.Align align, int colour) {
        text.setTextAlign(align);
        text.setColor(colour);
        c.drawText(s, x, y, text);
    }

    @Override
    protected void onDraw(Canvas c) {
        c.getClipBounds(part);
        c.drawColor(BACK);
        List<Setting> rows = pages.get(page).rows;
        if (part.top < HEAD) {
            for (int i = 0; i < pages.size(); i++) {
                Page p = pages.get(i);
                if (i == page) box(c, p.x, 6, tab - 3, 28, ORANGE);
                write(c, p.tab, p.x + (tab - 3) / 2f, 26, Paint.Align.CENTER, i == page ? Color.BLACK : p.group == pages.get(page).group ? Color.WHITE : GREY);
            }
            write(c, pages.get(page).head, WIDTH - 16, 26, Paint.Align.RIGHT, Color.WHITE);
        }
        if (of == null || part.left < LEFT)
            for (int i = Math.max(0, (part.top - HEAD) / ROW); i < rows.size() && HEAD + i * ROW < part.bottom; i++) {
                Setting s = rows.get(i);
                int y = HEAD + i * ROW;
                boolean can = settings.canSet(s);
                if (i == at) box(c, 0, y, WIDTH, ROW, HERE);
                write(c, s.title, 16, y + 29, Paint.Align.LEFT, can ? Color.WHITE : GREY);
                if (of == null) write(c, s.name(), WIDTH - 16, y + 29, Paint.Align.RIGHT, can ? ORANGE : GREY);
            }
        if (of == null || part.right <= LEFT) return;
        box(c, LEFT, 0, WIDTH - LEFT, getHeight(), LIST);
        if (part.top < HEAD) write(c, of.title, LEFT + 16, 26, Paint.Align.LEFT, GREY);
        for (int i = first; i < Math.min(of.size(), first + VALUES); i++) {
            int y = HEAD + (i - first) * VALUE;
            if (y >= part.bottom || y + VALUE <= part.top) continue;
            if (i == value) box(c, LEFT, y, WIDTH - LEFT, VALUE, HERE);
            write(c, of.name(i), LEFT + 34, y + 27, Paint.Align.LEFT, i == of.at() ? ORANGE : Color.WHITE);
            boolean above = i == first && first > 0, below = i == first + VALUES - 1 && i + 1 < of.size(); // there is more
            if (above || below) write(c, above ? "\u25b2" : "\u25bc", LEFT + 8, y + 27, Paint.Align.LEFT, GREY);
        }
    }

    // Fingers: a line opens its values, a value is taken, the tabs and a swipe to the side lead to another page, and what lies beside the values closes them

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        float x = e.getX(), y = e.getY();
        switch (e.getAction()) {
            case MotionEvent.ACTION_DOWN:
                downX = x;
                downY = y;
                from = first;
                moved = false;
                break;
            case MotionEvent.ACTION_MOVE:
                moved |= Math.abs(y - downY) > 12 || Math.abs(x - downX) > 12;
                if (of != null && moved && downX >= LEFT) scroll(from + Math.round((downY - y) / VALUE));
                break;
            case MotionEvent.ACTION_UP:
                if (moved) {
                    if (of == null && Math.abs(x - downX) > SWIPE) turn(x < downX ? 1 : -1);
                } else if (of != null) {
                    int i = first + ((int) y - HEAD) / VALUE;
                    if (x < LEFT) back();
                    else if (y >= HEAD && i < of.size()) {
                        value = i;
                        press();
                    }
                } else if (y < HEAD) {
                    for (int i = 0; i < pages.size(); i++) if (x >= pages.get(i).x - 2 && x < pages.get(i).x + tab - 2) turn(i - page);
                } else if (((int) y - HEAD) / ROW < pages.get(page).rows.size()) {
                    invalidateRow(at);
                    at = ((int) y - HEAD) / ROW;
                    invalidateRow(at);
                    press();
                }
                break;
        }
        return true;
    }
}
