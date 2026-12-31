package local.a5100.camera;

import java.util.ArrayList;
import java.util.List;

/** The drive modes: which photos one press of the shutter button takes. */
final class Drive {
    static final int ONE = 0, MANY = 1, TIMER = 2, TIMER_MANY = 20, BRACKET = 100, BRACKET_ONE = 200, WHITE_BRACKET = 300;
    static final int MOST_OF_FIVE = 2; // thirds of a stop between two photos. Sony offers five photos up to 0.7 EV, and only three above
    /** How one photo differs from the settings: thirds of a stop brighter, and mired warmer. */
    static final class Photo {
        private final int brighter, warmer;
        int press; // of the shutter button, if this is the first photo that it takes

        Photo() {
            this(0, 0);
        }

        Photo(int brighter, int warmer) {
            this.brighter = brighter;
            this.warmer = warmer;
        }

        void into(Order b, Settings s) {
            s.into(b, brighter);
            b.set(Settings.WARMER, warmer);
            b.set(Settings.PRESS, press);
        }
    }

    private Drive() {}

    static int seconds(Settings s) {
        int d = s.drive.value();
        return d == TIMER ? s.timer.value() : d == TIMER_MANY ? 10 : 0;
    }

    static boolean isBracket(Settings s) {
        return s.drive.value() >= BRACKET;
    }

    private static int count(Settings s) {
        return s.counts(s.series) ? s.series.value() : isBracket(s) ? 3 : 1;
    }

    /** All photos in their order. With BRACKET_ONE each press takes one of them. */
    static List<Photo> photos(Settings s) {
        List<Photo> all = new ArrayList<>();
        int n = count(s);
        for (int i = 0; i < n; i++) {
            int place = !isBracket(s) ? 0 : s.order.value() == 1 ? i - n / 2 : i % 2 == 0 ? i / 2 : -(i + 1) / 2; // -2, -1, 0, 1, 2 or 0, -1, 1, -2, 2
            all.add(s.drive.value() == WHITE_BRACKET ? new Photo(0, place * s.whiteStep.value()) : new Photo(place * s.step.value(), 0));
        }
        return all;
    }

    /** All of it in one short name: the row above live view has 90 points for it */
    static String name(Settings s) {
        switch (s.drive.value()) {
            case TIMER: return "Timer " + s.timer.name();
            case TIMER_MANY: return "10 s \u00d7" + count(s);
            case BRACKET: return "BRK C " + s.step.name().replace(" EV", "\u00d7") + count(s);
            case BRACKET_ONE: return "BRK S " + s.step.name().replace(" EV", "\u00d7") + count(s);
            case WHITE_BRACKET: return "BRK WB " + s.whiteStep.name();
            case MANY: return "Cont.";
            default: return "Single";
        }
    }
}
