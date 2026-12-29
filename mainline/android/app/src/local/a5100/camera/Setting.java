package local.a5100.camera;

/** One thing that the photographer can set: a list of values, each with the name that the screen shows. */
final class Setting {
    static final int FREE = Integer.MIN_VALUE;
    final String key, title;
    private final int[] values;
    private final String[] names;
    private int at;
    private int held = -1; // the place of a value that a scene mode has chosen. Then the photographer's own one waits

    Setting(String key, String title, int[] values, String[] names, int first) {
        if (values.length != names.length) throw new IllegalArgumentException(key + ": " + values.length + " values, " + names.length + " names");
        this.key = key;
        this.title = title;
        this.values = values;
        this.names = names;
        set(first);
    }

    int value() {
        return values[at()];
    }

    /** What the photographer chose, whatever is held. */
    int own() {
        return values[at];
    }

    /** It has this value until it is FREE again. */
    void hold(int value) {
        held = value == FREE ? -1 : find(value);
    }

    boolean isHeld() {
        return held >= 0;
    }

    int size() {
        return values.length;
    }

    int at() {
        return held < 0 ? at : held;
    }

    String name() {
        return names[at()];
    }

    String name(int i) {
        return names[i];
    }

    int value(int i) {
        return values[i];
    }

    /** The place of the value that is nearest to this one. */
    int find(long value) {
        int best = 0;
        for (int i = 1; i < values.length; i++) if (Math.abs(values[i] - value) < Math.abs(values[best] - value)) best = i;
        return best;
    }

    void set(int value) {
        at = find(value);
    }

    void go(int i) {
        at = Math.max(0, Math.min(values.length - 1, i));
    }
}
