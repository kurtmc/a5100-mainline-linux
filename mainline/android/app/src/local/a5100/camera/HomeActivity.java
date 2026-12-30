package local.a5100.camera;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.graphics.Bitmap;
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
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.stream.Collectors;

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
    protected void onDestroy() {
        grid.close();
        super.onDestroy();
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
        Bitmap icon; // as large as on the screen: to paint what an app has as its icon takes this processor long
        Intent start;
    }

    private static class Grid extends View {
        private static final int ACROSS = 5, ICON = 64;
        private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
        private List<App> apps = new ArrayList<>();
        private List<String> known = new ArrayList<>(); // this and the next only for the other thread
        private final ExecutorService work = Executors.newSingleThreadExecutor();
        private int chosen = -1, bottom, scroll, from;
        private float down;
        private boolean moved;

        Grid(Context c) {
            super(c);
            text.setTextAlign(Paint.Align.CENTER);
            text.setTextSize(14);
        }

        void load() {
            if (work.isShutdown()) return;
            work.execute(this::look);
            work.execute(() -> CameraActivity.warm(getContext().getApplicationContext()));
        }

        void close() {
            work.shutdown();
        }

        /** Asks Android for its apps. To read their icons takes long, so all cores do it. */
        private void look() {
            PackageManager p = getContext().getPackageManager();
            List<ResolveInfo> found = p.queryIntentActivities(new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER), 0);
            List<String> names = new ArrayList<>();
            for (ResolveInfo r : found) names.add(r.activityInfo.packageName + "/" + r.activityInfo.name);
            if (names.equals(known)) return;
            known = names;
            List<App> all = found.parallelStream().map(r -> app(p, r)).collect(Collectors.toList()), list = new ArrayList<>();
            int cameras = 0; // the camera comes first, then the other parts of this app
            for (int i = 0; i < all.size(); i++) {
                ResolveInfo r = found.get(i);
                boolean own = r.activityInfo.packageName.equals(getContext().getPackageName()), camera = r.activityInfo.name.equals(CameraActivity.class.getName());
                list.add(camera ? 0 : own ? cameras : list.size(), all.get(i));
                if (camera) cameras = 1;
            }
            post(() -> {
                apps = list;
                chosen = Math.min(chosen, apps.size() - 1);
                invalidate();
            });
        }

        private static App app(PackageManager p, ResolveInfo r) {
            App a = new App();
            a.label = r.loadLabel(p).toString();
            a.icon = Bitmap.createBitmap(ICON, ICON, Bitmap.Config.ARGB_8888);
            Drawable icon = r.loadIcon(p);
            icon.setBounds(0, 0, ICON, ICON);
            synchronized (App.class) { // two parts of an app may have the same icon
                icon.draw(new Canvas(a.icon));
            }
            a.start = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER).setClassName(r.activityInfo.packageName, r.activityInfo.name).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED);
            return a;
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
                if (y > getHeight() || y + h < 0 || c.quickReject(x - w / 2f, y - 8, x + w / 2f, y + ICON + 28)) continue;
                if (i == chosen) {
                    text.setColor(0xff404040);
                    c.drawRect(x - w / 2f + 4, y - 6, x + w / 2f - 4, y + ICON + 26, text);
                }
                App a = apps.get(i);
                c.drawBitmap(a.icon, x - ICON / 2, y, null);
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
            else {
                cell(chosen);
                if (chosen < 0) chosen = 0;
                else if (chosen + step >= 0 && chosen + step < apps.size()) chosen += step;
                cell(chosen);
            }
            return true;
        }

        /** Paints one of them again. */
        private void cell(int i) {
            int w = getWidth() / ACROSS, h = cellHeight(), y = getPaddingTop() + i / ACROSS * h - scroll + (h - ICON - 24) / 2;
            if (i >= 0) invalidate(i % ACROSS * w, y - 8, i % ACROSS * w + w, y + ICON + 28);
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
