package local.a5100.camera;

import android.content.ContentResolver;
import android.content.ContentUris;
import android.database.Cursor;
import android.net.Uri;
import android.provider.MediaStore;
import android.util.Log;

import java.time.Instant;
import java.time.LocalDate;
import java.time.LocalDateTime;
import java.time.ZoneId;
import java.util.ArrayList;
import java.util.List;

/** A photo or a movie on the card. */
final class Shot {
    static final int ALL = 0, STILLS = 1, MOVIES = 2;
    /** Only what lies in the folders for cameras and for movies. Playback shows nothing else, and what it deletes or changes has to fulfil this once more. */
    static final String MINE = "(" + MediaStore.MediaColumns.RELATIVE_PATH + " LIKE 'DCIM/%' OR " + MediaStore.MediaColumns.RELATIVE_PATH + " LIKE 'Movies/%')";
    /** Protected files have Android's mark for favourites. Android's own cleaning up leaves these alone, too. */
    static final String KEPT = MediaStore.MediaColumns.IS_FAVORITE;

    final Uri uri;
    final String name, type;
    final boolean movie;
    final LocalDateTime taken;
    final int width, height, length; // as in the file. length: of a movie, in ms
    int turned; // so many degrees clockwise until the top is up
    boolean kept; // protected
    volatile String[] facts; // how it was taken, once somebody has asked
    volatile Tones tones;

    private Shot(Cursor c) {
        movie = c.getInt(1) == MediaStore.Files.FileColumns.MEDIA_TYPE_VIDEO;
        uri = ContentUris.withAppendedId(movie ? MediaStore.Video.Media.EXTERNAL_CONTENT_URI : MediaStore.Images.Media.EXTERNAL_CONTENT_URI, c.getLong(0));
        name = c.getString(2);
        taken = LocalDateTime.ofInstant(Instant.ofEpochMilli(c.isNull(3) ? c.getLong(4) * 1000 : c.getLong(3)), ZoneId.systemDefault()); // the file does not know it if the clock was never set
        width = c.getInt(5);
        height = c.getInt(6);
        length = c.getInt(7);
        turned = c.getInt(8);
        kept = c.getInt(9) != 0;
        type = c.isNull(10) ? "" : c.getString(10);
    }

    LocalDate day() {
        return taken.toLocalDate();
    }

    /** What is there, the oldest first. which: ALL, STILLS or MOVIES */
    static List<Shot> all(ContentResolver files, int which) {
        String types = which == STILLS ? " IN (1)" : which == MOVIES ? " IN (3)" : " IN (1,3)"; // MEDIA_TYPE_IMAGE, MEDIA_TYPE_VIDEO
        List<Shot> list = new ArrayList<>();
        String[] what = {"_id", MediaStore.Files.FileColumns.MEDIA_TYPE, MediaStore.MediaColumns.DISPLAY_NAME, MediaStore.MediaColumns.DATE_TAKEN, MediaStore.MediaColumns.DATE_ADDED, MediaStore.MediaColumns.WIDTH, MediaStore.MediaColumns.HEIGHT,
                MediaStore.MediaColumns.DURATION, MediaStore.MediaColumns.ORIENTATION, KEPT, MediaStore.MediaColumns.MIME_TYPE};
        try (Cursor c = files.query(MediaStore.Files.getContentUri(MediaStore.VOLUME_EXTERNAL), what, MINE + " AND " + MediaStore.Files.FileColumns.MEDIA_TYPE + types, null, "_id")) {
            while (c != null && c.moveToNext()) list.add(new Shot(c));
        } catch (RuntimeException e) {
            Log.e(CameraActivity.TAG, "no list of photos", e);
        }
        list.sort((a, b) -> a.taken.compareTo(b.taken)); // keeps the order of the numbers within a second
        return list;
    }
}
