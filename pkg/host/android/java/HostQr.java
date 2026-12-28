package dev.zrowui.host;

import java.nio.ByteBuffer;
import java.nio.charset.CharacterCodingException;
import java.nio.charset.Charset;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/**
 * Reads a QR code (ISO/IEC 18004, model 2, all versions and levels) from a gray picture. Android has none of its own, and the ones that are used
 * everywhere come with a store. {@code tools/check_qr.sh} tries it on codes that macOS draws, turned, seen from the side and blurred.
 */
final class HostQr {
    private static final int[][] CHECK_PER_BLOCK = {
        {7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24, 28, 30, 28, 28, 28, 28, 30, 30, 26, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
        {10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26, 26, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28},
        {13, 22, 18, 26, 18, 24, 18, 22, 20, 24, 28, 26, 24, 20, 30, 24, 28, 28, 26, 30, 28, 30, 30, 30, 30, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
        {17, 28, 22, 16, 22, 28, 26, 26, 24, 28, 24, 28, 22, 24, 24, 30, 28, 28, 26, 28, 30, 24, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
    };
    private static final int[][] BLOCKS = {
        {1, 1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4, 4, 6, 6, 6, 6, 7, 8, 8, 9, 9, 10, 12, 12, 12, 13, 14, 15, 16, 17, 18, 19, 19, 20, 21, 22, 24, 25},
        {1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9, 9, 10, 10, 11, 13, 14, 16, 17, 17, 18, 20, 21, 23, 25, 26, 28, 29, 31, 33, 35, 37, 38, 40, 43, 45, 47, 49},
        {1, 1, 2, 2, 4, 4, 6, 6, 8, 8, 8, 10, 12, 16, 12, 17, 16, 18, 21, 20, 23, 23, 25, 27, 29, 34, 34, 35, 38, 40, 43, 45, 48, 51, 53, 56, 59, 62, 65, 68},
        {1, 1, 2, 4, 4, 4, 5, 6, 8, 8, 11, 11, 16, 16, 18, 16, 19, 21, 25, 25, 25, 34, 30, 32, 35, 37, 40, 42, 45, 48, 51, 54, 57, 60, 63, 66, 70, 74, 77, 81},
    };
    /** The two bits of the level in the format words, as rows of the tables above. */
    private static final int[] LEVEL = {1, 0, 3, 2};
    private static final String LETTERS = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";
    private static final int[] EXP = new int[512], LOG = new int[256];

    static {
        for (int i = 0, x = 1; i < 255; i++) {
            EXP[i] = EXP[i + 255] = x;
            LOG[x] = i;
            x <<= 1;
            if (x > 255) x ^= 0x11D;
        }
    }

    private final int w, h;
    private final boolean[] dark;

    private HostQr(byte[] luma, int w, int h, int stride) {
        this.w = w;
        this.h = h;
        dark = new boolean[w * h];
        // Each point, with its neighbours against the noise of the camera, against the mean around it: a code is seldom lit evenly. The room around has
        // to be larger than the middle of an eye.
        int[] sums = new int[(w + 1) * (h + 1)];
        for (int y = 0; y < h; y++) {
            int row = 0;
            for (int x = 0; x < w; x++) {
                row += luma[y * stride + x] & 255;
                sums[(y + 1) * (w + 1) + x + 1] = sums[y * (w + 1) + x + 1] + row;
            }
        }
        int r = Math.max(Math.min(w, h) / 8, 8);
        for (int y = 0; y < h; y++) {
            int top = Math.max(y - r, 0), bottom = Math.min(y + r + 1, h);
            for (int x = 0; x < w; x++) {
                int left = Math.max(x - r, 0), right = Math.min(x + r + 1, w);
                int sum = sums[bottom * (w + 1) + right] - sums[top * (w + 1) + right] - sums[bottom * (w + 1) + left] + sums[top * (w + 1) + left];
                int t = Math.max(y - 1, 0), b = Math.min(y + 2, h), l = Math.max(x - 1, 0), e = Math.min(x + 2, w);
                int near = sums[b * (w + 1) + e] - sums[t * (w + 1) + e] - sums[b * (w + 1) + l] + sums[t * (w + 1) + l];
                dark[y * w + x] = near / ((b - t) * (e - l)) + 6 < sum / ((bottom - top) * (right - left));
            }
        }
    }

    /** What the code says, or null when there is none that can be read. */
    static String read(byte[] luma, int w, int h, int stride) {
        HostQr q = new HostQr(luma, w, h, stride);
        List<double[]> eyes = q.eyes();
        int n = Math.min(eyes.size(), 7);
        for (int a = 0; a < n; a++) for (int b = a + 1; b < n; b++) for (int c = b + 1; c < n; c++) {
            String s = q.tryThree(eyes.get(a), eyes.get(b), eyes.get(c));
            if (s != null) return s;
        }
        return null;
    }

    private boolean at(double x, double y) {
        int i = (int) Math.floor(x), j = (int) Math.floor(y);
        return i >= 0 && j >= 0 && i < w && j < h && dark[j * w + i];
    }

    // ---- The three eyes in the corners ----

    /** Runs of dark and light as 1:1:3:1:1. */
    private static boolean looksLikeEye(int[] run) {
        int all = run[0] + run[1] + run[2] + run[3] + run[4];
        if (all < 7 || run[0] == 0 || run[1] == 0 || run[2] == 0 || run[3] == 0 || run[4] == 0) return false;
        double one = all / 7.0, slack = one * 0.7;
        return Math.abs(run[0] - one) < slack && Math.abs(run[1] - one) < slack && Math.abs(run[2] - 3 * one) < 3 * slack && Math.abs(run[3] - one) < slack && Math.abs(run[4] - one) < slack;
    }

    /** The same through a point in one direction. Gives {offset of the middle, length of all}, or null. */
    private double[] across(int x, int y, int dx, int dy) {
        int[] run = new int[5];
        int up = 0, down = 1;
        int[] order = {2, 1, 0};
        for (int k = 0; k < 3; k++) {
            boolean want = k != 1;
            while (in(x - up * dx, y - up * dy) && dark[(y - up * dy) * w + x - up * dx] == want) { run[order[k]]++; up++; }
        }
        for (int k = 0; k < 3; k++) {
            boolean want = k != 1;
            while (in(x + down * dx, y + down * dy) && dark[(y + down * dy) * w + x + down * dx] == want) { run[2 + k]++; down++; }
        }
        if (!looksLikeEye(run)) return null;
        double start = -(up - 1) + run[0] + run[1];
        return new double[] {start + run[2] / 2.0, run[0] + run[1] + run[2] + run[3] + run[4]};
    }

    private boolean in(int x, int y) { return x >= 0 && y >= 0 && x < w && y < h; }

    /** {x, y, size of a module, how often it was seen}, those seen most often first. */
    private List<double[]> eyes() {
        List<double[]> found = new ArrayList<>();
        for (int y = 1; y < h; y += 2) {
            int[] run = new int[5];
            int x = 0;
            while (x < w && !dark[y * w + x]) x++;
            int k = 0;
            for (; x <= w; x++) {
                boolean now = x < w && dark[y * w + x], want = k % 2 == 0;
                if (x < w && now == want) { run[k]++; continue; }
                if (k == 4) {
                    if (looksLikeEye(run)) addEye(found, x - run[4] - run[3] - run[2] / 2 - 1, y);
                    // The last three may be the first three of the next.
                    run[0] = run[2]; run[1] = run[3]; run[2] = run[4]; run[3] = 0; run[4] = 0;
                    k = 3;
                } else {
                    k++;
                }
                if (x < w) run[k]++;
            }
        }
        List<double[]> good = new ArrayList<>();
        for (double[] f : found) if (f[3] >= 2) good.add(f);
        good.sort((a, b) -> Double.compare(b[3], a[3]));
        return good;
    }

    private void addEye(List<double[]> found, int x, int y) {
        if (!in(x, y) || !dark[y * w + x]) return;
        double[] v = across(x, y, 0, 1);
        if (v == null) return;
        int cy = (int) Math.floor(y + v[0]);
        double[] u = in(x, cy) && dark[cy * w + x] ? across(x, cy, 1, 0) : null;
        if (u == null || u[1] > v[1] * 2.5 || v[1] > u[1] * 2.5) return;
        double ex = x + u[0], ey = y + v[0], size = (u[1] + v[1]) / 14;
        for (double[] f : found) {
            if (Math.abs(f[0] - ex) < f[2] * 2 && Math.abs(f[1] - ey) < f[2] * 2) {
                double n = f[3];
                f[0] = (f[0] * n + ex) / (n + 1);
                f[1] = (f[1] * n + ey) / (n + 1);
                f[2] = (f[2] * n + size) / (n + 1);
                f[3]++;
                return;
            }
        }
        found.add(new double[] {ex, ey, size, 1});
    }

    private static double far(double[] a, double[] b) { return Math.hypot(a[0] - b[0], a[1] - b[1]); }

    private String tryThree(double[] a, double[] b, double[] c) {
        double small = Math.min(a[2], Math.min(b[2], c[2])), large = Math.max(a[2], Math.max(b[2], c[2]));
        if (large > small * 1.9) return null;
        // The longest side is opposite of the corner.
        double ab = far(a, b), bc = far(b, c), ca = far(c, a);
        double[] corner = bc >= ab && bc >= ca ? a : ca >= ab ? b : c;
        double[] p = corner == a ? b : a, q = corner == c ? b : c;
        double side = far(corner, p), other = far(corner, q), across = far(p, q);
        if (Math.max(side, other) > Math.min(side, other) * 1.9 || across > (side + other) * 0.95 || across < Math.max(side, other) * 1.02) return null;
        double turn = (p[0] - corner[0]) * (q[1] - corner[1]) - (p[1] - corner[1]) * (q[0] - corner[0]);
        double[] right = turn > 0 ? p : q, below = turn > 0 ? q : p;
        double ms = (step(corner, right) + step(right, corner) + step(corner, below) + step(below, corner)) / 4;
        if (!(ms > 0.9)) ms = (a[2] + b[2] + c[2]) / 3;
        int about = (int) Math.round((side + other) / 2 / ms) + 7;
        int guess = Math.max(21, Math.min(177, Math.round((about - 17) / 4f) * 4 + 17));
        for (int d : new int[] {0, 4, -4, 8, -8}) {
            int dim = guess + d;
            if (dim < 21 || dim > 177) continue;
            String s = sample(corner, right, below, dim, ms);
            if (s != null) return s;
        }
        return null;
    }

    /** The size of a module on the way from one eye to another: from the middle of the eye over its dark, light and dark ring are 3.5 of them. */
    private double step(double[] from, double[] to) {
        double len = far(from, to), dx = (to[0] - from[0]) / len, dy = (to[1] - from[1]) / len;
        int changes = 0;
        boolean was = true;
        for (double t = 0; t < len / 2; t += 0.5) {
            boolean now = at(from[0] + dx * t, from[1] + dy * t);
            if (now == was) continue;
            was = now;
            if (++changes == 3) return t / 3.5;
        }
        return 0;
    }

    // ---- The modules ----

    private String sample(double[] tl, double[] tr, double[] bl, int dim, double ms) {
        boolean[][] fixed = fixed((dim - 17) / 4);
        double[] end = lastCorner(tl, tr, bl, ms);
        double[] flat = {tr[0] + bl[0] - tl[0], tr[1] + bl[1] - tl[1]};
        double[][] ends = {end, flat};
        for (int k = 0; k < 2; k++) {
            if (ends[k] == null) continue;
            double[][] to = {tl.clone(), tr.clone(), bl.clone(), ends[k].clone()};
            double far = k == 0 ? dim : dim - 3.5;
            double[] m = map(far, to, dim);
            if (m == null) continue;
            if (dim > 21) {
                double[] small = smallEye(m, dim, ms);
                if (small != null) {
                    double[][] with = {to[0], to[1], to[2], small};
                    double[] better = map(dim - 6.5, with, dim);
                    if (better != null && fit(better, fixed) > fit(m, fixed)) { m = better; to = with; far = dim - 6.5; }
                }
            }
            m = settle(m, to, far, dim, ms, fixed);
            boolean[][] grid = new boolean[dim][dim];
            for (int y = 0; y < dim; y++) for (int x = 0; x < dim; x++) grid[y][x] = module(m, x + 0.5, y + 0.5);
            String s = decode(grid);
            if (s != null) return s;
        }
        return null;
    }

    private boolean module(double[] m, double u, double v) {
        double z = m[6] * u + m[7] * v + 1;
        return at((m[0] * u + m[1] * v + m[2]) / z, (m[3] * u + m[4] * v + m[5]) / z);
    }

    private static double[] place(double[] m, double u, double v) {
        double z = m[6] * u + m[7] * v + 1;
        return new double[] {(m[0] * u + m[1] * v + m[2]) / z, (m[3] * u + m[4] * v + m[5]) / z};
    }

    /** Where the edges of the whole code meet that have no eye between them: the outer edges of the eyes beside it lead there. */
    private double[] lastCorner(double[] tl, double[] tr, double[] bl, double ms) {
        double[] right = edge(tr, tl, bl, ms), bottom = edge(bl, tl, tr, ms);
        if (right == null || bottom == null) return null;
        double turn = right[2] * bottom[3] - right[3] * bottom[2];
        if (Math.abs(turn) < 0.2) return null;
        double t = ((bottom[0] - right[0]) * bottom[3] - (bottom[1] - right[1]) * bottom[2]) / turn;
        return new double[] {right[0] + t * right[2], right[1] + t * right[3]};
    }

    /** The line {x, y, dx, dy} along the side of an eye that looks away from {@code from}. */
    private double[] edge(double[] eye, double[] from, double[] beside, double ms) {
        double out = far(eye, from), ox = (eye[0] - from[0]) / out, oy = (eye[1] - from[1]) / out;
        double side = far(from, beside), sx = (beside[0] - from[0]) / side, sy = (beside[1] - from[1]) / side;
        List<double[]> hits = new ArrayList<>();
        for (double k = -2.8; k <= 2.8; k += 0.4) {
            double x = eye[0] + (sx * k + ox * 4.3) * ms, y = eye[1] + (sy * k + oy * 4.3) * ms;
            if (at(x, y)) continue;
            for (double t = 0; t < 3 * ms; t += 0.25) if (at(x - ox * t, y - oy * t)) { hits.add(new double[] {x - ox * t, y - oy * t}); break; }
        }
        if (hits.size() < 8) return null;
        double mx = 0, my = 0, a = 0, b = 0, c = 0;
        for (double[] p : hits) { mx += p[0] / hits.size(); my += p[1] / hits.size(); }
        for (double[] p : hits) { a += (p[0] - mx) * (p[0] - mx); b += (p[0] - mx) * (p[1] - my); c += (p[1] - my) * (p[1] - my); }
        double angle = Math.atan2(2 * b, a - c) / 2;
        return new double[] {mx, my, Math.cos(angle), Math.sin(angle)};
    }

    /** What stands at a place that is the same in every code of this size. */
    private static boolean known(int x, int y, int dim) {
        int ex = x < 9 ? x - 3 : x >= dim - 8 ? x - dim + 4 : 99, ey = y < 9 ? y - 3 : y >= dim - 8 ? y - dim + 4 : 99;
        if (ex != 99 && ey != 99 && !(x >= dim - 8 && y >= dim - 8)) { int r = Math.max(Math.abs(ex), Math.abs(ey)); return r != 2 && r < 4; }
        return (x + y) % 2 == 0;
    }

    private int fit(double[] m, boolean[][] fixed) {
        int dim = fixed.length, sum = 0;
        for (int i = 0; i < dim; i++) {
            if (module(m, i + 0.5, 6.5) == known(i, 6, dim)) sum++;
            if (module(m, 6.5, i + 0.5) == known(6, i, dim)) sum++;
        }
        for (int[] e : new int[][] {{0, 0}, {dim - 7, 0}, {0, dim - 7}}) for (int y = 0; y < 7; y++) for (int x = 0; x < 7; x++) {
            if (module(m, e[0] + x + 0.5, e[1] + y + 0.5) == known(e[0] + x, e[1] + y, dim)) sum++;
        }
        int[] at = smallEyes((dim - 17) / 4);
        for (int i = 0; i < at.length; i++) for (int j = 0; j < at.length; j++) {
            if ((i == 0 && j == 0) || (i == 0 && j == at.length - 1) || (i == at.length - 1 && j == 0)) continue;
            for (int y = -2; y <= 2; y++) for (int x = -2; x <= 2; x++) if (module(m, at[j] + x + 0.5, at[i] + y + 0.5) == (Math.max(Math.abs(x), Math.abs(y)) != 1)) sum++;
        }
        return sum;
    }

    /** Moves the four points a little for as long as more of what is known stands where it should. */
    private double[] settle(double[] m, double[][] to, double far, int dim, double ms, boolean[][] fixed) {
        int best = fit(m, fixed);
        for (double by = ms * 0.8; by > ms * 0.08; by *= 0.6) for (int round = 0; round < 3; round++) {
            boolean moved = false;
            for (int p = 0; p < 4; p++) for (int way = 0; way < 4; way++) {
                double was = to[p][way & 1], d = way < 2 ? by : -by;
                to[p][way & 1] = was + (p == 3 ? d * 1.5 : d * 0.5);
                double[] next = map(far, to, dim);
                int f = next == null ? 0 : fit(next, fixed);
                if (f > best) { best = f; m = next; moved = true; } else to[p][way & 1] = was;
            }
            if (!moved) break;
        }
        return m;
    }

    /** The middle of the small eye near the last corner, looked for around where {@code m} has it. */
    private double[] smallEye(double[] m, int dim, double ms) {
        double[] c = place(m, dim - 6.5, dim - 6.5), u = place(m, dim - 5.5, dim - 6.5), v = place(m, dim - 6.5, dim - 5.5);
        double ux = u[0] - c[0], uy = u[1] - c[1], vx = v[0] - c[0], vy = v[1] - c[1];
        double[] best = null;
        int most = 21;
        double reach = Math.max(4 * ms, 6), fine = Math.max(ms / 3, 1);
        for (double y = c[1] - reach; y <= c[1] + reach; y += fine) for (double x = c[0] - reach; x <= c[0] + reach; x += fine) {
            if (!at(x, y)) continue;
            int hits = 0;
            for (int j = -2; j <= 2; j++) for (int i = -2; i <= 2; i++) {
                if (at(x + i * ux + j * vx, y + i * uy + j * vy) == (Math.max(Math.abs(i), Math.abs(j)) != 1)) hits++;
            }
            boolean nearer = best != null && hits == most && Math.hypot(x - c[0], y - c[1]) < Math.hypot(best[0] - c[0], best[1] - c[1]);
            if (hits > most || nearer) { most = hits; best = new double[] {x, y}; }
        }
        return best;
    }

    /** The projection that takes the middles of the eyes, and the module {@code far} in both directions, to the points {@code to} of the picture. */
    private static double[] map(double far, double[][] to, int dim) {
        double[][] from = {{3.5, 3.5}, {dim - 3.5, 3.5}, {3.5, dim - 3.5}, {far, far}};
        double[][] m = new double[8][9];
        for (int i = 0; i < 4; i++) {
            double u = from[i][0], v = from[i][1], x = to[i][0], y = to[i][1];
            m[2 * i] = new double[] {u, v, 1, 0, 0, 0, -u * x, -v * x, x};
            m[2 * i + 1] = new double[] {0, 0, 0, u, v, 1, -u * y, -v * y, y};
        }
        for (int c = 0; c < 8; c++) {
            int p = c;
            for (int r = c + 1; r < 8; r++) if (Math.abs(m[r][c]) > Math.abs(m[p][c])) p = r;
            if (Math.abs(m[p][c]) < 1e-9) return null;
            double[] t = m[c]; m[c] = m[p]; m[p] = t;
            for (int r = 0; r < 8; r++) {
                if (r == c) continue;
                double f = m[r][c] / m[c][c];
                for (int k = c; k < 9; k++) m[r][k] -= f * m[c][k];
            }
        }
        double[] out = new double[8];
        for (int i = 0; i < 8; i++) out[i] = m[i][8] / m[i][i];
        return out;
    }

    // ---- From modules to words ----

    private static int formatWord(int data) {
        int rest = data;
        for (int i = 0; i < 10; i++) rest = (rest << 1) ^ ((rest >>> 9) * 0x537);
        return (data << 10 | rest) ^ 0x5412;
    }

    private static int[] smallEyes(int version) {
        if (version == 1) return new int[0];
        int n = version / 7 + 2, step = version == 32 ? 26 : (version * 4 + n * 2 + 1) / (n * 2 - 2) * 2;
        int[] out = new int[n];
        out[0] = 6;
        for (int i = n - 1, p = version * 4 + 10; i > 0; i--, p -= step) out[i] = p;
        return out;
    }

    private static boolean[][] fixed(int version) {
        int dim = version * 4 + 17;
        boolean[][] f = new boolean[dim][dim];
        for (int y = 0; y < dim; y++) for (int x = 0; x < dim; x++) {
            f[y][x] = x == 6 || y == 6 || (x < 9 && y < 9) || (x < 9 && y >= dim - 8) || (x >= dim - 8 && y < 9)
                || (version >= 7 && ((x < 6 && y >= dim - 11) || (y < 6 && x >= dim - 11)));
        }
        int[] at = smallEyes(version);
        for (int i = 0; i < at.length; i++) for (int j = 0; j < at.length; j++) {
            if ((i == 0 && j == 0) || (i == 0 && j == at.length - 1) || (i == at.length - 1 && j == 0)) continue;
            for (int y = -2; y <= 2; y++) for (int x = -2; x <= 2; x++) f[at[i] + y][at[j] + x] = true;
        }
        return f;
    }

    private static boolean masked(int mask, int x, int y) {
        switch (mask) {
            case 0: return (x + y) % 2 == 0;
            case 1: return y % 2 == 0;
            case 2: return x % 3 == 0;
            case 3: return (x + y) % 3 == 0;
            case 4: return (x / 3 + y / 2) % 2 == 0;
            case 5: return x * y % 2 + x * y % 3 == 0;
            case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
            default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
        }
    }

    private static String decode(boolean[][] g) {
        String s = decodeAs(g);
        if (s != null) return s;
        // Seen from behind, as on glass.
        boolean[][] t = new boolean[g.length][g.length];
        for (int y = 0; y < g.length; y++) for (int x = 0; x < g.length; x++) t[x][y] = g[y][x];
        return decodeAs(t);
    }

    private static String decodeAs(boolean[][] g) {
        int dim = g.length, version = (dim - 17) / 4;
        int one = 0, two = 0;
        for (int i = 0; i < 15; i++) {
            // Bit i, from the lowest up, beside the eye of the corner and beside the two others.
            boolean a = i < 6 ? g[i][8] : i < 8 ? g[i + 1][8] : i == 8 ? g[8][7] : g[8][14 - i];
            boolean b = i < 8 ? g[8][dim - 1 - i] : g[dim - 15 + i][8];
            if (a) one |= 1 << i;
            if (b) two |= 1 << i;
        }
        int best = -1, distance = 4;
        for (int f = 0; f < 32; f++) {
            int d = Math.min(Integer.bitCount(formatWord(f) ^ one), Integer.bitCount(formatWord(f) ^ two));
            if (d < distance) { distance = d; best = f; }
        }
        if (best < 0) return null;
        int level = LEVEL[best >> 3], mask = best & 7;

        boolean[][] fixed = fixed(version);
        int total = 0;
        for (boolean[] row : fixed) for (boolean f : row) if (!f) total++;
        byte[] raw = new byte[total / 8];
        int bit = 0;
        for (int right = dim - 1; right >= 1; right -= 2) {
            if (right == 6) right = 5;
            for (int k = 0; k < dim; k++) for (int j = 0; j < 2; j++) {
                int x = right - j, y = ((right + 1) & 2) == 0 ? dim - 1 - k : k;
                if (fixed[y][x]) continue;
                if (bit < raw.length * 8 && g[y][x] != masked(mask, x, y)) raw[bit >> 3] |= (byte) (128 >> (bit & 7));
                bit++;
            }
        }

        int blocks = BLOCKS[level][version - 1], check = CHECK_PER_BLOCK[level][version - 1];
        int shorter = raw.length / blocks, longer = raw.length % blocks;
        byte[] data = new byte[raw.length - blocks * check];
        int out = 0;
        for (int b = 0; b < blocks; b++) {
            boolean more = b >= blocks - longer;
            int plain = shorter - check;
            byte[] block = new byte[shorter + (more ? 1 : 0)];
            for (int i = 0; i < plain; i++) block[i] = raw[i * blocks + b];
            if (more) block[plain] = raw[plain * blocks + b - (blocks - longer)];
            for (int i = 0; i < check; i++) block[block.length - check + i] = raw[raw.length - blocks * check + i * blocks + b];
            if (!repair(block, check)) return null;
            System.arraycopy(block, 0, data, out, block.length - check);
            out += block.length - check;
        }
        return words(data, version);
    }

    private static int mul(int a, int b) { return a == 0 || b == 0 ? 0 : EXP[LOG[a] + LOG[b]]; }

    /** Reed and Solomon: finds what is wrong in the block and puts it right. */
    private static boolean repair(byte[] block, int check) {
        int[] syndromes = new int[check];
        boolean clean = true;
        for (int i = 0; i < check; i++) {
            int s = 0;
            for (byte b : block) s = mul(s, EXP[i]) ^ (b & 255);
            syndromes[i] = s;
            clean &= s == 0;
        }
        if (clean) return true;
        // Berlekamp and Massey: the shortest polynomial whose zeros are the places of the errors.
        int[] where = new int[check + 1], old = new int[check + 1];
        where[0] = old[0] = 1;
        int size = 0, since = 1, last = 1;
        for (int n = 0; n < check; n++) {
            int d = syndromes[n];
            for (int i = 1; i <= size; i++) d ^= mul(where[i], syndromes[n - i]);
            if (d == 0) { since++; continue; }
            int[] was = where.clone();
            int f = mul(d, EXP[255 - LOG[last]]);
            for (int i = since; i <= check; i++) where[i] ^= mul(f, old[i - since]);
            if (2 * size <= n) { size = n + 1 - size; old = was; last = d; since = 1; } else since++;
        }
        if (size * 2 > check) return false;
        int[] much = new int[check];
        for (int i = 0; i < check; i++) for (int j = 0; j <= size && j <= i; j++) much[i] ^= mul(syndromes[i - j], where[j]);
        int found = 0;
        for (int p = 0; p < block.length; p++) {
            int inverse = (255 - p % 255) % 255, zero = 0, up = 0, slope = 0;
            for (int i = 0; i <= size; i++) {
                int t = mul(where[i], EXP[inverse * i % 255]);
                zero ^= t;
                if (i % 2 == 1) slope ^= t;
            }
            if (zero != 0) continue;
            for (int i = 0; i < size; i++) up ^= mul(much[i], EXP[inverse * i % 255]);
            if (slope == 0) return false;
            // `slope` still has one factor of the place too many, which is the one the size of the error asks for.
            block[block.length - 1 - p] ^= (byte) mul(up, EXP[255 - LOG[slope]]);
            found++;
        }
        return found == size;
    }

    private static final class Bits {
        final byte[] data;
        int at;

        Bits(byte[] data) { this.data = data; }

        int left() { return data.length * 8 - at; }

        int take(int n) {
            int v = 0;
            for (int i = 0; i < n; i++, at++) v = v << 1 | (data[at >> 3] >> (7 - (at & 7)) & 1);
            return v;
        }
    }

    private static String words(byte[] data, int version) {
        Bits b = new Bits(data);
        StringBuilder out = new StringBuilder();
        int size = version < 10 ? 0 : version < 27 ? 1 : 2;
        Charset said = null;
        while (b.left() >= 4) {
            int mode = b.take(4);
            if (mode == 0) break;
            if (mode == 5 || mode == 9) { if (mode == 9) b.take(8); continue; }
            if (mode == 3) { b.take(16); continue; }
            if (mode == 7) {
                int first = b.take(8);
                int eci = first < 128 ? first : first < 192 ? (first & 63) << 8 | b.take(8) : (first & 31) << 16 | b.take(16);
                said = eci == 26 ? StandardCharsets.UTF_8 : eci == 20 ? Charset.forName("Shift_JIS") : eci <= 3 ? StandardCharsets.ISO_8859_1 : null;
                continue;
            }
            int bits = mode == 1 ? 10 + 2 * size : mode == 2 ? 9 + 2 * size : mode == 4 ? (size == 0 ? 8 : 16) : mode == 8 ? 8 + 2 * size : 0;
            if (bits == 0 || b.left() < bits) return null;
            int n = b.take(bits);
            if (mode == 1) {
                if (b.left() < n / 3 * 10 + (n % 3 == 0 ? 0 : n % 3 * 3 + 1)) return null;
                for (; n >= 3; n -= 3) out.append(String.format("%03d", b.take(10)));
                if (n == 2) out.append(String.format("%02d", b.take(7)));
                if (n == 1) out.append(b.take(4));
            } else if (mode == 2) {
                if (b.left() < n / 2 * 11 + n % 2 * 6) return null;
                for (; n >= 2; n -= 2) { int v = b.take(11); if (v >= 45 * 45) return null; out.append(LETTERS.charAt(v / 45)).append(LETTERS.charAt(v % 45)); }
                if (n == 1) { int v = b.take(6); if (v >= 45) return null; out.append(LETTERS.charAt(v)); }
            } else if (mode == 4) {
                if (b.left() < n * 8) return null;
                byte[] bytes = new byte[n];
                for (int i = 0; i < n; i++) bytes[i] = (byte) b.take(8);
                out.append(text(bytes, said));
            } else {
                if (b.left() < n * 13) return null;
                byte[] bytes = new byte[n * 2];
                for (int i = 0; i < n; i++) {
                    int v = b.take(13), two = v / 0xC0 << 8 | v % 0xC0;
                    two += two < 0x1F00 ? 0x8140 : 0xC140;
                    bytes[2 * i] = (byte) (two >> 8);
                    bytes[2 * i + 1] = (byte) two;
                }
                out.append(new String(bytes, Charset.forName("Shift_JIS")));
            }
        }
        return out.toString();
    }

    /** Nearly every code says nothing of its letters and has UTF-8. */
    private static String text(byte[] bytes, Charset said) {
        if (said != null) return new String(bytes, said);
        try {
            return StandardCharsets.UTF_8.newDecoder().decode(ByteBuffer.wrap(bytes)).toString();
        } catch (CharacterCodingException e) {
            return new String(bytes, StandardCharsets.ISO_8859_1);
        }
    }
}
