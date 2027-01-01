package android.content.res;

import android.util.DisplayMetrics;

public abstract class ResourcesImpl {
	public volatile Object mKept;
	public abstract void was$updateConfiguration(Configuration config, DisplayMetrics metrics, CompatibilityInfo compat);
	public abstract void was$clearAllCaches();
}
