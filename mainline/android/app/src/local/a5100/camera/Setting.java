package local.a5100.camera;

/** One thing that the photographer can set: a list of values, each with the name that the screen shows. */
final class Setting {
    static final int CAMERA = 0, CUSTOM = 1, SETUP = 2; // the groups of the menu, as Sony has them
    private static final int LAST = 99;
    static final int FREE = Integer.MIN_VALUE;

    final String key, title;
    private final int[] values;
    private final String[] names;
    private final int first;
    private int at;
    private int held = -1; // the place of a value that a scene mode has chosen. Then the photographer's own one waits
    int group = CAMERA, page = LAST, row; // its place in the menu
    float wide; // of the longest name, once the dial has measured it
    Runnable go; // a line of the menu that does something. The camera is not told then

    Setting(String key, String title, int[] values, String[] names, int first) {
        if (values.length != names.length) throw new IllegalArgumentException(key + ": " + values.length + " values, " + names.length + " names");
        this.key = key;
        this.title = title;
        this.values = values;
        this.names = names;
        this.first = first;
        set(first);
    }

    /** A line of the menu that is no setting: what it says on the right, and what happens. */
    Setting(String title, String shown, Runnable go) {
        this("", title, new int[1], new String[] {shown}, 0);
        this.go = go;
    }

    /** Where the menu has it: the group, the page in it, and the row. Without this it comes after all other pages of the first group, so that it can be found. */
    Setting on(int group, int page, int row) {
        this.group = group;
        this.page = page;
        this.row = row;
        return this;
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

    int[] values() {
        return values;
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

    /** Back to what it was in the beginning. */
    void reset() {
        set(first);
    }
}
