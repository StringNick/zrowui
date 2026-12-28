package dev.zrowui.host;

import android.annotation.SuppressLint;
import android.graphics.ImageFormat;
import android.graphics.Rect;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CameraMetadata;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.params.MeteringRectangle;
import android.hardware.camera2.params.StreamConfigurationMap;
import android.media.Image;
import android.media.ImageReader;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.Log;
import android.util.Range;
import android.util.Size;
import android.view.Surface;
import java.io.File;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.file.Files;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.List;

/** One camera, for the view of an app ({@link HostLive}) and for the scanner. Everything here runs on the thread of {@code handler}. */
final class HostCamera {
    /** What it gives, on the same thread. */
    interface Ear {
        /** Where the pictures go: a surface that takes {@code size}. {@code turn} is how far the sensor is turned in the device. */
        Surface surface(Size size, int turn, boolean front);
        void runs();
        /** A {@code CameraEnd}. It is closed. */
        void ends(String why);
        void code(String text);
    }

    /** What a person asked for of a photo: a file, or null when it did not come about. */
    interface Shot { void take(File file, String why); }

    private static final int LONG = 1920, SHORT = 1440;
    private static final long FOCUS_MS = 5000, CODE_MS = 2000;

    private final Handler handler;
    private final Ear ear;
    private final CameraManager manager = Host.app.getSystemService(CameraManager.class);
    private CameraCharacteristics about;
    private CameraDevice device;
    private CameraCaptureSession session;
    private ImageReader photos, codes;
    private HandlerThread reading;
    private Surface seen;
    /** Goes up with each start and stop: what the system says of an earlier one is not for this one. */
    private int turnOf;
    private MeteringRectangle[] point;
    private final ArrayDeque<Shot> shots = new ArrayDeque<>();
    private String lastCode;
    private long lastCodeAt;

    int turn;
    boolean front, torch, wantsCodes;
    /** A device with a camera on one side only: that one will do. */
    boolean anySide;
    float zoom = 1;
    Size size;

    HostCamera(Handler handler, Ear ear) { this.handler = handler; this.ear = ear; }

    boolean isOpen() { return device != null; }
    boolean hasTorch() { return about != null && Boolean.TRUE.equals(about.get(CameraCharacteristics.FLASH_INFO_AVAILABLE)); }

    float zoomMax() {
        if (about == null) return 1;
        Range<Float> r = Build.VERSION.SDK_INT >= 30 ? about.get(CameraCharacteristics.CONTROL_ZOOM_RATIO_RANGE) : null;
        Float most = r != null ? r.getUpper() : about.get(CameraCharacteristics.SCALER_AVAILABLE_MAX_DIGITAL_ZOOM);
        return most == null ? 1 : Math.min(most, 10);
    }

    /** Only after the person has said yes to the camera. */
    @SuppressLint("MissingPermission")
    void open(boolean front) {
        close();
        int mine = turnOf;
        this.front = front;
        try {
            String id = find(front);
            if (id == null) { ear.ends("Unavailable"); return; }
            about = manager.getCameraCharacteristics(id);
            Integer t = about.get(CameraCharacteristics.SENSOR_ORIENTATION);
            turn = t == null ? 0 : t;
            manager.openCamera(id, new CameraDevice.StateCallback() {
                @Override public void onOpened(CameraDevice d) { if (mine != turnOf) { d.close(); return; } device = d; start(d, mine); }
                @Override public void onDisconnected(CameraDevice d) { d.close(); if (mine == turnOf) end("Interrupted"); }
                @Override public void onError(CameraDevice d, int e) {
                    d.close();
                    Log.w(Host.TAG, "camera error " + e);
                    if (mine == turnOf) end(e == ERROR_CAMERA_IN_USE || e == ERROR_MAX_CAMERAS_IN_USE ? "Interrupted" : e == ERROR_CAMERA_DISABLED ? "Unavailable" : "Failed");
                }
            }, handler);
        } catch (CameraAccessException e) {
            Log.w(Host.TAG, "camera", e);
            end(e.getReason() == CameraAccessException.CAMERA_IN_USE || e.getReason() == CameraAccessException.MAX_CAMERAS_IN_USE ? "Interrupted" : "Failed");
        } catch (SecurityException | IllegalArgumentException e) {
            Log.w(Host.TAG, "camera", e);
            end("Failed");
        }
    }

    private String find(boolean front) throws CameraAccessException {
        String other = null;
        int want = front ? CameraMetadata.LENS_FACING_FRONT : CameraMetadata.LENS_FACING_BACK;
        for (String id : manager.getCameraIdList()) {
            Integer facing = manager.getCameraCharacteristics(id).get(CameraCharacteristics.LENS_FACING);
            if (facing != null && facing == want) return id;
            other = id;
        }
        return anySide ? other : null;
    }

    private void end(String why) { close(); ear.ends(why); }

    void close() {
        turnOf++;
        if (device != null) device.close();
        if (photos != null) photos.close();
        if (codes != null) codes.close();
        if (reading != null) reading.quitSafely();
        device = null;
        session = null;
        photos = codes = null;
        reading = null;
        seen = null;
        point = null;
        lastCode = null;
        handler.removeCallbacks(looksAgain);
        for (Shot s; (s = shots.poll()) != null; ) s.take(null, null);
    }

    private static Size largest(Size[] all) {
        Size best = all[0];
        for (Size s : all) if ((long) s.getWidth() * s.getHeight() > (long) best.getWidth() * best.getHeight()) best = s;
        return best;
    }

    /** The largest that a screen can use, of the same shape as `like` when there is one. */
    private static Size fitting(Size[] all, Size like) {
        Size best = null;
        boolean bestSame = false;
        for (Size s : all) {
            if (s.getWidth() > LONG || s.getHeight() > SHORT) continue;
            boolean same = Math.abs((float) s.getWidth() / s.getHeight() - (float) like.getWidth() / like.getHeight()) < 0.02f;
            boolean more = best == null || s.getWidth() * s.getHeight() > best.getWidth() * best.getHeight();
            if (best == null || (same && !bestSame) || (same == bestSame && more)) { best = s; bestSame = same; }
        }
        return best == null ? all[all.length - 1] : best;
    }

    private void start(CameraDevice d, int mine) {
        StreamConfigurationMap m = about.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
        Size photo = largest(m.getOutputSizes(ImageFormat.JPEG));
        size = fitting(m.getOutputSizes(android.graphics.SurfaceTexture.class), photo);
        seen = ear.surface(size, turn, front);
        if (seen == null) { end("Failed"); return; }
        photos = ImageReader.newInstance(photo.getWidth(), photo.getHeight(), ImageFormat.JPEG, 2);
        photos.setOnImageAvailableListener(this::shot, handler);
        Size s = size;
        for (Size x : m.getOutputSizes(ImageFormat.YUV_420_888)) if (Math.abs(x.getWidth() * x.getHeight() - 1280 * 720) < Math.abs(s.getWidth() * s.getHeight() - 1280 * 720)) s = x;
        codes = ImageReader.newInstance(s.getWidth(), s.getHeight(), ImageFormat.YUV_420_888, 2);
        // To read one takes longer than a picture lasts.
        reading = new HandlerThread("zrowui.codes");
        reading.start();
        codes.setOnImageAvailableListener(r -> read(r, mine), new Handler(reading.getLooper()));
        List<Surface> to = new ArrayList<>();
        to.add(seen);
        to.add(photos.getSurface());
        to.add(codes.getSurface());
        try {
            join(d, to, mine);
        } catch (CameraAccessException | IllegalStateException | IllegalArgumentException e) {
            Log.w(Host.TAG, "camera", e);
            end("Failed");
        }
    }

    @SuppressWarnings("deprecation")
    private void join(CameraDevice d, List<Surface> to, int mine) throws CameraAccessException {
        d.createCaptureSession(to, new CameraCaptureSession.StateCallback() {
            @Override public void onConfigured(CameraCaptureSession s) { if (mine != turnOf) return; session = s; adjust(); ear.runs(); }
            @Override public void onConfigureFailed(CameraCaptureSession s) { if (mine == turnOf) end("Failed"); }
        }, handler);
    }

    private void fill(CaptureRequest.Builder b) {
        b.set(CaptureRequest.CONTROL_AF_MODE, point == null ? CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_PICTURE : CaptureRequest.CONTROL_AF_MODE_AUTO);
        if (point != null) {
            if (count(CameraCharacteristics.CONTROL_MAX_REGIONS_AF) > 0) b.set(CaptureRequest.CONTROL_AF_REGIONS, point);
            if (count(CameraCharacteristics.CONTROL_MAX_REGIONS_AE) > 0) b.set(CaptureRequest.CONTROL_AE_REGIONS, point);
        }
        if (hasTorch()) b.set(CaptureRequest.FLASH_MODE, torch ? CaptureRequest.FLASH_MODE_TORCH : CaptureRequest.FLASH_MODE_OFF);
        float z = Math.max(1, Math.min(zoom, zoomMax()));
        if (byRatio()) b.set(CaptureRequest.CONTROL_ZOOM_RATIO, z);
        else b.set(CaptureRequest.SCALER_CROP_REGION, crop(z));
    }

    private boolean byRatio() { return Build.VERSION.SDK_INT >= 30 && about.get(CameraCharacteristics.CONTROL_ZOOM_RATIO_RANGE) != null; }

    private Rect crop(float z) {
        Rect all = about.get(CameraCharacteristics.SENSOR_INFO_ACTIVE_ARRAY_SIZE);
        int w = Math.round(all.width() / z), h = Math.round(all.height() / z), x = (all.width() - w) / 2, y = (all.height() - h) / 2;
        return new Rect(x, y, x + w, y + h);
    }

    private int count(CameraCharacteristics.Key<Integer> k) { Integer n = about.get(k); return n == null ? 0 : n; }

    /** Light, zoom, codes and the point to look at, as they are wanted now. */
    void adjust() {
        if (session == null) return;
        try {
            CaptureRequest.Builder b = device.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW);
            b.addTarget(seen);
            if (wantsCodes) b.addTarget(codes.getSurface());
            fill(b);
            session.setRepeatingRequest(b.build(), null, handler);
        } catch (CameraAccessException | IllegalStateException e) {
            // It was taken away meanwhile, and says so.
            Log.i(Host.TAG, "camera " + e.getMessage());
        }
    }

    // ---- A photo ----

    /** {@code way}: how far the display is turned, in degrees. */
    void photo(int way, Shot then) {
        if (session == null) { then.take(null, null); return; }
        try {
            CaptureRequest.Builder b = device.createCaptureRequest(CameraDevice.TEMPLATE_STILL_CAPTURE);
            b.addTarget(photos.getSurface());
            fill(b);
            b.set(CaptureRequest.JPEG_ORIENTATION, (front ? turn + way : turn - way + 360) % 360);
            b.set(CaptureRequest.JPEG_QUALITY, (byte) 92);
            shots.add(then);
            session.capture(b.build(), new CameraCaptureSession.CaptureCallback() {
                @Override public void onCaptureFailed(CameraCaptureSession s, CaptureRequest r, android.hardware.camera2.CaptureFailure f) {
                    if (shots.remove(then)) then.take(null, "the camera gave no picture");
                }
            }, handler);
        } catch (CameraAccessException | IllegalStateException e) {
            shots.remove(then);
            then.take(null, String.valueOf(e.getMessage()));
        }
    }

    private void shot(ImageReader from) {
        try (Image i = from.acquireNextImage()) {
            Shot s = shots.poll();
            if (i == null || s == null) return;
            ByteBuffer b = i.getPlanes()[0].getBuffer();
            byte[] jpeg = new byte[b.remaining()];
            b.get(jpeg);
            try {
                File to = HostPick.place("photo.jpg");
                Files.write(to.toPath(), jpeg);
                s.take(to, null);
            } catch (IOException e) {
                s.take(null, String.valueOf(e.getMessage()));
            }
        }
    }

    // ---- What is tapped ----

    /** `x` and `y` in the picture as it stands on the screen, from 0 to 1. False: this camera cannot. */
    boolean focus(float x, float y, int way) {
        if (session == null || (count(CameraCharacteristics.CONTROL_MAX_REGIONS_AF) == 0 && count(CameraCharacteristics.CONTROL_MAX_REGIONS_AE) == 0)) return false;
        float u = front ? 1 - x : x, sx, sy;
        switch ((front ? turn + way : turn - way + 360) % 360) {
            case 90: sx = y; sy = 1 - u; break;
            case 180: sx = 1 - u; sy = 1 - y; break;
            case 270: sx = 1 - y; sy = u; break;
            default: sx = u; sy = y; break;
        }
        // With a ratio the system puts the point into the part that is seen.
        Rect in = crop(byRatio() ? 1 : zoom);
        int half = Math.min(in.width(), in.height()) / 16;
        int cx = clamp(in.left + Math.round(sx * in.width()), in.left + half, in.right - half), cy = clamp(in.top + Math.round(sy * in.height()), in.top + half, in.bottom - half);
        point = new MeteringRectangle[] {new MeteringRectangle(cx - half, cy - half, 2 * half, 2 * half, MeteringRectangle.METERING_WEIGHT_MAX - 1)};
        adjust();
        try {
            CaptureRequest.Builder b = device.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW);
            b.addTarget(seen);
            fill(b);
            b.set(CaptureRequest.CONTROL_AF_TRIGGER, CaptureRequest.CONTROL_AF_TRIGGER_START);
            session.capture(b.build(), null, handler);
        } catch (CameraAccessException | IllegalStateException e) {
            return false;
        }
        handler.removeCallbacks(looksAgain);
        handler.postDelayed(looksAgain, FOCUS_MS);
        return true;
    }

    private final Runnable looksAgain = () -> { point = null; adjust(); };
    private static int clamp(int v, int a, int b) { return Math.max(a, Math.min(v, b)); }

    // ---- Codes, on the thread `reading` ----

    private void read(ImageReader from, int mine) {
        String s;
        try (Image i = from.acquireLatestImage()) {
            if (i == null) return;
            Image.Plane p = i.getPlanes()[0];
            ByteBuffer b = p.getBuffer();
            byte[] luma = new byte[b.remaining()];
            b.get(luma);
            s = HostQr.read(luma, i.getWidth(), i.getHeight(), p.getRowStride());
        } catch (IllegalStateException e) {
            // The reader was closed on the way out.
            return;
        }
        if (s == null || s.isEmpty()) return;
        handler.post(() -> {
            if (mine != turnOf || !wantsCodes) return;
            long now = System.nanoTime() / 1_000_000;
            boolean same = s.equals(lastCode) && now - lastCodeAt < CODE_MS;
            lastCode = s;
            lastCodeAt = now;
            if (!same) ear.code(s);
        });
    }
}
