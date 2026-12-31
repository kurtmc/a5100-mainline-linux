package local.a5100.camera;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ContentResolver;
import android.content.ContentUris;
import android.content.ContentValues;
import android.content.SharedPreferences;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.provider.MediaStore.Images.Media;
import android.util.Log;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.Map;

/**
 * Offers to copy older photos onto the memory card. Before Names.java they went into DCIM/Camera, which is inside of data.img, where no computer sees them. Nothing happens without an answer.
 * Each photo gets the next number, in the order in which they were taken, and the copy is compared. The photos in data.img stay.
 * "Photos to Card" in the menu.
 */
public class ToCardActivity extends Activity {
    private AlertDialog shown;
    private volatile boolean stop;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        Map<String, Uri> photos = photos();
        if (!Names.isCard()) say("The memory card's photo folder is not there.");
        else if (photos.isEmpty()) say("All photos are on the memory card already.");
        else show(new AlertDialog.Builder(this).setMessage(photos.size() + " photos are in Android's own memory. Computers and Sony's software can't see them. Copy them into the card's photo folder?")
                .setPositiveButton("Copy", (d, w) -> start(photos)).setNegativeButton("Cancel", (d, w) -> finish()));
    }

    @Override
    protected void onDestroy() {
        stop = true;
        if (shown != null) shown.dismiss();
        super.onDestroy();
    }

    private void show(AlertDialog.Builder b) {
        if (isDestroyed()) return;
        if (shown != null) shown.dismiss();
        shown = b.setCancelable(false).show();
        for (int which : new int[] {AlertDialog.BUTTON_NEGATIVE, AlertDialog.BUTTON_POSITIVE}) { // the last one there gets the mark
            Button button = shown.getButton(which);
            if (button.getVisibility() != View.VISIBLE) continue;
            button.setFocusableInTouchMode(true); // Android starts in touch mode, where the first press would only mark the button
            button.requestFocus();
        }
    }

    private void say(String text) {
        show(new AlertDialog.Builder(this).setMessage(text).setPositiveButton("OK", (d, w) -> finish()));
    }

    /** Those that were not copied yet, by their names, which are unique in the folder. */
    private Map<String, Uri> photos() {
        Map<String, Uri> found = new LinkedHashMap<>();
        try (Cursor c = getContentResolver().query(Media.EXTERNAL_CONTENT_URI, new String[] {Media._ID, Media.DISPLAY_NAME}, Media.RELATIVE_PATH + " = ?", new String[] {Names.INSIDE}, Media.DATE_TAKEN + ", " + Media._ID)) {
            while (c != null && c.moveToNext()) if (!copied().contains(c.getString(1))) found.put(c.getString(1), ContentUris.withAppendedId(Media.EXTERNAL_CONTENT_URI, c.getLong(0)));
        }
        return found;
    }

    private SharedPreferences copied() {
        return getSharedPreferences("copied", MODE_PRIVATE);
    }

    private void start(Map<String, Uri> photos) {
        show(new AlertDialog.Builder(this).setMessage("0 of " + photos.size()).setNegativeButton("Stop", (d, w) -> stop = true));
        new Thread(() -> {
            int done = 0;
            String trouble = "";
            try {
                for (String name : photos.keySet()) {
                    if (stop) break;
                    copy(photos.get(name));
                    copied().edit().putBoolean(name, true).commit(); // on the card at once: if the app ends now, the photo is not copied again
                    String now = ++done + " of " + photos.size();
                    runOnUiThread(() -> shown.setMessage(now));
                }
            } catch (IOException | RuntimeException e) {
                Log.e(CameraActivity.TAG, "a photo did not get onto the card", e);
                trouble = " Then it stopped: " + e.getMessage();
            }
            String end = done + " of " + photos.size() + " photos were copied." + trouble;
            Log.i(CameraActivity.TAG, end);
            runOnUiThread(() -> say(end));
        }, "to the card").start();
    }

    private void copy(Uri from) throws IOException {
        ContentResolver files = getContentResolver();
        Names names = Names.next(this);
        ContentValues v = new ContentValues();
        v.put(Media.DISPLAY_NAME, names.file + ".JPG");
        v.put(Media.MIME_TYPE, "image/jpeg");
        v.put(Media.RELATIVE_PATH, names.folder);
        v.put(Media.IS_PENDING, 1);
        Uri to = Names.insert(files, Media.EXTERNAL_CONTENT_URI, v);
        if (to == null) throw new IOException("no new file");
        boolean good = false;
        try {
            try (InputStream in = files.openInputStream(from); OutputStream out = files.openOutputStream(to)) {
                in.transferTo(out);
            }
            v.clear();
            v.put(Media.IS_PENDING, 0);
            files.update(to, v, null, null);
            Names.sync(files, to);
            good = same(from, to);
        } finally {
            if (!good) files.delete(to, null, null); // only what was just made here
        }
        if (!good) throw new IOException("the copy is not the same");
    }

    private boolean same(Uri a, Uri b) {
        try (InputStream x = getContentResolver().openInputStream(a); InputStream y = getContentResolver().openInputStream(b)) {
            byte[] part;
            do {
                part = x.readNBytes(1 << 16);
                if (!Arrays.equals(part, y.readNBytes(1 << 16))) return false;
            } while (part.length > 0);
            return true;
        } catch (IOException | RuntimeException e) {
            return false;
        }
    }
}
