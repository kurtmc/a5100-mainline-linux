package local.a5100.camera;

import android.view.KeyEvent;

/** Which button does what, and in which situation. CameraActivity knows the situation and does it. */
final class Keys {
    /** The control wheel is pressed at four sides and in the middle, and turned. */
    static final int UP = 0, DOWN = 1, LEFT = 2, RIGHT = 3, CENTRE = 4, HELP = 5, MENU = 6, WHEEL = 7;

    /** What is open. PICTURE: nothing, the photographer looks at the scene. SPOT: the arrows move the focus spot. CLOSER: the magnifier. */
    enum Where { PICTURE, DIAL, SPOT, CLOSER, MENU }

    enum Do { INFO, BRIGHTER, DRIVE, ISO, FOCUS, LAST, MAIN, OTHER, VALUE, DONE, MOVE, LARGER, ROW, PRESS, OPEN_MENU, CLOSE }

    private static final Do[][] TABLE = {
        //             up        down         left       right      centre      ?         Menu          wheel
        /* PICTURE */ {Do.INFO,  Do.BRIGHTER, Do.DRIVE,  Do.ISO,    Do.FOCUS,   Do.LAST,  Do.OPEN_MENU, Do.MAIN},
        /* DIAL */    {Do.OTHER, Do.OTHER,    Do.VALUE,  Do.VALUE,  Do.DONE,    Do.CLOSE, Do.OPEN_MENU, Do.VALUE},
        /* SPOT */    {Do.MOVE,  Do.MOVE,     Do.MOVE,   Do.MOVE,   Do.CLOSE,   Do.CLOSE, Do.OPEN_MENU, Do.MAIN},
        /* CLOSER */  {Do.MOVE,  Do.MOVE,     Do.MOVE,   Do.MOVE,   Do.LARGER,  Do.CLOSE, Do.OPEN_MENU, Do.MAIN},
        /* MENU */    {Do.ROW,   Do.ROW,      Do.VALUE,  Do.VALUE,  Do.PRESS,   Do.CLOSE, Do.CLOSE,     Do.ROW},
    };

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

    /** Whether it goes on while the button is held. */
    static boolean goesOn(int button) {
        return button <= RIGHT || button == WHEEL;
    }

    /** Up, left and the wheel to the left go back in a list. */
    static int direction(int key) {
        return key == KeyEvent.KEYCODE_DPAD_UP || key == KeyEvent.KEYCODE_DPAD_LEFT || key == KeyEvent.KEYCODE_NAVIGATE_PREVIOUS ? -1 : 1;
    }
}
