package local.a5100.camera;

import android.view.KeyEvent;

import java.util.Arrays;

/** Which button does what, and in which situation. CameraActivity knows the situation and does it. */
final class Keys {
    /** The control wheel is pressed at four sides and in the middle, and turned. */
    static final int UP = 0, DOWN = 1, LEFT = 2, RIGHT = 3, CENTRE = 4, HELP = 5, MENU = 6, WHEEL = 7;

    /** What is open. PICTURE: nothing, the photographer looks at the scene. FN: the row of settings above the picture. SPOT: the arrows move the focus spot. CLOSER: the magnifier. FIELD: the fine tuning of the white balance. MENU, and VALUES of a line in it. */
    enum Where { PICTURE, DIAL, FN, SPOT, CLOSER, FIELD, MENU, VALUES }

    enum Do {
        NOTHING, DISP, OWN, DONE, LARGER, OPEN, BACK, OPEN_MENU, CLOSE,
        MAIN(true), OTHER(true), VALUE(true), ITEM(true), MOVE(true), PAGE(true);

        final boolean goesOn; // while the button is held

        Do() {
            this(false);
        }

        Do(boolean goesOn) {
            this.goesOn = goesOn;
        }
    }

    private static final Do[][] TABLE = {
        //             up        down      left      right     centre     ?         Menu          wheel
        /* PICTURE */ {Do.DISP,  Do.OWN,   Do.OWN,   Do.OWN,   Do.OWN,    Do.OWN,   Do.OPEN_MENU, Do.MAIN},
        /* DIAL */    {Do.OTHER, Do.OTHER, Do.VALUE, Do.VALUE, Do.DONE,   Do.CLOSE, Do.OPEN_MENU, Do.VALUE},
        /* FN */      {Do.VALUE, Do.VALUE, Do.ITEM,  Do.ITEM,  Do.OPEN,   Do.CLOSE, Do.OPEN_MENU, Do.VALUE},
        /* SPOT */    {Do.MOVE,  Do.MOVE,  Do.MOVE,  Do.MOVE,  Do.CLOSE,  Do.CLOSE, Do.OPEN_MENU, Do.MAIN},
        /* CLOSER */  {Do.MOVE,  Do.MOVE,  Do.MOVE,  Do.MOVE,  Do.LARGER, Do.CLOSE, Do.OPEN_MENU, Do.MAIN},
        /* FIELD */   {Do.MOVE,  Do.MOVE,  Do.MOVE,  Do.MOVE,  Do.DONE,   Do.CLOSE, Do.OPEN_MENU, Do.VALUE},
        /* MENU */    {Do.ITEM,  Do.ITEM,  Do.PAGE,  Do.PAGE,  Do.OPEN,   Do.CLOSE, Do.CLOSE,     Do.ITEM},
        /* VALUES */  {Do.VALUE, Do.VALUE, Do.BACK,  Do.NOTHING, Do.OPEN,   Do.CLOSE, Do.BACK,      Do.VALUE},
    };

    // What the photographer can give a button to do (Custom Key Settings). A setting's key opens that setting. The others have a word of their own
    static final String NOT_SET = "", STANDARD = "standard", FN = "fn", LAST = "last", TIMER = "timer", AEL_TOGGLE = "aelToggle", AEL_HOLD = "aelHold", MAGNIFIER = "magnifier", AF_MF = "afMf", AF_MF_HOLD = "afMfHold", AF_ON = "afOn";
    /** Their places are what is saved, so a new one belongs at the end. One whose setting does not exist is not offered. */
    static final String[] FUNCTIONS = {NOT_SET, STANDARD, FN, LAST, "mode", "drive", TIMER, "flash", "focus", "area", "brighter", "iso", "metering", "white", "style", "size", "shape", "quality", AEL_TOGGLE, AEL_HOLD, MAGNIFIER, AF_MF, AF_MF_HOLD, AF_ON, "peaking", "zebra", "grid", "effect", "flashMore"};
    private static final String[] NAMES = {"Not set", "Standard", "Function Menu", "Last Dial", null, null, "Self-timer", null, null, null, null, null, null, null, null, null, null, null, "AEL toggle", "AEL hold", "Focus Magnifier", "AF/MF Ctrl Toggle", "AF/MF Control Hold", "AF On"};
    /** Sony's, and for "?" the row of settings in place of the In-Camera Guide. The centre button is Shoot Mode there, "Standard" has that, too. */
    private static final String[] TITLES = {"", "Down Button", "Left Button", "Right Button", "Center Button", "? Button"}, FIRST = {"", "brighter", "drive", "iso", STANDARD, FN};

    private Keys() {}

    static Do what(Where where, int button) {
        return TABLE[where.ordinal()][button];
    }

    /** The button that Android calls so, -1 for one that does the same everywhere. "?" is KEY_HELP in the kernel and comes as BACK (keys-help.kl), so it also leaves other apps. */
    static int button(int key) {
        switch (key) {
            case KeyEvent.KEYCODE_DPAD_UP: return UP;
            case KeyEvent.KEYCODE_DPAD_DOWN: return DOWN;
            case KeyEvent.KEYCODE_DPAD_LEFT: return LEFT;
            case KeyEvent.KEYCODE_DPAD_RIGHT: return RIGHT;
            case KeyEvent.KEYCODE_DPAD_CENTER:
            case KeyEvent.KEYCODE_ENTER: return CENTRE;
            case KeyEvent.KEYCODE_BACK: return HELP;
            case KeyEvent.KEYCODE_MENU: return MENU;
            case KeyEvent.KEYCODE_NAVIGATE_PREVIOUS:
            case KeyEvent.KEYCODE_NAVIGATE_NEXT: return WHEEL;
            default: return -1;
        }
    }

    /** Up, left and the wheel to the left go back in a list. */
    static int direction(int key) {
        return key == KeyEvent.KEYCODE_DPAD_UP || key == KeyEvent.KEYCODE_DPAD_LEFT || key == KeyEvent.KEYCODE_NAVIGATE_PREVIOUS ? -1 : 1;
    }

    /** Whether this ends when the button goes up. */
    static boolean isHeld(String function) {
        return function.equals(AEL_HOLD) || function.equals(AF_MF_HOLD) || function.equals(AF_ON);
    }

    /** The setting that says what a button does, with all functions of these settings. As on Sony's, only the centre button and "?" can hold something as long as they are pressed. */
    static Setting choose(Settings settings, int button) {
        int n = 0;
        int[] values = new int[FUNCTIONS.length];
        String[] names = new String[FUNCTIONS.length];
        for (int i = 0; i < FUNCTIONS.length; i++) {
            Setting s = settings.find(FUNCTIONS[i]);
            String name = s != null ? s.title : i < NAMES.length ? NAMES[i] : null;
            if (name == null || button <= RIGHT && isHeld(FUNCTIONS[i])) continue;
            values[n] = i;
            names[n++] = name;
        }
        return settings.add("key" + button, TITLES[button], Arrays.copyOf(values, n), Arrays.copyOf(names, n), Arrays.asList(FUNCTIONS).indexOf(FIRST[button]));
    }
}
