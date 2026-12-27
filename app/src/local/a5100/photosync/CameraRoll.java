package local.a5100.photosync;

import android.os.Environment;
import java.io.File;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;

final class CameraRoll {
    private CameraRoll() {}

    /** Null when the card is absent or not mounted, which differs from a card with no photos. */
    static List<Photo> list() {
        File[] folders = new File(Environment.getExternalStorageDirectory(), "DCIM").listFiles();
        if (folders == null) {
            return null;
        }
        List<Photo> photos = new ArrayList<Photo>();
        for (File folder : folders) {
            File[] files = folder.listFiles();
            if (files != null) {
                addPhotos(files, photos);
            }
        }
        Collections.sort(photos, new Comparator<Photo>() {
            @Override
            public int compare(Photo a, Photo b) {
                long x = a.file.lastModified();
                long y = b.file.lastModified();
                return x < y ? -1 : x > y ? 1 : a.file.compareTo(b.file);
            }
        });
        return photos;
    }

    private static void addPhotos(File[] files, List<Photo> photos) {
        Set<String> names = new HashSet<String>();
        for (File file : files) {
            names.add(file.getName().toLowerCase(Locale.US));
        }
        for (File file : files) {
            String name = file.getName().toLowerCase(Locale.US);
            boolean jpeg = name.endsWith(".jpg");
            boolean rawOnly = name.endsWith(".arw") && !names.contains(name.replace(".arw", ".jpg"));
            if ((jpeg || rawOnly) && file.length() > 0) {
                photos.add(new Photo(file));
            }
        }
    }
}
