package local.a5100.camera;

import android.content.SharedPreferences;
import android.hardware.camera2.CaptureRequest;

import static local.a5100.camera.Setting.CAMERA;

/** How the picture looks: Sony's Creative Styles, each with a contrast, a saturation and a sharpness of its own, and the Picture Effects. The values are the rows of the table in mainline/initramfs/style.h. */
final class Looks {
    private static final CaptureRequest.Key<int[]> LOOK = new CaptureRequest.Key<>("local.a5100.look", int[].class);
    private static final String[] STYLES = {"Standard", "Vivid", "Portrait", "Landscape", "Sunset", "B/W"}, STEPS = {"\u22123", "\u22122", "\u22121", "0", "+1", "+2", "+3"};
    private static final String[] EFFECTS = {"Off", "Toy Camera", "Toy Cool", "Toy Warm", "Toy Green", "Toy Magenta", "Pop Color", "Posterization", "Posteriz. B/W", "Retro Photo", "Soft High-key", "Partial Red", "Partial Green", "Partial Blue",
            "Partial Yellow", "High Contr. Mono"};
    private static final int BLACK_AND_WHITE = 5;

    private final Settings settings;
    final Setting style, contrast, saturation, sharpness, effect;
    private final Setting[] changes;
    private final int[][] kept = new int[STYLES.length][]; // the changes of each style
    private int of; // the style whose changes are in the settings now

    Looks(Settings settings, SharedPreferences saved) {
        this.settings = settings;
        effect = settings.add("effect", "Picture Effect", count(EFFECTS.length, 0), EFFECTS, 0);
        style = settings.add("style", "Creative Style", count(STYLES.length, 0), STYLES, 0);
        contrast = settings.add("contrast", "Contrast", count(STEPS.length, -3), STEPS, 0);
        saturation = settings.add("saturation", "Saturation", count(STEPS.length, -3), STEPS, 0);
        sharpness = settings.add("sharpness", "Sharpness", count(STEPS.length, -3), STEPS, 0);
        style.on(CAMERA, 6, 1);
        contrast.on(CAMERA, 6, 2);
        saturation.on(CAMERA, 6, 3);
        sharpness.on(CAMERA, 6, 4);
        effect.on(CAMERA, 6, 5);
        changes = new Setting[] {contrast, saturation, sharpness};
        for (int s = 0; s < kept.length; s++) {
            kept[s] = new int[changes.length];
            for (int c = 0; c < changes.length; c++) kept[s][c] = saved.getInt(changes[c].key + s, 0);
        }
        of = style.value();
    }

    private static int[] count(int n, int from) {
        int[] v = new int[n];
        for (int i = 0; i < n; i++) v[i] = from + i;
        return v;
    }

    /** After every change: another style brings its own contrast, saturation and sharpness back. */
    void follow() {
        int s = style.value();
        for (int c = 0; c < changes.length; c++) {
            if (s == of) kept[s][c] = changes[c].value();
            else changes[c].set(kept[s][c]);
        }
        of = s;
    }

    void save(SharedPreferences.Editor e) {
        for (int s = 0; s < kept.length; s++) for (int c = 0; c < changes.length; c++) e.putInt(changes[c].key + s, kept[s][c]);
    }

    /** The other settings are reset by Settings. */
    void reset() {
        for (int[] k : kept) java.util.Arrays.fill(k, 0);
    }

    boolean has(Setting s) {
        return s == effect || s == style || s == contrast || s == saturation || s == sharpness;
    }

    /** Whether the photographer chooses the look in this mode. */
    boolean on() {
        return settings.mode.value() != Settings.AUTO && settings.mode.value() != Settings.SCENE;
    }

    /** As in Sony's software: with an effect there is no style, and black and white has no saturation. */
    boolean counts(Setting s) {
        return on() && (s == effect || effect.value() == 0 && !(s == saturation && style.value() == BLACK_AND_WHITE));
    }

    /** Why one of these does not count now, although the mode has them. */
    String why() {
        return effect.isHeld() ? "not with RAW" : effect.value() != 0 ? "effect is on" : "not in B/W";
    }

    /** Not worth a place above live view: no effect, or the style Standard as it is. */
    boolean plain(Setting s) {
        return s == effect ? effect.value() == 0 : s == style && style.value() == 0 && contrast.value() == 0 && saturation.value() == 0 && sharpness.value() == 0;
    }

    void into(CaptureRequest.Builder b) {
        b.set(LOOK, new int[] {now(style), now(contrast), now(saturation), now(sharpness), now(effect)});
    }

    private int now(Setting s) {
        return counts(s) ? s.value() : 0;
    }
}
