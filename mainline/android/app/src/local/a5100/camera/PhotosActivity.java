package local.a5100.camera;

import android.Manifest;
import android.app.Activity;
import android.content.ContentResolver;
import android.content.ContentUris;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.media.ExifInterface;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.provider.MediaStore;
import android.util.Log;
import android.util.LruCache;
import android.util.Size;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.VelocityTracker;
import android.view.View;
import android.view.WindowInsets;
import android.widget.OverScroller;

import java.io.IOException;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Looks at photos: all of them small, or one on the whole screen. The small pictures come out of the files (exif_small in mainline/initramfs/exif.h), so no photo is decoded for them.
 * A whole photo first appears as its small picture, and sharp as soon as it is decoded.
 * Buttons: the arrows go from photo to photo. Up shows how a photo was taken. The zoom lever makes it larger, then the arrows move it, and smaller up to all photos. Menu deletes, after a question.
 */
public class PhotosActivity extends Activity {
    private Photos photos;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        photos = new Photos(this);
        setContentView(photos);
        if (checkSelfPermission(Manifest.permission.READ_MEDIA_IMAGES) != PackageManager.PERMISSION_GRANTED) requestPermissions(new String[] {Manifest.permission.READ_MEDIA_IMAGES}, 1); // without it only this app's own
        photos.load();
        show(getIntent());
    }

    @Override
    protected void onNewIntent(Intent i) {
        setIntent(i);
        photos.load();
        show(i);
    }

    @Override
    public void onRequestPermissionsResult(int request, String[] names, int[] results) {
        photos.load();
    }

    private void show(Intent i) {
        photos.show(i.getData() == null ? -1 : photos.find(i.getData()));
    }

    @Override
    public void onBackPressed() {
        if (photos.back()) return;
        if (photos.isGrid() || getIntent().getData() != null) finish();
        else photos.show(-1);
    }

    @Override
    public boolean onKeyDown(int key, KeyEvent event) {
        if (key == KeyEvent.KEYCODE_CAMERA || key == KeyEvent.KEYCODE_FOCUS || key == KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE) {
            if (event.getRepeatCount() == 0) startActivity(new Intent(this, CameraActivity.class));
            return true;
        }
        return photos.key(key) || super.onKeyDown(key, event);
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        photos.load(); // Android has asked about a photo of another app
        photos.show(-1);
    }

    @Override
    protected void onDestroy() {
        photos.close();
        super.onDestroy();
    }

    @SuppressWarnings("deprecation") // shorter than the new way, and Android 13 still does it
    private static class Photos extends View {
        private static final int ACROSS = 5, GAP = 2;
        private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG), smooth = new Paint(Paint.FILTER_BITMAP_FLAG);
        private final ContentResolver files;
        private final ExecutorService smallWork = Executors.newFixedThreadPool(2), bigWork = Executors.newSingleThreadExecutor();
        private final LruCache<Uri, Bitmap> cells = new LruCache<>(150), small = new LruCache<>(20), big = new LruCache<>(4); // cells: in the size they have among all, small: as they are in the files
        private final Set<Uri> asked = Collections.synchronizedSet(new HashSet<>()), broken = Collections.synchronizedSet(new HashSet<>());
        private final OverScroller fling;
        private List<Uri> all = new ArrayList<>();
        private final Map<Uri, Uri> raws = new HashMap<>(); // the raw pictures (DNG files). A photo and its raw picture are one here: for the JPEG file this has the DNG file, for a DNG file alone itself
        private VelocityTracker speed;
        private volatile Uri wanted; // the one on the whole screen
        private int open = -1, chosen = -1, top, bottom, scroll, from, dragged;
        private float downX, downY;
        private boolean moved, details, asking;
        private int larger = 1, middleX, middleY; // larger: 1, 2, 4 or 8 times. The middle of the part on the screen, in thousandths of the photo
        private Bitmap part;
        private String partOf = "", facts = "";

        Photos(Context c) {
            super(c);
            files = c.getContentResolver();
            fling = new OverScroller(c);
            text.setTextAlign(Paint.Align.CENTER);
            text.setTextSize(14);
            text.setColor(Color.LTGRAY);
            setBackgroundColor(Color.BLACK);
        }

        void load() {
            List<Uri> list = new ArrayList<>();
            Uri images = MediaStore.Images.Media.EXTERNAL_CONTENT_URI;
            try (Cursor c = files.query(images, new String[] {MediaStore.Images.Media._ID, MediaStore.Images.Media.RELATIVE_PATH, MediaStore.Images.Media.DISPLAY_NAME}, null, null, MediaStore.Images.Media.DATE_ADDED + " DESC, " + MediaStore.Images.Media._ID + " DESC")) {
                Map<String, Uri> jpegs = new HashMap<>(), dngs = new HashMap<>();
                while (c != null && c.moveToNext()) {
                    Uri uri = ContentUris.withAppendedId(images, c.getLong(0));
                    String name = c.getString(1) + c.getString(2), lower = name.toLowerCase(java.util.Locale.US);
                    list.add(uri);
                    if (lower.endsWith(".jpg")) jpegs.put(name.substring(0, name.length() - 4), uri);
                    if (lower.endsWith(".dng")) dngs.put(name.substring(0, name.length() - 4), uri);
                }
                raws.clear();
                for (Map.Entry<String, Uri> d : dngs.entrySet()) {
                    Uri jpeg = jpegs.get(d.getKey());
                    raws.put(jpeg == null ? d.getValue() : jpeg, d.getValue());
                    if (jpeg != null) list.remove(d.getValue());
                }
            }
            all = list;
            broken.clear();
            invalidate();
        }

        /** The place of a photo. One that is not in the list, from another app, comes to its front. */
        int find(Uri uri) {
            for (int i = 0; i < all.size(); i++)
                if (all.get(i).getLastPathSegment().equals(uri.getLastPathSegment())) return i;
            all.add(0, uri);
            return 0;
        }

        boolean isGrid() {
            return open < 0;
        }

        /** One photo on the whole screen, or all of them for -1. */
        void show(int i) {
            open = i;
            dragged = 0;
            larger = 1;
            part = null;
            asking = false;
            facts = "";
            wanted = i < 0 ? null : all.get(i);
            setSystemUiVisibility(i < 0 ? SYSTEM_UI_FLAG_FULLSCREEN : SYSTEM_UI_FLAG_FULLSCREEN | SYSTEM_UI_FLAG_HIDE_NAVIGATION | SYSTEM_UI_FLAG_IMMERSIVE_STICKY | SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
            invalidate();
        }

        /** Closes what is open over the photo. Returns whether there was something. */
        boolean back() {
            boolean something = asking || larger > 1;
            asking = false;
            larger = 1;
            part = null;
            invalidate();
            return something;
        }

        private void delete() {
            asking = false;
            Uri uri = all.get(open), raw = raws.get(uri);
            try {
                if (raw != null && !raw.equals(uri)) files.delete(raw, null, null);
                files.delete(uri, null, null);
                int next = Math.min(open, all.size() - 2);
                load();
                show(next);
            } catch (SecurityException e) { // a photo of another app: Android asks
                try {
                    ((Activity) getContext()).startIntentSenderForResult(MediaStore.createDeleteRequest(files, raw == null || raw.equals(uri) ? Collections.singletonList(uri) : java.util.Arrays.asList(uri, raw)).getIntentSender(), 1, null, 0, 0, 0);
                } catch (android.content.IntentSender.SendIntentException f) {
                    Log.w(CameraActivity.TAG, "cannot delete " + uri, f);
                }
            }
        }

        private void askFacts(Uri uri) {
            facts = " ";
            smallWork.execute(() -> {
                String s;
                try (ParcelFileDescriptor f = files.openFileDescriptor(uri, "r")) {
                    ExifInterface e = new ExifInterface(f.getFileDescriptor());
                    double time = e.getAttributeDouble(ExifInterface.TAG_EXPOSURE_TIME, 0), aperture = e.getAttributeDouble(ExifInterface.TAG_F_NUMBER, 0), focal = e.getAttributeDouble(ExifInterface.TAG_FOCAL_LENGTH, 0), more = e.getAttributeDouble(ExifInterface.TAG_EXPOSURE_BIAS_VALUE, 0);
                    int iso = e.getAttributeInt(ExifInterface.TAG_ISO_SPEED_RATINGS, 0);
                    String date = e.getAttribute(ExifInterface.TAG_DATETIME_ORIGINAL);
                    s = (time > 0 ? Settings.timeName(Math.round(time * 1e9)) + "   " : "") + (aperture > 0 ? "F" + Settings.apertureName((float) aperture) + "   " : "") + (iso > 0 ? "ISO " + iso + "   " : "") + (more != 0 ? Settings.thirds((int) Math.round(more * 3)) + "   " : "")
                            + (focal > 0 ? Math.round(focal) + " mm   " : "") + (date == null ? "" : date.substring(0, Math.min(16, date.length())).replaceFirst(":", "-").replaceFirst(":", "-"));
                } catch (IOException | RuntimeException e) {
                    s = "no details";
                }
                facts = s;
                postInvalidate();
            });
        }

        /** Which part of a photo of this size fills the screen. */
        private android.graphics.Rect partIn(int width, int height, int times, int middleX, int middleY) {
            int h = height / times, w = h * getWidth() / getHeight(), x = Math.max(0, Math.min(width - w, width * middleX / 1000 - w / 2)), y = Math.max(0, Math.min(height - h, height * middleY / 1000 - h / 2));
            return new android.graphics.Rect(x, y, Math.min(width, x + w), y + h);
        }

        /** The part of a photo that the screen shows, out of the file. */
        private void askPart(Uri uri) {
            String key = uri + " " + larger + " " + middleX + " " + middleY;
            if (key.equals(partOf)) return;
            partOf = key;
            part = null;
            int height = getHeight(), times = larger, mx = middleX, my = middleY;
            bigWork.execute(() -> {
                if (!key.equals(partOf)) return;
                try (ParcelFileDescriptor f = files.openFileDescriptor(uri, "r")) {
                    android.graphics.BitmapRegionDecoder d = android.graphics.BitmapRegionDecoder.newInstance(f);
                    android.graphics.Rect in = partIn(d.getWidth(), d.getHeight(), times, mx, my);
                    BitmapFactory.Options o = new BitmapFactory.Options();
                    for (o.inSampleSize = 1; in.height() / (o.inSampleSize * 2) >= height; ) o.inSampleSize *= 2;
                    Bitmap b = d.decodeRegion(in, o);
                    d.recycle();
                    if (key.equals(partOf)) part = b;
                } catch (IOException | RuntimeException e) {
                    Log.w(CameraActivity.TAG, "no part of " + uri, e);
                }
                postInvalidate();
            });
        }

        void close() {
            smallWork.shutdownNow();
            bigWork.shutdownNow();
        }

        // Work for the other threads. Each photo is asked for once until it is there.

        private Bitmap small(LruCache<Uri, Bitmap> kind, Uri uri) {
            Bitmap b = kind.get(uri);
            int width = cellWidth() - 2 * GAP, height = cellHeight() - 2 * GAP;
            if (b == null && !broken.contains(uri) && asked.add(uri)) smallWork.execute(() -> {
                Bitmap got = readSmall(uri);
                if (got == null) broken.add(uri);
                else {
                    int w = fit(got.getWidth(), got.getHeight(), width, height);
                    cells.put(uri, Bitmap.createScaledBitmap(got, w, w * got.getHeight() / got.getWidth(), true));
                    small.put(uri, got);
                }
                asked.remove(uri);
                postInvalidate();
            });
            return b;
        }

        private void askBig(Uri uri, int width, int height) {
            Uri key = uri.buildUpon().fragment("big").build();
            if (big.get(uri) != null || broken.contains(key) || !asked.add(key)) return;
            bigWork.execute(() -> {
                if (uri.equals(wanted)) { // not if it is off the screen already
                    Bitmap got = readBig(uri, width, height);
                    if (got == null) broken.add(key);
                    else big.put(uri, got);
                }
                asked.remove(key);
                postInvalidate();
            });
        }

        private Bitmap readSmall(Uri uri) {
            try (ParcelFileDescriptor f = files.openFileDescriptor(uri, "r")) {
                Bitmap b = new ExifInterface(f.getFileDescriptor()).getThumbnailBitmap();
                if (b != null) return b;
            } catch (IOException | RuntimeException e) {
                Log.i(CameraActivity.TAG, "no small picture in " + uri + ": " + e);
            }
            try {
                return files.loadThumbnail(uri, new Size(240, 160), null).copy(Bitmap.Config.ARGB_8888, false);
            } catch (IOException | RuntimeException e) {
                Log.w(CameraActivity.TAG, "no small picture of " + uri, e);
                return null;
            }
        }

        /** The photo in the size it has on the screen, so that drawing it is only copying. */
        private Bitmap readBig(Uri uri, int width, int height) {
            long start = System.nanoTime();
            try (ParcelFileDescriptor f = files.openFileDescriptor(uri, "r")) {
                BitmapFactory.Options o = new BitmapFactory.Options();
                o.inJustDecodeBounds = true;
                BitmapFactory.decodeFileDescriptor(f.getFileDescriptor(), null, o);
                if (o.outWidth <= 0) return null;
                for (o.inSampleSize = 1; o.inSampleSize < 8 && o.outWidth / (o.inSampleSize * 2) >= fit(o.outWidth, o.outHeight, width, height);) o.inSampleSize *= 2;
                o.inJustDecodeBounds = false;
                Bitmap b = BitmapFactory.decodeFileDescriptor(f.getFileDescriptor(), null, o);
                if (b == null) return null;
                int w = fit(b.getWidth(), b.getHeight(), width, height);
                Bitmap sized = Bitmap.createScaledBitmap(b, w, w * b.getHeight() / b.getWidth(), true);
                Log.i(CameraActivity.TAG, "decoded " + uri + " with 1/" + o.inSampleSize + " in " + (System.nanoTime() - start) / 1000000 + " ms");
                return sized;
            } catch (IOException | RuntimeException e) {
                Log.w(CameraActivity.TAG, "cannot read " + uri, e);
                return null;
            }
        }

        /** The width of a picture that fills the screen as far as its shape allows. */
        private static int fit(int w, int h, int width, int height) {
            return Math.max(1, (long) w * height < (long) h * width ? w * height / h : width);
        }

        // Drawing

        @Override
        public WindowInsets onApplyWindowInsets(WindowInsets insets) {
            top = insets.getSystemWindowInsetTop();
            bottom = insets.getSystemWindowInsetBottom();
            invalidate();
            return insets;
        }

        private int cellWidth() {
            return getWidth() / ACROSS;
        }

        private int cellHeight() {
            return cellWidth() * 2 / 3;
        }

        private int longest() {
            return Math.max(0, (all.size() + ACROSS - 1) / ACROSS * cellHeight() + top + bottom - getHeight());
        }

        @Override
        public void computeScroll() {
            if (!fling.computeScrollOffset()) return;
            scroll = fling.getCurrY();
            postInvalidateOnAnimation();
        }

        @Override
        protected void onDraw(Canvas c) {
            if (open >= all.size()) open = -1;
            if (open >= 0 && larger > 1) {
                askPart(all.get(open));
                Bitmap b = big.get(all.get(open));
                if (part != null) picture(c, part, 0, 0, getWidth(), getHeight());
                else if (b != null) c.drawBitmap(b, partIn(b.getWidth(), b.getHeight(), larger, middleX, middleY), new android.graphics.Rect(0, 0, getWidth(), getHeight()), null); // coarse, until the part is read from the file
                c.drawText(larger + "x", getWidth() - 24, getHeight() - 10, text);
                return;
            }
            if (open >= 0) {
                one(c, open, dragged, true);
                if (dragged < 0 && open + 1 < all.size()) one(c, open + 1, dragged + getWidth(), false);
                if (dragged > 0 && open > 0) one(c, open - 1, dragged - getWidth(), false);
                if (details && facts.isEmpty()) askFacts(all.get(open));
                if (details) line(c, facts, 0);
                if (asking) line(c, "Delete this photo?    Centre: yes    ?: no", getHeight() / 2 - 24);
                return;
            }
            if (all.isEmpty()) c.drawText("no photos yet", getWidth() / 2f, getHeight() / 2f, text);
            int w = cellWidth(), h = cellHeight();
            for (int i = Math.max(0, (scroll - top) / h * ACROSS); i < all.size(); i++) {
                int x = i % ACROSS * w, y = i / ACROSS * h + top - scroll;
                if (y >= getHeight()) break;
                Bitmap b = small(cells, all.get(i));
                if (i == chosen) c.drawRect(x, y, x + w, y + h, text);
                if (b != null) picture(c, b, x + GAP, y + GAP, w - 2 * GAP, h - 2 * GAP);
            }
        }

        private void line(Canvas c, String s, int y) {
            Paint shade = new Paint();
            shade.setColor(0xc0000000);
            c.drawRect(0, y, getWidth(), y + (y == 0 ? 30 : 48), shade);
            c.drawText(s, getWidth() / 2f, y + (y == 0 ? 20 : 30), text);
        }

        private void one(Canvas c, int i, int x, boolean sharp) {
            Uri uri = all.get(i);
            Bitmap b = big.get(uri);
            if (b == null) {
                if (sharp) askBig(uri, getWidth(), getHeight());
                b = small(small, uri);
            }
            if (b != null) picture(c, b, x, 0, getWidth(), getHeight());
            c.drawText((i + 1) + "/" + all.size(), x + 24, getHeight() - 10, text);
            if (raws.containsKey(uri)) c.drawText("RAW", x + getWidth() - 24, getHeight() - 10, text);
        }

        private void picture(Canvas c, Bitmap b, int x, int y, int width, int height) {
            int w = fit(b.getWidth(), b.getHeight(), width, height), h = w * b.getHeight() / b.getWidth(), left = x + (width - w) / 2, up = y + (height - h) / 2;
            if (w == b.getWidth()) c.drawBitmap(b, left, up, null);
            else c.drawBitmap(b, null, new android.graphics.Rect(left, up, left + w, up + h), smooth);
        }

        // Fingers and buttons

        private void step(int by) {
            if (open + by >= 0 && open + by < all.size()) show(open + by);
            else show(open);
        }

        /** The four-way button. Returns whether the key was one of it. */
        boolean key(int key) {
            int x = key == KeyEvent.KEYCODE_DPAD_LEFT ? -1 : key == KeyEvent.KEYCODE_DPAD_RIGHT ? 1 : 0, y = key == KeyEvent.KEYCODE_DPAD_UP ? -1 : key == KeyEvent.KEYCODE_DPAD_DOWN ? 1 : 0;
            boolean centre = key == KeyEvent.KEYCODE_DPAD_CENTER || key == KeyEvent.KEYCODE_ENTER;
            int zoom = key == KeyEvent.KEYCODE_ZOOM_IN ? 1 : key == KeyEvent.KEYCODE_ZOOM_OUT ? -1 : 0;
            if (key == KeyEvent.KEYCODE_MENU) {
                asking = open >= 0 && !asking;
                invalidate();
                return true;
            }
            if (x == 0 && y == 0 && zoom == 0 && !centre) return false;
            if (asking) {
                if (centre) delete();
                return true;
            }
            if (open >= 0) {
                if (zoom < 0 && larger == 1 || centre && larger == 1) show(-1);
                else if (centre) back();
                else if (zoom != 0) {
                    if (larger == 1) middleX = middleY = 500;
                    larger = zoom > 0 ? Math.min(8, larger * 2) : larger / 2;
                    part = null;
                } else if (larger > 1) {
                    int half = 500 / larger;
                    middleX = Math.max(half, Math.min(1000 - half, middleX + x * half));
                    middleY = Math.max(half, Math.min(1000 - half, middleY + y * half));
                } else if (y < 0) details = !details;
                else step(x + y);
                invalidate();
                return true;
            }
            if (zoom < 0) return true;
            centre |= zoom > 0;
            if (centre) {
                if (chosen >= 0 && chosen < all.size()) show(chosen);
                return true;
            }
            int next = chosen < 0 ? 0 : chosen + x + y * ACROSS;
            if (next >= 0 && next < all.size()) chosen = next;
            int row = Math.max(0, chosen) / ACROSS * cellHeight();
            scroll = Math.max(0, Math.min(longest(), Math.max(row + cellHeight() + top + bottom - getHeight(), Math.min(row, scroll))));
            invalidate();
            return true;
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            if (speed == null) speed = VelocityTracker.obtain();
            speed.addMovement(e);
            float x = e.getX() - downX, y = e.getY() - downY;
            switch (e.getAction()) {
                case MotionEvent.ACTION_DOWN:
                    fling.forceFinished(true);
                    downX = e.getX();
                    downY = e.getY();
                    from = scroll;
                    moved = false;
                    break;
                case MotionEvent.ACTION_MOVE:
                    moved |= Math.abs(open < 0 ? y : x) > 12;
                    if (!moved) break;
                    if (open < 0) scroll = Math.max(0, Math.min(longest(), from - (int) y));
                    else dragged = (int) x;
                    invalidate();
                    break;
                case MotionEvent.ACTION_UP:
                    speed.computeCurrentVelocity(1000);
                    if (asking && open >= 0) {
                        if (Math.abs(e.getY() - getHeight() / 2f) < 40 && e.getX() < getWidth() * .75f) delete();
                        else back();
                    } else if (open >= 0) {
                        if (moved) step(Math.abs(x) < 60 ? 0 : x < 0 ? 1 : -1);
                        else show(-1);
                    } else if (moved) {
                        fling.fling(0, scroll, 0, (int) -speed.getYVelocity(), 0, 0, 0, longest());
                        invalidate();
                    } else {
                        int i = ((int) e.getY() - top + scroll) / cellHeight() * ACROSS + (int) e.getX() / cellWidth();
                        if (i >= 0 && i < all.size()) show(i);
                    }
                    break;
                case MotionEvent.ACTION_CANCEL:
                    dragged = 0;
                    invalidate();
                    break;
            }
            if (e.getAction() == MotionEvent.ACTION_UP || e.getAction() == MotionEvent.ACTION_CANCEL) {
                speed.recycle();
                speed = null;
            }
            return true;
        }
    }
}
