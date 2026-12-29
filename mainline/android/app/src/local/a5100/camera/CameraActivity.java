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
import android.graphics.Paint;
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
import java.util.Arrays;
import java.util.Date;
import java.util.Locale;

/**
 * A camera app for a small wide screen and a slow processor. Live view has the size that the camera service delivers, so nothing has to scale it, and the column beside it is only drawn
 * when something in it changes. The camera's own shutter button works as well as the one on the screen.
 */
public class CameraActivity extends Activity implements SurfaceHolder.Callback {
    static final String TAG = "a5100";
    static final int LIVE_WIDTH = 540, LIVE_HEIGHT = 360, PHOTO_WIDTH = 6000, PHOTO_HEIGHT = 4000;

    private final HandlerThread thread = new HandlerThread("camera");
    private Handler background;
    private SurfaceView live;
    private Column column;
    private CameraDevice camera;
    private CameraCaptureSession session;
    private ImageReader photos;
    private boolean surfaceReady, resumed, opening;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        thread.start();
        background = new Handler(thread.getLooper());
        getWindow().addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        FrameLayout all = new FrameLayout(this);
        all.setBackgroundColor(Color.BLACK);
        live = new SurfaceView(this);
        live.getHolder().setFixedSize(LIVE_WIDTH, LIVE_HEIGHT);
        live.getHolder().addCallback(this);
        all.addView(live, new FrameLayout.LayoutParams(LIVE_WIDTH, LIVE_HEIGHT, Gravity.LEFT | Gravity.CENTER_VERTICAL));
        column = new Column(this);
        FrameLayout.LayoutParams right = new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT);
        right.leftMargin = LIVE_WIDTH;
        all.addView(column, right);
        setContentView(all);
        hideBars();
        if (!allowed()) ask();
    }

    private boolean allowed() {
        return checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED;
    }

    private void ask() {
        requestPermissions(new String[] {Manifest.permission.CAMERA}, 1);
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
        stop();
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        thread.quitSafely();
        super.onDestroy();
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
        start();
        if (!allowed()) column.say("not allowed");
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

    /** Opens the camera once everything it needs is there. */
    private void start() {
        if (!resumed || !surfaceReady || opening || camera != null || !allowed()) return;
        CameraManager manager = getSystemService(CameraManager.class);
        try {
            String[] ids = manager.getCameraIdList();
            if (ids.length == 0) {
                column.say("no camera");
                return;
            }
            opening = true;
            manager.openCamera(ids[0], new CameraDevice.StateCallback() {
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
            }, null);
        } catch (CameraAccessException e) {
            opening = false;
            Log.e(TAG, "cannot open the camera", e);
            column.say("no camera");
        }
    }

    /** The camera service has ended. It comes back by itself. */
    private void again() {
        stop();
        live.postDelayed(this::start, 1500);
    }

    private void stop() {
        session = null;
        if (camera != null) camera.close();
        camera = null;
        column.busy(false);
    }

    @SuppressWarnings("deprecation") // as above
    private void look() {
        if (photos == null) {
            photos = ImageReader.newInstance(PHOTO_WIDTH, PHOTO_HEIGHT, ImageFormat.JPEG, 1);
            photos.setOnImageAvailableListener(this::save, background);
        }
        CameraDevice device = camera;
        try {
            device.createCaptureSession(Arrays.asList(live.getHolder().getSurface(), photos.getSurface()), new CameraCaptureSession.StateCallback() {
                @Override
                public void onConfigured(CameraCaptureSession s) {
                    if (camera != device) return;
                    session = s;
                    try {
                        CaptureRequest.Builder b = device.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW);
                        b.addTarget(live.getHolder().getSurface());
                        s.setRepeatingRequest(b.build(), new Light(), null);
                    } catch (CameraAccessException | IllegalStateException e) {
                        Log.e(TAG, "no live view", e);
                    }
                }

                @Override
                public void onConfigureFailed(CameraCaptureSession s) {
                    column.say("no live view");
                }
            }, null);
        } catch (CameraAccessException | IllegalStateException e) {
            Log.e(TAG, "no live view", e);
        }
    }

    /** Shows the exposure of live view, which the next photo gets too. */
    private class Light extends CameraCaptureSession.CaptureCallback {
        private long shown;

        @Override
        public void onCaptureCompleted(CameraCaptureSession s, CaptureRequest request, TotalCaptureResult result) {
            long now = result.getFrameNumber();
            if (now - shown < 10) return;
            shown = now;
            Long time = result.get(CaptureResult.SENSOR_EXPOSURE_TIME);
            Integer iso = result.get(CaptureResult.SENSOR_SENSITIVITY);
            if (time != null && iso != null && time > 0) column.light("1/" + Math.round(1e9 / time), "ISO " + iso);
        }
    }

    void take() {
        if (!allowed()) ask();
        if (session == null || column.isBusy()) return;
        column.busy(true);
        try {
            CaptureRequest.Builder b = camera.createCaptureRequest(CameraDevice.TEMPLATE_STILL_CAPTURE);
            b.addTarget(photos.getSurface());
            session.capture(b.build(), new CameraCaptureSession.CaptureCallback() {
                @Override
                public void onCaptureFailed(CameraCaptureSession s, CaptureRequest request, CaptureFailure failure) {
                    column.busy(false);
                    column.say("no photo");
                }
            }, null);
        } catch (CameraAccessException | IllegalStateException e) {
            Log.e(TAG, "no photo", e);
            column.busy(false);
        }
    }

    /** Writes the photo into Android's photo collection, where Google Photos finds it. Runs beside live view. */
    private void save(ImageReader reader) {
        Uri uri = null;
        try (Image image = reader.acquireNextImage()) {
            if (image == null) return;
            ByteBuffer jpeg = image.getPlanes()[0].getBuffer();
            ContentValues v = new ContentValues();
            v.put(MediaStore.Images.Media.DISPLAY_NAME, "A5100_" + new SimpleDateFormat("yyyyMMdd_HHmmss", Locale.US).format(new Date()) + ".jpg");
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
            column.saved(small(bytes), uri);
        } catch (IOException | RuntimeException e) {
            Log.e(TAG, "not saved", e);
            if (uri != null) getContentResolver().delete(uri, null, null);
            column.say("not saved");
        }
        column.busy(false);
    }

    /** The photo's own small picture. Without one, all of the photo has to be read, which takes seconds. */
    private static Bitmap small(byte[] jpeg) throws IOException {
        Bitmap b = new ExifInterface(new ByteArrayInputStream(jpeg)).getThumbnailBitmap();
        if (b != null) return Bitmap.createScaledBitmap(b, 90, 90 * b.getHeight() / b.getWidth(), true);
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inSampleSize = 64;
        return BitmapFactory.decodeByteArray(jpeg, 0, jpeg.length, o);
    }

    @Override
    public boolean onKeyDown(int key, KeyEvent event) {
        if (key == KeyEvent.KEYCODE_CAMERA || key == KeyEvent.KEYCODE_VOLUME_DOWN || key == KeyEvent.KEYCODE_ENTER) {
            if (event.getRepeatCount() == 0) take();
            return true;
        }
        return key == KeyEvent.KEYCODE_FOCUS || super.onKeyDown(key, event);
    }

    /** Exposure, shutter button and last photo, on the right of live view. */
    private static class Column extends View {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private String time = "", iso = "", message = "";
        private boolean busy;
        private Bitmap last;
        private Uri lastUri;

        Column(Context c) {
            super(c);
            paint.setTextAlign(Paint.Align.CENTER);
        }

        // Another thread calls these, too.
        void light(String t, String i) {
            if (t.equals(time) && i.equals(iso)) return;
            time = t;
            iso = i;
            postInvalidate();
        }

        void say(String m) {
            message = m;
            postInvalidate();
        }

        void busy(boolean b) {
            if (b) message = "";
            busy = b;
            postInvalidate();
        }

        boolean isBusy() {
            return busy;
        }

        void saved(Bitmap b, Uri uri) {
            last = b;
            lastUri = uri;
            postInvalidate();
        }

        @Override
        protected void onDraw(Canvas c) {
            int w = getWidth(), h = getHeight(), x = w / 2;
            paint.setColor(Color.WHITE);
            paint.setTextSize(17);
            c.drawText(time, x, 28, paint);
            c.drawText(iso, x, 50, paint);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(4);
            c.drawCircle(x, h / 2f, 38, paint);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(busy ? 0xff804000 : 0xffe07000);
            c.drawCircle(x, h / 2f, 31, paint);
            paint.setColor(Color.LTGRAY);
            paint.setTextSize(14);
            c.drawText(busy ? "saving" : message, x, h / 2f + 62, paint);
            Bitmap b = last;
            if (b != null) c.drawBitmap(b, x - b.getWidth() / 2f, h - 12 - b.getHeight(), paint);
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            if (e.getAction() != MotionEvent.ACTION_DOWN) return true;
            if (e.getY() > getHeight() - 90 && lastUri != null) getContext().startActivity(new Intent(Intent.ACTION_VIEW).setDataAndType(lastUri, "image/jpeg").addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION));
            else ((CameraActivity) getContext()).take();
            return true;
        }
    }
}
