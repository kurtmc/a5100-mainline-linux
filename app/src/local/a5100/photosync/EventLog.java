package local.a5100.photosync;

import android.content.Context;
import android.os.SystemClock;
import android.util.Log;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

final class EventLog {
    private static final int MAX_BYTES = 64 * 1024;

    private EventLog() {}

    static synchronized void add(Context context, String message) {
        String line = new SimpleDateFormat("MM-dd HH:mm:ss", Locale.US).format(new Date())
                + " up" + SystemClock.elapsedRealtime() / 1000 + "s " + message;
        Log.i("PhotoSync", line);
        File file = context.getFileStreamPath("events.txt");
        try {
            FileOutputStream out = new FileOutputStream(file, file.length() < MAX_BYTES);
            try {
                out.write((line + "\n").getBytes("UTF-8"));
            } finally {
                out.close();
            }
        } catch (IOException e) {
            Log.e("PhotoSync", "cannot write the event log", e);
        }
    }

    static synchronized String tail(Context context, int lines) {
        try {
            String[] all = Streams.readText(new FileInputStream(context.getFileStreamPath("events.txt"))).split("\n");
            StringBuilder text = new StringBuilder();
            for (int i = Math.max(0, all.length - lines); i < all.length; i++) {
                text.append(all[i]).append('\n');
            }
            return text.toString();
        } catch (IOException e) {
            return "";
        }
    }
}
