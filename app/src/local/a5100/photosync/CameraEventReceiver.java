package local.a5100.photosync;

import android.app.AlarmManager;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.os.SystemClock;

public class CameraEventReceiver extends BroadcastReceiver {
    private static final long CHECK_EVERY_MS = 60000;

    @Override
    public void onReceive(Context context, Intent intent) {
        String action = String.valueOf(intent.getAction());
        EventLog.add(context, "event " + action.substring(action.lastIndexOf('.') + 1));
        if (action.endsWith(".SUSPEND")) {
            UploadService.pauseForSuspend(context);
        } else {
            startSyncing(context);
        }
    }

    static void startSyncing(Context context) {
        Intent service = new Intent(context, UploadService.class);
        context.startService(service);
        PendingIntent check = PendingIntent.getService(context, 0, service, 0);
        ((AlarmManager) context.getSystemService(Context.ALARM_SERVICE)).setRepeating(
                AlarmManager.ELAPSED_REALTIME, SystemClock.elapsedRealtime() + CHECK_EVERY_MS, CHECK_EVERY_MS, check);
    }
}
