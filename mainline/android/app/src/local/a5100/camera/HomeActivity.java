package local.a5100.camera;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.drawable.Drawable;
import android.os.Bundle;
import android.util.Log;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowInsets;

import java.util.ArrayList;
import java.util.List;

/** The home screen: every app that can be started, the camera and its photos first. No pages, no widgets, no wallpaper. The camera's shutter button opens the camera. */
public class HomeActivity extends Activity {
    private Grid grid;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        grid = new Grid(this);
        setContentView(grid);
    }

    @Override
    protected void onResume() {
        super.onResume();
        grid.load(); // an app may be new
    }

    @Override
    public void onBackPressed() {}

    @Override
    public boolean onKeyDown(int key, KeyEvent event) {
        if (key == KeyEvent.KEYCODE_CAMERA || key == KeyEvent.KEYCODE_FOCUS) {
            startActivity(new Intent(this, CameraActivity.class));
            return true;
        }
        if (key == KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE) {
            startActivity(new Intent(this, PhotosActivity.class));
            return true;
        }
        return grid.key(key) || super.onKeyDown(key, event);
    }

    private static class App {
        String label;
        Drawable icon;
        Intent start;
    }

    private static class Grid extends View {
        private static final int ACROSS = 5, ICON = 64;
        private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
        private List<App> apps = new ArrayList<>();
        private List<String> known = new ArrayList<>();
        private int chosen = -1, bottom, scroll, from;
        private float down;
        private boolean moved;

        Grid(Context c) {
            super(c);
            text.setTextAlign(Paint.Align.CENTER);
            text.setTextSize(14);
        }

        void load() {
            PackageManager p = getContext().getPackageManager();
            List<ResolveInfo> found = p.queryIntentActivities(new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER), 0);
            List<String> names = new ArrayList<>();
            for (ResolveInfo r : found) names.add(r.activityInfo.packageName + "/" + r.activityInfo.name);
            if (names.equals(known)) return;
            known = names;
            List<App> list = new ArrayList<>();
            int cameras = 0; // the camera comes first, then the other parts of this app
            for (ResolveInfo r : found) {
                App a = new App();
                a.label = r.loadLabel(p).toString();
                a.icon = r.loadIcon(p);
                a.start = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER).setClassName(r.activityInfo.packageName, r.activityInfo.name).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED);
                boolean own = r.activityInfo.packageName.equals(getContext().getPackageName()), camera = r.activityInfo.name.equals(CameraActivity.class.getName());
                list.add(camera ? 0 : own ? cameras : list.size(), a);
                if (camera) cameras = 1;
            }
            apps = list;
            invalidate();
        }

        @Override
        public WindowInsets onApplyWindowInsets(WindowInsets insets) {
            bottom = insets.getSystemWindowInsetBottom();
            setPadding(0, insets.getSystemWindowInsetTop(), 0, 0);
            return insets;
        }

        private int cellHeight() {
            return Math.max(ICON + 34, (getHeight() - getPaddingTop() - bottom) / 2);
        }

        private int longest() {
            return Math.max(0, (apps.size() + ACROSS - 1) / ACROSS * cellHeight() + getPaddingTop() + bottom - getHeight());
        }

        @Override
        protected void onDraw(Canvas c) {
            int w = getWidth() / ACROSS, h = cellHeight();
            for (int i = 0; i < apps.size(); i++) {
                int x = i % ACROSS * w + w / 2, y = getPaddingTop() + i / ACROSS * h - scroll + (h - ICON - 24) / 2;
                if (y > getHeight() || y + h < 0) continue;
                if (i == chosen) {
                    text.setColor(0xff404040);
                    c.drawRect(x - w / 2f + 4, y - 6, x + w / 2f - 4, y + ICON + 26, text);
                }
                App a = apps.get(i);
                a.icon.setBounds(x - ICON / 2, y, x + ICON / 2, y + ICON);
                a.icon.draw(c);
                text.setColor(Color.WHITE);
                int n = text.breakText(a.label, true, w - 8, null);
                c.drawText(a.label, 0, n, x, y + ICON + 18, text);
            }
        }

        private void open(int i) {
            if (i < 0 || i >= apps.size()) return;
            try {
                getContext().startActivity(apps.get(i).start);
            } catch (RuntimeException e) {
                Log.e(CameraActivity.TAG, "does not start", e);
            }
        }

        /** The four-way button. Returns whether the key was one of it. */
        boolean key(int key) {
            int step = key == KeyEvent.KEYCODE_DPAD_LEFT ? -1 : key == KeyEvent.KEYCODE_DPAD_RIGHT ? 1 : key == KeyEvent.KEYCODE_DPAD_UP ? -ACROSS : key == KeyEvent.KEYCODE_DPAD_DOWN ? ACROSS : 0;
            if (key == KeyEvent.KEYCODE_DPAD_CENTER || key == KeyEvent.KEYCODE_ENTER) open(chosen);
            else if (step == 0) return false;
            else if (chosen < 0) chosen = 0;
            else if (chosen + step >= 0 && chosen + step < apps.size()) chosen += step;
            invalidate();
            return true;
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            switch (e.getAction()) {
                case MotionEvent.ACTION_DOWN:
                    down = e.getY();
                    from = scroll;
                    moved = false;
                    break;
                case MotionEvent.ACTION_MOVE:
                    moved |= Math.abs(e.getY() - down) > 12;
                    if (!moved) break;
                    scroll = Math.max(0, Math.min(longest(), from + (int) (down - e.getY())));
                    invalidate();
                    break;
                case MotionEvent.ACTION_UP:
                    int row = ((int) e.getY() - getPaddingTop() + scroll) / cellHeight();
                    if (!moved) open(row * ACROSS + (int) e.getX() * ACROSS / getWidth());
                    break;
            }
            return true;
        }
    }
}
