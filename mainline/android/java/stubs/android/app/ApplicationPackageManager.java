package android.app;

import android.content.Intent;
import android.content.pm.*;
import android.content.res.Resources;
import android.os.UserManager;
import java.util.List;

public abstract class ApplicationPackageManager extends PackageManager {
	public volatile Object mKept;
	abstract UserManager getUserManager();
	public abstract Resources was$getResourcesForApplication(String name) throws NameNotFoundException;
	public abstract List<ResolveInfo> was$queryIntentServicesAsUser(Intent intent, ResolveInfoFlags flags, int user);
}
