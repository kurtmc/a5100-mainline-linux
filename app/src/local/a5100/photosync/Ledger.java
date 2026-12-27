package local.a5100.photosync;

import android.content.Context;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Collection;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/** Photos that need no upload, one key per line, in internal storage so the SD card is never written. */
final class Ledger {
    private final File file;
    private final Set<String> keys = new HashSet<String>();

    Ledger(Context context) throws IOException {
        file = context.getFileStreamPath("ledger.txt");
        if (file.exists()) {
            Collections.addAll(keys, Streams.readText(new FileInputStream(file)).split("\n"));
        }
    }

    boolean isNew() {
        return !file.exists();
    }

    List<Photo> missingFrom(List<Photo> photos) {
        List<Photo> missing = new ArrayList<Photo>();
        for (Photo photo : photos) {
            if (!keys.contains(photo.key)) {
                missing.add(photo);
            }
        }
        return missing;
    }

    void add(Collection<Photo> photos) throws IOException {
        // The leading newline keeps a line torn by a power cut from swallowing the next key.
        StringBuilder text = new StringBuilder("\n");
        for (Photo photo : photos) {
            text.append(photo.key).append('\n');
        }
        FileOutputStream out = new FileOutputStream(file, true);
        try {
            out.write(text.toString().getBytes("UTF-8"));
            out.getFD().sync();
        } finally {
            out.close();
        }
        for (Photo photo : photos) {
            keys.add(photo.key);
        }
    }
}
