import java.math.*; import java.text.*; import java.util.*; import java.util.concurrent.*; import java.util.concurrent.atomic.*; import java.util.stream.*;
/** Calculates with everything that a compiler can get wrong, always the same, and prints a number for each part. tools/android_dex_test.py compares what Android's own compiled code and ours say. */
public class Check {
  static long h = 1; static void add(long v) { h = h * 1000003 + v; } static void add(String s) { for (int i = 0; i < s.length(); i++) h = h * 31 + s.charAt(i); }
  static volatile long vl; static volatile double vd; static final AtomicLong al = new AtomicLong();
  static double many(double a, double b, double c, double d, double e, double f, double g, double i, double j, long k) { return a - b * c + d / (e + 1) - f + g * i - j + k; }
  static void step(String name) { System.out.println(name + " " + Long.toHexString(h)); }
  public static void main(String[] x) throws Exception {
    Random r = new Random(42);
    for (int i = 0; i < 400; i++) { BigDecimal a = new BigDecimal(new BigInteger(200, r), r.nextInt(50)), b = new BigDecimal(new BigInteger(90, r).add(BigInteger.ONE), r.nextInt(20)); add(a.divide(b, new MathContext(1 + r.nextInt(60))).toString()); add(a.multiply(b).setScale(5, RoundingMode.HALF_EVEN).toPlainString()); }
    step("bigdecimal");
    BigInteger p = BigInteger.probablePrime(200, r); for (int i = 0; i < 40; i++) add(new BigInteger(190, r).modPow(new BigInteger(150, r), p).toString(16)); step("biginteger");
    SimpleDateFormat f = new SimpleDateFormat("yyyy-MM-dd HH:mm:ss.SSS EEE zzz", Locale.US); f.setTimeZone(TimeZone.getTimeZone("UTC"));
    for (int i = 0; i < 300; i++) { String s = f.format(new Date((r.nextLong() >> 22))); add(s); add(f.parse(s).getTime()); } step("dates");
    for (int i = 0; i < 2000; i++) { double d = Double.longBitsToDouble(r.nextLong()); String s = Double.toString(d); add(s); add(Double.doubleToRawLongBits(Double.parseDouble(s))); add(Float.floatToRawIntBits((float) d)); add(Long.bitCount(r.nextLong()) + Integer.bitCount(r.nextInt())); add(Long.numberOfTrailingZeros(r.nextLong())); } step("numbers");
    for (int i = 0; i < 2000; i++) { double a = r.nextGaussian(), b = r.nextDouble() * 9, c = r.nextGaussian(); vd = many(a, b, c, a + b, b + c, a * c, a - b, b * b, c - a, r.nextLong() >> 20); vl += Double.doubleToRawLongBits(vd); al.addAndGet(vl); al.compareAndSet(vl, 7); add(al.get()); add(Double.doubleToRawLongBits(Math.max(a, b) + Math.min(b, c) + Math.abs(c) + Math.sin(a) + Math.floor(b) + Math.rint(c) + Math.round(a) + Math.sqrt(b))); add(Float.floatToRawIntBits(Math.max((float) a, 0f) - Math.min(-0f, 0f))); } step("double");
    int[] v = new int[1003]; short[] s = new short[1003]; byte[] y = new byte[1003]; char[] c = new char[1003]; float[] fl = new float[1003]; long[] lo = new long[1003];
    for (int n = 0; n < 60; n++) { for (int i = 0; i < v.length; i++) { v[i] = r.nextInt(); s[i] = (short) v[i]; y[i] = (byte) (v[i] >> 9); c[i] = (char) (v[i] >> 3); fl[i] = v[i] / 77f; lo[i] = r.nextLong(); }
      int sum = 0, sad = 0; long ls = 0; for (int i = 0; i < v.length; i++) sum += v[i]; for (int i = 0; i < v.length; i++) sad += Math.abs(y[i] - s[i]); for (int i = 0; i < v.length; i++) v[i] = v[i] * 3 + s[i]; for (int i = 0; i < v.length; i++) s[i] = (short) (s[i] + y[i] >> 1); for (int i = 0; i < v.length; i++) fl[i] = fl[i] * 1.5f - 2; for (int i = 0; i < v.length; i++) ls += lo[i]; for (int i = 0; i < v.length; i++) y[i] = 7;
      add(sum); add(sad); add(ls); add(Arrays.hashCode(v)); add(Arrays.hashCode(s)); add(Arrays.hashCode(y)); add(Arrays.hashCode(fl)); add(new String(c).hashCode()); System.arraycopy(v, 3, v, 0, 900); System.arraycopy(c, 0, c, 5, 900); add(Arrays.hashCode(v)); add(Arrays.hashCode(c)); BitSet b = BitSet.valueOf(lo); add(b.cardinality()); } step("arrays");
    TreeMap<String, Long> t = new TreeMap<>(); ConcurrentHashMap<Long, String> m = new ConcurrentHashMap<>(); for (int i = 0; i < 4000; i++) { long k = r.nextLong() % 5000; t.merge(Long.toString(k, 36), k, Long::sum); m.merge(k, "x" + i, String::concat); } for (Map.Entry<String, Long> e : t.entrySet()) { add(e.getKey()); add(e.getValue()); } add(m.values().stream().sorted().collect(Collectors.joining(","))); step("maps");
    for (int i = 0; i < 300; i++) add(String.format(Locale.US, "%08.3f|%-12s|%,d|%x|%e|%b", r.nextGaussian() * 1e4, "q" + i, r.nextLong(), r.nextInt(), r.nextDouble(), i % 3 == 0)); step("format");
    add("the quick brown fox 12:34 a=b;c=d".replaceAll("([a-z])=([a-z])", "$2-$1")); add(new String(Base64.getEncoder().encode(new String(c).getBytes("UTF-8")))); GregorianCalendar g = new GregorianCalendar(TimeZone.getTimeZone("UTC"), Locale.US); for (int i = 0; i < 1000; i++) { g.setTimeInMillis(r.nextLong() >> 21); g.add(Calendar.MONTH, r.nextInt(40) - 20); add(g.getTimeInMillis()); add(g.get(Calendar.WEEK_OF_YEAR)); } step("rest");
  }
}
