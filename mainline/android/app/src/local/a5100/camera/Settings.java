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

import static local.a5100.camera.Setting.CAMERA;
import static local.a5100.camera.Setting.CUSTOM;
import static local.a5100.camera.Setting.SETUP;

/** Everything the photographer can set, which of it counts in which mode, and how the camera is told. The names of the camera's own keys are in mainline/android/camera/service.cc. */
final class Settings {
    static final CaptureRequest.Key<Long> TIME = new CaptureRequest.Key<>("local.a5100.time", Long.class);
    static final CaptureRequest.Key<Integer> ISO = new CaptureRequest.Key<>("local.a5100.iso", Integer.class), KELVIN = new CaptureRequest.Key<>("local.a5100.kelvin", Integer.class),
            METERING = new CaptureRequest.Key<>("local.a5100.metering", Integer.class), ZOOM = new CaptureRequest.Key<>("local.a5100.zoom", Integer.class), LINES = new CaptureRequest.Key<>("local.a5100.lines", Integer.class),
            PEAKING = new CaptureRequest.Key<>("local.a5100.peaking", Integer.class), CLOSER = new CaptureRequest.Key<>("local.a5100.closer", Integer.class), HALF = new CaptureRequest.Key<>("local.a5100.half", Integer.class);
    static final CaptureRequest.Key<Integer> RAW = new CaptureRequest.Key<>("local.a5100.raw", Integer.class);
    static final CaptureRequest.Key<Integer> FOCUS_EARLY = new CaptureRequest.Key<>("local.a5100.focusEarly", Integer.class);
    static final CaptureRequest.Key<Integer> LOCK_ON = new CaptureRequest.Key<>("local.a5100.lockOn", Integer.class);
    static final CaptureRequest.Key<int[]> BUTTON = new CaptureRequest.Key<>("local.a5100.button", int[].class); // what the shutter button may do before we hear of it: ARM_, whether a half press holds the light, and the last event that we have seen
    static final int ARM_FOCUS = 1, ARM_PHOTO = 2, ARM_REVIEW = 4, ARM_ROW = 8; // as in mainline/android/camera/shared.h
    static final CaptureRequest.Key<Integer> PRESS = new CaptureRequest.Key<>("local.a5100.press", Integer.class); // the press that a photo or the focus is for: when it was, in ms, or 0
    static final CaptureResult.Key<int[]> PRESSED = new CaptureResult.Key<>("local.a5100.pressed", int[].class); // the presses with a photo that we have not asked for yet
    static final CaptureResult.Key<Integer> SHOWN = new CaptureResult.Key<>("local.a5100.shown", Integer.class); // another number: there is a new picture for Auto Review
    static final CaptureResult.Key<int[]> LOCKED = new CaptureResult.Key<>("local.a5100.locked", int[].class); // its number, or 0 if it is lost, then its middle and width
    static final CaptureResult.Key<int[]> FACES = new CaptureResult.Key<>("local.a5100.faces", int[].class); // see faces() in service.cc
    static final CaptureResult.Key<Integer> FOCUS_WINDOWS = new CaptureResult.Key<>("local.a5100.focusWindows", Integer.class);
    static final CaptureRequest.Key<Integer> FOCUS_ON = new CaptureRequest.Key<>("local.a5100.focusOn", Integer.class), FOCUS_BY = new CaptureRequest.Key<>("local.a5100.focusBy", Integer.class);
    static final CaptureRequest.Key<Integer> ISO_LEAST = new CaptureRequest.Key<>("local.a5100.isoLeast", Integer.class), ISO_MOST = new CaptureRequest.Key<>("local.a5100.isoMost", Integer.class);
    static final CaptureRequest.Key<Integer> WARMER = new CaptureRequest.Key<>("local.a5100.warmer", Integer.class);
    static final CaptureRequest.Key<Integer> TIME_FIRST = new CaptureRequest.Key<>("local.a5100.timeFirst", Integer.class), TIME_MOST = new CaptureRequest.Key<>("local.a5100.timeMost", Integer.class);
    static final CaptureResult.Key<Integer> MOVING = new CaptureResult.Key<>("local.a5100.moving", Integer.class), BACKLIT = new CaptureResult.Key<>("local.a5100.backlit", Integer.class);
    static final CaptureResult.Key<int[]> TAKEN = new CaptureResult.Key<>("local.a5100.taken", int[].class); // so many photos since the camera was opened, and those that the sensor has at least begun with
    static final CaptureRequest.Key<Integer> NOISE = new CaptureRequest.Key<>("local.a5100.noise", Integer.class), RANGE = new CaptureRequest.Key<>("local.a5100.range", Integer.class);
    static final CaptureRequest.Key<Integer> FLASH_SLOWLY = new CaptureRequest.Key<>("local.a5100.flashSlow", Integer.class), FLASH_MORE = new CaptureRequest.Key<>("local.a5100.flashMore", Integer.class);
    static final CaptureResult.Key<Integer> FLASH_READY = new CaptureResult.Key<>("local.a5100.flashReady", Integer.class); // 0: it is down, 1: up, but not charged, 2: ready
    static final CaptureRequest.Key<Float> APERTURE = new CaptureRequest.Key<>("local.a5100.aperture", Float.class);
    static final CaptureResult.Key<Long> PHOTO_TIME = new CaptureResult.Key<>("local.a5100.photoTime", Long.class);
    static final CaptureResult.Key<Integer> PHOTO_ISO = new CaptureResult.Key<>("local.a5100.photoIso", Integer.class), OFF = new CaptureResult.Key<>("local.a5100.off", Integer.class);
    static final CaptureResult.Key<Float> PHOTO_APERTURE = new CaptureResult.Key<>("local.a5100.photoAperture", Float.class), FOCAL = new CaptureResult.Key<>("local.a5100.focal", Float.class);
    static final CaptureResult.Key<int[]> BARS = new CaptureResult.Key<>("local.a5100.bars", int[].class);
    static final CaptureRequest.Key<Integer> ZEBRA = new CaptureRequest.Key<>("local.a5100.zebra", Integer.class);
    private static final CameraCharacteristics.Key<Integer> ABLE = new CameraCharacteristics.Key<>("local.a5100.able", Integer.class);

    static final int AUTO = 0, P = 1, A = 2, S = 3, M = 4;
    static final int SCENE = 5;
    static final int HALF_AUTO = 0, HALF_ON = 1, HALF_OFF = 2; // the shutter button half pressed holds the exposure. Auto: not in AF-C
    static final int FOCUS_ONCE = 0, FOCUS_FOLLOW = 1, FOCUS_BY_HAND = 2;
    static final int FOCUS_AUTO = 3; // like FOCUS_ONCE, and follows the subject if it moves while the button is half pressed
    static final int FOCUS_DMF = 4; // like FOCUS_ONCE, and the wheel corrects it while the button is half pressed
    static final int FLASH_OFF = 0, FLASH_AUTO = 1, FLASH_ON = 2, FLASH_SLOW = 3; // no Rear Sync.: how Sony's software asks for it is not known
    static final int PLAIN = 0, DETAILS = 1, HISTOGRAM = 2;
    static final int HDR = 10; // HDR + n: three photos, n stops between the first and the last, put together by the camera program
    static final int GRAPHIC = 3;
    static final int RAW_ALONE = 1, RAW_AND_JPEG = 2; // RAW_ in mainline/android/camera/shared.h
    private static final int BEST = 95, QUALITY_RAW = 300; // of the JPEG file. QUALITY_RAW + RAW_: with a raw picture
    static final int TOUCH_NOTHING = 0, TOUCH_FOCUS = 1, TOUCH_SHUTTER = 2;
    private static final int BEYOND = 101; // zebra 100+

    /** Exact times are a third of a stop apart: 2 to the power of 15/3 seconds, 14/3 and so on. Everybody calls them by these names. */
    static final String[] TIMES = {"30\"", "25\"", "20\"", "15\"", "13\"", "10\"", "8\"", "6\"", "5\"", "4\"", "3.2\"", "2.5\"", "2\"", "1.6\"", "1.3\"", "1\"", "0.8\"", "0.6\"", "0.5\"", "0.4\"", "1/3", "1/4", "1/5", "1/6",
            "1/8", "1/10", "1/13", "1/15", "1/20", "1/25", "1/30", "1/40", "1/50", "1/60", "1/80", "1/100", "1/125", "1/160", "1/200", "1/250", "1/320", "1/400", "1/500", "1/640", "1/800", "1/1000", "1/1250", "1/1600", "1/2000",
            "1/2500", "1/3200", "1/4000"};
    static final String[] APERTURES = {"1.4", "1.6", "1.8", "2.0", "2.2", "2.5", "2.8", "3.2", "3.5", "4.0", "4.5", "5.0", "5.6", "6.3", "7.1", "8.0", "9.0", "10", "11", "13", "14", "16", "18", "20", "22"};
    private static final int[] ISOS = {100, 125, 160, 200, 250, 320, 400, 500, 640, 800, 1000, 1250, 1600, 2000, 2500, 3200, 4000, 5000, 6400, 8000, 10000, 12800, 16000, 20000, 25600};

    final Setting mode, time, aperture, iso, brighter, drive, focus, area, distance, metering, white, kelvin, flash, flashMore, info, grid, shape, peaking, peakingColour, assist, size, quality;
    final Looks looks;
    final Setting early, faces, lockOn;
    int subject, subjectX, subjectY; // what the camera follows: another number for each subject, 0 for none, and where it was at first
    final Setting scene;
    Scene recognised; // in the mode Auto, null: nothing special
    final Setting lock, lockHalf;
    final Setting timer, series, step, whiteStep, order;
    final Setting amber, green; // the fine tuning of the white balance
    final WhiteBalance balance;
    final Setting isoLeast, isoMost, noise, range;
    final Setting review, zebra, assistTime, touch, showGraphic, showAll, showNothing, showHistogram, powerSave;
    final Setting signals, volume;
    final Setting[] keys = new Setting[Keys.MENU]; // what each button does, UP is empty
    final List<Setting> all = new ArrayList<>();
    final boolean canFocus, canZoom, canFlash, canAperture;
    private final SharedPreferences saved;
    private final int width, height;
    final Setting movie;
    final Setting audio;
    boolean filming; // a movie is being made
    final FocusArea place = new FocusArea();
    int closer = 1, closerX = 500, closerY = 500; // live view shows a part this many times larger, around this place in thousandths
    boolean wheelIsAperture; // mode M: the wheel turns the aperture, not the time
    int focusBy; // DMF: how far the photographer moved the focus from what the camera found, thousandths of a dioptre
    boolean correcting; // the photographer does that now
    int shift; // mode P: thirds of a stop that the aperture is away from the camera's choice
    private int lastSubject;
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

        mode = add("mode", "Shoot Mode", canAperture ? new int[] {AUTO, P, A, S, M, SCENE} : new int[] {AUTO, P, S, M, SCENE}, canAperture ? new String[] {"Auto", "P", "A", "S", "M", "SCN"} : new String[] {"Auto", "P", "S", "M", "SCN"}, P);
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
        focus = add("focus", "Focus mode", new int[] {FOCUS_ONCE, FOCUS_AUTO, FOCUS_FOLLOW, FOCUS_DMF, FOCUS_BY_HAND}, new String[] {"AF-S", "AF-A", "AF-C", "DMF", "MF"}, FOCUS_ONCE);
        area = add("area", "Focus area", new int[] {FocusArea.WIDE, FocusArea.ZONE, FocusArea.CENTRE, FocusArea.SPOT_S, FocusArea.SPOT_M, FocusArea.SPOT_L}, new String[] {"Wide", "Zone", "Center", "Flexible Spot S", "Flexible Spot M", "Flexible Spot L"}, FocusArea.WIDE);
        early = add("early", "Pre-AF", new int[] {0, 1}, new String[] {"Off", "On"}, 1);
        faces = add("faces", "Face Detection", new int[] {0, 1}, new String[] {"Off", "On"}, 1);
        lockOn = add("lockOn", "Center Lock-on AF", new int[] {0, 1}, new String[] {"Off", "On"}, 0);
        Float closest = about.get(CameraCharacteristics.LENS_INFO_MINIMUM_FOCUS_DISTANCE);
        int near = closest == null ? 0 : Math.round(closest * 1000);
        v = new int[near / 50 + 1];
        n = new String[v.length];
        for (int i = 0; i < v.length; i++) n[i] = distanceName(v[i] = i * 50);
        distance = add("distance", "Distance", v, n, 1000);
        peaking = add("peaking", "Focus peaking", new int[] {0, 18, 30, 48}, new String[] {"Off", "High", "Mid", "Low"}, 30); // how much a point differs from its neighbours
        peakingColour = add("peakingColour", "Peaking colour", new int[] {0xffffff, 0x0000ff, 0x00ffff}, new String[] {"White", "Red", "Yellow"}, 0x0000ff); // blue, green, red
        assist = add("assist", "MF Assist", new int[] {0, 1}, new String[] {"Off", "On"}, 1); // the wheel starts the magnifier
        metering = add("metering", "Metering", new int[] {0, 1, 2}, new String[] {"Multi", "Centre", "Spot"}, 0);
        v = java.util.Arrays.copyOfRange(iso.values(), 1, iso.size());
        n = new String[v.length];
        for (int i = 0; i < v.length; i++) n[i] = Integer.toString(v[i]);
        isoLeast = add("isoLeast", "ISO Auto minimum", v, n, 100);
        isoMost = add("isoMost", "ISO Auto maximum", v, n, 3200);
        noise = add("noise", "High ISO NR", new int[] {2, 1, 0}, new String[] {"Normal", "Low", "Off"}, 2);
        range = add("range", "DRO/Auto HDR", new int[] {0, 6, 1, 2, 3, 4, 5, HDR, HDR + 1, HDR + 2, HDR + 3, HDR + 4, HDR + 5, HDR + 6}, new String[] {"Off", "DRO Auto", "DRO Lv1", "DRO Lv2", "DRO Lv3", "DRO Lv4", "DRO Lv5",
                "HDR Auto", "HDR 1.0 EV", "HDR 2.0 EV", "HDR 3.0 EV", "HDR 4.0 EV", "HDR 5.0 EV", "HDR 6.0 EV"}, 0);
        white = add("white", "White balance", WhiteBalance.VALUES, WhiteBalance.NAMES, WhiteBalance.VALUES[0]);
        amber = add("amber", "White: blue - amber", WhiteBalance.STEPS, WhiteBalance.names('B', 'A'), 0);
        green = add("green", "White: magenta - green", WhiteBalance.STEPS, WhiteBalance.names('M', 'G'), 0);
        balance = new WhiteBalance(saved, white, amber, green);
        v = new int[75];
        n = new String[75];
        for (int i = 0; i < 75; i++) n[i] = (v[i] = 2500 + 100 * i) + " K";
        kelvin = add("kelvin", "Colour temperature", v, n, 5500);
        looks = new Looks(this, saved);
        flash = add("flash", "Flash Mode", new int[] {FLASH_OFF, FLASH_AUTO, FLASH_ON, FLASH_SLOW}, new String[] {"Flash Off", "Autoflash", "Fill-flash", "Slow Sync."}, FLASH_OFF);
        v = new int[13];
        n = new String[13];
        for (int i = 0; i < 13; i++) n[i] = thirds(v[i] = i - 6);
        flashMore = add("flashMore", "Flash Comp.", v, n, 0);
        info = add("info", "Display", new int[] {GRAPHIC, DETAILS, PLAIN, HISTOGRAM}, new String[] {"Graphic Display", "All Info.", "No Disp. Info.", "Histogram"}, DETAILS);
        grid = add("grid", "Grid Line", new int[] {0, 1, 2, 3}, new String[] {"Off", "Rule of 3rds Grid", "Square Grid", "Diag. + Square Grid"}, 0);
        shape = add("shape", "Aspect ratio", new int[] {0, 3376}, new String[] {"3:2", "16:9"}, 0); // the lines of the photo, 0: all. Live view shows 16:9
        movie = add("movie", "Record Setting", new int[] {10, 5}, new String[] {"25p 10M", "25p 5M"}, 10); // Mbit/s at most
        audio = add("audio", "Audio Recording", new int[] {0, 1}, new String[] {"Off", "On"}, 1);
        size = add("size", "Image size", new int[] {0, 2, 1}, new String[] {"L 24M", "M 12M", "S 6M"}, 0);
        quality = add("quality", "Quality", new int[] {QUALITY_RAW + RAW_ALONE, QUALITY_RAW + RAW_AND_JPEG, BEST, 85}, new String[] {"RAW", "RAW & JPEG", "Fine", "Standard"}, BEST);
        zebra = add("zebra", "Zebra", new int[] {0, 70, 75, 80, 85, 90, 95, 100, BEYOND}, new String[] {"Off", "70", "75", "80", "85", "90", "95", "100", "100+"}, 0);
        zebra.on(CUSTOM, 1, 1);
        assistTime = add("assistTime", "Focus Magnif. Time", new int[] {2, 5, 0}, new String[] {"2 Sec", "5 Sec", "No Limit"}, 2);
        assistTime.on(CUSTOM, 1, 3);
        touch = add("touch", "Touch Operation", new int[] {TOUCH_NOTHING, TOUCH_FOCUS, TOUCH_SHUTTER}, new String[] {"Off", "Touch Focus", "Touch Shutter"}, TOUCH_FOCUS);
        touch.on(SETUP, 1, 2);
        review = add("review", "Auto Review", new int[] {0, 2, 5, 10}, new String[] {"Off", "2 Sec", "5 Sec", "10 Sec"}, 2);
        review.on(CUSTOM, 2, 1);
        showGraphic = add("showGraphic", "DISP: Graphic Display", new int[] {0, 1}, new String[] {"Off", "On"}, 0);
        showGraphic.on(CUSTOM, 3, 1);
        showAll = add("showAll", "DISP: All Info.", new int[] {0, 1}, new String[] {"Off", "On"}, 1);
        showAll.on(CUSTOM, 3, 2);
        showNothing = add("showNothing", "DISP: No Disp. Info.", new int[] {0, 1}, new String[] {"Off", "On"}, 1);
        showNothing.on(CUSTOM, 3, 3);
        showHistogram = add("showHistogram", "DISP: Histogram", new int[] {0, 1}, new String[] {"Off", "On"}, 1);
        showHistogram.on(CUSTOM, 3, 4);
        powerSave = add("powerSave", "Pwr Save Start Time", new int[] {0, 10, 60, 120, 300, 1800}, new String[] {"Off", "10 Sec", "1 Min", "2 Min", "5 Min", "30 Min"}, 60);
        powerSave.on(SETUP, 1, 1);
        volume = add("volume", "Volume Settings", new int[] {0, 1, 2, 3, 4, 5, 6, 7}, new String[] {"0", "1", "2", "3", "4", "5", "6", "7"}, 4); // Android's volume for media, see ro.config.media_vol_steps in android.prop
        volume.on(SETUP, 1, 0);
        signals = add("signals", "Audio signals", new int[] {0, 1}, new String[] {"Off", "On"}, 1);
        signals.on(SETUP, 1, 0);
        // Where the menu has what comes from above
        mode.on(CAMERA, 1, 1);
        scene.on(CAMERA, 1, 1);
        time.on(CAMERA, 1, 2);
        aperture.on(CAMERA, 1, 3);
        size.on(CAMERA, 1, 4);
        shape.on(CAMERA, 1, 5);
        quality.on(CAMERA, 1, 6);
        movie.on(CAMERA, 1, 7);
        audio.on(CAMERA, 1, 8);
        drive.on(CAMERA, 2, 1);
        timer.on(CAMERA, 2, 1); // the same row: they stay in their order
        step.on(CAMERA, 2, 1);
        series.on(CAMERA, 2, 1);
        whiteStep.on(CAMERA, 2, 1);
        order.on(CAMERA, 2, 1);
        flash.on(CAMERA, 2, 2);
        flashMore.on(CAMERA, 2, 3);
        focus.on(CAMERA, 3, 1);
        area.on(CAMERA, 3, 2);
        distance.on(CAMERA, 3, 3);
        lockOn.on(CAMERA, 3, 4);
        faces.on(CAMERA, 3, 5);
        brighter.on(CAMERA, 3, 6);
        iso.on(CAMERA, 3, 7);
        isoLeast.on(CAMERA, 3, 8);
        isoMost.on(CAMERA, 3, 9);
        metering.on(CAMERA, 4, 1);
        white.on(CAMERA, 4, 2);
        kelvin.on(CAMERA, 4, 3);
        lockHalf.on(CUSTOM, 2, 2);
        lock.on(CUSTOM, 2, 3);
        amber.on(CAMERA, 4, 3); // belong to the white balance
        green.on(CAMERA, 4, 3);
        range.on(CAMERA, 4, 4);
        noise.on(CAMERA, 5, 3);
        assist.on(CUSTOM, 1, 2);
        grid.on(CUSTOM, 1, 4);
        peaking.on(CUSTOM, 2, 5);
        peakingColour.on(CUSTOM, 2, 6);
        early.on(CUSTOM, 2, 7);
        info.on(CUSTOM, 3, 5);
        // The buttons come last, because they choose from all others
        for (int button = Keys.DOWN; button <= Keys.HELP; button++) {
            keys[button] = Keys.choose(this, button);
            keys[button].on(CUSTOM, 4, button == Keys.CENTRE ? 0 : button);
        }
        place.x = saved.getInt("spotX", 500);
        place.y = saved.getInt("spotY", 500);
        place.zone = saved.getInt("zone", 4);
        preset();
    }

    /** What presets some of the settings now, or null. */
    private Scene scene() {
        return mode.value() == SCENE ? Scene.ALL[scene.value()] : mode.value() == AUTO ? recognised : null;
    }

    /** After the mode, the scene or HDR changed: what the photographer cannot choose now. */
    void preset() {
        Scene.preset(scene(), this);
        range.hold(raw() != 0 && range.own() >= HDR ? 0 : Setting.FREE); // three raw pictures do not make one
        looks.effect.hold(raw() != 0 && looks.effect.own() != 0 ? 0 : Setting.FREE); // Sony's software has no effects with RAW
        if (counts(range) && range.value() >= HDR && (drive.own() == Drive.MANY || drive.own() >= Drive.BRACKET)) drive.hold(Drive.ONE); // each photo is made of three
    }

    Setting add(String key, String title, int[] values, String[] names, int first) {
        Setting s = new Setting(key, title, values, names, first);
        s.set(saved.getInt(key, first));
        all.add(s);
        return s;
    }

    /** Center Lock-on AF is on */
    boolean locks() {
        return counts(lockOn) && lockOn.value() == 1;
    }

    /** The camera follows what is at this place, in thousandths of live view. */
    void track(int x, int y) {
        subject = lastSubject = lastSubject % 100 + 1;
        subjectX = x;
        subjectY = y;
    }

    /** Thousandths of a dioptre */
    int closest() {
        return distance.value(distance.size() - 1);
    }

    /** Whether the DISP button stops at this display. */
    boolean shows(int info) {
        return (info == GRAPHIC ? showGraphic : info == DETAILS ? showAll : info == PLAIN ? showNothing : showHistogram).value() != 0;
    }

    /** Back to what everything was in the beginning, or only what the menu has under Camera Settings. */
    void reset(boolean everything) {
        for (Setting s : all) if (everything || s.group == CAMERA) s.reset();
        looks.reset();
        recognised = null;
        balance.reset();
        place.x = place.y = 500;
        place.zone = 4;
        subject = 0;
        shift = 0;
    }

    /** Null if there is none. */
    Setting find(String key) {
        for (Setting s : all) if (s.key.equals(key)) return s;
        return null;
    }

    void save() {
        SharedPreferences.Editor e = saved.edit();
        for (Setting s : all) e.putInt(s.key, s.own());
        looks.save(e);
        e.putInt("spotX", place.x).putInt("spotY", place.y).putInt("zone", place.zone).apply();
    }

    /** Whether the photographer has answered the question if the app may use the microphones. */
    boolean wasAsked() {
        return saved.getBoolean("askedSound", false);
    }

    void asked() {
        saved.edit().putBoolean("askedSound", true).apply();
    }

    /** Whether it makes a difference now, with this camera and in this mode. */
    boolean counts(Setting s) {
        int m = mode.value();
        if (s.isHeld()) return false;
        if (s == scene) return m == SCENE;
        if (m == SCENE && (s == iso || s == isoLeast || s == isoMost || s == metering || s == noise || s == range)) return false;
        if (s == timer) return drive.value() == Drive.TIMER;
        if (s == step) return drive.value() == Drive.BRACKET || drive.value() == Drive.BRACKET_ONE;
        if (s == series) return drive.value() == Drive.TIMER_MANY || counts(step) && step.value() <= Drive.MOST_OF_FIVE;
        if (s == whiteStep) return drive.value() == Drive.WHITE_BRACKET;
        if (s == order) return Drive.isBracket(this);
        if (s == lock) return canFocus;
        if (s == time) return m == S || m == M;
        if (s == aperture) return canAperture && (m == A || m == M);
        if (s == noise || s == range) return m != AUTO;
        if (s == iso || s == metering || s == white) return m != AUTO;
        if (looks.has(s)) return looks.counts(s);
        if (s == isoLeast || s == isoMost) return m != AUTO && iso.value() == 0;
        if (s == brighter) return m == P || m == A || m == S || m == M && iso.value() == 0;
        if (s == amber || s == green) return m != AUTO;
        if (s == kelvin) return m != AUTO && white.value() == WhiteBalance.KELVIN;
        if (s == focus) return canFocus;
        if (s == area) return canFocus && focus.value() != FOCUS_BY_HAND;
        if (s == lockOn) return canFocus && focus.value() != FOCUS_BY_HAND;
        if (s == early) return canFocus && focus.value() != FOCUS_BY_HAND && focus.value() != FOCUS_FOLLOW; // AF-C does it anyway
        if (s == distance) return canFocus && focus.value() == FOCUS_BY_HAND;
        if (s == peaking || s == assist) return canFocus && (focus.value() == FOCUS_BY_HAND || focus.value() == FOCUS_DMF);
        if (s == peakingColour) return counts(peaking) && peaking.value() != 0;
        if (s == flash) return canFlash && !(counts(range) && range.value() >= HDR); // it would not light all three photos
        if (s == size) return raw() != RAW_ALONE; // a raw picture has all of the sensor
        if (s == flashMore) return m != AUTO && m != SCENE && counts(flash) && flash.value() != FLASH_OFF;
        return true;
    }

    /** What the photo becomes besides a JPEG file, or instead of one: RAW_, or 0. */
    int raw() {
        return Math.max(0, quality.value() - QUALITY_RAW);
    }

    /** What the screen says about the flash. ready: FLASH_READY */
    static final int SIGN_NONE = 0, SIGN_DOWN = 1, SIGN_EMPTY = 2, SIGN_READY = 3;
    int flashSign(int ready) {
        return canFlash && used(flash) && flash.value() != FLASH_OFF ? ready + 1 : SIGN_NONE;
    }

    /** It counts, or a scene has preset it. */
    private boolean used(Setting s) {
        return s.isHeld() || counts(s);
    }

    /** Whether the menu offers it. What belongs to the way the camera is used can be set at any time. */
    boolean canSet(Setting s) {
        return s.group != CAMERA || counts(s);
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
    void into(Order b, int brighterBy) {
        int m = mode.value();
        b.set(CaptureRequest.CONTROL_AE_MODE, !used(flash) || flash.value() == FLASH_OFF ? CaptureRequest.CONTROL_AE_MODE_ON : flash.value() == FLASH_AUTO ? CaptureRequest.CONTROL_AE_MODE_ON_AUTO_FLASH : CaptureRequest.CONTROL_AE_MODE_ON_ALWAYS_FLASH);
        b.set(FLASH_SLOWLY, flash.value() == FLASH_SLOW ? 1 : 0);
        b.set(FLASH_MORE, counts(flashMore) ? flashMore.value() : 0);
        b.set(TIME, counts(time) ? time.value() * 1000L : 0L);
        if (m == M && iso.value() != 0 && brighterBy != 0) b.set(TIME, Math.round(time.value() * 1000 * Math.pow(2, brighterBy / 3.0))); // the camera has nothing to choose, so a bracket has to change the time
        Scene.into(b, scene());
        b.set(APERTURE, used(aperture) ? aperture.value() / 100f : m == P && shift != 0 ? shifted() : 0f);
        b.set(ISO, counts(iso) ? iso.value() : 0);
        b.set(METERING, counts(metering) ? metering.value() : 0);
        b.set(ISO_LEAST, counts(isoLeast) ? isoLeast.value() : 0);
        b.set(ISO_MOST, used(isoMost) ? isoMost.value() : 0);
        b.set(NOISE, counts(noise) ? noise.value() : 2);
        b.set(RANGE, counts(range) ? range.value() : 0);
        b.set(LINES, shape.value());
        b.set(HALF, counts(size) ? size.value() : 0);
        b.set(CaptureRequest.JPEG_QUALITY, (byte) Math.min(BEST, quality.value()));
        b.set(RAW, raw());
        b.set(PEAKING, counts(peakingColour) && (focus.value() == FOCUS_BY_HAND || correcting) ? peaking.value() << 24 | peakingColour.value() : 0);
        b.set(ZEBRA, zebra.value() == 0 ? 0 : zebra.value() == BEYOND ? 252 : 16 + 219 * zebra.value() / 100); // how bright, 0 to 255. 100 is the white of video, 100+ what the photo will not tell from white
        b.set(CLOSER, closer > 1 ? closer << 24 | closerX << 12 | closerY : 0);
        b.set(CaptureRequest.CONTROL_AE_EXPOSURE_COMPENSATION, Math.max(-18, Math.min(18, (used(brighter) ? brighter.value() : 0) + brighterBy)));
        b.set(KELVIN, counts(kelvin) ? kelvin.value() : 0);
        balance.into(b, used(white));
        b.set(CaptureRequest.STATISTICS_FACE_DETECT_MODE, faces.value() == 1 ? CaptureRequest.STATISTICS_FACE_DETECT_MODE_SIMPLE : CaptureRequest.STATISTICS_FACE_DETECT_MODE_OFF);
        looks.into(b);
        if (!canFocus) return;
        int f = filming && focus.value() != FOCUS_BY_HAND ? FOCUS_FOLLOW : focus.value();
        b.set(CaptureRequest.CONTROL_AF_MODE, f == FOCUS_BY_HAND ? CaptureRequest.CONTROL_AF_MODE_OFF : f == FOCUS_FOLLOW ? CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_PICTURE : CaptureRequest.CONTROL_AF_MODE_AUTO);
        b.set(FOCUS_ON, f == FOCUS_FOLLOW || f == FOCUS_AUTO ? 1 : 0);
        b.set(FOCUS_EARLY, counts(early) && closer == 1 ? early.value() : 0);
        b.set(FOCUS_BY, focusBy);
        b.set(LOCK_ON, locks() && subject != 0 ? subject << 24 | subjectX << 12 | subjectY : 0);
        if (f == FOCUS_BY_HAND) b.set(CaptureRequest.LENS_FOCUS_DISTANCE, distance.value() / 1000f);
        b.set(CaptureRequest.CONTROL_AF_REGIONS, new MeteringRectangle[] {place.region(area.value(), width, height)});
    }

    private float shifted() {
        return aperture.value(shiftFrom + shift) / 100f;
    }

    private static float parse(String s) {
        return Float.parseFloat(s);
    }

    // Names

    private static int micros(int i) {
        return (int) Math.round(1e6 * Math.pow(2, (15 - i) / 3.0));
    }

    static String timeName(long nanos) {
        return TIMES[timeAt(nanos)];
    }

    /** Its place in TIMES */
    static int timeAt(long nanos) {
        return (int) Math.max(0, Math.min(TIMES.length - 1, Math.round(15 - 3 * Math.log(nanos / 1e9) / Math.log(2))));
    }

    static String apertureName(float f) {
        return APERTURES[apertureAt(f)];
    }

    /** Its place in APERTURES, which are exactly 2 to the power of 3/6, 4/6 and so on */
    static int apertureAt(float f) {
        return (int) Math.max(0, Math.min(APERTURES.length - 1, Math.round(6 * Math.log(f) / Math.log(2)) - 3));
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
