package local.a5100.camera;

import android.Manifest;
import android.app.Activity;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.database.ContentObserver;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.BitmapRegionDecoder;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Point;
import android.graphics.Rect;
import android.media.ExifInterface;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.provider.MediaStore;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;
import android.util.LruCache;
import android.util.Size;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.VelocityTracker;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.OverScroller;

import java.io.FileInputStream;
import java.io.IOException;
import java.time.LocalDate;
import java.time.format.DateTimeFormatter;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collection;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Playback: one photo or movie on the whole screen, or many small. The small pictures come out of the files (exif_small in mainline/initramfs/exif.h), so no photo is decoded for them.
 * A whole photo first appears as its small picture, and sharp as soon as it is decoded. The buttons do what they do in Sony's software:
 *   left, right, wheel    the next photo. In an enlarged one the arrows move the part, and the wheel shows the same part of the next photo
 *   zoom lever            larger, and smaller as far as the image index, first 12 images and then 30. Left of them is a bar: with it, up and down go from day to day
 *   up                    the facts, the histogram with what is lost in light and dark blinking, or only the picture
 *   centre                plays a movie, leaves an enlarged photo, opens one of the index
 *   up, down in a movie   louder and quieter
 *   ?                     deletes, after a question
 *   Menu                  the menu, or leaves an enlarged photo
 *   shutter, playback     back to taking photos
 */
public class PhotosActivity extends Activity {
    private Photos photos;
    private boolean old; // the list, because something else was on the screen

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        photos = new Photos(this);
        getWindow().setBackgroundDrawable(null); // it has its own
        setContentView(photos);
        askRights(this, 1);
        photos.open(getIntent().getData(), null);
    }

    /** Without them playback shows only this app's own. */
    static void askRights(Activity a, int request) {
        String[] rights = {Manifest.permission.READ_MEDIA_IMAGES, Manifest.permission.READ_MEDIA_VIDEO};
        if (a.checkSelfPermission(rights[0]) != PackageManager.PERMISSION_GRANTED || a.checkSelfPermission(rights[1]) != PackageManager.PERMISSION_GRANTED) a.requestPermissions(rights, request);
    }

    @Override
    protected void onNewIntent(Intent i) {
        setIntent(i);
        old = false;
        photos.open(i.getData(), null);
    }

    @Override
    public void onRequestPermissionsResult(int request, String[] names, int[] results) {
        photos.open(null, null);
    }

    @Override
    public void onBackPressed() {
        if (!photos.back()) finish();
    }

    @Override
    public boolean onKeyDown(int key, KeyEvent event) {
        if (key == KeyEvent.KEYCODE_CAMERA || key == KeyEvent.KEYCODE_FOCUS || key == KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE) {
            if (event.getRepeatCount() == 0) startActivity(new Intent(this, CameraActivity.class));
            return true;
        }
        return photos.key(key, event) || super.onKeyDown(key, event);
    }

    /** The wheel, which Android takes for a thing that scrolls. */
    @Override
    public boolean onGenericMotionEvent(MotionEvent e) {
        return photos.wheel(e) || super.onGenericMotionEvent(e);
    }

    @Override
    public void onWindowFocusChanged(boolean focus) {
        if (focus) photos.hideBars();
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        photos.load(); // Android has asked about files of another app
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (old) photos.load();
        old = false;
    }

    @Override
    protected void onStop() {
        old = true;
        photos.stop();
        super.onStop();
    }

    @Override
    protected void onDestroy() {
        photos.close();
        super.onDestroy();
    }

    @SuppressWarnings("deprecation") // shorter than the new way, and Android 13 still does it
    static final class Photos extends FrameLayout {
        private static final int HELP_KEY = 138; // the ? button. Android calls it Back (keys-help.kl), and so are other ways back, but they do not have the number of the kernel's key
        private static final int GAP = 2, BAR = 52, FOOT = 26, ORANGE = 0xffff8c1a, SHADE = 0xa0000000;
        private static final int BLINK = 500, SAID = 2500; // ms
        private static final DateTimeFormatter DAY = DateTimeFormatter.ofPattern("d MMM yyyy", Locale.US), TIME = DateTimeFormatter.ofPattern("d MMM yyyy  H:mm", Locale.US), SHORT = DateTimeFormatter.ofPattern("d MMM", Locale.US);
        private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG), smooth = new Paint(Paint.FILTER_BITMAP_FLAG), fill = new Paint();
        private final ContentResolver files;
        private final Viewing set;
        private final Choice choice;
        private final ExecutorService smallWork = Executors.newFixedThreadPool(2), changes = Executors.newSingleThreadExecutor(), bigWork = Executors.newSingleThreadExecutor(), cores = Executors.newFixedThreadPool(4);
        private final LruCache<Uri, Bitmap> cells = new LruCache<>(150), small = new LruCache<>(20), big = new LruCache<>(6); // cells: in the size they have among all, small: as they are in the files
        private final Set<Uri> asked = Collections.synchronizedSet(new HashSet<>()), broken = Collections.synchronizedSet(new HashSet<>());
        private final OverScroller fling;
        private final Runnable quiet = this::quiet, blink = this::blink, next = this::next;
        private List<Shot> all = new ArrayList<>(); // the oldest first
        private int[] rows = {0}; // the first of each row in the index, and how many there are at the end. A day begins with a new row
        private VelocityTracker speed;
        private volatile Uri wanted, soon, other; // the one on the whole screen, the one that comes next if it goes on like this, and its other neighbour
        private volatile int from, to; // the first and the last one on the screen
        private int open = -1, chosen, way = 1, scroll, began, dragged;
        private float downX, downY;
        private boolean bar, moved, drawn, dark, busy; // bar: chosen is the bar with the days. dark: lost parts are marked at the moment
        private int larger = 1, middleX, middleY; // larger: 1, 2, 4 or 8 times. The middle of the part on the screen, in thousandths of the photo
        private Bitmap part;
        private String partOf = "", said = "";
        private Set<Shot> marked; // while several are chosen, to delete them or to protect them (keeping)
        private boolean keeping, turning, running; // turning: the centre button rotates. running: the slide show
        private int left, waited; // the slide show: photos to come, and how often it has waited for this one
        private Player player;
        private final Sounds sounds;
        private volatile Quarters held; // the file of the enlarged photo, because it is looked at in several places
        private volatile Uri heldOf;
        private boolean loaded; // the list is there
        private volatile boolean stale; // Android has changed something since then
        private Uri awaited; // what somebody has asked for, until the list is there
        private final List<Runnable> later = new ArrayList<>(); // the buttons that were pressed before that
        private final ContentObserver news = new ContentObserver(null) {
            @Override
            public void onChange(boolean self) {
                stale = true;
            }
        };

        Photos(Context c) {
            super(c);
            files = c.getContentResolver();
            sounds = Sounds.of(c);
            set = new Viewing(c);
            fling = new OverScroller(c);
            choice = new Choice(c);
            addView(choice, new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));
            text.setTextSize(15);
            setBackgroundColor(Color.BLACK);
            setWillNotDraw(false);
            files.registerContentObserver(MediaStore.AUTHORITY_URI, true, news);
        }

        void hideBars() {
            setSystemUiVisibility(SYSTEM_UI_FLAG_FULLSCREEN | SYSTEM_UI_FLAG_HIDE_NAVIGATION | SYSTEM_UI_FLAG_IMMERSIVE_STICKY | SYSTEM_UI_FLAG_LAYOUT_STABLE | SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
        }

        /** The photo that somebody asks for, or the last one. Android needs some time to say what is there. Until then its small picture is on the screen, if somebody has it already. */
        void open(Uri photo, Bitmap picture) {
            stop();
            open = -1;
            if (photo != null && picture != null) small.put(photo, picture);
            if (loaded && !stale && (photo == null || find(photo) >= 0)) {
                show(photo == null ? last() : find(photo));
                return;
            }
            loaded = false;
            awaited = photo;
            load(() -> {
                int found = photo == null ? -1 : find(photo);
                show(found < 0 ? last() : found);
            });
            invalidate();
        }

        void load() {
            load(null);
        }

        /** Before somebody opens it: the list, the small picture of the last photo, and the names of the months, which Android reads from a large file the first time. */
        void prepare() {
            int which = set.which.value();
            changes.execute(() -> {
                List<Shot> list = Shot.all(files, which);
                Shot s = list.isEmpty() ? null : list.get(list.size() - 1);
                Bitmap b = s == null || s.movie ? null : readSmall(s, s.turned);
                if (b != null) small.put(s.uri, b);
                if (s != null) Log.i(CameraActivity.TAG, list.size() + " in the list, the last one of " + TIME.format(s.taken));
                post(() -> take(list, null));
            });
        }

        /** Asks Android what is there, and stays where it is, as far as possible. The screen does not wait for the answer. */
        private void load(Runnable then) {
            int which = set.which.value();
            stale = false;
            if (!changes.isShutdown()) changes.execute(() -> {
                List<Shot> list = Shot.all(files, which);
                post(() -> take(list, then));
            });
        }

        private void take(List<Shot> list, Runnable then) {
            Shot now = now();
            all = list;
            loaded = true;
            broken.clear();
            marked = null;
            int i = now == null ? last() : find(now.uri);
            chosen = Math.max(0, i >= 0 ? i : Math.min(chosen, last()));
            arrange();
            if (open >= 0) go(all.isEmpty() ? -1 : chosen);
            if (then != null) then.run();
            for (Runnable r : later) r.run();
            later.clear();
            invalidate();
        }

        int last() {
            return all.size() - 1;
        }

        /** The place of a photo, or -1. */
        int find(Uri uri) {
            for (int i = 0; i < all.size(); i++)
                if (all.get(i).uri.getLastPathSegment().equals(uri.getLastPathSegment())) return i;
            return -1;
        }

        private Shot now() {
            return chosen < all.size() ? all.get(chosen) : null;
        }

        /** One photo on the whole screen, or all of them for -1. */
        void show(int i) {
            larger = 1;
            go(i);
        }

        /** The same, enlarged like the one before. */
        private void go(int i) {
            boolean opens = open < 0;
            open = i < all.size() ? i : -1;
            if (larger == 1) held = null;
            dragged = 0;
            part = null;
            partOf = "";
            if (open >= 0) {
                way = all.size() > 2 && (opens ? open == last() : open == Math.floorMod(chosen - 1, all.size())) ? -1 : 1; // from the last photo most people go back
                chosen = open;
                if (now().movie) larger = 1;
                soon = all.get(Math.floorMod(open + way, all.size())).uri;
                other = all.get(Math.floorMod(open - way, all.size())).uri;
            } else {
                larger = 1;
                bar = false;
                reveal();
            }
            wanted = open < 0 ? null : now().uri;
            invalidate();
        }

        /** After the last one comes the first. */
        private void step(int by) {
            go(Math.floorMod(open + by, all.size()));
        }

        /** One step back, for Android's own way back. Returns false if there is none. */
        boolean back() {
            if (player != null) endPlayer();
            else if (choice.isOpen()) choice.close();
            else if (running) endShow();
            else if (turning) turning = false;
            else if (larger > 1) show(open);
            else if (marked != null) marked = null;
            else if (open >= 0) show(-1);
            else return false;
            invalidate();
            return true;
        }

        /** Ends what must not go on, or wait for an answer, while something else is on the screen. */
        void stop() {
            endPlayer();
            endShow();
            choice.close();
            later.clear();
            turning = false;
            marked = null;
            invalidate();
        }

        /** Something happens without a button. */
        boolean goesOn() {
            return running || player != null || busy;
        }

        /** Gives back the memory of all pictures. They are read again when somebody wants to see them. */
        void forget() {
            cells.evictAll();
            small.evictAll();
            big.evictAll();
            part = null;
            partOf = "";
            held = null;
        }

        void close() {
            stop();
            files.unregisterContentObserver(news);
            removeCallbacks(quiet);
            changes.shutdown(); // photos that were to be deleted still are
            smallWork.shutdownNow();
            bigWork.shutdownNow();
            cores.shutdown();
        }

        private void say(String s) {
            said = s;
            removeCallbacks(quiet);
            if (!busy) postDelayed(quiet, SAID);
            invalidate();
        }

        private void quiet() {
            said = "";
            invalidate();
        }

        // Changes of files

        /** Deletes files, after the question. No other place does. The condition asks Android's list once more: only in the camera's folders, and nothing that is protected. */
        private void delete(List<Shot> gone) {
            busy = true;
            say("Deleting \u2026");
            int which = set.which.value();
            changes.execute(() -> {
                List<Uri> foreign = new ArrayList<>();
                int stay = 0;
                for (Shot s : gone) {
                    try {
                        if (files.delete(s.uri, Shot.MINE + " AND " + Shot.KEPT + "=0", null) == 0) stay++;
                        else if (s.raw != null) files.delete(s.raw, Shot.MINE + " AND " + Shot.KEPT + "=0", null);
                    } catch (SecurityException e) {
                        if (isFree(s.uri)) foreign.addAll(s.raw == null ? Collections.singletonList(s.uri) : Arrays.asList(s.uri, s.raw));
                        else stay++;
                    } catch (RuntimeException e) {
                        Log.w(CameraActivity.TAG, "cannot delete " + s.name, e);
                        stay++;
                    }
                }
                int stayed = stay;
                List<Shot> left = Shot.all(files, which);
                post(() -> {
                    busy = false;
                    say(stayed == 0 ? "" : count(stayed) + " not deleted");
                    larger = 1;
                    take(left, null);
                    if (!foreign.isEmpty() && getWindowVisibility() == VISIBLE) askAndroid(foreign);
                });
            });
        }

        private boolean isFree(Uri uri) {
            try (Cursor c = files.query(uri, new String[] {"_id"}, Shot.MINE + " AND " + Shot.KEPT + "=0", null, null)) {
                return c != null && c.moveToNext();
            }
        }

        /** Files of another app: Android asks for itself, and deletes. */
        private void askAndroid(List<Uri> foreign) {
            try {
                ((Activity) getContext()).startIntentSenderForResult(MediaStore.createDeleteRequest(files, foreign).getIntentSender(), 1, null, 0, 0, 0);
            } catch (android.content.IntentSender.SendIntentException | RuntimeException e) {
                Log.w(CameraActivity.TAG, "cannot delete files of another app", e);
            }
        }

        private void keep(Collection<Shot> list, boolean yes) {
            busy = true;
            changes.execute(() -> {
                ContentValues v = new ContentValues();
                v.put(Shot.KEPT, yes ? 1 : 0);
                int failed = 0;
                for (Shot s : list) {
                    try {
                        if (files.update(s.uri, v, Shot.MINE, null) > 0) s.kept = yes;
                        else failed++;
                        if (s.raw != null) files.update(s.raw, v, Shot.MINE, null);
                    } catch (RuntimeException e) {
                        Log.w(CameraActivity.TAG, "cannot protect " + s.name, e);
                        failed++;
                    }
                }
                int n = failed;
                post(() -> {
                    busy = false;
                    say(n > 0 ? "not possible for " + count(n) : yes ? "Protected" : "Protection cancelled");
                });
            });
        }

        /** A quarter to the left. Only the note about it in the file changes (Turn.java). */
        private void rotate(Shot s) {
            if (s.movie) {
                say("Movies cannot be rotated");
                return;
            }
            int before = s.turned, to = (before + 270) % 360;
            turn(s, to);
            changes.execute(() -> {
                if (!writeTurn(s.uri, to)) post(() -> {
                    turn(s, before);
                    say("This photo cannot be rotated");
                });
            });
        }

        /** Shows it so. The big picture has to come out of the file again. */
        private void turn(Shot s, int to) {
            Bitmap b = small.get(s.uri);
            if (b != null) small.put(s.uri, Turn.turned(b, (to - s.turned + 360) % 360));
            s.turned = to;
            s.tones = null;
            big.remove(s.uri);
            cells.remove(s.uri);
            invalidate();
        }

        private boolean writeTurn(Uri uri, int degrees) {
            try (ParcelFileDescriptor f = files.openFileDescriptor(uri, "rw")) {
                byte[] head = new byte[Turn.HEAD];
                int at = Turn.put(head, Os.pread(f.getFileDescriptor(), head, 0, head.length, 0), degrees);
                if (at < 0) return false;
                Os.pwrite(f.getFileDescriptor(), head, at, 12, at);
                Os.fsync(f.getFileDescriptor());
                return true;
            } catch (IOException | ErrnoException | RuntimeException e) {
                Log.w(CameraActivity.TAG, "cannot rotate " + uri, e);
                return false;
            }
        }

        // The menu and its questions

        private static String count(int n) {
            return n == 1 ? "1 image" : n + " images";
        }

        private void ask(String question, String yes, Runnable go) {
            choice.open(question, set.first.value(), new Choice.Line(yes, go), new Choice.Line("Cancel", () -> marked = null));
        }

        private void askDelete() {
            Shot s = now();
            if (s.kept) say("This image is protected");
            else ask("Delete this " + (s.movie ? "movie?" : "image?"), "Delete", () -> delete(Collections.singletonList(s)));
        }

        /** One or the other half of the photos of a day: the protected ones, or those that are not. */
        private List<Shot> ofDay(LocalDate day, boolean kept) {
            List<Shot> list = new ArrayList<>();
            for (Shot s : all) if (s.kept == kept && s.day().equals(day)) list.add(s);
            return list;
        }

        private void askDeleteDay() {
            LocalDate day = now().day();
            List<Shot> gone = ofDay(day, false);
            int stay = ofDay(day, true).size();
            if (gone.isEmpty()) say("All images of this day are protected");
            else ask("Delete " + count(gone.size()) + " of " + DAY.format(day) + "?" + (stay > 0 ? "  " + stay + " protected stay" : ""), "Delete", () -> delete(gone));
        }

        private void mark(boolean keep) {
            marked = new HashSet<>();
            keeping = keep;
            if (keep) for (Shot s : all) if (s.kept) marked.add(s);
            show(-1);
        }

        /** Menu, after some were marked. */
        private void marksDone() {
            List<Shot> on = new ArrayList<>(), off = new ArrayList<>();
            for (Shot s : all) if (marked.contains(s) != (keeping && s.kept)) (marked.contains(s) ? on : off).add(s);
            if (on.isEmpty() && off.isEmpty()) marked = null;
            else if (!keeping) ask("Delete " + count(on.size()) + "?", "Delete", () -> delete(on));
            else ask((on.isEmpty() ? "" : "Protect " + count(on.size()) + "?  ") + (off.isEmpty() ? "" : "No longer protect " + count(off.size()) + "?"), "OK", () -> {
                marked = null;
                if (!on.isEmpty()) keep(on, true);
                if (!off.isEmpty()) keep(off, false);
            });
        }

        private void menu() {
            List<Choice.Line> lines = new ArrayList<>();
            if (!all.isEmpty()) lines.add(new Choice.Line("Delete", () -> choice.open("Delete", 0, new Choice.Line("This image", this::askDelete), new Choice.Line("Multiple Img.", () -> mark(false)), new Choice.Line("All with this date", this::askDeleteDay))));
            lines.add(new Choice.Line(set.which, () -> {
                set.save();
                load();
            }));
            if (!all.isEmpty()) {
                lines.add(new Choice.Line("Slide Show", () -> choice.open("Slide Show", 0, new Choice.Line("Enter", this::startShow), new Choice.Line(set.repeat, set::save), new Choice.Line(set.interval, set::save))));
                lines.add(new Choice.Line("Rotate", () -> {
                    turning = true;
                    show(chosen);
                }));
                lines.add(new Choice.Line("Protect", this::keepMenu));
            }
            lines.add(new Choice.Line(set.first, set::save));
            choice.open("Playback", 0, lines.toArray(new Choice.Line[0]));
        }

        private void keepMenu() {
            Shot s = now();
            LocalDate day = s.day();
            choice.open("Protect", 0, new Choice.Line(s.kept ? "This image: cancel" : "This image", () -> keep(Collections.singletonList(s), !s.kept)), new Choice.Line("Multiple Img.", () -> mark(true)),
                    new Choice.Line("All with this date", () -> keep(ofDay(day, false), true)), new Choice.Line("Cancel all with this date", () -> keep(ofDay(day, true), false)));
        }

        // The slide show and movies

        private void startShow() {
            running = true;
            left = all.size() - 1;
            waited = 0;
            setKeepScreenOn(true);
            show(chosen);
            present();
        }

        /** The one on the screen now stays for its time. A movie takes its own. */
        private void present() {
            if (now().movie) play(this::next);
            else postDelayed(next, set.interval.value() * 1000);
        }

        private void next() {
            if (!running) return;
            Shot s = all.get(Math.floorMod(open + 1, all.size()));
            if (left == 0 && set.repeat.value() == 0) endShow();
            else if (!s.movie && big.get(s.uri) == null && !broken.contains(sharp(s.uri)) && waited++ < 60) postDelayed(next, 150); // it comes when it is sharp
            else {
                waited = 0;
                left--;
                show(all.indexOf(s));
                present();
            }
        }

        private void endShow() {
            if (!running) return;
            running = false;
            removeCallbacks(next);
            setKeepScreenOn(false);
            invalidate();
        }

        private void play(Runnable then) {
            player = new Player(getContext(), now(), () -> {
                endPlayer();
                if (then != null) then.run();
            });
            addView(player, indexOfChild(choice), new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));
        }

        private void endPlayer() {
            if (player == null) return;
            Player p = player;
            player = null;
            p.close();
            removeView(p);
            invalidate();
        }

        // Work for the other threads. Each photo is asked for once until it is there.

        /** How a photo was taken: in short, the focal length, the rest, and the focal length alone. */
        private void askFacts(Shot shot) {
            shot.facts = new String[] {"", "", "", ""};
            smallWork.execute(() -> {
                String[] s = {"no details", "", "", ""};
                try (ParcelFileDescriptor f = files.openFileDescriptor(shot.uri, "r")) {
                    ExifInterface e = new ExifInterface(f.getFileDescriptor());
                    double time = e.getAttributeDouble(ExifInterface.TAG_EXPOSURE_TIME, 0), aperture = e.getAttributeDouble(ExifInterface.TAG_F_NUMBER, 0), focal = e.getAttributeDouble(ExifInterface.TAG_FOCAL_LENGTH, 0), more = e.getAttributeDouble(ExifInterface.TAG_EXPOSURE_BIAS_VALUE, 0);
                    int iso = e.getAttributeInt(ExifInterface.TAG_ISO_SPEED_RATINGS, 0), mode = e.getAttributeInt(ExifInterface.TAG_EXPOSURE_PROGRAM, 0), metering = e.getAttributeInt(ExifInterface.TAG_METERING_MODE, 0);
                    int film = e.getAttributeInt(ExifInterface.TAG_FOCAL_LENGTH_IN_35MM_FILM, 0);
                    s[0] = (time > 0 ? Settings.timeName(Math.round(time * 1e9)) + "   " : "") + (aperture > 0 ? "F" + Settings.apertureName((float) aperture) + "   " : "") + (iso > 0 ? "ISO " + iso + "   " : "") + Settings.thirds((int) Math.round(more * 3));
                    s[3] = focal > 0 ? Math.round(focal) + " mm" : "";
                    s[1] = s[3] + (film > 0 ? "   as " + film + " mm on film" : "");
                    s[2] = (mode > 0 && mode < 5 ? "-MPAS".charAt(mode) + "   " : "") + (metering == 5 ? "Multi   " : metering == 2 ? "Center   " : metering == 3 ? "Spot   " : "") + ((e.getAttributeInt(ExifInterface.TAG_FLASH, 0) & 1) != 0 ? "Flash   " : "")
                            + (e.getAttributeInt(ExifInterface.TAG_WHITE_BALANCE, 0) == 0 ? "AWB" : "WB set");
                } catch (IOException | RuntimeException e) {
                    Log.i(CameraActivity.TAG, "no details of " + shot.name + ": " + e);
                }
                shot.facts = s;
                came(shot, true);
            });
        }

        /** Which part of a photo of this size fills the screen. */
        private Rect partIn(int width, int height, int times, int middleX, int middleY) {
            int h = height / times, w = h * getWidth() / getHeight(), x = Math.max(0, Math.min(width - w, width * middleX / 1000 - w / 2)), y = Math.max(0, Math.min(height - h, height * middleY / 1000 - h / 2));
            return new Rect(x, y, Math.min(width, x + w), y + h);
        }

        /** The part of a photo that the screen shows, out of the file. */
        private void askPart(Shot s) {
            String key = s.uri + " " + larger + " " + middleX + " " + middleY + " " + s.turned;
            if (key.equals(partOf)) return;
            partOf = key;
            part = null;
            int height = getHeight(), times = larger, mx = middleX, my = middleY, turned = s.turned;
            bigWork.execute(() -> {
                if (!key.equals(partOf)) return;
                try (ParcelFileDescriptor f = files.openFileDescriptor(s.uri, "r")) {
                    long start = System.nanoTime();
                    if (held == null || !s.uri.equals(heldOf)) {
                        held = null;
                        heldOf = s.uri;
                        held = quarters(s, f);
                    }
                    Quarters q = held;
                    BitmapRegionDecoder d = q == null ? BitmapRegionDecoder.newInstance(f) : null;
                    int w = q == null ? d.getWidth() : q.width, h = q == null ? d.getHeight() : q.height;
                    Rect in = turned % 180 == 0 ? partIn(w, h, times, mx, my) : partIn(h, w, times, mx, my);
                    BitmapFactory.Options o = new BitmapFactory.Options();
                    for (o.inSampleSize = 1; in.height() / (o.inSampleSize * 2) >= height; ) o.inSampleSize *= 2;
                    in = Turn.inFile(in, w, h, turned);
                    Bitmap b = Turn.turned(q == null ? d.decodeRegion(in, o) : q.decode(in, o.inSampleSize, cores), turned);
                    if (q == null) d.recycle();
                    if (key.equals(partOf)) part = b;
                    Log.i(CameraActivity.TAG, "part of " + s.name + (q == null ? "" : " in quarters") + " with 1/" + o.inSampleSize + " in " + (System.nanoTime() - start) / 1000000 + " ms");
                } catch (IOException | RuntimeException e) {
                    Log.w(CameraActivity.TAG, "no part of " + s.uri, e);
                }
                postInvalidate();
            });
        }

        /** The picture out of the file, in one of its two sizes. Null as long as it is not there. */
        private Bitmap small(LruCache<Uri, Bitmap> kind, int i) {
            Shot s = all.get(i);
            Bitmap b = kind.get(s.uri);
            int width = cellWidth() - 2 * GAP, height = cellHeight() - 2 * GAP, n = all.size();
            if (b == null && !broken.contains(s.uri) && asked.add(s.uri)) smallWork.execute(() -> {
                if (Math.floorMod(i - from + 2, n) <= to - from + 4) { // not if the wheel has turned on already
                    int turned = s.turned;
                    Bitmap got = readSmall(s, turned);
                    if (got == null) broken.add(s.uri);
                    else if (turned == s.turned) { // else it was rotated meanwhile
                        int w = fit(got.getWidth(), got.getHeight(), width, height);
                        cells.put(s.uri, Bitmap.createScaledBitmap(got, w, Math.max(1, w * got.getHeight() / got.getWidth()), true));
                        small.put(s.uri, got);
                    }
                }
                asked.remove(s.uri);
                came(s, false);
            });
            return b;
        }

        /** Another thread has got something of this photo. Only the part of the screen where that is seen is painted again, and nothing if it is there for later. */
        private void came(Shot s, boolean words) {
            post(() -> {
                if (open >= 0 && words && s == now() && set.shown.value() != Viewing.TONES) invalidate(0, getHeight() - FOOT, getWidth(), getHeight());
                else if (open >= 0 && (s == now() || dragged != 0)) invalidate();
                int i = open < 0 ? all.indexOf(s) : -1;
                if (i < from || i > to || i < 0) return;
                int row = rowOf(i), x = BAR + (i - rows[row]) * cellWidth(), y = row * cellHeight() - scroll;
                invalidate(x, y, x + cellWidth(), y + cellHeight());
            });
        }

        private static Uri sharp(Uri uri) {
            return uri.buildUpon().fragment("big").build();
        }

        private void askBig(Shot s) {
            Uri uri = s.uri, key = sharp(uri);
            Point whole = new Point(); // not this view's size: it is lower as long as Android's bars are there, and the photo would stay too small
            getDisplay().getRealSize(whole);
            int width = whole.x, height = whole.y;
            if (s.movie || big.get(uri) != null || broken.contains(key) || !asked.add(key)) return;
            bigWork.execute(() -> {
                if (uri.equals(wanted) || uri.equals(soon) || uri.equals(other)) { // not if it is off the screen already
                    int turned = s.turned;
                    Bitmap got = readBig(s, turned, width, height);
                    if (got == null) broken.add(key);
                    else if (turned == s.turned) big.put(uri, got);
                }
                asked.remove(key);
                came(s, false);
            });
        }

        private Bitmap readSmall(Shot s, int turned) {
            Size size = s.movie ? new Size(getWidth(), getHeight()) : new Size(240, 160);
            if (!s.movie) try (ParcelFileDescriptor f = files.openFileDescriptor(s.uri, "r")) {
                Bitmap b = new ExifInterface(f.getFileDescriptor()).getThumbnailBitmap();
                if (b != null) return Turn.turned(b, turned);
            } catch (IOException | RuntimeException e) {
                Log.i(CameraActivity.TAG, "no small picture in " + s.uri + ": " + e);
            }
            try {
                return files.loadThumbnail(s.uri, size, null).copy(Bitmap.Config.ARGB_8888, false);
            } catch (IOException | RuntimeException e) {
                Log.w(CameraActivity.TAG, "no small picture of " + s.uri, e);
                return null;
            }
        }

        /** The photo in the size it has on the screen, so that drawing it is only copying. */
        private Bitmap readBig(Shot s, int turned, int width, int height) {
            long start = System.nanoTime();
            boolean lies = turned % 180 != 0;
            int across = lies ? height : width, down = lies ? width : height;
            try (ParcelFileDescriptor f = files.openFileDescriptor(s.uri, "r")) {
                Quarters q = quarters(s, f);
                BitmapFactory.Options o = new BitmapFactory.Options();
                o.inJustDecodeBounds = true;
                if (q == null) BitmapFactory.decodeFileDescriptor(f.getFileDescriptor(), null, o);
                else {
                    o.outWidth = q.width;
                    o.outHeight = q.height;
                }
                if (o.outWidth <= 0) return null;
                for (o.inSampleSize = 1; o.inSampleSize < 8 && o.outWidth / (o.inSampleSize * 2) >= fit(o.outWidth, o.outHeight, across, down);) o.inSampleSize *= 2;
                o.inJustDecodeBounds = false;
                Bitmap b = q == null ? BitmapFactory.decodeFileDescriptor(f.getFileDescriptor(), null, o) : q.decode(new Rect(0, 0, q.width, q.height), o.inSampleSize, cores);
                if (b == null) return null;
                int w = fit(b.getWidth(), b.getHeight(), across, down);
                Bitmap sized = Turn.turned(Bitmap.createScaledBitmap(b, w, w * b.getHeight() / b.getWidth(), true), turned);
                Log.i(CameraActivity.TAG, "decoded " + s.name + (q == null ? "" : " in quarters") + " with 1/" + o.inSampleSize + " for " + sized.getWidth() + "x" + sized.getHeight() + " in " + (System.nanoTime() - start) / 1000000 + " ms");
                return sized;
            } catch (IOException | RuntimeException e) {
                Log.w(CameraActivity.TAG, "cannot read " + s.uri, e);
                return null;
            }
        }

        /** The whole file, if our camera has written it. Null for others. */
        private Quarters quarters(Shot s, ParcelFileDescriptor f) throws IOException {
            FileInputStream in = new FileInputStream(f.getFileDescriptor());
            if (s.isRaw()) {
                byte[] inside = Dng.jpeg(in.getChannel());
                in.getChannel().position(0);
                return inside == null ? null : Quarters.of(inside, cores);
            }
            if (!s.type.equals("image/jpeg")) return null;
            byte[] b = new byte[(int) f.getStatSize()];
            try { // Java's own streams would copy all of it once more
                for (int at = 0, n; at < b.length; at += n) if ((n = Os.pread(f.getFileDescriptor(), b, at, b.length - at, at)) <= 0) throw new IOException("the file ends early");
            } catch (ErrnoException e) {
                throw new IOException(e);
            }
            return Quarters.of(b, cores);
        }

        private void askTones(Shot s, Bitmap b) {
            if (b == null || !asked.add(s.uri.buildUpon().fragment("tones").build())) return;
            smallWork.execute(() -> {
                s.tones = new Tones(b);
                asked.remove(s.uri.buildUpon().fragment("tones").build());
                came(s, false);
            });
        }

        /** The width of a picture that fills the screen as far as its shape allows. */
        private static int fit(int w, int h, int width, int height) {
            return Math.max(1, (long) w * height < (long) h * width ? w * height / h : width);
        }

        // Drawing

        private int across() {
            return set.across.value();
        }

        private int cellWidth() {
            return (getWidth() - BAR) / across();
        }

        private int cellHeight() {
            return cellWidth() * 2 / 3;
        }

        private int longest() {
            return Math.max(0, (rows.length - 1) * cellHeight() + FOOT - getHeight());
        }

        /** Puts all photos into rows. */
        private void arrange() {
            int[] r = new int[all.size() + 1];
            int n = 0;
            for (int i = 0, begin = 0; i < all.size(); i++) {
                boolean day = i > 0 && !all.get(i).day().equals(all.get(i - 1).day());
                if (i > 0 && !day && i - begin < across()) continue;
                r[n++] = begin = i;
            }
            r[n] = all.size();
            rows = Arrays.copyOf(r, n + 1);
        }

        private int rowOf(int i) {
            int at = Arrays.binarySearch(rows, i);
            return at >= 0 ? at : -at - 2;
        }

        /** Scrolls the index to the chosen one. */
        private void reveal() {
            if (all.isEmpty()) return;
            fling.forceFinished(true);
            int row = rowOf(chosen) * cellHeight();
            scroll = Math.max(0, Math.min(longest(), Math.max(row + cellHeight() + FOOT - getHeight(), Math.min(row, scroll))));
        }

        @Override
        protected void onSizeChanged(int w, int h, int oldW, int oldH) {
            reveal();
        }

        @Override
        public void computeScroll() {
            if (!fling.computeScrollOffset()) return;
            scroll = fling.getCurrY();
            postInvalidateOnAnimation();
        }

        @Override
        protected void onDraw(Canvas c) {
            drawn = true;
            if (!loaded) {
                Bitmap b = awaited == null ? null : small.get(awaited);
                if (b != null) picture(c, b, 0, 0, getWidth(), getHeight());
            } else if (all.isEmpty()) words(c, set.which.value() == Shot.MOVIES ? "No movies" : "No images", getWidth() / 2, getHeight() / 2, Paint.Align.CENTER);
            else if (open < 0) index(c);
            else if (larger > 1) enlarged(c);
            else whole(c);
            if (said.isEmpty()) return;
            int w = (int) text.measureText(said) + 40;
            box(c, (getWidth() - w) / 2, getHeight() / 2 - 20, w, 40, 0xe0202020);
            words(c, said, getWidth() / 2, getHeight() / 2 + 5, Paint.Align.CENTER);
        }

        private void index(Canvas c) {
            int w = cellWidth(), h = cellHeight(), first = Math.max(0, scroll / h);
            from = rows[Math.min(first, rows.length - 1)];
            if (bar) box(c, 0, 0, BAR - 4, getHeight(), 0xff404040);
            for (int row = first; row < rows.length - 1 && row * h - scroll < getHeight(); row++) {
                int y = row * h - scroll;
                if (row == 0 || !all.get(rows[row]).day().equals(all.get(rows[row] - 1).day())) words(c, SHORT.format(all.get(rows[row]).day()), BAR / 2 - 2, y + 18, Paint.Align.CENTER);
                for (int i = to = rows[row]; i < rows[row + 1]; to = i++) {
                    int x = BAR + (i - rows[row]) * w;
                    if (i == chosen && !bar) box(c, x, y, w, h, ORANGE);
                    Bitmap b = small(cells, i);
                    box(c, x + GAP, y + GAP, w - 2 * GAP, h - 2 * GAP, 0xff181818);
                    if (b != null) picture(c, b, x + GAP, y + GAP, w - 2 * GAP, h - 2 * GAP);
                    signs(c, all.get(i), x + GAP + 2, y + GAP + 2, 16);
                }
            }
            Shot s = now();
            box(c, 0, getHeight() - FOOT, getWidth(), FOOT, 0xe0000000);
            words(c, (chosen + 1) + "/" + all.size(), 10, getHeight() - 8, Paint.Align.LEFT);
            words(c, marked != null ? count(marked.size()) + " marked.  Centre: mark   Menu: " + (keeping ? "protect" : "delete") : TIME.format(s.taken) + "     " + s.name, getWidth() - 10, getHeight() - 8, Paint.Align.RIGHT);
        }

        /** What a small picture does not show: whether it is a movie, protected, marked. */
        private void signs(Canvas c, Shot s, int x, int y, int size) {
            if (marked != null) {
                box(c, x, y, size, size, Color.BLACK);
                box(c, x + 1, y + 1, size - 2, size - 2, Color.WHITE);
                if (marked.contains(s)) box(c, x + 3, y + 3, size - 6, size - 6, ORANGE);
                x += size + 4;
            }
            if (s.movie) {
                box(c, x, y, size, size, SHADE);
                triangle(c, x + size / 2, y + size / 2, size / 3);
                x += size + 4;
            }
            if (s.kept) key(c, x, y, size);
        }

        private void key(Canvas c, int x, int y, int size) {
            box(c, x, y, size, size, SHADE);
            fill.setColor(Color.WHITE);
            fill.setAntiAlias(true);
            c.drawCircle(x + size * .3f, y + size / 2f, size * .22f, fill);
            c.drawRect(x + size * .4f, y + size * .42f, x + size * .95f, y + size * .58f, fill);
            c.drawRect(x + size * .8f, y + size * .5f, x + size * .95f, y + size * .8f, fill);
        }

        private void triangle(Canvas c, int x, int y, int r) {
            android.graphics.Path p = new android.graphics.Path();
            p.moveTo(x - r * .7f, y - r);
            p.lineTo(x + r, y);
            p.lineTo(x - r * .7f, y + r);
            p.close();
            text.setColor(Color.WHITE);
            c.drawPath(p, text);
        }

        private void enlarged(Canvas c) {
            Shot s = now();
            from = to = open;
            askPart(s);
            Bitmap b = big.get(s.uri), p = part;
            if (b == null) b = small(small, open);
            if (p != null) picture(c, p, 0, 0, getWidth(), getHeight());
            else if (b != null) { // coarse, until the part is read from the file
                Rect in = partIn(b.getWidth(), b.getHeight(), larger, middleX, middleY);
                int w = fit(in.width(), in.height(), getWidth(), getHeight());
                c.drawBitmap(b, in, new Rect((getWidth() - w) / 2, 0, (getWidth() + w) / 2, getHeight()), null);
            }
            if (b == null) return;
            int high = 60, wide = high * b.getWidth() / b.getHeight(), x = 12, y = getHeight() - high - 12; // where in the photo this is
            Rect in = partIn(wide, high, larger, middleX, middleY);
            box(c, x - 1, y - 1, wide + 2, high + 2, Color.WHITE);
            c.drawBitmap(b, null, new Rect(x, y, x + wide, y + high), null);
            fill.setStyle(Paint.Style.STROKE);
            fill.setStrokeWidth(2);
            fill.setColor(ORANGE);
            c.drawRect(x + in.left, y + in.top, x + in.right, y + in.bottom, fill);
            fill.setStyle(Paint.Style.FILL);
            box(c, getWidth() - 44, getHeight() - 30, 44, 30, SHADE);
            words(c, larger + "x", getWidth() - 12, getHeight() - 10, Paint.Align.RIGHT);
        }

        private void whole(Canvas c) {
            Shot s = now();
            from = to = open;
            int n = all.size(), shown = running || turning ? Viewing.PLAIN : set.shown.value();
            if (shown == Viewing.TONES && !s.movie && dragged == 0) {
                tones(c, s);
                return;
            }
            one(c, open, dragged);
            if (dragged < 0) one(c, Math.floorMod(open + 1, n), dragged + getWidth());
            if (dragged > 0) one(c, Math.floorMod(open - 1, n), dragged - getWidth());
            if (big.get(s.uri) != null || s.movie) for (int by : new int[] {way, -way}) askBig(all.get(Math.floorMod(open + by, n))); // the next ones, so that they are there when somebody wants to see them
            for (int i = 1; i < 3; i++) small(small, Math.floorMod(open + i * way, n));
            if (dragged != 0) return;
            if (s.movie && !running) {
                fill.setAntiAlias(true);
                fill.setColor(SHADE);
                c.drawCircle(getWidth() / 2f, getHeight() / 2f, 36, fill);
                triangle(c, getWidth() / 2, getHeight() / 2, 18);
            }
            if (turning) foot(c, "Centre: rotate   Menu: done", "");
            else if (marked != null) signs(c, s, 12, 12, 26);
            else if (shown != Viewing.PLAIN) {
                if (s.facts == null && !s.movie) askFacts(s);
                box(c, 0, 0, getWidth(), FOOT, SHADE);
                words(c, (open + 1) + "/" + n + "     " + s.name, 10, 18, Paint.Align.LEFT);
                words(c, s.quality() + s.width + "x" + s.height, getWidth() - 10, 18, Paint.Align.RIGHT);
                if (s.kept) key(c, getWidth() - 116, 4, 18);
                foot(c, s.movie ? Player.time(s.length) : s.facts[0] + "   " + s.facts[3], TIME.format(s.taken));
            }
        }

        private void foot(Canvas c, String left, String right) {
            box(c, 0, getHeight() - FOOT, getWidth(), FOOT, SHADE);
            words(c, left, 10, getHeight() - 8, Paint.Align.LEFT);
            words(c, right, getWidth() - 10, getHeight() - 8, Paint.Align.RIGHT);
        }

        /** The histogram, and all that is known about the photo. */
        private void tones(Canvas c, Shot s) {
            Bitmap b = big.get(s.uri), little = small(small, open);
            if (b == null) {
                askBig(s);
                b = little;
            }
            if (s.facts == null) askFacts(s);
            if (s.tones == null) askTones(s, little);
            int w = 384, h = 256, x = w + 12, wide = getWidth() - x - 10, high = 58;
            if (b != null) picture(c, b, 0, 0, w, h);
            Tones t = s.tones;
            if (t != null && t.marks != null && dark) picture(c, t.marks, 0, 0, w, h);
            removeCallbacks(blink);
            if (t != null && t.marks != null) postDelayed(blink, BLINK);
            for (int k = 0; t != null && k < 4; k++) {
                int y = 4 + k * (high + 6), most = 1;
                box(c, x, y, wide, high, 0xff282828);
                for (int n : t.bars[k]) most = Math.max(most, n);
                fill.setColor(new int[] {Color.LTGRAY, 0xffff5050, 0xff50e050, 0xff6080ff}[k]);
                for (int i = 0; i < 64; i++) c.drawRect(x + wide * i / 64f, y + high - high * (float) Math.sqrt(t.bars[k][i] / (double) most), x + wide * (i + 1) / 64f, y + high, fill);
            }
            words(c, s.facts[0], 10, 282, Paint.Align.LEFT);
            words(c, s.facts[2], 10, 304, Paint.Align.LEFT);
            words(c, s.facts[1], 10, 326, Paint.Align.LEFT);
            words(c, TIME.format(s.taken), getWidth() - 10, 282, Paint.Align.RIGHT);
            words(c, s.quality() + s.width + "x" + s.height, getWidth() - 10, 304, Paint.Align.RIGHT);
            words(c, s.name, getWidth() - 10, 326, Paint.Align.RIGHT);
            words(c, (open + 1) + "/" + all.size(), 10, 348, Paint.Align.LEFT);
            if (s.kept) key(c, getWidth() - 28, 334, 18);
        }

        private void blink() {
            dark = !dark;
            if (open >= 0 && set.shown.value() == Viewing.TONES) invalidate(0, 0, 384, 256);
        }

        private void one(Canvas c, int i, int x) {
            Shot s = all.get(i);
            Bitmap b = big.get(s.uri);
            if (b == null) {
                if (i == open) askBig(s);
                b = small(small, i);
            }
            if (b != null) picture(c, b, x, 0, getWidth(), getHeight());
        }

        private void picture(Canvas c, Bitmap b, int x, int y, int width, int height) {
            int w = fit(b.getWidth(), b.getHeight(), width, height), h = w * b.getHeight() / b.getWidth(), left = x + (width - w) / 2, up = y + (height - h) / 2;
            if (w == b.getWidth()) c.drawBitmap(b, left, up, null);
            else c.drawBitmap(b, null, new Rect(left, up, left + w, up + h), smooth);
        }

        private void box(Canvas c, int x, int y, int width, int height, int colour) {
            fill.setColor(colour);
            c.drawRect(x, y, x + width, y + height, fill);
        }

        private void words(Canvas c, String s, int x, int y, Paint.Align where) {
            text.setTextAlign(where);
            text.setColor(Color.WHITE);
            c.drawText(s, x, y, text);
        }

        // Buttons and fingers

        /** Returns whether the key is one that playback uses. */
        boolean key(int key, KeyEvent event) {
            return key(key == KeyEvent.KEYCODE_BACK && event.getScanCode() == HELP_KEY ? KeyEvent.KEYCODE_HELP : key, event.getRepeatCount() == 0);
        }

        /** The wheel, which Android takes for a thing that scrolls. */
        boolean wheel(MotionEvent e) {
            if (e.getAction() != MotionEvent.ACTION_SCROLL) return false;
            float by = e.getAxisValue(MotionEvent.AXIS_SCROLL) + e.getAxisValue(MotionEvent.AXIS_VSCROLL);
            for (int i = Math.max(1, Math.round(Math.abs(by))); i > 0; i--) key(by < 0 ? KeyEvent.KEYCODE_NAVIGATE_NEXT : KeyEvent.KEYCODE_NAVIGATE_PREVIOUS, true);
            return true;
        }

        /** first: not repeated because the button is held */
        private boolean key(int key, boolean first) {
            int x = key == KeyEvent.KEYCODE_DPAD_LEFT ? -1 : key == KeyEvent.KEYCODE_DPAD_RIGHT ? 1 : 0, y = key == KeyEvent.KEYCODE_DPAD_UP ? -1 : key == KeyEvent.KEYCODE_DPAD_DOWN ? 1 : 0;
            int wheel = key == KeyEvent.KEYCODE_NAVIGATE_PREVIOUS ? -1 : key == KeyEvent.KEYCODE_NAVIGATE_NEXT ? 1 : 0, zoom = key == KeyEvent.KEYCODE_ZOOM_IN ? 1 : key == KeyEvent.KEYCODE_ZOOM_OUT ? -1 : 0;
            boolean centre = key == KeyEvent.KEYCODE_DPAD_CENTER || key == KeyEvent.KEYCODE_ENTER, menu = key == KeyEvent.KEYCODE_MENU, help = key == KeyEvent.KEYCODE_HELP;
            if (x == 0 && y == 0 && wheel == 0 && zoom == 0 && !centre && !menu && !help) return false;
            if (busy || !first && (x == 0 && y == 0 || !drawn)) return true; // a held arrow goes on when its last step is on the screen
            if (!loaded) {
                later.add(() -> key(key, first));
                return true;
            }
            drawn = false;
            if (player == null) sounds.play(x + y + wheel < 0 ? Sounds.Tone.UP : x + y + wheel > 0 ? Sounds.Tone.DOWN : menu && !choice.isOpen() ? Sounds.Tone.MENU : menu || help ? Sounds.Tone.BACK : Sounds.Tone.SELECT);
            if (player != null) {
                if (menu || help) {
                    endPlayer();
                    endShow();
                    if (help) askDelete();
                } else if (centre) player.toggle();
                else if (x != 0) player.jump(x);
                else if (wheel != 0) player.step(wheel);
                else if (y != 0) player.louder(-y);
            } else if (choice.isOpen()) {
                if (menu || help) choice.close();
                else if (centre) choice.press();
                else if (y + wheel != 0) choice.walk(y + wheel);
                else if (x != 0) choice.turn(x);
            } else if (running) endShow();
            else if (turning) {
                if (centre) rotate(now());
                else if (x + wheel != 0) step(x + wheel);
                else if (menu || help) turning = false;
            } else if (all.isEmpty()) {
                if (menu) menu();
            } else if (larger > 1 && (centre || menu)) show(open);
            else if (marked != null && (menu || help)) marksDone();
            else if (marked != null && centre) {
                if (!marked.remove(now())) mark(now());
            } else if (menu) menu();
            else if (help) askDelete();
            else if (open >= 0) wholeKey(x, y, wheel, zoom, centre);
            else indexKey(x, y, wheel, zoom, centre);
            invalidate();
            return true;
        }

        private void mark(Shot s) {
            if (!keeping && s.kept) say("This image is protected");
            else marked.add(s);
        }

        private void wholeKey(int x, int y, int wheel, int zoom, boolean centre) {
            boolean movie = now().movie;
            if (centre && movie) play(null);
            else if (zoom < 0 && larger == 1) show(-1);
            else if (zoom != 0 && !movie) {
                if (larger == 1) middleX = middleY = 500;
                larger = zoom > 0 ? Math.min(8, larger * 2) : larger / 2;
                part = null;
            } else if (wheel != 0 || larger == 1 && x != 0) step(wheel + x);
            else if (larger > 1) {
                int half = 500 / larger;
                middleX = Math.max(half, Math.min(1000 - half, middleX + x * half));
                middleY = Math.max(half, Math.min(1000 - half, middleY + y * half));
            } else if (y < 0) {
                set.shown.go((set.shown.at() + 1) % set.shown.size());
                set.save();
            }
        }

        private void indexKey(int x, int y, int wheel, int zoom, boolean centre) {
            int row = rowOf(chosen), to = row + y;
            if (centre && bar) bar = false;
            else if (centre || zoom > 0 && set.across.at() == 0) show(chosen);
            else if (zoom != 0) {
                set.across.go(set.across.at() - zoom);
                set.save();
                cells.evictAll();
                arrange();
            } else if (bar && x == 0) chosen = nextDay(y + wheel);
            else if (bar) bar = x < 0;
            else if (x < 0 && chosen == rows[row]) bar = true;
            else if (y == 0) chosen = Math.max(0, Math.min(last(), chosen + x + wheel));
            else if (to >= 0 && to < rows.length - 1) chosen = Math.min(rows[to] + chosen - rows[row], rows[to + 1] - 1);
            if (open < 0) reveal();
        }

        /** The first photo of the next day, or of this one or the one before it. */
        private int nextDay(int by) {
            int i = chosen;
            if (by > 0) while (i < all.size() && all.get(i).day().equals(now().day())) i++;
            else if (i > 0) for (i--; i > 0 && all.get(i).day().equals(all.get(i - 1).day()); ) i--;
            return i < all.size() ? i : chosen;
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            if (busy || !loaded || all.isEmpty() || e.getAction() == MotionEvent.ACTION_DOWN && running) {
                endShow();
                return false;
            }
            if (speed == null) speed = VelocityTracker.obtain();
            speed.addMovement(e);
            float x = e.getX() - downX, y = e.getY() - downY;
            boolean still = turning || larger > 1; // no other photo by finger
            switch (e.getAction()) {
                case MotionEvent.ACTION_DOWN:
                    fling.forceFinished(true);
                    downX = e.getX();
                    downY = e.getY();
                    began = scroll;
                    moved = false;
                    break;
                case MotionEvent.ACTION_MOVE:
                    moved |= Math.abs(open < 0 ? y : x) > 12;
                    if (!moved || still) break;
                    if (open < 0) scroll = Math.max(0, Math.min(longest(), began - (int) y));
                    else dragged = (int) x;
                    invalidate();
                    break;
                case MotionEvent.ACTION_UP:
                    speed.computeCurrentVelocity(1000);
                    if (open >= 0) {
                        if (moved && !still) step(Math.abs(x) < 60 ? 0 : x < 0 ? 1 : -1);
                        else if (moved) break;
                        else if (turning) rotate(now());
                        else if (now().movie && Math.hypot(downX - getWidth() / 2f, downY - getHeight() / 2f) < 50) play(null);
                        else show(larger > 1 ? open : -1);
                    } else if (moved) {
                        fling.fling(0, scroll, 0, (int) -speed.getYVelocity(), 0, 0, 0, longest());
                        invalidate();
                    } else {
                        int row = ((int) e.getY() + scroll) / cellHeight(), column = ((int) e.getX() - BAR) / cellWidth();
                        if (e.getX() < BAR || row >= rows.length - 1 || rows[row] + column >= rows[row + 1]) break;
                        chosen = rows[row] + column;
                        bar = false;
                        if (marked == null) show(chosen);
                        else if (!marked.remove(now())) mark(now());
                        invalidate();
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
