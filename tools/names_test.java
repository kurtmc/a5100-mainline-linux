package local.a5100.camera;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;

/**
 * Names.java against folders like those of a memory card. On a computer:
 *   j=~/Android/Sdk/platforms/android-34/android.jar; t=$(mktemp -d); cp tools/names_test.java $t/NamesTest.java
 *   javac -d $t -cp $j $t/NamesTest.java mainline/android/app/src/local/a5100/camera/{Names,CameraActivity,Settings,Setting,Views,PhotosActivity}.java && java -cp $t:$j local.a5100.camera.NamesTest
 */
public class NamesTest {
    private static int bad;

    private static void check(String what, int want, String... files) throws IOException {
        File card = Files.createTempDirectory("card").toFile();
        for (String f : files) {
            File file = new File(card, f);
            if (f.endsWith("/")) file.mkdirs();
            else {
                file.getParentFile().mkdirs();
                file.createNewFile();
            }
        }
        int got;
        try {
            got = Names.after(card, Names.highest(card));
        } catch (IOException e) {
            got = -1;
        }
        System.out.println((got == want ? "good " : "BAD  ") + what + (got == want ? "" : ": " + got + " in place of " + want));
        if (got != want) bad++;
    }

    public static void main(String[] args) throws IOException {
        check("an empty card starts with 100", 1000001);
        check("on after the highest", 1011235, "101MSDCF/DSC01234.JPG", "101MSDCF/DSC00007.JPG", "100MSDCF/DSC09999.JPG");
        check("a RAW file or a movie counts", 1010046, "101MSDCF/DSC00045.ARW", "101MSDCF/DSC00044.JPG");
        check("Adobe RGB names and small letters count", 1010301, "101MSDCF/_DSC0299.JPG", "101MSDCF/dsc00300.jpg");
        check("a new folder goes on from the one before", 1010501, "100MSDCF/DSC00500.JPG", "101MSDCF/");
        check("a new folder after a full one starts with 1", 1010001, "100MSDCF/DSC09999.JPG", "101MSDCF/");
        check("a full folder is followed by a new one", 1010001, "100MSDCF/DSC09999.JPG");
        check("the new one takes no number of another camera", 1030001, "100MSDCF/DSC09999.JPG", "101CANON/IMG_0001.JPG", "102_PANA/");
        check("other cameras' folders are left alone", 1020001, "100CANON/IMG_4711.JPG", "101APPLE/IMG_0815.JPG");
        check("other files don't count", 1010002, "101MSDCF/DSC00001.JPG", "101MSDCF/.pending-1767000000-DSC00009.JPG", "101MSDCF/DSC00008 (1).JPG", "101MSDCF/Thumbs.db", "notes 9999.txt");
        check("no number is left", -1, "999MSDCF/DSC09999.JPG");
        System.exit(bad);
    }
}
