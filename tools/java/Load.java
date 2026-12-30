import java.io.*; import java.util.*;
/** Loads the classes that a file names out of an app: Load APP.apk FILE */
public class Load {
  public static void main(String[] a) throws Exception {
    ClassLoader l = (ClassLoader) Class.forName("dalvik.system.PathClassLoader").getConstructor(String.class, ClassLoader.class).newInstance(a[0], ClassLoader.getSystemClassLoader().getParent());
    int ok = 0, bad = 0; String last = "";
    long t = System.nanoTime();
    try (BufferedReader r = new BufferedReader(new FileReader(a[1]))) {
      for (String s; (s = r.readLine()) != null;) try { Class.forName(s, false, l); ok++; } catch (Throwable e) { bad++; last = s + " " + e; }
    }
    System.out.println("loaded " + ok + " failed " + bad + " " + last + " ms " + (System.nanoTime() - t) / 1000000);
  }
}
