package local.a5100.photosync;

import android.app.IntentService;
import android.content.Context;
import android.content.Intent;
import android.net.ConnectivityManager;
import android.net.NetworkInfo;
import android.net.wifi.WifiManager;
import android.os.PowerManager;
import java.io.IOException;
import java.util.Collections;
import java.util.List;

/** IntentService runs one pass at a time, so overlapping triggers never upload the same photo twice. */
public class UploadService extends IntentService {
    private static final int NETWORK_WAIT_SECONDS = 60;
    private static final int MAX_FAILURES_PER_PASS = 3;

    static volatile String status = "idle";
    private static volatile boolean wifiIsOurs;
    private static volatile boolean suspended;

    public UploadService() {
        super("upload");
    }

    static void pauseForSuspend(Context context) {
        suspended = true;
        if (wifiIsOurs) {
            wifi(context).setWifiEnabled(false);
        }
    }

    @Override
    protected void onHandleIntent(Intent intent) {
        suspended = false;
        try {
            Ledger ledger = new Ledger(this);
            List<Photo> photos = CameraRoll.list();
            if (photos == null) {
                status = "no memory card";
                return;
            }
            if (ledger.isNew()) {
                ledger.add(photos);
                EventLog.add(this, "first run, leaving " + photos.size() + " existing photos alone");
            }
            List<Photo> pending = ledger.missingFrom(photos);
            if (!pending.isEmpty()) {
                uploadAll(pending, ledger);
            }
            int left = ledger.missingFrom(photos).size();
            status = left == 0 ? "all photos uploaded" : left + " photos waiting";
        } catch (IOException e) {
            status = "error: " + e.getMessage();
            EventLog.add(this, status);
        }
    }

    private void uploadAll(List<Photo> pending, Ledger ledger) throws IOException {
        PowerManager.WakeLock awake = ((PowerManager) getSystemService(POWER_SERVICE))
                .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "PhotoSync");
        awake.acquire();
        setAutoPowerOff(false);
        wifiIsOurs = !wifi(this).isWifiEnabled();
        try {
            status = "connecting for " + pending.size() + " photos";
            EventLog.add(this, status);
            if (wifiIsOurs) {
                wifi(this).setWifiEnabled(true);
            }
            if (!waitForNetwork()) {
                EventLog.add(this, "no Wi-Fi connection");
                return;
            }
            GooglePhotos google = new GooglePhotos(Config.load(this));
            int failures = 0;
            for (int i = 0; i < pending.size() && !suspended && failures < MAX_FAILURES_PER_PASS; i++) {
                Photo photo = pending.get(i);
                status = "uploading " + (i + 1) + " of " + pending.size();
                try {
                    google.upload(photo.file);
                    ledger.add(Collections.singletonList(photo));
                    EventLog.add(this, "uploaded " + photo.file.getName());
                } catch (GooglePhotos.RejectedException e) {
                    EventLog.add(this, "rejected " + photo.file.getName() + ": " + e.getMessage());
                } catch (IOException e) {
                    failures++;
                    EventLog.add(this, "failed " + photo.file.getName() + ": " + e);
                }
            }
        } finally {
            if (wifiIsOurs) {
                wifi(this).setWifiEnabled(false);
                wifiIsOurs = false;
            }
            setAutoPowerOff(true);
            awake.release();
        }
    }

    private boolean waitForNetwork() {
        ConnectivityManager network = (ConnectivityManager) getSystemService(CONNECTIVITY_SERVICE);
        for (int i = 0; i < NETWORK_WAIT_SECONDS && !suspended; i++) {
            NetworkInfo active = network.getActiveNetworkInfo();
            if (active != null && active.isConnected()) {
                return true;
            }
            try {
                Thread.sleep(1000);
            } catch (InterruptedException e) {
                return false;
            }
        }
        return false;
    }

    private void setAutoPowerOff(boolean enabled) {
        sendBroadcast(new Intent("com.android.server.DAConnectionManagerService.apo")
                .putExtra("apo_info", enabled ? "APO/NORMAL" : "APO/NO"));
    }

    private static WifiManager wifi(Context context) {
        return (WifiManager) context.getApplicationContext().getSystemService(Context.WIFI_SERVICE);
    }
}
