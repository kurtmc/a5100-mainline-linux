package local.a5100.camera;

import android.app.Activity;
import android.content.Intent;
import android.os.Build;
import android.provider.Settings;
import android.util.Log;

import java.util.Arrays;
import java.util.List;

/** The lines of the menu that are no settings of the camera, most of them in Setup. What Android has pages for is only a way to them. */
final class Setup {
    private Setup() {}

    static List<Setting> lines(Activity a, Runnable magnifier, Runnable playback, Runnable home, Runnable camera, Runnable all) {
        Setting reset = new Setting("reset", "Setting Reset", new int[] {0, 1, 2}, new String[] {"Cancel", "Camera Settings Reset", "Initialize"}, 0);
        reset.go = () -> {
            if (reset.value() != 0) (reset.value() == 1 ? camera : all).run();
            reset.reset();
        };
        return Arrays.asList(
                new Setting("Focus Magnifier", "", magnifier).on(Setting.CAMERA, 5, 2),
                new Setting("Playback", "", playback).on(Setting.SETUP, 1, 5),
                new Setting("Android", "", home).on(Setting.SETUP, 1, 6),
                new Setting("Wi-Fi", "", page(a, Settings.ACTION_WIFI_SETTINGS)).on(Setting.SETUP, 2, 1),
                new Setting("Language", "", page(a, Settings.ACTION_LOCALE_SETTINGS)).on(Setting.SETUP, 2, 2),
                new Setting("Date/Time Setup", "", page(a, Settings.ACTION_DATE_SETTINGS)).on(Setting.SETUP, 2, 3),
                new Setting("Photos to Card", "", () -> a.startActivity(new Intent(a, ToCardActivity.class))).on(Setting.SETUP, 2, 5),
                new Setting("Version", "Android " + Build.VERSION.RELEASE + ", Linux " + System.getProperty("os.version").split("-")[0], () -> {}).on(Setting.SETUP, 2, 6),
                reset.on(Setting.SETUP, 2, 7));
    }

    private static Runnable page(Activity a, String action) {
        return () -> {
            try {
                a.startActivity(new Intent(action));
            } catch (RuntimeException e) {
                Log.w(CameraActivity.TAG, "Android has no page for this", e);
            }
        };
    }
}
