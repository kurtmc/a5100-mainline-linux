package local.a5100.camera;

import android.content.SharedPreferences;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.CaptureResult;
import android.os.SystemClock;

/** The white balances of Sony's menu, a measured one, and the fine tuning, of which each has its own. Android has no words for some of them, so the camera gets gains for red and blue, 256 is 1. */
final class WhiteBalance {
    /** What the camera is told: gains for red and blue or 0, steps to amber, steps to green, and a number that is new when the middle of the picture has to be measured. */
    private static final CaptureRequest.Key<int[]> WHITE = new CaptureRequest.Key<>("local.a5100.white", int[].class);
    /** The number of the last measurement that is done, and its gains, 0 if it did not work. */
    private static final CaptureResult.Key<int[]> MEASURED = new CaptureResult.Key<>("local.a5100.whiteMeasured", int[].class);
    static final int KELVIN = -1, CUSTOM = 21, SETUP = 22, MOST = 9; // MOST: steps of fine tuning, each way
    static final int[] STEPS = java.util.stream.IntStream.rangeClosed(-MOST, MOST).toArray();
    private static final int RED = 690, BLUE = 428; // daylight, for "Custom" until something is measured
    private static final int AUTO = CaptureRequest.CONTROL_AWB_MODE_AUTO, WARM = CaptureRequest.CONTROL_AWB_MODE_WARM_FLUORESCENT, COOL = CaptureRequest.CONTROL_AWB_MODE_FLUORESCENT, DAY = 11, DAYLIGHT = 12, FLASH = 13;
    static final int[] VALUES = {AUTO, CaptureRequest.CONTROL_AWB_MODE_DAYLIGHT, CaptureRequest.CONTROL_AWB_MODE_SHADE, CaptureRequest.CONTROL_AWB_MODE_CLOUDY_DAYLIGHT, CaptureRequest.CONTROL_AWB_MODE_INCANDESCENT,
            WARM, COOL, DAY, DAYLIGHT, FLASH, KELVIN, CUSTOM, SETUP};
    static final String[] NAMES = {"AWB", "Daylight", "Shade", "Cloudy", "Incandescent", "Fl. Warm White", "Fl. Cool White", "Fl. Day White", "Fl. Daylight", "Flash", "Kelvin", "Custom", "Custom Setup"};

    private final SharedPreferences saved;
    private final Setting white, amber, green;
    private int red, blue, asked; // of "Custom". asked: the last measurement that somebody wanted
    private int tuned; // the white balance that the fine tuning belongs to

    WhiteBalance(SharedPreferences saved, Setting white, Setting amber, Setting green) {
        this.saved = saved;
        this.white = white;
        this.amber = amber;
        this.green = green;
        red = saved.getInt("whiteRed", RED);
        blue = saved.getInt("whiteBlue", BLUE);
        tuned = white.value();
    }

    /** What this camera's own software uses, from the public list of white balances of darktable. Null: Android has a word for it. */
    private int[] gains() {
        switch (white.value()) {
            case WARM: return new int[] {504, 764};
            case COOL: return new int[] {628, 633};
            case DAY: return new int[] {665, 454};
            case DAYLIGHT: return new int[] {743, 410};
            case FLASH: return new int[] {778, 397};
            case CUSTOM:
            case SETUP: return new int[] {red, blue};
            default: return null;
        }
    }

    /** If another white balance was chosen, the fine tuning is now the one that belongs to it. */
    void follow() {
        if (white.value() == tuned) return;
        saved.edit().putInt("amber" + tuned, amber.value()).putInt("green" + tuned, green.value()).apply();
        tuned = white.value();
        amber.set(saved.getInt("amber" + tuned, 0));
        green.set(saved.getInt("green" + tuned, 0));
    }

    /** counts: whether the photographer's choice counts in this mode. */
    void into(CaptureRequest.Builder b, boolean counts) {
        int[] gains = counts ? gains() : null;
        b.set(WHITE, new int[] {gains == null ? 0 : gains[0], gains == null ? 0 : gains[1], counts ? amber.value() : 0, counts ? green.value() : 0, asked});
        b.set(CaptureRequest.CONTROL_AWB_MODE, !counts || gains != null || white.value() == KELVIN ? AUTO : white.value());
    }

    /** From now on the camera is asked to measure. */
    void measure() {
        asked = (int) SystemClock.uptimeMillis();
    }

    /** Whether the measurement is done. If it worked, "Custom" has it now. */
    boolean isMeasured(CaptureResult r) {
        int[] m = r.get(MEASURED);
        if (m == null || m.length < 3 || m[0] != asked) return false;
        if (m[1] == 0) return true;
        red = m[1];
        blue = m[2];
        saved.edit().putInt("whiteRed", red).putInt("whiteBlue", blue).apply();
        white.set(CUSTOM);
        return true;
    }

    /** As Sony's cameras write it: A2 G1. Nothing without fine tuning. */
    String tuning() {
        return (amber.value() == 0 ? "" : " " + amber.name()) + (green.value() == 0 ? "" : " " + green.name());
    }

    /** Every white balance forgets its fine tuning, and "Custom" what was measured. */
    void reset() {
        SharedPreferences.Editor e = saved.edit().remove("whiteRed").remove("whiteBlue");
        for (int v : VALUES) e.remove("amber" + v).remove("green" + v);
        e.apply();
        red = RED;
        blue = BLUE;
        tuned = white.value();
    }

    /** The names of the steps: B9 .. 0 .. A9. */
    static String[] names(char less, char more) {
        String[] n = new String[STEPS.length];
        for (int i = 0; i < n.length; i++) n[i] = STEPS[i] == 0 ? "0" : (STEPS[i] < 0 ? "" + less : "" + more) + Math.abs(STEPS[i]);
        return n;
    }
}
