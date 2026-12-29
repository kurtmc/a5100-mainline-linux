package local.a5100.camera;

import android.Manifest;
import android.app.Activity;
import android.content.ContentValues;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.ImageFormat;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCaptureSession;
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
import android.os.Environment;
import android.os.Handler;
import android.os.HandlerThread;
import android.provider.MediaStore;
import android.util.Log;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.widget.FrameLayout;

import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.text.SimpleDateFormat;
import java.util.ArrayDeque;
import java.util.Arrays;
import java.util.Date;
import java.util.List;
import java.util.Locale;

/**
 * The camera. Live view has the size that the camera service delivers, so nothing has to scale it. The buttons do what they do in Sony's software:
 *   shutter    half: focus and keep the exposure. All the way: take the photo
 *   wheel      the main value of the mode: aperture, time, or in P another pair of both. With a dial open, its value
 *   up         what is shown. Right: ISO. Down: exposure compensation, in M time or aperture. Left: drive mode
 *   centre     where to focus. With the area "Spot" the arrows then move it. With focus by hand: a part of the picture 2 and 4 times larger, which the arrows move
 *   ?          the last dial. In a dial, up and down go to the next one. Closes whatever is open
 *   Menu       all settings
 */
public class CameraActivity extends Activity implements SurfaceHolder.Callback {
    static final String TAG = "a5100";
    static final int LIVE_WIDTH = 640, LIVE_HEIGHT = 360, FREE_WIDTH = 540, PHOTO_WIDTH = 6000, PHOTO_HEIGHT = 4000;
    private static final int FAST_IN = 202, FAST_OUT = 203; // the zoom lever pushed all the way, see keys-zoom.kl
    private static final long FOCUS_PATIENCE = 3000, CLOSER_AFTER_WHEEL = 2000; // ms

    private final HandlerThread thread = new HandlerThread("camera");
    private Handler background, main;
    private Settings settings;
    private SurfaceView live;
    private Views.Column column;
    private Views.Strip strip;
    private Views.Dial dial;
    private Views.Marks marks;
    private Views.Menu menu;
    private String id;
    private CameraDevice camera;
    private CameraCaptureSession session;
    private CaptureRequest.Builder preview;
    private ImageReader photos;
    private Uri lastPhoto;
    private boolean surfaceReady, resumed, opening;

    // What is going on
    private final Runnable allAgain = () -> look(1);
    private boolean looking; // at a part of the picture, until a button ends it
    private boolean halfPressed, pressed, letGo, asked, moving; // asked: the camera has not yet answered to a new wish for the focus. letGo: the button is up again, but a photo still waits for the focus. moving: the arrows move the focus spot
    private int focusState, photoAperture;
    private Runnable afterFocus; // the photo that waits for the focus
    private int countdown;
    private static final int MOST_PHOTOS = 6; // as LIVE_PHOTOS in mainline/android/camera/shared.h
    private final ArrayDeque<Drive.Photo> waiting = new ArrayDeque<>(); // photos to come
    private int sent, taken, unsaved; // since the camera was opened: photos that it was asked for, those that need the sensor no more, and those without a finished file
    private boolean going, leaving; // going: photos follow each other. leaving: the camera gets closed when all photos are saved
    private int single; // Single Bracket: the next photo's place in the series
    private Setting lastDial;
    private boolean held; // the exposure, by hold()
    private final Recognition recognition = new Recognition();

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        main = new Handler(getMainLooper());
        thread.start();
        background = new Handler(thread.getLooper());
        getWindow().addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        hideBars();
        if (allowed()) prepare();
        else requestPermissions(new String[] {Manifest.permission.CAMERA}, 1);
    }

    /** What the camera can do decides what is on the screen, so this waits for the camera service. Without the permission Android leaves out some of it. */
    private void prepare() {
        if (isDestroyed() || settings != null) return;
        try {
            CameraManager manager = getSystemService(CameraManager.class);
            String[] ids = manager.getCameraIdList();
            if (ids.length > 0) {
                id = ids[0];
                settings = new Settings(this, manager.getCameraCharacteristics(id));
            }
        } catch (CameraAccessException | RuntimeException e) {
            Log.w(TAG, "the camera service is not ready", e);
        }
        if (settings == null) {
            main.postDelayed(this::prepare, 1500);
            return;
        }
        live = new SurfaceView(this);
        live.getHolder().setFixedSize(LIVE_WIDTH, LIVE_HEIGHT);
        live.getHolder().addCallback(this);
        column = new Views.Column(this, settings, this::pick, this::touchShutter, this::playback);
        strip = new Views.Strip(this, settings, this::pick);
        dial = new Views.Dial(this, this::changed);
        marks = new Views.Marks(this, settings);
        menu = new Views.Menu(this, settings, this::changed, new String[] {"Playback", "Android"}, this::playback, this::goHome);
        marks.setOnTouchListener(this::touchPicture);
        lastDial = settings.iso;
        FrameLayout all = new FrameLayout(this);
        all.setBackgroundColor(Color.BLACK);
        put(all, live, LIVE_WIDTH, LIVE_HEIGHT, 0, 0);
        put(all, marks, LIVE_WIDTH, LIVE_HEIGHT, 0, 0);
        put(all, strip, FREE_WIDTH, Views.Strip.HEIGHT, 0, 0);
        put(all, dial, FREE_WIDTH, Views.Dial.HEIGHT, 0, LIVE_HEIGHT - Views.Dial.HEIGHT);
        put(all, menu, FREE_WIDTH, LIVE_HEIGHT, 0, 0);
        put(all, column, FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT, FREE_WIDTH, 0);
        dial.open(null);
        menu.open(false);
        setContentView(all);
        show();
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
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        start();
    }

    @Override
    protected void onPause() {
        resumed = false;
        if (settings != null) settings.save();
        stop();
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        if (!leaving) thread.quitSafely();
        super.onDestroy();
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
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
        stop();
    }

    // The camera

    /** Opens the camera once everything it needs is there. */
    private void start() {
        if (!resumed || !surfaceReady || opening || camera != null) return;
        try {
            opening = true;
            getSystemService(CameraManager.class).openCamera(id, new CameraDevice.StateCallback() {
                @Override
                public void onOpened(CameraDevice device) {
                    opening = false;
                    camera = device;
                    if (resumed && surfaceReady) look();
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
        } catch (CameraAccessException | IllegalArgumentException e) {
            opening = false;
            Log.e(TAG, "cannot open the camera", e);
            column.say("no camera");
        }
    }

    /** The camera service has ended. It comes back by itself. */
    private void again() {
        stop();
        shut();
        main.postDelayed(this::start, 1500);
    }

    private void stop() {
        waiting.clear();
        afterFocus = null;
        halfPressed = pressed = letGo = asked = going = false;
        countdown = 0;
        single = 0;
        held = false;
        if (marks != null) marks.seconds(0);
        if (column != null) column.hold(false);
        leaving = session != null && unsaved > 0;
        if (!leaving) {
            shut();
            return;
        }
        try {
            session.stopRepeating();
        } catch (CameraAccessException | IllegalStateException e) {
            shut();
        }
    }

    private void shut() {
        session = null;
        preview = null;
        if (camera != null) camera.close();
        camera = null;
        leaving = false;
        sent = taken = unsaved = 0;
        if (column != null) column.busy(0);
        if (isDestroyed()) thread.quitSafely();
    }

    @SuppressWarnings("deprecation") // as above
    private void look() {
        if (photos == null) {
            photos = ImageReader.newInstance(PHOTO_WIDTH, PHOTO_HEIGHT, ImageFormat.JPEG, 2);
            photos.setOnImageAvailableListener(this::save, background);
        }
        CameraDevice device = camera;
        try {
            device.createCaptureSession(Arrays.asList(live.getHolder().getSurface(), photos.getSurface()), new CameraCaptureSession.StateCallback() {
                @Override
                public void onConfigured(CameraCaptureSession s) {
                    if (camera != device) return;
                    try {
                        preview = device.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW);
                        preview.addTarget(live.getHolder().getSurface());
                        session = s;
                        tell();
                    } catch (CameraAccessException | IllegalStateException e) {
                        Log.e(TAG, "no live view", e);
                    }
                }

                @Override
                public void onConfigureFailed(CameraCaptureSession s) {
                    column.say("no live view");
                }
            }, main);
        } catch (CameraAccessException | IllegalStateException e) {
            Log.e(TAG, "no live view", e);
        }
    }

    /** Live view follows the settings from now on. */
    private void tell() {
        if (session == null || leaving) return;
        settings.into(preview, 0);
        boolean same = going && Drive.isBracket(settings); // the photos of a bracket only differ by what it changes
        int half = settings.lockHalf.value();
        preview.set(CaptureRequest.CONTROL_AE_LOCK, held || same || halfPressed && (half == Settings.HALF_ON || half == Settings.HALF_AUTO && settings.focus.value() != Settings.FOCUS_FOLLOW));
        preview.set(CaptureRequest.CONTROL_AWB_LOCK, same);
        try {
            session.setRepeatingRequest(preview.build(), new Watch(), main);
        } catch (CameraAccessException | IllegalStateException | IllegalArgumentException e) {
            Log.e(TAG, "the camera does not take these settings", e);
        }
    }

    /** AEL: the exposure stays as it is now, or follows the light again. If the setting says so, the camera focuses, and the focus stays as well. No button does this yet. */
    void hold(boolean yes) {
        if (held == yes) return;
        held = yes;
        column.hold(yes);
        tell();
        if (settings.lock.value() != 0 && !halfPressed) trigger(yes ? CaptureRequest.CONTROL_AF_TRIGGER_START : CaptureRequest.CONTROL_AF_TRIGGER_CANCEL);
    }

    private void trigger(int what) {
        if (session == null || !settings.canFocus || settings.focus.value() == Settings.FOCUS_BY_HAND) return;
        try {
            preview.set(CaptureRequest.CONTROL_AF_TRIGGER, what);
            session.capture(preview.build(), new Watch(), main);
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
            Integer photo = result.get(Settings.TAKEN);
            if (photo != null && photo > taken) {
                taken = photo;
                next();
            }
            Integer focus = result.get(CaptureResult.CONTROL_AF_STATE);
            if (request.get(CaptureRequest.CONTROL_AF_TRIGGER) != CaptureRequest.CONTROL_AF_TRIGGER_IDLE) asked = false;
            else if (!asked) { // else this picture is from before the camera heard about the focus
                focusState = focus == null ? 0 : focus;
                if (afterFocus != null && focusState != CaptureResult.CONTROL_AF_STATE_ACTIVE_SCAN) focusIsDone();
            }
            frame();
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
            if (settings.info.value() == Settings.HISTOGRAM && result.getFrameNumber() % 10 == 0) marks.bars(result.get(Settings.BARS));
        }
    }

    private void frame() {
        boolean spot = settings.counts(settings.area) && settings.area.value() != Settings.WIDE;
        marks.frame(moving ? Views.Marks.MOVED : focusState == CaptureResult.CONTROL_AF_STATE_FOCUSED_LOCKED || halfPressed && focusState == CaptureResult.CONTROL_AF_STATE_PASSIVE_FOCUSED ? Views.Marks.SHARP
                : focusState == CaptureResult.CONTROL_AF_STATE_NOT_FOCUSED_LOCKED ? Views.Marks.NOT_FOUND : spot ? Views.Marks.IDLE : 0);
    }

    // Taking photos

    /** The shutter button, all the way down. */
    private void take() {
        if (countdown > 0) { // a second press stops the self-timer
            countdown = 0;
            marks.seconds(0);
            return;
        }
        if (session == null || leaving || afterFocus != null || !waiting.isEmpty()) { // a photo that is only waiting for its file keeps nobody from taking the next one
            column.say("busy");
            return;
        }
        close();
        countdown = Drive.seconds(settings);
        if (countdown > 0) {
            count();
            return;
        }
        if (!settings.canFocus || focusState != CaptureResult.CONTROL_AF_STATE_ACTIVE_SCAN) go();
        else {
            afterFocus = this::go;
            main.postDelayed(this::focusIsDone, FOCUS_PATIENCE);
        }
    }

    /** Takes the photos of the drive mode. */
    private void go() {
        List<Drive.Photo> photos = Drive.photos(settings);
        if (settings.drive.value() == Drive.BRACKET_ONE) {
            waiting.add(photos.get(single));
            single = (single + 1) % photos.size();
        } else waiting.addAll(photos);
        going = true;
        if (Drive.isBracket(settings)) tell();
        next();
    }

    private void focusIsDone() {
        Runnable r = afterFocus;
        afterFocus = null;
        if (r == null) return;
        r.run();
        if (letGo) half(false);
    }

    private void count() {
        if (countdown == 0) return;
        marks.seconds(countdown);
        main.postDelayed(() -> {
            if (countdown == 0) return;
            if (--countdown > 0) {
                count();
                return;
            }
            marks.seconds(0);
            go();
        }, 1000);
    }

    /** The next photo, if the camera has taken the last one. The file of that one is still being made, and as many wait as the camera has room for. */
    private void next() {
        if (!going || session == null || unsaved > 0 && taken < sent || unsaved >= MOST_PHOTOS) return;
        if (waiting.isEmpty() && settings.drive.value() == Drive.MANY && pressed) waiting.add(Drive.PLAIN);
        if (waiting.isEmpty()) {
            going = false;
            if (Drive.isBracket(settings)) tell();
            return;
        }
        Drive.Photo photo = waiting.poll();
        sent++;
        column.busy(++unsaved);
        column.say(settings.drive.value() == Drive.BRACKET_ONE ? (single == 0 ? Drive.photos(settings).size() : single) + "/" + Drive.photos(settings).size() : "");
        try {
            CaptureRequest.Builder b = camera.createCaptureRequest(CameraDevice.TEMPLATE_STILL_CAPTURE);
            b.addTarget(photos.getSurface());
            photo.into(b, settings);
            session.capture(b.build(), new CameraCaptureSession.CaptureCallback() {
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
        if (leaving && unsaved == 0) {
            shut();
            start();
        }
        next();
    }

    /** Writes the photo into Android's photo collection, where Google Photos finds it. Runs beside live view. */
    private void save(ImageReader reader) {
        Uri uri = null;
        try (Image image = reader.acquireNextImage()) {
            if (image == null) return;
            ByteBuffer jpeg = image.getPlanes()[0].getBuffer();
            ContentValues v = new ContentValues();
            v.put(MediaStore.Images.Media.DISPLAY_NAME, "A5100_" + new SimpleDateFormat("yyyyMMdd_HHmmss_SSS", Locale.US).format(new Date()) + ".jpg");
            v.put(MediaStore.Images.Media.MIME_TYPE, "image/jpeg");
            v.put(MediaStore.Images.Media.RELATIVE_PATH, Environment.DIRECTORY_DCIM + "/Camera");
            v.put(MediaStore.Images.Media.IS_PENDING, 1);
            uri = getContentResolver().insert(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, v);
            byte[] bytes = new byte[jpeg.remaining()];
            jpeg.get(bytes);
            try (OutputStream out = getContentResolver().openOutputStream(uri)) {
                out.write(bytes);
            }
            ContentValues done = new ContentValues();
            done.put(MediaStore.Images.Media.IS_PENDING, 0);
            getContentResolver().update(uri, done, null, null);
            Log.i(TAG, "saved " + bytes.length + " bytes as " + uri);
            lastPhoto = uri;
            column.last(small(bytes));
        } catch (IOException | RuntimeException e) {
            Log.e(TAG, "not saved", e);
            if (uri != null) getContentResolver().delete(uri, null, null);
            column.say("not saved");
        }
        main.post(this::finished);
    }

    /** The photo's own small picture. Without one, all of the photo has to be read, which takes seconds. */
    private static Bitmap small(byte[] jpeg) throws IOException {
        Bitmap b = new ExifInterface(new ByteArrayInputStream(jpeg)).getThumbnailBitmap();
        if (b != null) return Bitmap.createScaledBitmap(b, 90, 90 * b.getHeight() / b.getWidth(), true);
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inSampleSize = 64;
        return BitmapFactory.decodeByteArray(jpeg, 0, jpeg.length, o);
    }

    // Settings

    /** Another value was chosen. */
    private void changed() {
        settings.shift = 0;
        settings.preset();
        single = 0;
        show();
        if (dial.of() == settings.distance && settings.assist.value() != 0 && !looking) {
            settings.closer = 2;
            main.removeCallbacks(allAgain);
            main.postDelayed(allAgain, CLOSER_AFTER_WHEEL);
        }
        tell();
    }

    /** Live view shows a part of the picture, so many times larger. 1: all of it. */
    private void look(int closer) {
        main.removeCallbacks(allAgain);
        looking = false;
        if (settings.closer == closer) return;
        settings.closer = closer;
        if (closer > 1) moveCloser(0, 0);
        marks.invalidate();
        tell();
    }

    private void moveCloser(int dx, int dy) {
        int step = 200 / settings.closer, edge = 500 / settings.closer;
        settings.closerX = Math.max(edge, Math.min(1000 - edge, settings.closerX + dx * step));
        settings.closerY = Math.max(edge, Math.min(1000 - edge, settings.closerY + dy * step));
    }

    private void show() {
        column.invalidate();
        strip.invalidate();
        marks.invalidate();
        strip.setVisibility(settings.info.value() == Settings.PLAIN ? View.GONE : View.VISIBLE);
        column.setVisibility(settings.info.value() == Settings.PLAIN && !menu.isOpen() ? View.GONE : View.VISIBLE);
        frame();
    }

    private void pick(Setting s) {
        menu.open(false);
        look(1);
        moving = false;
        if (!settings.counts(s)) { // it has a value, but the camera chooses it
            column.say(s == settings.time || s == settings.aperture ? "set mode " + (s == settings.time ? "S" : "A") : "not in " + settings.mode.name());
            return;
        }
        column.say("");
        if (dial.of() == s) dial.open(null);
        else {
            dial.open(s);
            lastDial = s;
        }
        frame();
    }

    /** Closes what is open. Returns whether there was something. */
    private boolean close() {
        boolean something = dial.of() != null || menu.isOpen() || moving || looking;
        look(1);
        dial.open(null);
        menu.open(false);
        moving = false;
        frame();
        return something;
    }

    /** The next setting that counts now, for up and down in a dial. */
    private void walkDial(int by) {
        int n = settings.all.size(), i = settings.all.indexOf(dial.of());
        do i = (i + by + n) % n; while (!settings.counts(settings.all.get(i)));
        dial.open(settings.all.get(i));
        lastDial = dial.of();
    }

    private void moveSpot(int dx, int dy) {
        settings.spotX = Math.max(50, Math.min(950, settings.spotX + dx));
        settings.spotY = Math.max(75, Math.min(925, settings.spotY + dy));
        marks.invalidate();
        tell();
    }

    // Fingers

    private void touchShutter() {
        if (countdown == 0 && waiting.isEmpty()) half(true);
        take();
        if (countdown == 0) half(false);
    }

    /** A touch on the picture focuses there. */
    private boolean touchPicture(View v, MotionEvent e) {
        if (e.getAction() != MotionEvent.ACTION_DOWN || close() || !settings.canFocus || settings.focus.value() == Settings.FOCUS_BY_HAND) return true;
        settings.area.set(Settings.SPOT);
        settings.spotX = settings.spotY = 0;
        moveSpot(Math.round(e.getX() * 1000 / LIVE_WIDTH), Math.round(e.getY() * 1000 / LIVE_HEIGHT));
        trigger(CaptureRequest.CONTROL_AF_TRIGGER_START);
        show();
        return true;
    }

    private void playback() {
        Intent i = new Intent(this, PhotosActivity.class);
        startActivity(lastPhoto == null ? i : i.setData(lastPhoto));
    }

    private void goHome() {
        startActivity(new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_HOME).setFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    // Buttons

    /** The shutter button is half pressed, or not any more. */
    private void half(boolean down) {
        letGo = !down && afterFocus != null; // pressed all the way in between: the photo comes first, with its focus
        if (letGo || halfPressed == down) return;
        halfPressed = down;
        if (down) close();
        tell();
        if (held && settings.lock.value() != 0) return; // the focus stays
        trigger(down ? CaptureRequest.CONTROL_AF_TRIGGER_START : CaptureRequest.CONTROL_AF_TRIGGER_CANCEL);
        if (down && settings.canFocus && settings.focus.value() == Settings.FOCUS_ONCE) focusState = CaptureResult.CONTROL_AF_STATE_ACTIVE_SCAN; // until the camera says more
        frame();
    }

    private void wheel(int by) {
        if (menu.isOpen()) menu.walk(by);
        else if (dial.of() != null) dial.turn(by);
        else if (settings.main() != null) {
            dial.open(settings.main());
            dial.turn(by);
        } else {
            settings.shift(by, photoAperture);
            column.invalidate();
            tell();
        }
    }

    private void zoom(int speed) {
        if (session == null || !settings.canZoom) return;
        preview.set(Settings.ZOOM, speed);
        tell();
    }

    private boolean arrow(int dx, int dy) {
        if (menu.isOpen()) {
            if (dy != 0) menu.walk(dy);
            else menu.turn(dx);
        } else if (looking) {
            moveCloser(dx, dy);
            marks.invalidate();
            tell();
        } else if (moving) moveSpot(dx * 25, dy * 38);
        else if (dial.of() != null) {
            if (dx != 0) dial.turn(dx);
            else walkDial(dy);
        } else if (dy < 0) {
            settings.info.go((settings.info.at() + 1) % settings.info.size());
            show();
        } else if (dy > 0) {
            if (settings.mode.value() == Settings.M) settings.wheelIsAperture = !settings.wheelIsAperture;
            pick(settings.mode.value() == Settings.M ? settings.main() : settings.brighter);
        }
        else pick(dx > 0 ? settings.iso : settings.drive);
        return true;
    }

    private void centre() {
        if (menu.isOpen()) menu.press();
        else if (settings.counts(settings.distance) && (dial.of() == null || dial.of() == settings.distance)) {
            int next = !looking ? 2 : settings.closer == 2 ? 4 : 1;
            look(next);
            looking = next > 1;
        }
        else if (moving || !settings.counts(settings.area)) close();
        else if (dial.of() == settings.area || dial.of() == null && settings.area.value() == Settings.SPOT) {
            boolean spot = settings.area.value() == Settings.SPOT;
            close();
            moving = spot;
            frame();
        } else if (dial.of() != null) close();
        else pick(settings.area);
    }

    @Override
    public boolean onKeyDown(int key, KeyEvent event) {
        if (settings == null) return super.onKeyDown(key, event);
        boolean first = event.getRepeatCount() == 0;
        switch (key) {
            case KeyEvent.KEYCODE_FOCUS: if (first) half(true); return true;
            case KeyEvent.KEYCODE_CAMERA:
            case KeyEvent.KEYCODE_VOLUME_DOWN:
                if (first) {
                    pressed = true;
                    half(true);
                    take();
                }
                return true;
            case KeyEvent.KEYCODE_DPAD_UP: return arrow(0, -1);
            case KeyEvent.KEYCODE_DPAD_DOWN: return arrow(0, 1);
            case KeyEvent.KEYCODE_DPAD_LEFT: return arrow(-1, 0);
            case KeyEvent.KEYCODE_DPAD_RIGHT: return arrow(1, 0);
            case KeyEvent.KEYCODE_DPAD_CENTER:
            case KeyEvent.KEYCODE_ENTER: if (first) centre(); return true;
            case KeyEvent.KEYCODE_NAVIGATE_PREVIOUS: wheel(-1); return true;
            case KeyEvent.KEYCODE_NAVIGATE_NEXT: wheel(1); return true;
            case KeyEvent.KEYCODE_ZOOM_IN: if (first) zoom(event.getScanCode() == FAST_IN ? 2 : 1); return true;
            case KeyEvent.KEYCODE_ZOOM_OUT: if (first) zoom(event.getScanCode() == FAST_OUT ? -2 : -1); return true;
            case KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE: if (first) playback(); return true;
            case KeyEvent.KEYCODE_MEDIA_RECORD: if (first) column.say("no video yet"); return true;
            case KeyEvent.KEYCODE_BACK:
                if (first && !close()) pick(settings.counts(lastDial) ? lastDial : settings.drive);
                return true;
            case KeyEvent.KEYCODE_MENU:
                if (!first) return true;
                boolean open = menu.isOpen();
                close();
                menu.open(!open);
                return true;
            default: return super.onKeyDown(key, event);
        }
    }

    @Override
    public boolean onKeyUp(int key, KeyEvent event) {
        if (settings == null) return super.onKeyUp(key, event);
        switch (key) {
            case KeyEvent.KEYCODE_FOCUS: half(false); return true;
            case KeyEvent.KEYCODE_CAMERA:
            case KeyEvent.KEYCODE_VOLUME_DOWN:
                pressed = false;
                if (event.getDevice() == null || !event.getDevice().hasKeys(KeyEvent.KEYCODE_FOCUS)[0]) half(false); // no half way on this button
                return true;
            case KeyEvent.KEYCODE_ZOOM_IN:
            case KeyEvent.KEYCODE_ZOOM_OUT: zoom(0); return true;
            case KeyEvent.KEYCODE_BACK: return true;
            default: return super.onKeyUp(key, event);
        }
    }

    /** The wheel, if the driver reports it as a rotary encoder, which also scrolls in other apps. */
    @Override
    public boolean onGenericMotionEvent(MotionEvent e) {
        if (settings == null || e.getAction() != MotionEvent.ACTION_SCROLL) return super.onGenericMotionEvent(e);
        wheel(e.getAxisValue(MotionEvent.AXIS_SCROLL) + e.getAxisValue(MotionEvent.AXIS_VSCROLL) < 0 ? 1 : -1);
        return true;
    }
}
