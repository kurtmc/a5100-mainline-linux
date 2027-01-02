package local.a5100.camera;

import android.Manifest;
import android.app.Activity;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.ImageFormat;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureFailure;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.CaptureResult;
import android.hardware.camera2.TotalCaptureResult;
import android.media.ExifInterface;
import android.media.Image;
import android.media.ImageReader;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.provider.MediaStore;
import android.util.Log;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.ImageView;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * The camera. Live view has the size that the camera service delivers, so nothing has to scale it. The buttons do what they do in Sony's software:
 *   shutter    half: focus and keep the exposure, in AF-C and in AF-A with a moving subject follow it. All the way: take the photo. In DMF the wheel corrects the focus while the button is half pressed
 *   wheel      the main value of the mode: aperture, time, or in P another pair of both. With a dial open, its value
 *   up         what is shown (DISP)
 *   the other sides of the wheel, its centre and ?: what the photographer chose in the menu, see Keys.java. In a dial, up and down go to the next one. ? closes whatever is open
 *   centre     while the arrows move the zone or the spot, the wheel makes the spot larger. With Center Lock-on AF: the camera follows what is in the middle, or no longer
 *   Menu       all settings, and one step back in it
 *   movie      starts a movie and ends it. Photos, the menu, the magnifier and playback have to wait meanwhile
 * In the dial of the white balance the centre button opens the field for its fine tuning (WhiteField).
 */
public class CameraActivity extends Activity implements SurfaceHolder.Callback, Movie.Owner {
    static final String TAG = "a5100";
    static final int LIVE_WIDTH = 640, LIVE_HEIGHT = 360, FREE_WIDTH = 540, PHOTO_WIDTH = 6000, PHOTO_HEIGHT = 4000;
    private static final String RAW_FILES = "/dev/a5100/raw"; // mainline/android/camera/shared.h
    private static final String REVIEW = "/dev/a5100/review"; // as above, 540 x 360 points

    static { // raw pictures that this app did not come to save when it was ended. They lie in memory
        File[] left = new File(RAW_FILES).listFiles();
        if (left != null) for (File f : left) f.delete();
    }

    private static final int FAST_IN = 202, FAST_OUT = 203; // the zoom lever pushed all the way, see keys-zoom.kl
    private static final long LATE = 200, SAVE_AFTER = 3000, PICTURE = 40; // ms. PICTURE: from one of live view to the next
    private static final int HELD_LONG = 10; // repeats, 20 of them come in a second
    private static final int HEAD = 1 << 17; // bytes. What a photo says about itself is at its beginning, with the small picture
    private static final int PLAYBACK = 2, SOUND = 3; // for Android's answers about them
    private static final int CORRECTION = 20; // thousandths of a dioptre for each click of the wheel in DMF. At 50 mm and f/5.6 the depth of field is 45 to each side

    private final HandlerThread thread = new HandlerThread("camera");
    private Handler background, main;
    private Settings settings;
    private SurfaceView live;
    private Views.Column column;
    private Views.Strip strip;
    private Views.Dial dial;
    private Views.Marks marks;
    private WhiteField field;
    private Menu menu;
    private Scales scales;
    private Movie movie;
    private static String id;
    private static CameraCharacteristics can; // the same as long as Android runs
    private CameraDevice camera;
    private CameraCaptureSession session;
    private Order preview, still; // live view, and a photo
    private ImageReader photos;
    private Uri lastPhoto;
    private boolean surfaceReady, resumed, opening, looks; // opening: the camera is asked for. looks: live view is asked for

    // What is going on
    private final Runnable allAgain = () -> look(1);
    private boolean looking; // at a part of the picture, until a button ends it
    private boolean follows; // AF-A: the subject has moved while the button is half pressed
    private boolean through; // the shutter button was pressed all the way since it was half pressed
    private boolean halfPressed, pressed, letGo, again, asked, moving; // asked: the camera has not yet answered to a new wish for the focus. letGo: the button is up again, but the camera has not yet taken the photo, and needs the focus for it. again: and then it was half pressed once more. moving: the arrows move the focus area
    private int focusState, photoAperture;
    private int focusWindows; // the parts of the focus area that are sharp
    private int[] faces = {0}; // see faces() in service.cc
    private int[] locked = {0, 0, 0, 0}; // see Settings.LOCKED
    private int found; // where the lens was before a correction by hand, thousandths of a dioptre
    private int countdown;
    private static final int MOST_PHOTOS = 6; // as LIVE_PHOTOS in mainline/android/camera/shared.h
    private static final int EARLY = 3; // so many presses of the shutter button are remembered while the camera takes a photo
    private static final int FORGOTTEN = 1000; // ms. An older press in a quick row is no photo any more, if it had to wait for the files of others: nobody expects one then
    private final ArrayDeque<Drive.Photo> waiting = new ArrayDeque<>(); // photos to come
    private int sent, taken, unsaved; // since the camera was opened: photos that it was asked for, those that need the sensor no more, and those without a finished file
    private boolean going, leaving; // going: photos follow each other. leaving: the camera gets closed when all photos are saved
    private int single; // Single Bracket: the next photo's place in the series
    private Setting lastDial;
    private boolean held; // the exposure stays as it is (AEL)
    private final Recognition recognition = new Recognition();
    private int holder = -1; // the button that does this as long as it is pressed
    private int autofocus = Settings.FOCUS_ONCE; // where AF/MF Ctrl Toggle goes back to
    private float lensAt; // dioptres
    private final Wheel wheel = new Wheel();
    private Status status;
    private View dark; // over everything while the app sleeps
    private final Runnable sleep = this::sleep, save = () -> settings.save();
    private ImageView reviewed;
    private int reviews; // how often it was shown. A test on a busy computer can look too late to see it
    private long reviewBegan;
    private int shown, quiet; // shown: Settings.SHOWN. quiet: so many of the next photos that are saved were on the screen already
    private static final int LOST = 1000; // ms after which nothing will ask for a photo that the button has taken, so that we do
    private int halfPress, focusPress, soonPress; // presses of the shutter button: the one that holds it half way down, the one that the camera focuses for, and the one that belongs to "soon"
    private int seen, toldArmed; // when the last button or finger was handled that was not the shutter button, and what the camera was told about it
    private final int[] ordered = new int[16]; // the last presses that a photo was asked for
    private int orders;
    private int[] direct = {}; // see Settings.PRESSED, in their order
    private boolean byCamera; // the camera itself takes the photos after the first one, as long as the button is down
    private long sharpSince;
    private final Runnable endReview = this::endReview;
    private boolean soon; // the shutter button was pressed before the camera was ready: the photo comes as soon as it is
    private boolean waking; // by a button that is still pressed, or a finger. It does nothing else
    private Keys.Where pressedIn; // what was open when the button went down
    private final Runnable telling = this::tellNow;
    private boolean toTell;
    private long told; // when the camera heard of the settings last
    private boolean lives; // live view has begun
    private Meter meter;
    private Sounds sounds;
    private boolean sharp; // the camera has found the focus, and keeps it
    private boolean refused; // what the button that was just pressed should have done
    private FrameLayout all;
    private PhotosActivity.Photos playback; // lies over live view. Once it was open it stays, with its list and its pictures
    private Bitmap lastSmall; // the small picture out of the file of lastPhoto

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        main = new Handler(getMainLooper());
        thread.start();
        background = new Handler(thread.getLooper());
        getWindow().addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON); // the app goes to sleep by itself: sleep()
        hideBars();
        if (allowed()) prepare();
        else requestPermissions(new String[] {Manifest.permission.CAMERA}, 1);
    }

    /** What the camera can do decides what is on the screen, so this waits for the camera service. Without the permission Android leaves out some of it. */
    private void prepare() {
        if (isDestroyed() || settings != null) return;
        try {
            if (learn(this) != null) {
                open();
                settings = new Settings(this, can);
            }
        } catch (CameraAccessException | RuntimeException e) {
            Log.w(TAG, "the camera service is not ready", e);
        }
        if (settings == null) {
            main.postDelayed(this::prepare, 1500);
            return;
        }
        sounds = Sounds.of(this);
        live = new SurfaceView(this) {
            @Override
            protected void dispatchDraw(Canvas c) {} // would make a hole for the picture. There is one already: nothing below this draws, and Android empties a window with holes before
        };
        live.getHolder().setFixedSize(LIVE_WIDTH, LIVE_HEIGHT);
        live.getHolder().addCallback(this);
        column = new Views.Column(this, settings, this::pick, this::touchShutter, this::playback);
        strip = new Views.Strip(this, settings, this::pick);
        dial = new Views.Dial(this, this::changed);
        marks = new Views.Marks(this, settings);
        field = new WhiteField(this, settings, this::changed);
        scales = new Scales(this);
        status = new Status(this, settings, main, background);
        reviewed = new ImageView(this);
        reviewed.setBackgroundColor(Color.BLACK);
        reviewed.setVisibility(View.INVISIBLE);
        dark = new View(this);
        dark.setBackgroundColor(Color.BLACK);
        dark.setVisibility(View.INVISIBLE);
        menu = new Menu(this, settings, this::changed, this::refuse, Setup.lines(this, () -> own(Keys.MAGNIFIER, 0), this::playback, this::goHome, () -> reset(false), () -> reset(true)));
        movie = new Movie(this, this);
        movie.setOnClickListener(v -> film(false));
        marks.setOnTouchListener(this::touchPicture);
        lastDial = settings.iso;
        all = Meter.ON ? meter = new Meter(this) : new Layers(this);
        getWindow().setBackgroundDrawable(null); // live view covers all of it
        put(all, live, LIVE_WIDTH, LIVE_HEIGHT, 0, 0);
        put(all, marks, LIVE_WIDTH, LIVE_HEIGHT, 0, 0);
        put(all, status, Status.WIDTH, Status.HEIGHT, 0, Views.Strip.HEIGHT);
        put(all, scales, FREE_WIDTH, Scales.HEIGHT, 0, LIVE_HEIGHT - Scales.HEIGHT);
        put(all, strip, FREE_WIDTH, Views.Strip.HEIGHT, 0, 0);
        put(all, movie, Movie.WIDTH, Movie.HEIGHT, FREE_WIDTH - Movie.WIDTH, Views.Strip.HEIGHT);
        put(all, field, FREE_WIDTH, LIVE_HEIGHT - Views.Dial.HEIGHT, 0, 0);
        put(all, dial, FREE_WIDTH, Views.Dial.HEIGHT, 0, LIVE_HEIGHT - Views.Dial.HEIGHT);
        put(all, reviewed, FREE_WIDTH, LIVE_HEIGHT, 0, 0);
        put(all, menu, FREE_WIDTH, LIVE_HEIGHT, 0, 0);
        put(all, column, FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT, FREE_WIDTH, 0);
        put(all, dark, FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT, 0, 0);
        dial.open(null);
        menu.open(false);
        setContentView(all);
        show();
        if (resumed) {
            settings.volume.set(sounds.volume());
            awake();
            status.start();
        }
    }

    /** Asks once what the camera can do. */
    private static synchronized CameraCharacteristics learn(Context c) throws CameraAccessException {
        if (can != null || c.checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) return can;
        CameraManager manager = c.getSystemService(CameraManager.class);
        String[] ids = manager.getCameraIdList();
        if (ids.length > 0) can = manager.getCameraCharacteristics(id = ids[0]);
        return can;
    }

    /** While somebody looks at the home screen, another thread makes the parts of this screen once and paints them where nobody sees it. So Android has their classes, letters and settings in the memory when the camera is opened. */
    static void warm(Context c) {
        try {
            if (can != null || learn(c) == null) return;
            Settings s = new Settings(c, can);
            Sounds.of(c);
            Canvas nowhere = new Canvas(Bitmap.createBitmap(LIVE_WIDTH, LIVE_HEIGHT, Bitmap.Config.ARGB_8888));
            Views.Dial values = new Views.Dial(c, null);
            values.open(s.iso);
            for (View v : new View[] {new Views.Column(c, s, null, null, null), new Views.Strip(c, s, null), values, new Views.Marks(c, s), new Scales(c), new Menu(c, s, null, null, new ArrayList<>())}) {
                v.layout(0, 0, LIVE_WIDTH, LIVE_HEIGHT);
                v.draw(nowhere);
            }
        } catch (CameraAccessException | RuntimeException e) {
            Log.w(TAG, "the camera's screen is made later", e);
        }
    }

    private static void put(FrameLayout all, View v, int width, int height, int x, int y) {
        FrameLayout.LayoutParams p = new FrameLayout.LayoutParams(width, height, Gravity.LEFT | Gravity.TOP);
        p.leftMargin = x;
        p.topMargin = y;
        all.addView(v, p);
    }

    private boolean allowed() {
        return checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED;
    }

    @SuppressWarnings("deprecation") // shorter than the new way, and Android 13 still does it
    private void hideBars() {
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
    }

    @Override
    public void onWindowFocusChanged(boolean focus) {
        if (focus) hideBars();
        arm();
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        if (playing()) playback.load();
        if (settings != null) {
            settings.volume.set(sounds.volume()); // it is also changed elsewhere
            awake();
            if (!playing()) status.start();
        }
        start();
    }

    /** Somebody wants to take photos: the shutter button on another screen, or the app's icon. */
    @Override
    protected void onNewIntent(Intent i) {
        if (playing()) endPlayback();
    }

    @Override
    protected void onPause() {
        resumed = false;
        main.removeCallbacks(sleep);
        main.removeCallbacks(save);
        if (settings != null) {
            settings.save();
            status.stop();
            endReview();
            dark.setVisibility(View.INVISIBLE);
        }
        stop();
        super.onPause();
    }

    @Override
    protected void onStop() {
        if (playing()) playback.stop();
        super.onStop();
    }

    @Override
    protected void onDestroy() {
        if (playback != null) playback.close();
        if (!leaving) thread.quitSafely();
        super.onDestroy();
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
        if (code == PLAYBACK) {
            if (playing()) playback.load();
            return;
        }
        if (code == SOUND) {
            if (results.length > 0) settings.asked(); // it is empty when the question went away without an answer
            return;
        }
        if (!allowed()) finish();
        else if (settings == null) prepare();
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {}

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        surfaceReady = width == LIVE_WIDTH && height == LIVE_HEIGHT;
        start();
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        surfaceReady = false;
        if (camera != null) stop(); // else nothing goes on, and a press of the shutter button waits for the camera: renew()
    }

    // The camera

    /** Opens the camera once everything it needs is there. */
    private void start() {
        if (!resumed || !surfaceReady || opening || leaving || looks || session != null || playing()) return;
        if (camera == null) open();
        else look();
    }

    /** Android takes its time to open the camera. Another thread waits for it, while this one makes the screen. */
    private void open() {
        if (opening || camera != null) return;
        opening = true;
        background.post(this::openNow);
    }

    private void openNow() {
        try {
            if (photos == null) {
                photos = ImageReader.newInstance(PHOTO_WIDTH, PHOTO_HEIGHT, ImageFormat.JPEG, 2);
                photos.setOnImageAvailableListener(this::save, background);
            }
            getSystemService(CameraManager.class).openCamera(id, new CameraDevice.StateCallback() {
                @Override
                public void onOpened(CameraDevice device) {
                    opening = false;
                    camera = device;
                    if (resumed) start();
                    else stop();
                }

                @Override
                public void onDisconnected(CameraDevice device) {
                    opening = false;
                    camera = device;
                    again();
                }

                @Override
                public void onError(CameraDevice device, int error) {
                    opening = false;
                    camera = device;
                    again();
                    column.say("camera error " + error);
                }
            }, main);
        } catch (CameraAccessException | RuntimeException e) {
            Log.e(TAG, "cannot open the camera", e);
            main.post(() -> {
                opening = false;
                if (column != null) column.say("no camera");
                main.postDelayed(this::start, 1500); // the camera service may still be starting
            });
        }
    }

    /** The camera service has ended. It comes back by itself. */
    private void again() {
        stop();
        shut();
        main.postDelayed(this::start, 1500);
    }

    /** Nothing goes on any more that somebody has begun with a button. */
    private void calm() {
        waiting.clear();
        main.removeCallbacks(telling);
        toTell = false;
        halfPressed = pressed = letGo = again = asked = held = going = soon = false;
        countdown = single = 0;
        if (marks != null) marks.seconds(0);
        if (sounds != null) sounds.stop(Sounds.Tone.LAST_SECONDS);
        if (column != null) column.hold(false);
    }

    private void stop() {
        film(false);
        claim();
        calm();
        leaving = session != null && unsaved > 0;
        if (!leaving) {
            shut();
            return;
        }
        if (!rest()) shut();
    }

    private void shut() {
        session = null;
        lives = looks = false;
        preview = still = null;
        if (camera != null && !background.post(camera::close)) camera.close(); // nobody has to wait for it. The next time it is opened comes behind this
        camera = null;
        leaving = false;
        sent = taken = unsaved = 0;
        Arrays.fill(ordered, 0);
        direct = new int[0];
        quiet = 0;
        if (column != null) column.busy(0);
        if (isDestroyed()) thread.quitSafely();
    }

    @SuppressWarnings("deprecation") // as above
    private void look() {
        looks = true;
        CameraDevice device = camera;
        try {
            device.createCaptureSession(Arrays.asList(live.getHolder().getSurface(), photos.getSurface()), new CameraCaptureSession.StateCallback() {
                @Override
                public void onConfigured(CameraCaptureSession s) {
                    if (camera != device) return;
                    looks = false;
                    try {
                        preview = new Order(device.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW), live.getHolder().getSurface());
                        session = s;
                        tellNow();
                        ready();
                        main.post(CameraActivity.this::prepareStill);
                        main.postDelayed(CameraActivity.this::listPhotos, 5000);
                    } catch (CameraAccessException | IllegalStateException e) {
                        Log.e(TAG, "no live view", e);
                    }
                }

                @Override
                public void onConfigureFailed(CameraCaptureSession s) {
                    renew(device);
                }
            }, main);
        } catch (CameraAccessException | IllegalStateException e) {
            Log.e(TAG, "no live view", e);
            renew(device);
        }
    }

    /** What does not depend on the photo is done before somebody presses the button. */
    private void prepareStill() {
        if (session == null) return;
        try {
            orderStill(new Drive.Photo());
        } catch (CameraAccessException | IllegalStateException e) {
            Log.w(TAG, "the camera is gone", e);
        }
    }

    private CaptureRequest orderStill(Drive.Photo photo) throws CameraAccessException {
        if (still == null) still = new Order(camera.createCaptureRequest(CameraDevice.TEMPLATE_STILL_CAPTURE), photos.getSurface());
        photo.into(still, settings);
        return still.build();
    }

    /** The camera does not take live view's surface. If the camera service has ended before, the surface still belongs to the dead one, and never gets free. A new one calls start() by itself. */
    private void renew(CameraDevice device) {
        if (camera != device) return;
        column.say("no live view");
        shut(); // no photo is lost: without live view none was asked for, and a file that is being saved needs no camera
        main.postDelayed(() -> {
            if (!resumed || camera != null || opening) return;
            live.setVisibility(View.GONE);
            column.say("");
            main.post(() -> live.setVisibility(View.VISIBLE));
        }, 1500);
    }

    /** Live view follows the settings from now on. The camera hears it after the screen was drawn, because Android takes some ms for it, and only once for each of its pictures, however fast the wheel turns. */
    private void tell() {
        if (toTell || session == null || leaving) return;
        toTell = true;
        main.postDelayed(telling, Math.max(0, told + PICTURE - SystemClock.uptimeMillis()));
    }

    private void tellNow() {
        toTell = false;
        if (session == null || leaving || isDark() || playing()) return;
        told = SystemClock.uptimeMillis();
        fill();
        try {
            session.setRepeatingRequest(preview.build(), new Watch(), main);
        } catch (CameraAccessException | IllegalStateException | IllegalArgumentException e) {
            Log.e(TAG, "the camera does not take these settings", e);
        }
    }

    private void fill() {
        settings.into(preview, 0);
        boolean same = going && Drive.isBracket(settings); // the photos of a bracket only differ by what it changes
        int half = settings.lockHalf.value();
        boolean holds = half == Settings.HALF_ON || half == Settings.HALF_AUTO && settings.focus.value() != Settings.FOCUS_FOLLOW;
        preview.set(CaptureRequest.CONTROL_AE_LOCK, held || same || halfPressed && holds && (half == Settings.HALF_ON || !follows));
        preview.set(Settings.BUTTON, new int[] {toldArmed = armed(), holds ? 1 : 0, seen});
        preview.set(CaptureRequest.CONTROL_AWB_LOCK, same);
        if (held && settings.lock.value() != 0) preview.set(Settings.FOCUS_ON, 0); // the focus stays, in AF-C too
    }

    /** What the shutter button may do by itself: the camera hears it long before we do. Only what we would do as well, so nothing if something else is in front of the picture. */
    private int armed() {
        Keys.Where where = where(); // a dial only closes, its value counts already
        if (!resumed || !hasWindowFocus() || where != Keys.Where.PICTURE && where != Keys.Where.DIAL || isDark() || playing() || movie.running()) return 0;
        boolean focuses = settings.canFocus && settings.focus.value() != Settings.FOCUS_BY_HAND && !(held && settings.lock.value() != 0);
        int drive = settings.drive.value();
        return (focuses ? Settings.ARM_FOCUS : 0) | (drive == Drive.ONE || drive == Drive.MANY ? Settings.ARM_PHOTO : 0) | (drive == Drive.MANY ? Settings.ARM_ROW : 0) | (settings.review.value() > 0 ? Settings.ARM_REVIEW : 0);
    }

    /** Something may have changed what the shutter button may do. */
    private void arm() {
        if (preview != null && (toldArmed != 0 || armed() != 0)) tell();
    }

    /** A button or a finger did something, and what it changed is changed. Before the camera knows that, the shutter button does nothing by itself. */
    private void handled(long when) {
        seen = (int) when;
        arm();
    }

    /** Whether the camera program takes this for its shutter button, too. All else counts as another button there. */
    private static boolean isShutter(KeyEvent e) {
        return pressOf(e) != 0 && e.getDevice() != null && "keys-gpio".equals(e.getDevice().getName());
    }

    /** The press of the shutter button that this event belongs to, or 0. The camera program knows it by the same number. It may come from a device that is gone by now. */
    private static int pressOf(KeyEvent e) {
        return e.getKeyCode() == KeyEvent.KEYCODE_FOCUS || e.getKeyCode() == KeyEvent.KEYCODE_CAMERA ? (int) e.getDownTime() : 0;
    }

    private void trigger(int what) {
        trigger(what, 0);
    }

    private void trigger(int what, int press) {
        if (session == null || !settings.canFocus || settings.focus.value() == Settings.FOCUS_BY_HAND) return;
        if (toTell) fill(); // live view hears of it afterwards: the photo is in a hurry
        try {
            preview.set(CaptureRequest.CONTROL_AF_TRIGGER, what);
            preview.set(Settings.PRESS, press);
            session.capture(preview.build(), new Watch(), main);
            if (what == CaptureRequest.CONTROL_AF_TRIGGER_START) sounds.wake(); // after the camera has heard it
            asked = true;
        } catch (CameraAccessException | IllegalStateException e) {
            Log.e(TAG, "no focus", e);
        }
        preview.set(CaptureRequest.CONTROL_AF_TRIGGER, CaptureRequest.CONTROL_AF_TRIGGER_IDLE);
    }

    /** Shows what the camera does. */
    private class Watch extends CameraCaptureSession.CaptureCallback {
        @Override
        public void onCaptureCompleted(CameraCaptureSession s, CaptureRequest request, TotalCaptureResult result) {
            if (session != s) return;
            Integer focus = result.get(CaptureResult.CONTROL_AF_STATE);
            boolean found = focus != null && focus == CaptureResult.CONTROL_AF_STATE_FOCUSED_LOCKED; // first of all: after a quick press this may be the picture that ends the focus
            if (found && !sharp) sharpSince = SystemClock.uptimeMillis();
            if (found && !sharp && !follows && settings.focus.value() != Settings.FOCUS_FOLLOW) sounds.play(Sounds.Tone.FOCUS);
            sharp = found;
            int[] photo = result.get(Settings.TAKEN), presses = result.get(Settings.PRESSED);
            if (presses != null) pressed(presses);
            Integer picture = result.get(Settings.SHOWN);
            if (picture != null && picture != shown) {
                if (lives) early();
                shown = picture;
            }
            if (photo != null && photo[0] > taken) {
                taken = photo[0];
                proceed();
            }
            lives = true;
            if (request.get(CaptureRequest.CONTROL_AF_TRIGGER) != CaptureRequest.CONTROL_AF_TRIGGER_IDLE) asked = false;
            else if (!asked) { // else this picture is from before the camera heard about the focus
                int before = focusState;
                focusState = focus == null ? 0 : focus;
                if (halfPressed && !follows && focusState == CaptureResult.CONTROL_AF_STATE_ACTIVE_SCAN && before != focusState) {
                    follows = true;
                    tell();
                }
            }
            Integer windows = result.get(Settings.FOCUS_WINDOWS);
            if (windows != null) focusWindows = windows;
            int[] seen = result.get(Settings.FACES);
            if (seen != null && !Arrays.equals(seen, faces)) marks.faces(faces = seen);
            seen = result.get(Settings.LOCKED);
            if (seen != null && !Arrays.equals(seen, locked)) follow(seen);
            Float lens = result.get(CaptureResult.LENS_FOCUS_DISTANCE), mm = result.get(Settings.FOCAL);
            if (mm != null && settings.canZoom) status.focal(Math.round(mm));
            Integer flash = result.get(Settings.FLASH_READY);
            if (flash != null) status.flash(settings.flashSign(flash));
            if (lens != null) lensAt = lens;
            frame();
            field.taken(result);
            if (result.getFrameNumber() % 5 != 0) return;
            if (settings.mode.value() == Settings.AUTO && unsaved == 0 && focusState != CaptureResult.CONTROL_AF_STATE_ACTIVE_SCAN && recognition.look(result, settings)) {
                show();
                tell();
            }
            Long time = result.get(Settings.PHOTO_TIME);
            Integer iso = result.get(Settings.PHOTO_ISO), off = result.get(Settings.OFF);
            Float aperture = result.get(Settings.PHOTO_APERTURE);
            if (time == null || time <= 0 || iso == null || off == null || aperture == null) return;
            photoAperture = Math.round(aperture * 100);
            boolean metered = settings.mode.value() == Settings.M && settings.iso.value() != 0; // the camera only says how far off it is
            String shown = !metered && settings.counts(settings.brighter) ? settings.brighter.name() : Math.abs(off) > 6 ? (off < 0 ? "\u22122.0" : "+2.0") + "!" : Settings.thirds(off);
            column.show(Settings.timeName(time), "F" + Settings.apertureName(aperture), metered ? "M.M. " + shown : shown, settings.counts(settings.iso) && settings.iso.value() != 0 ? "ISO " + settings.iso.name() : "ISO " + Settings.isoName(iso));
            if (settings.info.value() == Settings.GRAPHIC) scales.show(Settings.timeAt(time), Settings.apertureAt(aperture));
            if (settings.info.value() == Settings.HISTOGRAM && result.getFrameNumber() % 10 == 0) marks.bars(result.get(Settings.BARS));
        }
    }

    /** Center Lock-on AF: where the subject is now. */
    private void follow(int[] now) {
        if (locked[0] != 0 && now[0] == 0 && settings.subject == locked[0]) { // the camera has lost it
            settings.subject = 0;
            tell();
        }
        marks.locked(locked = now);
    }

    /** Center Lock-on AF begins with what is at this place, in thousandths of live view, or ends. */
    private void track(boolean on, int x, int y) {
        if (on) settings.track(x, y);
        else settings.subject = 0;
        tell();
    }

    private void frame() {
        boolean chosen = settings.counts(settings.area) && settings.area.value() != FocusArea.WIDE;
        marks.frame(moving ? Views.Marks.MOVED : settings.correcting ? Views.Marks.IDLE : focusState == CaptureResult.CONTROL_AF_STATE_FOCUSED_LOCKED || halfPressed && focusState == CaptureResult.CONTROL_AF_STATE_PASSIVE_FOCUSED ? Views.Marks.SHARP
                : focusState == CaptureResult.CONTROL_AF_STATE_NOT_FOCUSED_LOCKED ? Views.Marks.NOT_FOUND : chosen ? Views.Marks.IDLE : 0, focusWindows);
    }

    /** "dumpsys activity local.a5100.camera/.CameraActivity" says what is open and what is set. For tests. */
    @Override
    public void dump(String prefix, java.io.FileDescriptor file, java.io.PrintWriter out, String[] words) {
        if (settings == null) return;
        Keys.Where where = where();
        out.println("a5100 open: " + (playing() ? "PLAYBACK" : where) + (where == Keys.Where.DIAL ? " " + dial.of().key : where == Keys.Where.FN ? " " + strip.of().key : menu.isOpen() ? " " + menu.where() : ""));
        out.println("a5100 ready: " + (hasWindowFocus() && lives));
        out.println("a5100 held: " + held);
        out.println("a5100 unsaved: " + unsaved);
        out.println("a5100 dark: " + isDark());
        out.println("a5100 sound: " + sounds);
        out.println("a5100 half: " + halfPressed);
        out.println("a5100 reviewing: " + (reviewed.getVisibility() == View.VISIBLE));
        out.println("a5100 reviews: " + reviews);
        out.println("a5100 flashSign: " + status.flash());
        for (Setting s : settings.all) out.println("a5100 " + s.key + ": " + s.name());
        if (words.length == 0) return;
        for (Setting s : settings.all) out.println("settings " + s.key + " " + Arrays.toString(s.values())); // what they can be. Each file has its own
        for (Setting s : new Viewing(this).all) out.println("playback " + s.key + " " + Arrays.toString(s.values()));
    }

    // Taking photos

    /** Whether the button has taken the photo for this press already. */
    private boolean isTaken(int press) {
        for (int d : direct) if (press != 0 && d == press) return true;
        return false;
    }

    private boolean isOrdered(int press) {
        for (int o : ordered) if (o == press) return true;
        return false;
    }

    /** The presses with a photo that nobody has asked for. Usually the button is handled soon, and take() does it. If that did not happen, the photo is still there. */
    private void pressed(int[] presses) {
        direct = inOrder(presses);
        for (int press : direct) {
            if (isOrdered(press)) continue;
            boolean waits = false;
            for (Drive.Photo p : waiting) waits |= p.press == press;
            if (!waits && ((int) SystemClock.uptimeMillis() - press > LOST || isNext(press))) {
                Drive.Photo p = new Drive.Photo();
                p.press = press;
                waiting.addFirst(p);
                going = waits = true;
            }
            if (waits) next();
            if (session == null) return;
        }
    }

    /** The presses of this list, the first one first. Their places in it are those of the files. */
    private static int[] inOrder(int[] presses) {
        int[] all = new int[presses.length];
        int n = 0;
        for (int press : presses) {
            if (press == 0) continue;
            int i = n++;
            for (; i > 0 && all[i - 1] - press > 0; i--) all[i] = all[i - 1];
            all[i] = press;
        }
        return Arrays.copyOf(all, n);
    }

    /** Whether this is a photo of a row that the camera takes while the button is down (ARM_ROW): they count as the presses right after the real one. No key event will come for it. */
    private boolean isNext(int press) {
        return settings.drive.value() == Drive.MANY && isOrdered(press - 1);
    }

    /** Asks for all photos that the button has taken already: whatever comes now, they are there. */
    private void claim() {
        for (int press : direct) {
            if (session == null || leaving || isOrdered(press)) continue;
            Drive.Photo p = new Drive.Photo();
            p.press = press;
            order(p);
            waiting.removeIf(w -> w.press == press);
        }
    }

    /** So many photos are still to be taken, without the one that the camera works on. */
    private int ahead() {
        return waiting.size() + Math.max(0, sent - taken - 1);
    }

    /** The shutter button, all the way down. */
    private void take(int press) {
        if (press != 0 && isOrdered(press)) return;
        if (countdown > 0) { // a second press stops the self-timer
            countdown = 0;
            marks.seconds(0);
            sounds.stop(Sounds.Tone.LAST_SECONDS);
            return;
        }
        if (session == null && resumed) {
            soon = true;
            soonPress = press;
            return;
        }
        if (filming()) return;
        if (session == null || leaving || !isTaken(press) && (ahead() >= (settings.drive.value() == Drive.ONE ? EARLY : 1) || unsaved >= MOST_PHOTOS || isLate(press))) { // a photo that is only waiting for its file keeps nobody from taking the next one
            column.say("busy");
            return;
        }
        close();
        countdown = Drive.seconds(settings);
        if (countdown > 0) {
            count();
            return;
        }
        go(press); // the camera itself waits until it has found the focus
    }

    private boolean isLate(int press) {
        return settings.drive.value() == Drive.ONE && unsaved > 0 && press != 0 && (int) SystemClock.uptimeMillis() - press > FORGOTTEN;
    }

    /** The photographer does something else, or lets go of the half pressed button: of the presses that came before their time only one is still a photo. */
    private void fewer() {
        if (settings.drive.value() != Drive.ONE || waiting.size() < 2) return;
        while (waiting.size() > 1) waiting.removeLast();
        column.say("busy");
    }

    /** Takes the photos of the drive mode. */
    private void go(int press) {
        List<Drive.Photo> photos = Drive.photos(settings);
        photos.get(settings.drive.value() == Drive.BRACKET_ONE ? single : 0).press = press;
        if (settings.drive.value() == Drive.BRACKET_ONE) {
            waiting.add(photos.get(single));
            single = (single + 1) % photos.size();
        } else waiting.addAll(photos);
        going = true;
        if (Drive.isBracket(settings)) tell();
        next();
    }

    private void count() {
        if (countdown == 0) return;
        marks.seconds(countdown);
        if (countdown > 1) sounds.play(countdown == 2 ? Sounds.Tone.LAST_SECONDS : Sounds.Tone.SECOND);
        main.postDelayed(() -> {
            if (countdown == 0) return;
            if (--countdown > 0) {
                count();
                return;
            }
            marks.seconds(0);
            go(0);
        }, 1000);
    }

    /** The camera has taken a photo, or there will be none. It looks for the focus before the next one if the subject has moved or the button was half pressed again. */
    private void proceed() {
        if (again && taken >= sent) {
            again = halfPressed = false;
            half(true, halfPress);
        }
        if (going) next();
    }

    /** The next photo, if the camera has taken the last one. The file of that one is still being made, and as many wait as the camera has room for. */
    private void next() {
        if (!going || session == null || unsaved >= MOST_PHOTOS) return;
        for (Drive.Photo p : waiting) for (int press : direct) if (press == p.press && !isOrdered(press)) { // it was taken already, so it need not wait until the camera is free
            waiting.remove(p);
            order(p);
            next();
            return;
        }
        if (unsaved > 0 && taken < sent) return;
        while (!waiting.isEmpty() && isLate(waiting.peek().press)) waiting.poll();
        if (waiting.isEmpty() && settings.drive.value() == Drive.MANY && pressed && !byCamera) waiting.add(new Drive.Photo());
        if (waiting.isEmpty()) {
            going = false;
            if (Drive.isBracket(settings)) tell();
            if (letGo) half(false, 0);
            return;
        }
        if (toTell && Drive.isBracket(settings)) tellNow(); // its photos need the light held first. Others have all settings with them
        order(waiting.poll());
    }

    private void order(Drive.Photo photo) {
        if (photo.press != 0) ordered[orders++ % ordered.length] = photo.press;
        sent++;
        column.busy(++unsaved);
        column.say(settings.drive.value() == Drive.BRACKET_ONE ? (single == 0 ? Drive.photos(settings).size() : single) + "/" + Drive.photos(settings).size() : "");
        try {
            session.capture(orderStill(photo), new CameraCaptureSession.CaptureCallback() {
                @Override
                public void onCaptureFailed(CameraCaptureSession s, CaptureRequest request, CaptureFailure failure) {
                    column.say("no photo");
                    finished();
                }

                @Override
                public void onCaptureBufferLost(CameraCaptureSession s, CaptureRequest request, android.view.Surface target, long frame) {
                    column.say("no photo");
                    finished();
                }
            }, main);
        } catch (CameraAccessException | IllegalStateException e) {
            Log.e(TAG, "no photo", e);
            waiting.clear();
            finished();
        }
    }

    /** A photo was saved, or there will be none. */
    private void finished() {
        if (unsaved == 0) return; // it is from before the camera was closed
        column.busy(--unsaved);
        if (quiet > 0) quiet--;
        if (leaving && unsaved == 0) {
            shut();
            start();
        }
        proceed();
    }

    /** Writes the photo into Android's photo collection, where Google Photos finds it. Runs beside live view. If a raw picture was wanted, it is a file already, and the camera service says behind the JPEG data which one. */
    private void save(ImageReader reader) {
        File file = null;
        try (Image image = reader.acquireNextImage()) {
            if (image == null) return;
            ByteBuffer jpeg = image.getPlanes()[0].getBuffer();
            int end = jpeg.remaining() - 5;
            boolean noted = end > 0 && jpeg.get(end) == 'R' && jpeg.get(end + 1) == 'A' && jpeg.get(end + 2) == 'W';
            int raw = noted ? jpeg.get(end + 3) - '0' : 0;
            if (raw != 0) file = new File(RAW_FILES, jpeg.get(end + 4) - '0' + ".dng");
            jpeg.limit(jpeg.position() + (noted ? end : end + 5));
            byte[] head = new byte[Math.min(jpeg.remaining(), HEAD)];
            jpeg.duplicate().get(head);
            Names names = Names.next(this);
            long size = raw == Settings.RAW_ALONE ? 0 : jpeg.remaining();
            lastSmall = null;
            if (raw != Settings.RAW_ALONE) lastPhoto = keep(names, ".JPG", "image/jpeg", out -> {
                for (ByteBuffer rest = jpeg.duplicate(); rest.hasRemaining(); ) out.write(rest);
            });
            if (raw != 0) {
                try {
                    size += file.length();
                    Uri uri = keep(names, ".DNG", "image/x-adobe-dng", copy(file));
                    if (raw == Settings.RAW_ALONE) lastPhoto = uri;
                } catch (IOException | RuntimeException e) {
                    if (raw == Settings.RAW_ALONE) throw e;
                    Log.e(TAG, "only the JPEG file is saved", e);
                    column.say("RAW not saved");
                }
            }
            saved(head, jpeg, size, raw == Settings.RAW_ALONE);
        } catch (IOException | RuntimeException e) {
            Log.e(TAG, "not saved", e);
            column.say("not saved");
        } finally {
            if (file != null) file.delete(); // it lies in memory
        }
        main.post(this::finished);
    }

    /** Writes what is in a file, without a detour through Java's memory. */
    private interface Content {
        void to(FileChannel out) throws IOException;
    }

    private static Content copy(File file) {
        return out -> {
            try (FileInputStream in = new FileInputStream(file)) {
                for (long at = 0, all = file.length(), n; at < all; at += n) if ((n = in.getChannel().transferTo(at, all - at, out)) <= 0) throw new IOException("the raw picture ends early");
            }
        };
    }

    /** One file for the collection. Nobody sees it before it is complete, and nothing is left of it if that fails. */
    private Uri keep(Names names, String end, String type, Content what) throws IOException {
        ContentValues v = new ContentValues();
        v.put(MediaStore.Images.Media.DISPLAY_NAME, names.file + end);
        v.put(MediaStore.Images.Media.MIME_TYPE, type);
        v.put(MediaStore.Images.Media.RELATIVE_PATH, names.folder);
        v.put(MediaStore.Images.Media.IS_PENDING, 1);
        Uri uri = null;
        try {
            uri = Names.insert(getContentResolver(), MediaStore.Images.Media.EXTERNAL_CONTENT_URI, v);
            long size;
            try (ParcelFileDescriptor f = getContentResolver().openFileDescriptor(uri, "w"); FileOutputStream out = new FileOutputStream(f.getFileDescriptor())) {
                what.to(out.getChannel());
                size = out.getChannel().position();
            }
            ContentValues done = new ContentValues();
            done.put(MediaStore.Images.Media.IS_PENDING, 0);
            getContentResolver().update(uri, done, null, null);
            Log.i(TAG, "saved " + size + " bytes as " + uri);
            Names.flush(getContentResolver(), uri);
            return uri;
        } catch (IOException | RuntimeException e) {
            if (uri != null) getContentResolver().delete(uri, null, null);
            throw e;
        }
    }

    /** Shows it. If that fails, the photo stays: save() deletes only what is not complete. */
    private void saved(byte[] head, ByteBuffer jpeg, long size, boolean rawAlone) {
        try {
            Bitmap small = new ExifInterface(new ByteArrayInputStream(head)).getThumbnailBitmap(); // the photo's own, 240 points wide
            if (!rawAlone) lastSmall = small;
            column.last(small == null ? coarse(jpeg) : Bitmap.createScaledBitmap(small, 90, 90 * small.getHeight() / small.getWidth(), true));
            status.saved(size);
            if (small != null && settings.review.value() > 0) review(small);
        } catch (IOException | RuntimeException e) {
            Log.w(TAG, "saved, but it cannot be shown", e);
        }
    }

    /** Of a photo without a small picture all has to be read, which takes seconds. */
    private static Bitmap coarse(ByteBuffer jpeg) {
        byte[] b = new byte[jpeg.remaining()];
        jpeg.duplicate().get(b);
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inSampleSize = 64;
        return BitmapFactory.decodeByteArray(b, 0, b.length, o);
    }

    // Movies

    /** Says so, if a movie is being made. */
    private boolean filming() {
        if (movie.running()) column.say("recording");
        return movie.running();
    }

    private void film(boolean yes) {
        if (movie == null || movie.running() == yes) return;
        if (yes && (countdown > 0 || !waiting.isEmpty() || taken < sent)) column.say("photo first"); // while the file of a photo is being made, a movie only has fewer pictures
        else if (yes && session != null && settings.audio.value() != 0 && !settings.wasAsked() && checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED)
            requestPermissions(new String[] {Manifest.permission.RECORD_AUDIO}, SOUND); // once. Without the permission the next press makes a movie without sound
        else if (yes && session != null) {
            close();
            sounds.play(Sounds.Tone.MOVIE_STARTS);
            sounds.follow(false, settings.volume.value()); // the microphones would hear every other beep
            boolean began = movie.start(settings.movie.value(), settings.audio.value() != 0);
            column.say(began ? "" : "card full");
            if (!began) beepAgain();
        } else if (!yes) {
            movie.stop();
            column.say("");
            beepAgain();
            sounds.play(Sounds.Tone.MOVIE_ENDS);
        }
        settings.filming = movie.running();
        tell();
    }

    private void beepAgain() {
        sounds.follow(settings.signals.value() != 0, settings.volume.value());
    }

    @Override
    public void movieStopped(String why) {
        settings.filming = false;
        beepAgain();
        sounds.play(Sounds.Tone.MOVIE_ENDS);
        tell();
        column.say(why);
    }

    @Override
    public void movieSaved(Uri uri, Bitmap small) {
        lastPhoto = uri;
        lastSmall = null; // this one is smaller than what playback shows
        if (small != null) column.last(small);
    }

    /** Auto Review: the photo that was just saved, for some seconds or until a button. Only its small picture, 240 points wide: to read all of it takes seconds. If the camera had a picture for it before, it was shown then. */
    private void review(Bitmap b) {
        main.post(() -> {
            if (quiet == 0 && unsaved <= 1 && !halfPressed) showReview(b);
        });
    }

    /** The camera has a picture of the photo that it has just taken, long before the file is there. The button may still be pressed for this photo, and we may not have heard of that yet. */
    private void early() {
        int unknown = 0;
        for (int press : direct) if (!isOrdered(press)) unknown++;
        Bitmap b = Bitmap.createBitmap(540, 360, Bitmap.Config.ARGB_8888);
        try (FileInputStream in = new FileInputStream(REVIEW)) {
            b.copyPixelsFromBuffer(in.getChannel().map(FileChannel.MapMode.READ_ONLY, 0, b.getByteCount()));
        } catch (IOException | RuntimeException e) {
            Log.w(TAG, "nothing to look at yet", e);
            return;
        }
        quiet = unsaved + unknown;
        if ((!halfPressed || through || unknown > 0) && !(pressed && settings.drive.value() == Drive.MANY)) showReview(b);
    }

    private void showReview(Bitmap b) {
        if (!resumed || settings.review.value() == 0 || !waiting.isEmpty() || countdown > 0 || isDark() || playing() || where() != Keys.Where.PICTURE) return; // the photographer is already doing something else
        reviewed.setImageBitmap(b);
        reviewed.setVisibility(View.VISIBLE);
        reviews++;
        reviewBegan = SystemClock.uptimeMillis();
        main.removeCallbacks(endReview);
        main.postDelayed(endReview, settings.review.value() * 1000L);
    }

    private void endReview() {
        if (reviewed.getVisibility() != View.VISIBLE) return;
        main.removeCallbacks(endReview);
        reviewed.setVisibility(View.INVISIBLE);
        reviewed.setImageBitmap(null);
    }

    // Sleep (Pwr Save Start Time): nobody asks for pictures of live view, so the camera program rests, and the screen is black. The camera stays open, so that everything is back with the next picture

    /** A button or a finger did something. */
    @Override
    public void onUserInteraction() {
        if (settings != null && resumed) awake();
    }

    private void awake() {
        main.removeCallbacks(sleep);
        if (settings.powerSave.value() > 0) main.postDelayed(sleep, settings.powerSave.value() * 1000L);
        if (!isDark()) return;
        waking = true;
        dark.setVisibility(View.INVISIBLE);
        if (playing()) return;
        status.start();
        tellNow();
    }

    private void sleep() {
        if (playing() ? playback.goesOn() : session == null || unsaved > 0 || countdown > 0 || halfPressed || !waiting.isEmpty() || movie.running()) { // it works
            awake();
            return;
        }
        dark.setVisibility(View.VISIBLE);
        if (playing()) return;
        close();
        endReview();
        settings.save();
        status.stop();
        rest();
    }

    /** Nobody asks for pictures of live view. Returns false if the camera is gone. */
    private boolean rest() {
        if (session == null || preview == null) return true;
        try {
            session.stopRepeating();
            preview.set(Settings.BUTTON, new int[] {toldArmed = 0, 0, seen});
            session.capture(preview.build(), null, null); // the shutter button waits for us again
            return true;
        } catch (CameraAccessException | IllegalStateException e) {
            Log.w(TAG, "live view goes on", e);
            return false;
        }
    }

    private boolean isDark() {
        return dark != null && dark.getVisibility() == View.VISIBLE;
    }

    // Settings

    /** Some seconds after the last change, so that nothing is lost if the battery is taken out. */
    private void saveSoon() {
        main.removeCallbacks(save);
        main.postDelayed(save, SAVE_AFTER);
    }

    /** Another value was chosen. */
    private void changed() {
        settings.shift = 0;
        settings.preset();
        single = 0;
        settings.balance.follow();
        sounds.follow(settings.signals.value() != 0 && !settings.filming, settings.volume.value());
        settings.looks.follow();
        if (dial.of() == settings.distance) lookForAWhile();
        saveSoon();
        awake(); // the time for that may be what changed
        show();
        tell();
    }

    /** The wheel moves the focus: the magnifier comes, and goes again by itself. */
    private void lookForAWhile() {
        if (settings.assist.value() == 0 || looking || movie.running()) return;
        settings.closer = 2;
        moveCloser(0, 0);
        main.removeCallbacks(allAgain);
        if (settings.assistTime.value() > 0) main.postDelayed(allAgain, settings.assistTime.value() * 1000L);
    }

    /** DMF: the wheel moves the focus away from what the camera found. */
    private void correct(int by) {
        if (focusState == CaptureResult.CONTROL_AF_STATE_ACTIVE_SCAN) return;
        if (!settings.correcting) {
            settings.correcting = true;
            found = Math.round(lensAt * 1000);
            android.graphics.Rect sharp = settings.place.around(settings.area.value(), focusWindows);
            boolean face = focusWindows == FocusArea.ON_ONE && faces[0] > 0;
            settings.closerX = locked[0] != 0 ? locked[1] : face ? faces[3 * faces[0] - 2] : sharp.centerX();
            settings.closerY = locked[0] != 0 ? locked[2] : face ? faces[3 * faces[0] - 1] : sharp.centerY();
        }
        settings.focusBy = Math.max(-found, Math.min(settings.closest() - found, settings.focusBy + by * CORRECTION));
        lookForAWhile();
        column.say(Settings.distanceName(found + settings.focusBy));
        marks.invalidate();
        tell();
    }

    private boolean canCorrect() {
        return halfPressed && settings.canFocus && settings.focus.value() == Settings.FOCUS_DMF;
    }

    /** Live view shows a part of the picture, so many times larger. 1: all of it. */
    private void look(int closer) {
        main.removeCallbacks(allAgain);
        looking = false;
        if (settings.closer == closer) return;
        settings.closer = closer;
        if (closer > 1) moveCloser(0, 0);
        show();
        tell();
    }

    private void moveCloser(int dx, int dy) {
        int step = 200 / settings.closer, edge = 500 / settings.closer;
        settings.closerX = Math.max(edge, Math.min(1000 - edge, settings.closerX + dx * step));
        settings.closerY = Math.max(edge, Math.min(1000 - edge, settings.closerY + dy * step));
    }

    /** What the settings changed on the screen is drawn again, and only that. */
    private void show() {
        boolean plain = settings.info.value() == Settings.PLAIN, list = menu.isOpen();
        column.look();
        strip.look();
        marks.look();
        field.look();
        Layers.show(strip, !list && (!plain || strip.of() != null));
        Layers.show(status, !list && !plain && settings.closer <= 1); // the magnifier shows there where it is
        Layers.show(marks, !list); // under the menu they would only cost time
        Layers.show(scales, settings.info.value() == Settings.GRAPHIC && !list && dial.of() == null);
        Layers.show(column, !plain || list);
        frame();
    }

    /** It has a value, but the camera chooses it. */
    private void refuse(Setting s) {
        refused = true;
        sounds.play(Sounds.Tone.CANNOT);
        if (settings.looks.has(s) && settings.looks.on()) {
            column.say(settings.looks.why());
            return;
        }
        column.say(s == settings.scene ? "set mode SCN" : s == settings.timer ? "set timer" : s == settings.series || s == settings.step || s == settings.order || s == settings.whiteStep ? "set bracket" : s == settings.drive && s.isHeld() && settings.mode.value() != Settings.SCENE ? "not with HDR"
                : s == settings.time ? "set mode S" : s == settings.aperture ? "set mode A" : s == settings.distance ? "set focus MF" : s == settings.area ? "not in MF" : "not in " + settings.mode.name());
    }

    private void pick(Setting s) {
        field.close();
        menu.open(false);
        strip.open(false);
        look(1);
        moving = false;
        if (!settings.canSet(s)) {
            refuse(s);
            show();
            return;
        }
        column.say("");
        if (dial.of() == s) dial.open(null);
        else {
            dial.open(s);
            lastDial = s;
        }
        show();
    }

    /** Closes what is open. Returns whether there was something. */
    private boolean close() {
        boolean something = where() != Keys.Where.PICTURE;
        look(1);
        field.close();
        dial.open(null);
        strip.open(false);
        menu.open(false);
        moving = false;
        if (something) {
            column.say("");
            show();
        }
        return something;
    }

    /** The next setting that counts now, for up and down in a dial. */
    private void walkDial(int by) {
        int n = settings.all.size(), i = settings.all.indexOf(dial.of());
        do i = (i + by + n) % n; while (settings.all.get(i).group != Setting.CAMERA || !settings.counts(settings.all.get(i)));
        dial.open(settings.all.get(i));
        lastDial = dial.of();
    }

    private void areaChanged() {
        saveSoon();
        strip.look();
        marks.look();
        tell();
    }

    // Fingers

    private void touchShutter() {
        if (countdown == 0 && waiting.isEmpty()) half(true, 0);
        take(0);
        if (countdown == 0) half(false, 0);
    }

    /** A touch on the picture focuses there. */
    private boolean touchPicture(View v, MotionEvent e) {
        if (e.getAction() != MotionEvent.ACTION_DOWN || close() || settings.touch.value() == Settings.TOUCH_NOTHING) return true;
        boolean shutter = settings.touch.value() == Settings.TOUCH_SHUTTER;
        if (!settings.canFocus || settings.focus.value() == Settings.FOCUS_BY_HAND) {
            if (shutter) touchShutter();
            return true;
        }
        int x = Math.round(e.getX() * 1000 / LIVE_WIDTH), y = Math.round(e.getY() * 1000 / LIVE_HEIGHT);
        if (settings.locks()) {
            track(true, x, y);
            if (shutter) touchShutter();
            return true;
        }
        if (!FocusArea.isSpot(settings.area.value())) settings.area.set(FocusArea.SPOT_M);
        settings.place.put(settings.area.value(), x, y);
        areaChanged();
        show();
        if (shutter) touchShutter();
        else trigger(CaptureRequest.CONTROL_AF_TRIGGER_START);
        return true;
    }

    /** Playback opens over live view, which rests meanwhile and is back at once. Another screen of Android would take a second each way. */
    private void playback() {
        if (filming()) return;
        close();
        endReview();
        if (halfPressed) search(false, focusPress);
        claim();
        int lost = waiting.size();
        calm();
        rest();
        settings.save();
        status.stop();
        preparePlayback();
        PhotosActivity.askRights(this, PLAYBACK);
        playback.setVisibility(View.VISIBLE);
        playback.open(lastPhoto, lastSmall);
        if (lost > 0) android.widget.Toast.makeText(this, lost == 1 ? "1 photo was not taken" : lost + " photos were not taken", android.widget.Toast.LENGTH_SHORT).show();
    }

    /** Some time after the start, when nobody waits for anything, so that the list of photos is there when the button is pressed. */
    private void listPhotos() {
        if (playback != null || !resumed) return;
        preparePlayback();
        playback.prepare();
    }

    private void preparePlayback() {
        if (playback != null) return;
        playback = new PhotosActivity.Photos(this);
        playback.setVisibility(View.INVISIBLE);
        all.addView(playback, all.indexOfChild(dark), new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
    }

    private void endPlayback() {
        playback.stop();
        playback.setVisibility(View.INVISIBLE);
        settings.volume.set(sounds.volume()); // a movie may have become louder
        awake();
        status.start();
        show();
        tellNow();
        start();
    }

    private boolean playing() {
        return playback != null && playback.getVisibility() == View.VISIBLE;
    }

    /** Another app needs the memory more than pictures that nobody sees. */
    @Override
    public void onTrimMemory(int level) {
        if (playback != null && !playing()) playback.forget();
    }

    /** Android has asked about files of another app. */
    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        if (playing()) playback.load();
    }

    @Override
    public void onBackPressed() {
        if (!playing()) super.onBackPressed();
        else if (!playback.back()) endPlayback();
    }

    private void goHome() {
        startActivity(new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_HOME).setFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    // Buttons

    /** The press that wakes the app does nothing else until the button is up again. */
    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        boolean used = dispatch(event);
        if (event.getAction() == KeyEvent.ACTION_DOWN && settings != null && !isShutter(event)) handled(event.getEventTime());
        return used;
    }

    private boolean dispatch(KeyEvent event) {
        if (isDark() || waking) {
            onUserInteraction();
            boolean shutter = event.getKeyCode() == KeyEvent.KEYCODE_FOCUS || event.getKeyCode() == KeyEvent.KEYCODE_CAMERA;
            waking = !shutter && event.getAction() == KeyEvent.ACTION_DOWN;
            if (!shutter) return true; // the shutter button wakes the camera and does its work, too
        }
        if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0 && event.getEventTime() > reviewBegan && reviewed != null) endReview(); // not the press that took the photo
        if (meter == null) return super.dispatchKeyEvent(event);
        meter.press(event);
        boolean used = super.dispatchKeyEvent(event);
        meter.handled(main);
        return used;
    }

    /** The shutter button is half pressed, or not any more. press: which time, or 0 if it is something else that does the same. */
    private void half(boolean down, int press) {
        if (down) halfPress = press;
        again = down && (letGo || again); // a held button repeats
        letGo = !down && (going || soon); // pressed all the way in between: the photo comes first, with its focus
        if (again) return;
        if (letGo || halfPressed == down) return;
        halfPressed = down;
        if (down || settings.correcting) close();
        if (settings.correcting) column.say("");
        settings.correcting = follows = false;
        if (down) settings.focusBy = 0; // later the lens stays where it is
        tell();
        if (held && settings.lock.value() != 0) return; // the focus stays
        if (down) focusPress = press;
        search(down, focusPress);
        frame();
    }

    /** The camera looks for the focus, or not any more. */
    private void search(boolean on, int press) {
        trigger(on ? CaptureRequest.CONTROL_AF_TRIGGER_START : CaptureRequest.CONTROL_AF_TRIGGER_CANCEL, press);
        boolean ready = press != 0 && sharp && (int) sharpSince - press > 0; // the camera was faster than we
        if (on && !ready && settings.canFocus && settings.focus.value() != Settings.FOCUS_BY_HAND) focusState = CaptureResult.CONTROL_AF_STATE_ACTIVE_SCAN; // until the camera says more
    }

    /** Live view starts. The shutter button may have been pressed before that. */
    private void ready() {
        if (halfPressed) search(true, focusPress);
        if (!soon) return;
        soon = false;
        take(soonPress);
        if (letGo && !going) half(false, 0);
    }

    private void zoom(int speed) {
        if (session == null || !settings.canZoom) return;
        preview.set(Settings.ZOOM, speed);
        tell();
    }

    private Keys.Where where() {
        return menu.isOpen() ? menu.hasValues() ? Keys.Where.VALUES : Keys.Where.MENU : strip.of() != null ? Keys.Where.FN : looking ? Keys.Where.CLOSER : moving ? Keys.Where.SPOT : field.isOpen() ? Keys.Where.FIELD : dial.of() != null ? Keys.Where.DIAL : Keys.Where.PICTURE;
    }

    /** by: how far the wheel turned, or -1 for up and left, 1 for down and right. quick: the photographer has far to go. */
    private void press(int button, int by, boolean quick) {
        int across = button == Keys.LEFT || button == Keys.RIGHT ? by : 0, down = by - across;
        Keys.Where where = where();
        refused = false;
        Keys.Do what = Keys.what(where, button);
        switch (what) {
            case DISP:
                int displays = settings.info.size();
                for (int i = 0; i < displays; i++) {
                    settings.info.go((settings.info.at() + 1) % displays);
                    if (settings.shows(settings.info.value())) break;
                }
                saveSoon();
                show();
                break;
            case OWN:
                if (button == Keys.CENTRE && canCorrect()) larger();
                else if (button == Keys.CENTRE && settings.locks()) track(settings.subject == 0, 500, 500);
                else own(Keys.FUNCTIONS[settings.keys[button].value()], button);
                break;
            case MAIN:
                if (canCorrect()) correct(by);
                else if (moving) resize(by);
                else turn(by, quick);
                break;
            case OTHER: walkDial(by); break;
            case VALUE:
                if (where == Keys.Where.VALUES) menu.walk(far(by, menu.length(), quick));
                else if (where == Keys.Where.FIELD) field.move(by, 0);
                else if (where == Keys.Where.FN) {
                    int before = strip.of().at();
                    strip.of().go(before + far(by, strip.of().size(), quick));
                    if (strip.of().at() != before) changed();
                } else dial.turn(far(by, dial.length(), quick));
                break;
            case ITEM:
                if (where == Keys.Where.FN) strip.walk(by);
                else menu.walk(by);
                break;
            case PAGE: menu.turn(by); break;
            case OPEN:
                if (where == Keys.Where.FN) pick(strip.of());
                else menu.press();
                break;
            case BACK: menu.back(); break;
            case DONE:
                if (where == Keys.Where.FIELD) field.press();
                else if (field.isFor(dial.of())) field.open();
                else if (dial.of() == settings.distance) larger();
                else if (dial.of() == settings.area && FocusArea.canMove(settings.area.value())) startMoving();
                else close();
                break;
            case MOVE:
                if (where == Keys.Where.FIELD) field.move(across, -down);
                else if (moving) {
                    settings.place.move(settings.area.value(), across, down);
                    areaChanged();
                } else {
                    moveCloser(across, down);
                    marks.look();
                    tell();
                }
                break;
            case LARGER: larger(); break;
            case OPEN_MENU:
                if (filming()) break;
                close();
                menu.open(true);
                show();
                break;
            case CLOSE: close(); break;
        }
        if (!refused && what != Keys.Do.NOTHING)
            sounds.play(what.goesOn ? by < 0 ? Sounds.Tone.UP : Sounds.Tone.DOWN : what == Keys.Do.OPEN_MENU ? Sounds.Tone.MENU : what == Keys.Do.BACK || what == Keys.Do.CLOSE ? Sounds.Tone.BACK : Sounds.Tone.SELECT);
    }

    /** Bigger steps in a long list. Three are a whole stop where a step is a third. */
    private static int far(int by, int length, boolean quick) {
        return quick && length > 20 ? by * 3 : by;
    }

    /** What the photographer gave the button to do. */
    private void own(String what, int button) {
        if (Keys.isHeld(what)) holder = button;
        switch (what) {
            case Keys.NOT_SET: break;
            case Keys.STANDARD:
                if (settings.counts(settings.distance)) larger();
                else if (FocusArea.canMove(settings.area.value()) && settings.counts(settings.area)) startMoving();
                else pick(settings.mode);
                break;
            case Keys.FN:
                strip.open(true);
                show();
                break;
            case Keys.LAST: pick(settings.counts(lastDial) ? lastDial : settings.drive); break;
            case Keys.TIMER:
                if (settings.drive.isHeld()) refuse(settings.drive);
                else {
                    settings.drive.set(settings.drive.value() == Drive.TIMER ? Drive.ONE : Drive.TIMER);
                    changed();
                }
                break;
            case Keys.AEL_TOGGLE: hold(!held); break;
            case Keys.AEL_HOLD: hold(true); break;
            case Keys.MAGNIFIER:
                close();
                larger();
                break;
            case Keys.AF_MF:
            case Keys.AF_MF_HOLD: otherFocus(); break;
            case Keys.AF_ON:
                trigger(CaptureRequest.CONTROL_AF_TRIGGER_START);
                break;
            case "brighter": // in M it chooses what the wheel turns
                if (settings.mode.value() == Settings.M) settings.wheelIsAperture = !settings.wheelIsAperture;
                pick(settings.mode.value() == Settings.M ? settings.main() : settings.brighter);
                break;
            default: pick(settings.find(what));
        }
    }

    /** The button is up again, that did something as long as it was pressed. */
    private void release(int button) {
        if (button != holder) return;
        holder = -1;
        switch (Keys.FUNCTIONS[settings.keys[button].value()]) {
            case Keys.AEL_HOLD: hold(false); break;
            case Keys.AF_MF_HOLD: otherFocus(); break;
            case Keys.AF_ON: trigger(CaptureRequest.CONTROL_AF_TRIGGER_CANCEL); break;
        }
    }

    /** From autofocus to focus by hand, where the lens stays as it is, and back. */
    private void otherFocus() {
        if (!settings.counts(settings.focus)) {
            refuse(settings.focus);
            return;
        }
        boolean byHand = settings.focus.value() == Settings.FOCUS_BY_HAND;
        if (!byHand) {
            autofocus = settings.focus.value();
            settings.distance.set(Math.round(lensAt * 1000));
        }
        settings.focus.set(byHand ? autofocus : Settings.FOCUS_BY_HAND);
        changed();
    }

    /** AEL: the exposure stays as it is now, or follows the light again. If the setting says so, the camera focuses, and the focus stays as well. */
    private void hold(boolean yes) {
        if (held == yes) return;
        held = yes;
        column.hold(yes);
        tell();
        if (settings.lock.value() != 0 && !halfPressed) trigger(yes ? CaptureRequest.CONTROL_AF_TRIGGER_START : CaptureRequest.CONTROL_AF_TRIGGER_CANCEL);
    }

    private void reset(boolean everything) {
        settings.reset(everything);
        hold(false);
        changed();
    }

    /** The wheel, while no list is open that it could turn. */
    private void turn(int by, boolean quick) {
        if (dial.of() != null) dial.turn(far(by, dial.length(), quick));
        else if (settings.main() != null) {
            dial.open(settings.main());
            dial.turn(far(by, dial.length(), quick));
        } else {
            settings.shift(by, photoAperture);
            column.look();
            tell();
        }
    }

    /** The magnifier: 2 times, 4 times, and all of the picture again. */
    private void larger() {
        if (filming()) return; // the movie shows what live view shows
        int next = !looking ? 2 : settings.closer == 2 ? 4 : 1;
        look(next);
        looking = next > 1;
    }

    /** The wheel, while the arrows move the spot. */
    private void resize(int by) {
        if (!FocusArea.isSpot(settings.area.value())) return;
        settings.area.set(FocusArea.resized(settings.area.value(), by));
        settings.place.move(settings.area.value(), 0, 0); // a larger spot may stick out
        areaChanged();
    }

    /** From now on the arrows move the focus area. */
    private void startMoving() {
        close();
        moving = true;
        frame();
    }

    @Override
    public boolean onKeyDown(int key, KeyEvent event) {
        if (settings == null) return super.onKeyDown(key, event);
        boolean first = event.getRepeatCount() == 0;
        if (playing()) {
            boolean shutter = key == KeyEvent.KEYCODE_CAMERA || key == KeyEvent.KEYCODE_FOCUS;
            if (!shutter && key != KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE) return playback.key(key, event) || super.onKeyDown(key, event);
            if (!first) return true;
            endPlayback();
            if (!shutter) return true; // the shutter button does its own work, too
        }
        if (first && key == KeyEvent.KEYCODE_FOCUS) through = false;
        else if (key == KeyEvent.KEYCODE_CAMERA || key == KeyEvent.KEYCODE_VOLUME_DOWN) through = true;
        else if (first) fewer();
        int button = Keys.button(key);
        if (button >= 0) {
            int by = Keys.direction(key);
            if (first) pressedIn = where();
            // A held button goes on with what it began, and stops when the finger does, even if the screen is late
            else if (where() != pressedIn || !Keys.what(pressedIn, button).goesOn || SystemClock.uptimeMillis() - event.getEventTime() > LATE) return true;
            press(button, by, button == Keys.WHEEL ? wheel.quick(by, event.getEventTime()) : event.getRepeatCount() > HELD_LONG);
            return true;
        }
        if (field.shutter(key, first)) return true;
        switch (key) {
            case KeyEvent.KEYCODE_FOCUS: half(true, pressOf(event)); return true; // a repeated one, too: it may have been pressed on another screen, and brought us here
            case KeyEvent.KEYCODE_CAMERA:
            case KeyEvent.KEYCODE_VOLUME_DOWN:
                if (first || !pressed) {
                    pressed = true;
                    byCamera = isShutter(event);
                    if (!halfPressed || letGo && !again) half(true, pressOf(event));
                    take(pressOf(event));
                }
                return true;
            case KeyEvent.KEYCODE_ZOOM_IN: if (first) zoom(event.getScanCode() == FAST_IN ? 2 : 1); return true;
            case KeyEvent.KEYCODE_ZOOM_OUT: if (first) zoom(event.getScanCode() == FAST_OUT ? -2 : -1); return true;
            case KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE: if (first) playback(); return true;
            case KeyEvent.KEYCODE_MEDIA_RECORD: if (first) film(!movie.running()); return true;
            default: return super.onKeyDown(key, event);
        }
    }

    @Override
    public boolean onKeyUp(int key, KeyEvent event) {
        if (settings == null || playing()) return super.onKeyUp(key, event);
        if (Keys.button(key) >= 0) {
            release(Keys.button(key));
            return true;
        }
        switch (key) {
            case KeyEvent.KEYCODE_FOCUS:
                if (!through) fewer();
                half(false, 0);
                return true;
            case KeyEvent.KEYCODE_CAMERA:
            case KeyEvent.KEYCODE_VOLUME_DOWN:
                pressed = false;
                if (event.getDevice() == null || !event.getDevice().hasKeys(KeyEvent.KEYCODE_FOCUS)[0]) half(false, 0); // no half way on this button
                return true;
            case KeyEvent.KEYCODE_ZOOM_IN:
            case KeyEvent.KEYCODE_ZOOM_OUT: zoom(0); return true;
            default: return super.onKeyUp(key, event);
        }
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent e) {
        boolean used = dispatchTouch(e);
        if (settings != null && (e.getActionMasked() == MotionEvent.ACTION_DOWN || e.getActionMasked() == MotionEvent.ACTION_POINTER_DOWN)) handled(e.getEventTime());
        return used;
    }

    private boolean dispatchTouch(MotionEvent e) {
        if (playing() && !isDark() && !waking) {
            onUserInteraction();
            playback.dispatchTouchEvent(e);
            return true;
        }
        if (settings != null) fewer();
        if (!isDark() && !waking && (reviewed == null || reviewed.getVisibility() != View.VISIBLE)) return super.dispatchTouchEvent(e);
        endReview();
        onUserInteraction();
        waking = e.getAction() != MotionEvent.ACTION_UP && e.getAction() != MotionEvent.ACTION_CANCEL;
        return true;
    }

    /** The wheel, if the driver reports it as a rotary encoder, which also scrolls in other apps. */
    @Override
    public boolean onGenericMotionEvent(MotionEvent e) {
        if (settings == null || e.getAction() != MotionEvent.ACTION_SCROLL) return super.onGenericMotionEvent(e);
        boolean used = wheel(e);
        handled(e.getEventTime());
        return used;
    }

    private boolean wheel(MotionEvent e) {
        if (waking) { // this was the click that did it
            waking = false;
            return true;
        }
        if (playing()) return playback.wheel(e);
        endReview();
        fewer();
        int by = -Math.round(e.getAxisValue(MotionEvent.AXIS_SCROLL) + e.getAxisValue(MotionEvent.AXIS_VSCROLL)); // the driver looks every 20 ms, that can be more than one click
        if (by != 0) press(Keys.WHEEL, by, wheel.quick(by, e.getEventTime()));
        return true;
    }
}
