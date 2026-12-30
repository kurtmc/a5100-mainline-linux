package local.a5100.camera;

import android.hardware.camera2.CaptureRequest;
import android.view.Surface;

import java.util.HashMap;
import java.util.Map;
import java.util.Objects;

/** What the camera is asked for, again and again with other values. Android packs each value that is set, which costs more than all the rest, so only those that are different from the last time are. */
final class Order {
    private final CaptureRequest.Builder b;
    private final Map<CaptureRequest.Key<?>, Object> values = new HashMap<>();

    Order(CaptureRequest.Builder b, Surface to) {
        this.b = b;
        b.addTarget(to);
    }

    <T> void set(CaptureRequest.Key<T> key, T value) {
        if (!Objects.deepEquals(values.put(key, value), value)) b.set(key, value);
    }

    CaptureRequest build() {
        return b.build();
    }
}
