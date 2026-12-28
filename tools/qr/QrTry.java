package dev.zrowui.host;

import java.nio.file.Files;
import java.nio.file.Path;

/** For tools/check_qr.sh: reads every picture of the list on stdin and says whether it found the text. */
public final class QrTry {
    public static void main(String[] a) throws Exception {
        for (String line : new String(System.in.readAllBytes(), "UTF-8").split("\n")) {
            String[] p = line.split(" ");
            byte[] luma = Files.readAllBytes(Path.of(p[0]));
            int w = Integer.parseInt(p[1]), h = Integer.parseInt(p[2]);
            long t = System.nanoTime();
            String got;
            try { got = HostQr.read(luma, w, h, w); } catch (RuntimeException e) { e.printStackTrace(); got = "!" + e; }
            long ms = (System.nanoTime() - t) / 1_000_000;
            String want = Files.readString(Path.of(p[3]));
            System.out.println((want.equals(got) ? "ok " : got == null ? "none " : "wrong ") + ms + " " + p[0].substring(p[0].lastIndexOf('/') + 1));
        }
    }
}
