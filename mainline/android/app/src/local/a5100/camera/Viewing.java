package local.a5100.camera;

import android.content.Context;
import android.content.SharedPreferences;

/** What can be set for playback. The names are those of Sony's menu. */
final class Viewing {
    static final int FACTS = 0, TONES = 1, PLAIN = 2;
    final Setting which, interval, repeat, first, shown, across;
    private final SharedPreferences saved;
    private final Setting[] all;

    Viewing(Context c) {
        saved = c.getSharedPreferences("playback", Context.MODE_PRIVATE);
        all = new Setting[] {
                which = make("which", "View Mode", new int[] {Shot.ALL, Shot.STILLS, Shot.MOVIES}, new String[] {"Date View", "Stills only", "Movies only"}, Shot.ALL),
                interval = make("interval", "Interval", new int[] {1, 3, 5, 10, 30}, new String[] {"1 Sec", "3 Sec", "5 Sec", "10 Sec", "30 Sec"}, 3),
                repeat = make("repeat", "Repeat", new int[] {0, 1}, new String[] {"Off", "On"}, 0),
                first = make("first", "Delete confirm.", new int[] {1, 0}, new String[] {"\"Cancel\" first", "\"Delete\" first"}, 1),
                shown = make("shown", "", new int[] {FACTS, TONES, PLAIN}, new String[3], FACTS), // the up button changes this one, the zoom lever the next
                across = make("across", "Image Index", new int[] {4, 6}, new String[] {"12 Images", "30 Images"}, 4)};
    }

    private Setting make(String key, String title, int[] values, String[] names, int first) {
        return new Setting(key, title, values, names, saved.getInt(key, first));
    }

    void save() {
        SharedPreferences.Editor e = saved.edit();
        for (Setting s : all) e.putInt(s.key, s.value());
        e.apply();
    }
}
