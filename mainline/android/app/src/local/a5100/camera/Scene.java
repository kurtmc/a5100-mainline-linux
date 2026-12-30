package local.a5100.camera;

import android.hardware.camera2.CaptureRequest;

/**
 * The scene modes, and the scenes that the mode Auto recognises (Recognition.java): what each of them presets. The camera still chooses time, ISO and mostly the aperture, within other limits.
 * Not here: Hand-held Twilight and Anti Motion Blur. They need something that puts four photos together.
 */
final class Scene {
    private static final int FREE = Setting.FREE, WIDEST = 100, AF_S = Settings.FOCUS_ONCE, AF_C = Settings.FOCUS_FOLLOW, OFF = Settings.FLASH_OFF, SLOW = Settings.FLASH_SLOW;
    private static final int AWB = CaptureRequest.CONTROL_AWB_MODE_AUTO, CLOUDY = CaptureRequest.CONTROL_AWB_MODE_CLOUDY_DAYLIGHT;
    private static final int STANDARD = 0, PORTRAIT = 2, LANDSCAPE = 3, SUNSET = 4;

    final String name;
    final int first, most, iso; // the longest time while there is more ISO, and at all, in us, and the highest ISO. 0: the camera's own
    final int aperture, brighter, focus, drive, white, flash; // values of the settings with these names, or FREE
    final int style; // the Creative Style: its place in Sony's menu, from 0 on. Nobody reads it yet

    private Scene(String name, int first, int most, int iso, int aperture, int brighter, int focus, int drive, int white, int flash, int style) {
        this.name = name;
        this.first = first;
        this.most = most;
        this.iso = iso;
        this.aperture = aperture;
        this.brighter = brighter;
        this.focus = focus;
        this.drive = drive;
        this.white = white;
        this.flash = flash;
        this.style = style;
    }

    static final Scene[] ALL = {
            //        name             first  longest     ISO  aperture  EV/3  focus  drive       white   flash  style
            new Scene("Portrait",      10000,   33333,     0,  WIDEST,   0,    AF_S,  FREE,       AWB,    FREE,  PORTRAIT), // a soft background
            new Scene("Sports Action",  2000,   16667,     0,  WIDEST,   0,    AF_C,  Drive.MANY, AWB,    OFF,   STANDARD),
            new Scene("Macro",          8000,   33333,     0,  560,      0,    AF_S,  FREE,       AWB,    FREE,  STANDARD), // so near, only a thin part would be sharp with an open aperture
            new Scene("Landscape",         0,       0,   800,  FREE,     0,    AF_S,  FREE,       AWB,    OFF,   LANDSCAPE),
            new Scene("Sunset",            0,       0,     0,  FREE,    -1,    AF_S,  FREE,       CLOUDY, OFF,   SUNSET), // keeps the red that the automatic white balance takes away
            new Scene("Night Scene",       0, 2000000,   400,  FREE,    -3,    AF_S,  FREE,       AWB,    OFF,   STANDARD), // from a tripod. It stays dark
            new Scene("Night Portrait",    0,  250000,     0,  FREE,     0,    AF_S,  FREE,       AWB,    SLOW,  PORTRAIT),
    };
    static final Scene NEAR = new Scene("Macro", 8000, 0, 0, 560, 0, FREE, FREE, FREE, FREE, STANDARD);
    static final Scene BACKLIGHT = new Scene("Backlight", 0, 0, 0, FREE, 2, FREE, FREE, FREE, FREE, STANDARD);
    static final Scene MOVING = new Scene("Moving", 4000, 0, 0, FREE, 0, FREE, FREE, FREE, FREE, STANDARD);
    static final Scene DARK = new Scene("Low Light", 0, 0, 0, FREE, 0, FREE, FREE, FREE, FREE, STANDARD);

    /** Whether a camera has what it is about. */
    boolean works(boolean canFlash) {
        return canFlash || flash != SLOW;
    }

    /** The settings get what the scene presets. Null: they are free again. */
    static void preset(Scene s, Settings to) {
        to.isoMost.hold(s == null || s.iso == 0 ? FREE : s.iso);
        to.aperture.hold(s == null || !to.canAperture ? FREE : s.aperture);
        to.brighter.hold(s == null ? FREE : s.brighter);
        to.focus.hold(s == null ? FREE : s.focus);
        to.drive.hold(s == null ? FREE : s.drive);
        to.white.hold(s == null ? FREE : s.white);
        to.flash.hold(s == null ? FREE : s.flash);
    }

    static void into(CaptureRequest.Builder b, Scene s) {
        b.set(Settings.TIME_FIRST, s == null ? 0 : s.first);
        b.set(Settings.TIME_MOST, s == null ? 0 : s.most);
    }
}
