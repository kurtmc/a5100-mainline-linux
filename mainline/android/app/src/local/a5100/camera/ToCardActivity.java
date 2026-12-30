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
import android.view.WindowManager;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * Offers to bring older photos onto the memory card. Before Names.java they went into DCIM/Camera, which is inside of data.img, where no computer sees them. Nothing happens without an answer.
 * Copy: each photo gets the next number, in the order in which they were taken, and the copy is compared. Move: after that the photo in data.img is deleted.
 * Started with: am start -n local.a5100.camera/.ToCardActivity
 */
public class ToCardActivity extends Activity {
    private AlertDialog shown;
    private volatile boolean stop;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        List<Uri> photos = photos();
        if (!Names.isCard()) say("The memory card's photo folder is not there.");
        else if (photos.isEmpty()) say("All photos are on the memory card already.");
        else show(new AlertDialog.Builder(this).setMessage(photos.size() + " photos are in Android's own memory. Computers and Sony's software can't see them. Bring them into the card's photo folder?")
                .setPositiveButton("Copy", (d, w) -> start(photos, false)).setNeutralButton("Move", (d, w) -> start(photos, true)).setNegativeButton("Cancel", (d, w) -> finish()));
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
    }

    private void say(String text) {
        show(new AlertDialog.Builder(this).setMessage(text).setPositiveButton("OK", (d, w) -> finish()));
    }

    private List<Uri> photos() {
        List<Uri> found = new ArrayList<>();
        try (Cursor c = getContentResolver().query(Media.EXTERNAL_CONTENT_URI, new String[] {Media._ID}, Media.RELATIVE_PATH + " = ?", new String[] {Names.INSIDE}, Media.DATE_TAKEN + ", " + Media._ID)) {
            while (c != null && c.moveToNext()) found.add(ContentUris.withAppendedId(Media.EXTERNAL_CONTENT_URI, c.getLong(0)));
        }
        return found;
    }

    private void start(List<Uri> photos, boolean move) {
        show(new AlertDialog.Builder(this).setMessage("0 of " + photos.size()).setNegativeButton("Stop", (d, w) -> stop = true));
        new Thread(() -> {
            int done = 0;
            String trouble = "";
            try {
                for (Uri u : photos) {
                    if (stop) break;
                    copy(u, move);
                    String now = ++done + " of " + photos.size();
                    runOnUiThread(() -> shown.setMessage(now));
                }
            } catch (IOException | RuntimeException e) {
                Log.e(CameraActivity.TAG, "a photo did not get onto the card", e);
                trouble = " Then it stopped: " + e.getMessage();
            }
            String end = done + " of " + photos.size() + " photos were " + (move ? "moved." : "copied.") + trouble;
            Log.i(CameraActivity.TAG, end);
            runOnUiThread(() -> say(end));
        }, "to the card").start();
    }

    private void copy(Uri from, boolean move) throws IOException {
        ContentResolver files = getContentResolver();
        SharedPreferences copied = getSharedPreferences("copied", MODE_PRIVATE); // so that a second try makes no second copy
        String before = copied.getString(from.toString(), null);
        Uri to = before == null ? null : Uri.parse(before);
        if (to == null || !same(from, to)) {
            Names names = Names.next(this);
            ContentValues v = new ContentValues();
            v.put(Media.DISPLAY_NAME, names.file + ".JPG");
            v.put(Media.MIME_TYPE, "image/jpeg");
            v.put(Media.RELATIVE_PATH, names.folder);
            v.put(Media.IS_PENDING, 1);
            to = files.insert(Media.EXTERNAL_CONTENT_URI, v);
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
                if (!good) files.delete(to, null, null);
            }
            if (!good) throw new IOException("the copy is not the same");
            copied.edit().putString(from.toString(), to.toString()).apply();
        }
        if (move) files.delete(from, null, null);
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
