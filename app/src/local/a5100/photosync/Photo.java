package local.a5100.photosync;

import java.io.File;

final class Photo {
    final File file;
    /** Sony reuses names such as DSC00001 after a counter reset, so size and time are part of the identity. */
    final String key;

    Photo(File file) {
        this.file = file;
        this.key = file.getName() + "|" + file.length() + "|" + file.lastModified();
    }
}
