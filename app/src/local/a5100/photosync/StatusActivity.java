package local.a5100.photosync;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.os.Handler;
import android.view.KeyEvent;
import android.widget.TextView;

public class StatusActivity extends Activity {
    private static final int SCAN_ENTER = 232;
    private static final int SCAN_MENU = 514;
    private static final int SCAN_TRASH = 595;
    private static final int SCAN_SOFT_KEY_2 = 513;
    private static final int LOG_LINES = 14;

    private final Handler handler = new Handler();
    private final Runnable refresh = new Runnable() {
        @Override
        public void run() {
            view.setText("Photo Sync: " + UploadService.status
                    + "\n\nCentre button: Wi-Fi settings    Menu or trash: exit\n\n"
                    + EventLog.tail(StatusActivity.this, LOG_LINES));
            handler.postDelayed(this, 1000);
        }
    };
    private TextView view;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        view = new TextView(this);
        view.setPadding(16, 16, 16, 16);
        setContentView(view);
    }

    @Override
    protected void onResume() {
        super.onResume();
        sendBroadcast(new Intent("com.android.server.DAConnectionManagerService.AppInfoReceive")
                .putExtra("package_name", getComponentName().getPackageName())
                .putExtra("class_name", getComponentName().getClassName()));
        EventLog.add(this, "app opened");
        CameraEventReceiver.startSyncing(this);
        handler.post(refresh);
    }

    @Override
    protected void onPause() {
        handler.removeCallbacks(refresh);
        super.onPause();
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event) {
        return isOurs(event) || super.onKeyDown(keyCode, event);
    }

    @Override
    public boolean onKeyUp(int keyCode, KeyEvent event) {
        if (event.getScanCode() == SCAN_ENTER) {
            startActivity(new Intent("com.sony.scalar.app.wifisettings.WifiSettings"));
            return true;
        }
        if (isOurs(event)) {
            finish();
            return true;
        }
        return super.onKeyUp(keyCode, event);
    }

    private static boolean isOurs(KeyEvent event) {
        int code = event.getScanCode();
        return code == SCAN_ENTER || code == SCAN_MENU || code == SCAN_TRASH || code == SCAN_SOFT_KEY_2;
    }
}
