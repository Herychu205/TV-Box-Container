import java.nio.file.*;
import java.security.MessageDigest;
import java.util.*;

public class Job {
    static String run() throws Exception {
        long s = 12345;
        double[] a = new double[300000];
        for (int i = 0; i < a.length; i++) { s = (s * 6364136223846793005L + 1442695040888963407L); a[i] = (s >>> 11) * 0x1.0p-53; }
        Arrays.sort(a);
        TreeMap<String, Integer> m = new TreeMap<>();
        for (double v : a) m.merge("k" + (int) Math.floor(v * 997), 1, Integer::sum);
        MessageDigest md = MessageDigest.getInstance("SHA-256");
        for (double v : a) { long b = Double.doubleToLongBits(v); for (int k = 0; k < 8; k++) md.update((byte) (b >>> (8 * k))); }
        md.update(m.toString().getBytes("UTF-8"));
        StringBuilder sb = new StringBuilder();
        for (byte b : md.digest()) sb.append(String.format("%02x", b));
        return sb.toString() + " buckets=" + m.size();
    }
    public static void main(String[] args) throws Exception {
        long t = System.currentTimeMillis();
        String r = run();
        String arch = System.getProperty("os.arch");
        if (args.length == 2 && args[0].equals("check")) {
            String ref = new String(Files.readAllBytes(Paths.get(args[1]))).trim();
            String refCore = ref.substring(0, ref.lastIndexOf(" arch="));
            boolean ok = refCore.equals(r);
            System.out.println((ok ? "MATCH " : "MISMATCH ") + "{\"runs_on\":\"" + arch + "\",\"java\":\"" + System.getProperty("java.version")
                + "\",\"made_on\":\"" + ref.substring(ref.lastIndexOf("arch=") + 5) + "\",\"ms\":" + (System.currentTimeMillis() - t) + "}");
            System.exit(ok ? 0 : 1);
        }
        System.out.println(r + " arch=" + arch);
    }
}
