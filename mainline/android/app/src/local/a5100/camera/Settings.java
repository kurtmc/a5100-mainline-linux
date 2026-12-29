package local.a5100.camera;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Rect;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.CaptureResult;
import android.hardware.camera2.params.MeteringRectangle;
import android.util.Range;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/** Everything the photographer can set, which of it counts in which mode, and how the camera is told. The names of the camera's own keys are in mainline/android/camera/service.cc. */
final class Settings {
    static final CaptureRequest.Key<Long> TIME = new CaptureRequest.Key<>("local.a5100.time", Long.class);
    static final CaptureRequest.Key<Integer> ISO = new CaptureRequest.Key<>("local.a5100.iso", Integer.class), KELVIN = new CaptureRequest.Key<>("local.a5100.kelvin", Integer.class),
            METERING = new CaptureRequest.Key<>("local.a5100.metering", Integer.class), ZOOM = new CaptureRequest.Key<>("local.a5100.zoom", Integer.class), LINES = new CaptureRequest.Key<>("local.a5100.lines", Integer.class),
            PEAKING = new CaptureRequest.Key<>("local.a5100.peaking", Integer.class), CLOSER = new CaptureRequest.Key<>("local.a5100.closer", Integer.class), HALF = new CaptureRequest.Key<>("local.a5100.half", Integer.class);
    static final CaptureRequest.Key<Integer> WARMER = new CaptureRequest.Key<>("local.a5100.warmer", Integer.class);
    static final CaptureRequest.Key<Integer> TIME_FIRST = new CaptureRequest.Key<>("local.a5100.timeFirst", Integer.class), TIME_MOST = new CaptureRequest.Key<>("local.a5100.timeMost", Integer.class);
    static final CaptureRequest.Key<Integer> ISO_MOST = new CaptureRequest.Key<>("local.a5100.isoMost", Integer.class);
    static final CaptureResult.Key<Integer> MOVING = new CaptureResult.Key<>("local.a5100.moving", Integer.class), BACKLIT = new CaptureResult.Key<>("local.a5100.backlit", Integer.class);
    static final CaptureResult.Key<Integer> TAKEN = new CaptureResult.Key<>("local.a5100.taken", Integer.class);
    static final CaptureRequest.Key<Float> APERTURE = new CaptureRequest.Key<>("local.a5100.aperture", Float.class);
    static final CaptureResult.Key<Long> PHOTO_TIME = new CaptureResult.Key<>("local.a5100.photoTime", Long.class);
    static final CaptureResult.Key<Integer> PHOTO_ISO = new CaptureResult.Key<>("local.a5100.photoIso", Integer.class), OFF = new CaptureResult.Key<>("local.a5100.off", Integer.class);
    static final CaptureResult.Key<Float> PHOTO_APERTURE = new CaptureResult.Key<>("local.a5100.photoAperture", Float.class), FOCAL = new CaptureResult.Key<>("local.a5100.focal", Float.class);
    static final CaptureResult.Key<int[]> BARS = new CaptureResult.Key<>("local.a5100.bars", int[].class);
    private static final CameraCharacteristics.Key<Integer> ABLE = new CameraCharacteristics.Key<>("local.a5100.able", Integer.class);

    static final int AUTO = 0, P = 1, A = 2, S = 3, M = 4;
    static final int SCENE = 5;
    static final int HALF_AUTO = 0, HALF_ON = 1, HALF_OFF = 2; // the shutter button half pressed holds the exposure. Auto: not in AF-C
    static final int FOCUS_ONCE = 0, FOCUS_FOLLOW = 1, FOCUS_BY_HAND = 2;
    static final int WIDE = 0, CENTRE = 180, SPOT = 100; // the size of the focus area, in thousandths of the picture's width
    static final int FLASH_OFF = 0, FLASH_AUTO = 1, FLASH_ON = 2;
    static final int PLAIN = 0, DETAILS = 1, HISTOGRAM = 2;
    private static final int KELVIN_BY_HAND = 1;

    /** Exact times are a third of a stop apart: 2 to the power of 15/3 seconds, 14/3 and so on. Everybody calls them by these names. */
    private static final String[] TIMES = {"30\"", "25\"", "20\"", "15\"", "13\"", "10\"", "8\"", "6\"", "5\"", "4\"", "3.2\"", "2.5\"", "2\"", "1.6\"", "1.3\"", "1\"", "0.8\"", "0.6\"", "0.5\"", "0.4\"", "1/3", "1/4", "1/5", "1/6",
            "1/8", "1/10", "1/13", "1/15", "1/20", "1/25", "1/30", "1/40", "1/50", "1/60", "1/80", "1/100", "1/125", "1/160", "1/200", "1/250", "1/320", "1/400", "1/500", "1/640", "1/800", "1/1000", "1/1250", "1/1600", "1/2000",
            "1/2500", "1/3200", "1/4000"};
    private static final String[] APERTURES = {"1.4", "1.6", "1.8", "2.0", "2.2", "2.5", "2.8", "3.2", "3.5", "4.0", "4.5", "5.0", "5.6", "6.3", "7.1", "8.0", "9.0", "10", "11", "13", "14", "16", "18", "20", "22"};
    private static final int[] ISOS = {100, 125, 160, 200, 250, 320, 400, 500, 640, 800, 1000, 1250, 1600, 2000, 2500, 3200, 4000, 5000, 6400, 8000, 10000, 12800, 16000, 20000, 25600};

    final Setting mode, time, aperture, iso, brighter, drive, focus, area, distance, metering, white, kelvin, flash, info, grid, shape, peaking, peakingColour, assist, size, quality;
    final Setting scene;
    Scene recognised; // in the mode Auto, null: nothing special
    final Setting lock, lockHalf;
    final Setting timer, series, step, whiteStep, order;
    final List<Setting> all = new ArrayList<>();
    final boolean canFocus, canZoom, canFlash, canAperture;
    private final SharedPreferences saved;
    private final int width, height;
    int spotX = 500, spotY = 500; // thousandths of the picture
    int closer = 1, closerX = 500, closerY = 500; // live view shows a part this many times larger, around this place in thousandths
    boolean wheelIsAperture; // mode M: the wheel turns the aperture, not the time
    int shift; // mode P: thirds of a stop that the aperture is away from the camera's choice
    private int shiftFrom; // the place of the camera's own aperture when that began

    Settings(Context c, CameraCharacteristics about) {
        saved = c.getSharedPreferences("settings", Context.MODE_PRIVATE);
        Integer able = about.get(ABLE);
        int can = able == null ? 0 : able;
        canAperture = (can & 1) != 0;
        canFocus = (can & 2) != 0;
        canZoom = (can & 4) != 0;
        canFlash = (can & 8) != 0;
        Rect all = about.get(CameraCharacteristics.SENSOR_INFO_ACTIVE_ARRAY_SIZE);
        width = all.width();
        height = all.height();

        mode = add("mode", "Mode", canAperture ? new int[] {AUTO, P, A, S, M, SCENE} : new int[] {AUTO, P, S, M, SCENE}, canAperture ? new String[] {"Auto", "P", "A", "S", "M", "SCN"} : new String[] {"Auto", "P", "S", "M", "SCN"}, P);
        int[] scenes = new int[Scene.ALL.length];
        String[] sceneNames = new String[scenes.length];
        int working = 0;
        for (int i = 0; i < scenes.length; i++) {
            if (!Scene.ALL[i].works(canFlash)) continue;
            scenes[working] = i;
            sceneNames[working++] = Scene.ALL[i].name;
        }
        scene = add("scene", "Scene Selection", Arrays.copyOf(scenes, working), Arrays.copyOf(sceneNames, working), 0);
        Range<Long> times = about.get(CameraCharacteristics.SENSOR_INFO_EXPOSURE_TIME_RANGE);
        int first = 0, last = TIMES.length - 1;
        while (micros(first) * 1000L > times.getUpper() * 1.1) first++;
        while (micros(last) * 1000L < times.getLower() * 0.9) last--;
        int[] v = new int[last - first + 1];
        String[] n = new String[v.length];
        for (int i = 0; i < v.length; i++) {
            v[i] = micros(first + i);
            n[i] = TIMES[first + i];
        }
        time = add("time", "Shutter speed", v, n, 16667);
        float[] lens = about.get(CameraCharacteristics.LENS_INFO_AVAILABLE_APERTURES);
        v = new int[lens.length];
        n = new String[lens.length];
        for (int i = 0; i < lens.length; i++) {
            v[i] = Math.round(lens[i] * 100);
            n[i] = "F" + apertureName(lens[i]);
        }
        aperture = add("aperture", "Aperture", v, n, 560);
        int most = about.get(CameraCharacteristics.SENSOR_INFO_SENSITIVITY_RANGE).getUpper(), count = 1;
        while (count <= ISOS.length && ISOS[count - 1] <= most) count++;
        v = new int[count];
        n = new String[count];
        n[0] = "Auto";
        for (int i = 1; i < count; i++) n[i] = Integer.toString(v[i] = ISOS[i - 1]);
        iso = add("iso", "ISO", v, n, 0);
        int far = about.get(CameraCharacteristics.CONTROL_AE_COMPENSATION_RANGE).getUpper();
        v = new int[2 * far + 1];
        n = new String[v.length];
        for (int i = 0; i < v.length; i++) n[i] = thirds(v[i] = i - far);
        brighter = add("brighter", "Exposure compensation", v, n, 0);
        drive = add("drive", "Drive Mode", new int[] {Drive.ONE, Drive.MANY, Drive.TIMER, Drive.TIMER_MANY, Drive.BRACKET, Drive.BRACKET_ONE, Drive.WHITE_BRACKET},
                new String[] {"Single Shooting", "Cont. Shooting", "Self-timer", "Self-timer(Cont)", "Cont. Bracket", "Single Bracket", "WB bracket"}, Drive.ONE);
        timer = add("timer", "Self-timer", new int[] {10, 2}, new String[] {"10 s", "2 s"}, 10);
        step = add("step", "Bracket step", new int[] {1, 2, 3, 6, 9}, new String[] {"0.3 EV", "0.7 EV", "1.0 EV", "2.0 EV", "3.0 EV"}, 1);
        series = add("series", "Number of images", new int[] {3, 5}, new String[] {"3", "5"}, 3);
        whiteStep = add("whiteStep", "WB bracket step", new int[] {10, 20}, new String[] {"Lo", "Hi"}, 10); // mired
        order = add("order", "Bracket order", new int[] {0, 1}, new String[] {"0 \u2192 \u2212 \u2192 +", "\u2212 \u2192 0 \u2192 +"}, 0);
        lock = add("lock", "AEL", new int[] {0, 1}, new String[] {"Exposure", "Exposure and focus"}, 0);
        lockHalf = add("lockHalf", "AEL w/ shutter", new int[] {HALF_AUTO, HALF_ON, HALF_OFF}, new String[] {"Auto", "On", "Off"}, HALF_AUTO);
        focus = add("focus", "Focus mode", new int[] {FOCUS_ONCE, FOCUS_FOLLOW, FOCUS_BY_HAND}, new String[] {"AF-S", "AF-C", "MF"}, FOCUS_ONCE);
        area = add("area", "Focus area", new int[] {WIDE, CENTRE, SPOT}, new String[] {"Wide", "Centre", "Spot"}, WIDE);
        Float closest = about.get(CameraCharacteristics.LENS_INFO_MINIMUM_FOCUS_DISTANCE);
        int near = closest == null ? 0 : Math.round(closest * 1000);
        v = new int[near / 50 + 1];
        n = new String[v.length];
        for (int i = 0; i < v.length; i++) n[i] = distanceName(v[i] = i * 50);
        distance = add("distance", "Distance", v, n, 1000);
        peaking = add("peaking", "Focus peaking", new int[] {0, 18, 30, 48}, new String[] {"Off", "High", "Mid", "Low"}, 30); // how much a point differs from its neighbours
        peakingColour = add("peakingColour", "Peaking colour", new int[] {0xffffff, 0x0000ff, 0x00ffff}, new String[] {"White", "Red", "Yellow"}, 0x0000ff); // blue, green, red
        assist = add("assist", "Focus magnifier", new int[] {0, 1}, new String[] {"Centre button", "With the wheel"}, 1);
        metering = add("metering", "Metering", new int[] {0, 1, 2}, new String[] {"Multi", "Centre", "Spot"}, 0);
        white = add("white", "White balance", new int[] {CaptureRequest.CONTROL_AWB_MODE_AUTO, CaptureRequest.CONTROL_AWB_MODE_DAYLIGHT, CaptureRequest.CONTROL_AWB_MODE_SHADE, CaptureRequest.CONTROL_AWB_MODE_CLOUDY_DAYLIGHT,
                CaptureRequest.CONTROL_AWB_MODE_INCANDESCENT, CaptureRequest.CONTROL_AWB_MODE_FLUORESCENT, -KELVIN_BY_HAND}, new String[] {"AWB", "Daylight", "Shade", "Cloudy", "Lamp", "Fluor.", "Kelvin"}, CaptureRequest.CONTROL_AWB_MODE_AUTO);
        v = new int[75];
        n = new String[75];
        for (int i = 0; i < 75; i++) n[i] = (v[i] = 2500 + 100 * i) + " K";
        kelvin = add("kelvin", "Colour temperature", v, n, 5500);
        flash = add("flash", "Flash", new int[] {FLASH_OFF, FLASH_AUTO, FLASH_ON}, new String[] {"Off", "Auto", "On"}, FLASH_OFF);
        info = add("info", "Display", new int[] {DETAILS, HISTOGRAM, PLAIN}, new String[] {"All", "Histogram", "Picture only"}, DETAILS);
        grid = add("grid", "Grid lines", new int[] {0, 1, 2}, new String[] {"Off", "Thirds", "Squares"}, 0);
        shape = add("shape", "Aspect ratio", new int[] {0, 3376}, new String[] {"3:2", "16:9"}, 0); // the lines of the photo, 0: all. Live view shows 16:9
        size = add("size", "Image size", new int[] {0, 2, 1}, new String[] {"L 24M", "M 12M", "S 6M"}, 0);
        quality = add("quality", "Quality", new int[] {95, 85}, new String[] {"Fine", "Standard"}, 95);
        spotX = saved.getInt("spotX", 500);
        spotY = saved.getInt("spotY", 500);
        preset();
    }

    /** What presets some of the settings now, or null. */
    private Scene scene() {
        return mode.value() == SCENE ? Scene.ALL[scene.value()] : mode.value() == AUTO ? recognised : null;
    }

    /** After the mode or the scene changed. */
    void preset() {
        Scene.preset(scene(), this);
    }

    private Setting add(String key, String title, int[] values, String[] names, int first) {
        Setting s = new Setting(key, title, values, names, saved.getInt(key, first));
        all.add(s);
        return s;
    }

    void save() {
        SharedPreferences.Editor e = saved.edit();
        for (Setting s : all) e.putInt(s.key, s.own());
        e.putInt("spotX", spotX).putInt("spotY", spotY).apply();
    }

    /** Whether it makes a difference now, with this camera and in this mode. */
    boolean counts(Setting s) {
        int m = mode.value();
        if (s.isHeld()) return false;
        if (s == scene) return m == SCENE;
        if (m == SCENE && (s == iso || s == metering)) return false;
        if (s == timer) return drive.value() == Drive.TIMER;
        if (s == step) return drive.value() == Drive.BRACKET || drive.value() == Drive.BRACKET_ONE;
        if (s == series) return drive.value() == Drive.TIMER_MANY || counts(step) && step.value() <= Drive.MOST_OF_FIVE;
        if (s == whiteStep) return drive.value() == Drive.WHITE_BRACKET;
        if (s == order) return Drive.isBracket(this);
        if (s == lock) return canFocus;
        if (s == time) return m == S || m == M;
        if (s == aperture) return canAperture && (m == A || m == M);
        if (s == iso || s == metering || s == white) return m != AUTO;
        if (s == brighter) return m == P || m == A || m == S || m == M && iso.value() == 0;
        if (s == kelvin) return m != AUTO && white.value() == -KELVIN_BY_HAND;
        if (s == focus) return canFocus;
        if (s == area) return canFocus && focus.value() != FOCUS_BY_HAND;
        if (s == distance || s == peaking || s == assist) return canFocus && focus.value() == FOCUS_BY_HAND;
        if (s == peakingColour) return counts(peaking) && peaking.value() != 0;
        if (s == flash) return canFlash;
        return true;
    }

    /** It counts, or a scene has preset it. */
    private boolean used(Setting s) {
        return s.isHeld() || counts(s);
    }

    /** What the control wheel turns when nothing else is chosen. Null in mode P, where it shifts, and in Auto. */
    Setting main() {
        int m = mode.value();
        if (m == SCENE) return scene;
        return focus.value() == FOCUS_BY_HAND && canFocus ? distance : m == A || m == M && canAperture && wheelIsAperture ? aperture : m == S || m == M ? time : null;
    }

    /** Mode P: another aperture with a time that fits. now: 100 times the f-number that the camera would take. */
    void shift(int by, int now) {
        if (mode.value() != P || !canAperture) return;
        if (shift == 0) shiftFrom = aperture.find(now);
        shift = Math.max(0, Math.min(aperture.size() - 1, shiftFrom + shift + by)) - shiftFrom; // at the end of the lens' range more clicks do nothing
    }

    /** Tells the camera about all of it. */
    void into(CaptureRequest.Builder b, int brighterBy) {
        int m = mode.value();
        b.set(CaptureRequest.CONTROL_AE_MODE, !canFlash || flash.value() == FLASH_OFF ? CaptureRequest.CONTROL_AE_MODE_ON : flash.value() == FLASH_ON ? CaptureRequest.CONTROL_AE_MODE_ON_ALWAYS_FLASH : CaptureRequest.CONTROL_AE_MODE_ON_AUTO_FLASH);
        b.set(TIME, counts(time) ? time.value() * 1000L : 0L);
        if (m == M && iso.value() != 0 && brighterBy != 0) b.set(TIME, Math.round(time.value() * 1000 * Math.pow(2, brighterBy / 3.0))); // the camera has nothing to choose, so a bracket has to change the time
        Scene.into(b, scene());
        b.set(APERTURE, used(aperture) ? aperture.value() / 100f : m == P && shift != 0 ? shifted() : 0f);
        b.set(ISO, counts(iso) ? iso.value() : 0);
        b.set(METERING, counts(metering) ? metering.value() : 0);
        b.set(LINES, shape.value());
        b.set(HALF, size.value());
        b.set(CaptureRequest.JPEG_QUALITY, (byte) quality.value());
        b.set(PEAKING, counts(peakingColour) ? peaking.value() << 24 | peakingColour.value() : 0);
        b.set(CLOSER, closer > 1 ? closer << 24 | closerX << 12 | closerY : 0);
        b.set(CaptureRequest.CONTROL_AE_EXPOSURE_COMPENSATION, Math.max(-18, Math.min(18, (used(brighter) ? brighter.value() : 0) + brighterBy)));
        boolean byHand = counts(kelvin);
        b.set(KELVIN, byHand ? kelvin.value() : 0);
        b.set(CaptureRequest.CONTROL_AWB_MODE, byHand || !used(white) ? CaptureRequest.CONTROL_AWB_MODE_AUTO : white.value());
        if (!canFocus) return;
        int f = focus.value();
        b.set(CaptureRequest.CONTROL_AF_MODE, f == FOCUS_ONCE ? CaptureRequest.CONTROL_AF_MODE_AUTO : f == FOCUS_FOLLOW ? CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_PICTURE : CaptureRequest.CONTROL_AF_MODE_OFF);
        if (f == FOCUS_BY_HAND) b.set(CaptureRequest.LENS_FOCUS_DISTANCE, distance.value() / 1000f);
        b.set(CaptureRequest.CONTROL_AF_REGIONS, new MeteringRectangle[] {focusRegion()});
    }

    private float shifted() {
        return aperture.value(shiftFrom + shift) / 100f;
    }

    private static float parse(String s) {
        return Float.parseFloat(s);
    }

    private MeteringRectangle focusRegion() {
        int size = area.value(), x = size == SPOT ? spotX : 500, y = size == SPOT ? spotY : 500, w = width * size / 1000;
        if (size == WIDE) return new MeteringRectangle(0, 0, width, height, 0);
        int left = Math.max(0, Math.min(width - w, width * x / 1000 - w / 2)), top = Math.max(0, Math.min(height - w, height / 2 + (y - 500) * (width * CameraActivity.LIVE_HEIGHT / CameraActivity.LIVE_WIDTH) / 1000 - w / 2));
        return new MeteringRectangle(left, top, w, w, 1000);
    }

    // Names

    private static int micros(int i) {
        return (int) Math.round(1e6 * Math.pow(2, (15 - i) / 3.0));
    }

    static String timeName(long nanos) {
        return TIMES[(int) Math.max(0, Math.min(TIMES.length - 1, Math.round(15 - 3 * Math.log(nanos / 1e9) / Math.log(2))))];
    }

    static String apertureName(float f) {
        String best = APERTURES[0];
        for (String s : APERTURES) if (Math.abs(parse(s) - f) < Math.abs(parse(best) - f)) best = s;
        return best;
    }

    static int isoName(int iso) {
        int best = ISOS[0];
        for (int i : ISOS) if (Math.abs(i - iso) < Math.abs(best - iso)) best = i;
        return best;
    }

    static String thirds(int n) {
        return n == 0 ? "\u00b10.0" : (n < 0 ? "\u2212" : "+") + Math.abs(n) / 3 + "." + "037".charAt(Math.abs(n) % 3);
    }

    static String distanceName(int thousandths) {
        if (thousandths == 0) return "\u221e";
        float m = 1000f / thousandths;
        return m >= 3 ? Math.round(m) + " m" : String.format(java.util.Locale.US, m >= 1 ? "%.1f m" : "%.2f m", m);
    }
}
