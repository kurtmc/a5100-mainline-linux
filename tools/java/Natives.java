import java.lang.reflect.*;
import java.nio.channels.*;
import java.nio.file.*;
import java.nio.file.attribute.*;
import java.util.*;
import java.util.concurrent.TimeUnit;

/** Loads libcompiler_rt.so as zygote does, then uses files, a watch and a socket through java.nio, and calls the methods that no library has: Natives FOLDER CLASS.METHOD... */
public class Natives {
    public static void main(String[] a) throws Exception {
        Method load = Runtime.class.getDeclaredMethod("loadLibrary0", Class.class, String.class);
        load.setAccessible(true);
        load.invoke(Runtime.getRuntime(), Object.class, "compiler_rt");
        files(Files.createTempDirectory(Paths.get(a[0]), "natives"));
        try (Selector s = Selector.open(); ServerSocketChannel c = ServerSocketChannel.open()) {
            c.configureBlocking(false);
            c.register(s, SelectionKey.OP_ACCEPT);
            System.out.println("select " + s.selectNow());
        }
        for (int k = 1; k < a.length; k++) call(a[k].substring(0, a[k].lastIndexOf('.')), a[k].substring(a[k].lastIndexOf('.') + 1));
    }

    static void files(Path d) throws Exception {
        Path one = d.resolve("one"), two = d.resolve("two"), link = d.resolve("link");
        try (WatchService w = FileSystems.getDefault().newWatchService()) {
            d.register(w, StandardWatchEventKinds.ENTRY_CREATE);
            Files.write(one, "hello".getBytes());
            Files.move(one, two);
            Files.createSymbolicLink(link, two);
            Files.createDirectory(d.resolve("folder"));
            System.out.println("watch " + (w.poll(20, TimeUnit.SECONDS) != null));
        }
        Files.setLastModifiedTime(two, FileTime.fromMillis(1000));
        Files.setPosixFilePermissions(two, PosixFilePermissions.fromString("rw-r-----"));
        PosixFileAttributes p = Files.readAttributes(link, PosixFileAttributes.class);
        System.out.println(new String(Files.readAllBytes(link)) + " " + p.lastModifiedTime() + " " + PosixFilePermissions.toString(p.permissions()) + " " + p.owner() + " " + Files.isSameFile(link, two) + Files.isWritable(two) + " " + link.toRealPath().getFileName());
        try {
            Files.readAllBytes(one);
        } catch (NoSuchFileException e) {
            System.out.println("one is gone");
        }
        TreeSet<String> names = new TreeSet<>();
        try (DirectoryStream<Path> s = Files.newDirectoryStream(d)) {
            for (Path x : s) {
                names.add(x.getFileName().toString());
                Files.delete(x);
            }
        }
        Files.delete(d);
        System.out.println(names + " " + Files.exists(d));
    }

    static void call(String name, String method) {
        try {
            Class<?> c = Class.forName(name), u = Class.forName("sun.misc.Unsafe");
            Field f = u.getDeclaredField("theUnsafe");
            f.setAccessible(true);
            for (Method m : c.getDeclaredMethods()) {
                if (!m.getName().equals(method)) continue;
                m.setAccessible(true);
                Object[] with = new Object[m.getParameterCount()];
                for (int k = 0; k < with.length; k++) if (m.getParameterTypes()[k].isPrimitive()) with[k] = Array.get(Array.newInstance(m.getParameterTypes()[k], 1), 0);
                m.invoke(Modifier.isStatic(m.getModifiers()) ? null : u.getMethod("allocateInstance", Class.class).invoke(f.get(null), c), with);
                System.out.println(m + " did something");
            }
        } catch (InvocationTargetException e) {
            System.out.println(e.getCause() + " at " + e.getCause().getStackTrace()[0]);
        } catch (Throwable t) {
            System.out.println(name + "." + method + ": " + t);
        }
    }
}
