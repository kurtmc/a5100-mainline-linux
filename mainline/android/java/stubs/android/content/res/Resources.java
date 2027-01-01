package android.content.res;

import java.io.InputStream;

public abstract class Resources {
	public abstract ResourcesImpl getImpl();
	public abstract InputStream was$openRawResource(int id);
}
