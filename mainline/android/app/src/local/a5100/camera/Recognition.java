package local.a5100.camera;

import android.hardware.camera2.CaptureResult;

/**
 * What makes the mode Auto more than P: it recognises some scenes by what live view measures and presets for them what a photographer would.
 * Not here, because nothing measures it: faces (Portrait, Infant, Backlight Portrait, Night Portrait), Landscape, and whether the camera stands on a tripod (Night Scene).
 */
final class Recognition {
    private static final int TIMES = 3; // it has to be the same so often, about a fifth of a second apart, before it counts
    private static final float NEAR = 2.5f; // dioptres: 40 cm
    private static final int BEHIND = 5, MOVES = 120; // thirds of a stop, and thousandths of the picture
    private static final long DARK = 30000000; // ns. Auto takes a longer time only when there is no more ISO

    private Scene seen;
    private int times;

    /** Whether the scene has become another one. It is in settings.recognised then. */
    boolean look(CaptureResult r, Settings settings) {
        Scene is = recognise(r, settings.recognised);
        times = is == seen ? times + 1 : 1;
        seen = is;
        if (is == settings.recognised || times < TIMES) return false;
        settings.recognised = is;
        settings.preset();
        return true;
    }

    /** now: what it is taken for. To stay, it needs a little less than to come, or it would come and go at the limit. */
    private static Scene recognise(CaptureResult r, Scene now) {
        Float distance = r.get(CaptureResult.LENS_FOCUS_DISTANCE);
        Integer behind = r.get(Settings.BACKLIT), moves = r.get(Settings.MOVING);
        Long time = r.get(Settings.PHOTO_TIME);
        if (distance != null && distance > (now == Scene.NEAR ? NEAR * .8f : NEAR)) return Scene.NEAR;
        if (behind != null && behind >= (now == Scene.BACKLIGHT ? BEHIND - 2 : BEHIND)) return Scene.BACKLIGHT; // it gets brighter then, and the rest has no room for that
        if (moves != null && moves > (now == Scene.MOVING ? MOVES / 2 : MOVES)) return Scene.MOVING;
        if (time != null && time > (now == Scene.DARK ? DARK * 4 / 5 : DARK)) return Scene.DARK;
        return null;
    }
}
