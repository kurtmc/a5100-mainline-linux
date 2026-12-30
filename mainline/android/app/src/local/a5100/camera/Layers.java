package local.a5100.camera;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Rect;
import android.view.View;
import android.widget.FrameLayout;

/** The parts of the screen, one over the other. This processor paints them, and what lies under a part without holes it does not have to paint. */
class Layers extends FrameLayout {
    private final Rect part = new Rect();
    private int lowest; // the uppermost one that covers all that is drawn now

    Layers(Context c) {
        super(c);
    }

    /** Shows this part or not. setVisibility would have the whole screen painted again instead of the part. */
    static void show(View v, boolean yes) {
        if (yes == (v.getVisibility() == VISIBLE)) return;
        v.setTransitionVisibility(yes ? VISIBLE : INVISIBLE);
        ((View) v.getParent()).invalidate(v.getLeft(), v.getTop(), v.getRight(), v.getBottom()); // what is not seen cannot ask for it itself
    }

    @Override
    protected void dispatchDraw(Canvas c) {
        c.getClipBounds(part);
        for (lowest = getChildCount() - 1; lowest > 0; lowest--) {
            View v = getChildAt(lowest);
            if (v.getVisibility() == VISIBLE && v.isOpaque() && v.getLeft() <= part.left && v.getTop() <= part.top && v.getRight() >= part.right && v.getBottom() >= part.bottom) break;
        }
        super.dispatchDraw(c);
    }

    @Override
    protected boolean drawChild(Canvas c, View v, long time) {
        return indexOfChild(v) >= lowest && super.drawChild(c, v, time);
    }
}
