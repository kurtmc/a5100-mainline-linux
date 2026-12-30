package local.a5100.camera;

import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Environment;
import android.os.ParcelFileDescriptor;
import android.os.StatFs;
import android.os.SystemClock;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.util.Locale;
import java.util.TreeMap;

/**
 * The folder and the name of a new photo, after the standard that all cameras share (DCF): DCIM/101MSDCF/DSC01234.JPG, as Sony's software makes them with "File Number: Series".
 * The number goes on after the highest one on the card and never comes again, not even when its photo was deleted. After 9999 comes 1 in a new folder. What belongs to one photo has one name with different endings.
 * CARD is the DCIM folder of the memory card (mainline/android/card.sh). Apps can only read the names in it. Android's photo collection shows it as DCIM/Card. Without it photos go into DCIM/Camera, which is inside of data.img.
 */
final class Names {
    static final String ON_CARD = Environment.DIRECTORY_DCIM + "/Card/", INSIDE = Environment.DIRECTORY_DCIM + "/Camera/";
    private static final File CARD = new File("/data/a5100/card");
    private static final String FOLDER = "MSDCF"; // as in Sony's software, behind the folder's number
    private static final int EACH = 10000, PATIENCE = 120000; // ms

    private static int last; // the folder's number times EACH, and the photo's

    final String folder, file; // for RELATIVE_PATH, and for DISPLAY_NAME with ".JPG" or another ending behind it

    private Names(String folder, String file) {
        this.folder = folder;
        this.file = file;
    }

    /** Looks at the card only once, because nobody else writes photos there while the app runs. If somebody does, Android's photo collection takes the next free name. It never writes over a file. */
    static synchronized Names next(Context context) throws IOException {
        SharedPreferences kept = context.getSharedPreferences("names", Context.MODE_PRIVATE);
        if (last == 0) last = Math.max(kept.getInt("last", 0), highest(CARD));
        last = after(CARD, last);
        kept.edit().putInt("last", last).apply();
        return new Names(isCard() ? ON_CARD + last / EACH + FOLDER : INSIDE, String.format(Locale.ROOT, "DSC%05d", last % EACH));
    }

    static int after(File card, int last) throws IOException {
        return (last + 1) % EACH != 0 ? last + 1 : free(folders(card), last / EACH + 1) * EACH + 1;
    }

    /** The highest number in the last of Sony's folders. If nothing is in it yet, the numbers go on from the folder before. */
    static int highest(File card) throws IOException {
        TreeMap<Integer, String> folders = folders(card);
        int newest = 0;
        for (int f : folders.descendingKeySet()) {
            if (!folders.get(f).endsWith(FOLDER)) continue;
            if (newest == 0) newest = f;
            int n = 0;
            for (String name : names(new File(card, folders.get(f)))) if (name.matches("\\w{4}\\d{4}\\.\\w{3}")) n = Math.max(n, Integer.parseInt(name.substring(4, 8)));
            if (n > 0) return newest * EACH + (n == EACH - 1 && f != newest ? 0 : n);
        }
        return (newest != 0 ? newest : free(folders, 100)) * EACH;
    }

    /** The first number from n on that no folder has. No two folders may have the same one, whoever made them. */
    private static int free(TreeMap<Integer, String> folders, int n) throws IOException {
        while (folders.containsKey(n)) n++;
        if (n > 999) throw new IOException("no folder number is left");
        return n;
    }

    private static TreeMap<Integer, String> folders(File card) {
        TreeMap<Integer, String> found = new TreeMap<>();
        for (String name : names(card)) if (name.matches("[1-9]\\d\\d\\w{5}")) found.put(Integer.parseInt(name.substring(0, 3)), name);
        return found;
    }

    private static String[] names(File folder) {
        String[] names = folder.list();
        if (names == null) return new String[0];
        for (int i = 0; i < names.length; i++) names[i] = names[i].toUpperCase(Locale.ROOT);
        return names;
    }

    static boolean isCard() {
        return CARD.isDirectory();
    }

    /** The bytes that are left where the next photo goes. */
    static long free() {
        return new StatFs((isCard() ? CARD : Environment.getDataDirectory()).getPath()).getAvailableBytes();
    }

    /** A new entry in Android's photo collection. Android brings that up after the camera app, now and then only at the second try. A photo that is taken before waits for it. */
    static Uri insert(ContentResolver files, Uri list, ContentValues v) {
        long end = SystemClock.elapsedRealtime() + PATIENCE;
        while (true) {
            try {
                return files.insert(list, v);
            } catch (IllegalArgumentException e) { // "Volume external_primary not found"
                if (SystemClock.elapsedRealtime() > end) throw e;
                SystemClock.sleep(300);
            }
        }
    }

    /** Takes a finished file out of the memory onto the card, with the card's lists. */
    static void sync(ContentResolver files, Uri uri) throws IOException {
        try (ParcelFileDescriptor f = files.openFileDescriptor(uri, "r")) {
            f.getFileDescriptor().sync();
        }
    }

    /** The same beside the next photo. Without it Android waits up to half a minute, and a power cut would cost all photos until then. */
    static void flush(ContentResolver files, Uri uri) {
        new Thread(() -> {
            long start = System.nanoTime();
            try {
                sync(files, uri);
                Log.i(CameraActivity.TAG, "on the card after " + (System.nanoTime() - start) / 1000000 + " ms: " + uri);
            } catch (IOException | RuntimeException e) {
                Log.w(CameraActivity.TAG, "not on the card yet: " + uri, e);
            }
        }, "flush").start();
    }
}
