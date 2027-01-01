package android.app;

import android.content.Intent;
import android.content.pm.*;
import android.content.res.*;
import android.os.Process;
import android.os.SystemProperties;
import android.util.DisplayMetrics;
import android.util.SparseArray;
import java.io.*;
import java.lang.ref.WeakReference;
import java.util.*;

/**
 * Answers that an app asks for again and again, kept in the app. Google Play services 23.10 registers its settings with 18000 reads of 190 small files and 2500 questions for its own services, and waits 6 s for that. It took 45 s on the camera, so it began again and again.
 *
 * tools/android_java.py puts this into framework.jar. Each public function stands in for the one of the same name in the class of its first parameter, which is called was$NAME then. ro.a5100.kept=0 in android.prop switches all of it off.
 */
public final class Kept {
	private static final int SMALL = 4096, FILES = 512;
	private static final byte[] ONCE = new byte[0], LARGE = new byte[0];
	private static Boolean on;

	private final ApplicationInfo app;
	private final WeakReference<Resources> resources;
	private final WeakReference<ResourcesImpl> files;

	private Kept(ApplicationInfo app, Resources r) {
		this.app = app;
		resources = new WeakReference<>(r);
		files = new WeakReference<>(r.getImpl());
	}

	/** Only in apps. Zygote runs as root and every app begins as its copy, so what is true there is not remembered. */
	private static boolean on() {
		if (on != null) return on;
		int uid = Process.myUid(), app = uid % 100000;
		if (uid == 0) return false;
		return on = app >= Process.FIRST_APPLICATION_UID && app <= Process.LAST_APPLICATION_UID && SystemProperties.getBoolean("ro.a5100.kept", true);
	}

	/** Android gives out the same ApplicationInfo until something changes in any package. As long as it does, the resources are the same, too. */
	public static Resources getResourcesForApplication(ApplicationPackageManager m, String name) throws PackageManager.NameNotFoundException {
		if (!on()) return m.was$getResourcesForApplication(name);
		ApplicationInfo app = m.getApplicationInfo(name, PackageManager.GET_SHARED_LIBRARY_FILES);
		Kept k = (Kept) m.mKept;
		Resources r = k != null && k.app == app ? k.resources.get() : null;
		if (r != null && r.getImpl() == k.files.get()) return r;
		r = m.getResourcesForApplication(app);
		m.mKept = new Kept(app, r);
		return r;
	}

	/** A small file that is opened a second time is kept until the language, the screen or the like changes. */
	public static InputStream openRawResource(Resources r, int id) {
		if (!on()) return r.was$openRawResource(id);
		ResourcesImpl owner = r.getImpl();
		SparseArray<byte[]> kept = (SparseArray<byte[]>) owner.mKept;
		if (kept == null) owner.mKept = kept = new SparseArray<>();
		byte[] file;
		synchronized (kept) {
			file = kept.get(id);
			if (file == null && kept.size() < FILES) kept.put(id, ONCE);
		}
		if (file == null || file == LARGE) return r.was$openRawResource(id);
		if (file == ONCE) {
			InputStream in = r.was$openRawResource(id);
			try {
				int size = in.available();
				if (size <= SMALL) {
					file = new byte[size];
					new DataInputStream(in).readFully(file);
					in.close();
				} else {
					file = LARGE;
				}
			} catch (IOException e) {
				return r.was$openRawResource(id);
			}
			synchronized (kept) {
				kept.put(id, file);
			}
			if (file == LARGE) return in;
		}
		return new ByteArrayInputStream(file);
	}

	public static void updateConfiguration(ResourcesImpl r, Configuration config, DisplayMetrics metrics, CompatibilityInfo compat) {
		r.was$updateConfiguration(config, metrics, compat);
		r.mKept = null;
	}

	/** Android calls this when an app changes where its own files come from. */
	public static void clearAllCaches(ResourcesImpl r) {
		r.was$clearAllCaches();
		r.mKept = null;
	}

	private static final class Question {
		final String action, name;
		final long flags;
		ApplicationPackageManager from;

		Question(ApplicationPackageManager from, Intent intent, long flags) {
			this.from = from;
			action = intent.getAction();
			name = intent.getPackage();
			this.flags = flags;
		}

		@Override
		public boolean equals(Object other) {
			return other instanceof Question && action.equals(((Question) other).action) && name.equals(((Question) other).name) && flags == ((Question) other).flags;
		}

		@Override
		public int hashCode() {
			return action.hashCode() ^ name.hashCode();
		}
	}

	/** Android's own way for what it says about packages: a number in a property changes with every change in any package, and then the answers are thrown away. */
	private static final class Services extends PropertyInvalidatedCache<Question, List<ResolveInfo>> {
		static final Services KEPT = new Services();

		Services() {
			super(8, "cache_key.package_info", "a5100_services");
		}

		/** Nothing found is not kept, as in Android's own caches: an app may be allowed to see a package later, and that does not count as a change. */
		@Override
		public List<ResolveInfo> recompute(Question q) {
			List<ResolveInfo> found = q.from.was$queryIntentServicesAsUser(new Intent(q.action).setPackage(q.name), PackageManager.ResolveInfoFlags.of(q.flags), Process.myUid() / 100000);
			return found.isEmpty() ? null : found;
		}
	}

	/** Before the user has unlocked the screen for the first time Android names fewer services, and unlocking does not count as a change in a package. So nothing is kept until then, and nothing about other users. */
	public static List<ResolveInfo> queryIntentServicesAsUser(ApplicationPackageManager m, Intent intent, PackageManager.ResolveInfoFlags flags, int user) {
		if (!on() || user != Process.myUid() / 100000 || !m.getUserManager().isUserUnlocked() || intent.getAction() == null || intent.getPackage() == null || intent.getComponent() != null || intent.getData() != null || intent.getType() != null || intent.getCategories() != null || intent.getSelector() != null || intent.getFlags() != 0)
			return m.was$queryIntentServicesAsUser(intent, flags, user);
		Question q = new Question(m, intent, flags.getValue());
		List<ResolveInfo> found = Services.KEPT.query(q), answer = new ArrayList<>();
		q.from = null;
		if (found != null) for (ResolveInfo r : found) answer.add(new ResolveInfo(r));
		return answer;
	}
}
