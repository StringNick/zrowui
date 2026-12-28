package dev.zrowui.host;

import android.graphics.PixelFormat;
import android.graphics.SurfaceTexture;
import android.hardware.HardwareBuffer;
import android.hardware.display.DisplayManager;
import android.media.Image;
import android.media.ImageReader;
import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLSurface;
import android.opengl.GLES11Ext;
import android.opengl.GLES20;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.Log;
import android.util.Size;
import android.view.Display;
import android.view.Surface;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * The camera of {@code zrowui_ui.camera_view}. It writes into a texture; a thread of its own draws that upright into a buffer the renderer of the app
 * reads as it is. No pixel goes through the memory of the program, but for the small copies the app waits for.
 */
final class HostLive implements HostCamera.Ear {
    /** Three on the screen or behind it, one that waits, one that is drawn, and one to spare. */
    private static final int BUFFERS = 6;
    private static HostLive now;

    // ---- What the app asks, on the UI thread ----

    /** The camera the app wants to run now. */
    private static JSONObject wanted;

    static void run(long id, JSONObject camera) {
        wanted = camera;
        HostPermission.when(id, "Camera", () -> {
            // The view may have left while the question was on the screen.
            if (wanted == camera) { if (now == null) now = new HostLive(); now.start(camera); }
            HostAsks.done(id);
        });
    }

    static void stop() {
        wanted = null;
        if (now != null) now.handler.post(now::halt);
    }

    static void photo(long id) {
        HostLive l = now;
        if (l == null || wanted == null) { HostAsks.fail(id, Host.UNAVAILABLE); return; }
        l.handler.post(() -> l.camera.photo(l.way, (file, why) -> Host.MAIN.post(() -> {
            if (file != null) HostPick.answer(id, file);
            else if (why != null) HostAsks.fail(id, new Exception(why));
            else HostAsks.fail(id, Host.UNAVAILABLE);
        })));
    }

    static void focus(long id, JSONObject a) throws JSONException {
        HostLive l = now;
        double x = a.getDouble("x"), y = a.getDouble("y"), w = a.getDouble("w"), h = a.getDouble("h");
        if (l == null || wanted == null || w <= 0 || h <= 0) { HostAsks.fail(id, Host.UNAVAILABLE); return; }
        l.handler.post(() -> {
            // The picture covers its box.
            double scale = l.outW == 0 ? 0 : Math.max(w / l.outW, h / l.outH);
            boolean ok = scale > 0 && l.camera.focus((float) ((x - w / 2) / scale / l.outW + 0.5), (float) ((y - h / 2) / scale / l.outH + 0.5), l.way);
            if (ok) HostAsks.done(id); else HostAsks.fail(id, Host.UNAVAILABLE);
        });
    }

    // ---- The thread of the camera ----

    private final Handler handler;
    private final HostCamera camera;
    private boolean on;
    /** How far the display is turned, in degrees. */
    private int way;
    private int longest;

    private HostLive() {
        HandlerThread t = new HandlerThread("zrowui.camera", android.os.Process.THREAD_PRIORITY_DISPLAY);
        t.start();
        handler = new Handler(t.getLooper());
        camera = new HostCamera(handler, this);
        Host.app.getSystemService(DisplayManager.class).registerDisplayListener(new DisplayManager.DisplayListener() {
            @Override public void onDisplayAdded(int id) {}
            @Override public void onDisplayRemoved(int id) {}
            @Override public void onDisplayChanged(int id) { if (on && turned() != way) { way = turned(); if (camera.size != null && reader != null) { frame(); say(); } } }
        }, handler);
    }

    private static int turned() {
        Display d = Host.app.getSystemService(DisplayManager.class).getDisplay(Display.DEFAULT_DISPLAY);
        return d == null ? 0 : d.getRotation() * 90;
    }

    private void start(JSONObject c) {
        boolean front = "Front".equals(c.optString("side"));
        handler.post(() -> {
            longest = c.optInt("frames");
            camera.torch = c.optBoolean("torch");
            camera.zoom = (float) c.optDouble("zoom", 1);
            camera.wantsCodes = c.optBoolean("codes");
            if (on && camera.isOpen() && camera.front == front) { camera.adjust(); return; }
            on = true;
            way = turned();
            camera.open(front);
        });
    }

    private void halt() {
        on = false;
        camera.close();
        free();
    }

    @Override public void runs() { say(); }

    @Override
    public void ends(String why) {
        on = false;
        free();
        Host.event("Camera", "state", object("Stopped", "why", why));
    }

    @Override public void code(String text) { Host.event("Code", "text", text); }

    private void say() { Host.event("Camera", "state", object("Running", "w", outW, "h", outH, "zoom_max", camera.zoomMax(), "torch", camera.hasTorch())); }

    private static JSONObject object(String name, Object... fields) {
        try {
            JSONObject in = new JSONObject();
            for (int i = 0; i < fields.length; i += 2) in.put((String) fields[i], fields[i + 1]);
            return new JSONObject().put(name, in);
        } catch (JSONException e) {
            throw new IllegalStateException(e);
        }
    }

    // ---- From the texture of the camera into a buffer of the renderer ----

    private EGLDisplay display;
    private EGLContext context;
    private EGLConfig config;
    private EGLSurface small, target;
    private int program, texture, copyTexture, copyFrame;
    private SurfaceTexture taken;
    private Surface into;
    private ImageReader reader;
    private int outW, outH;
    private final float[] matrix = new float[16];
    private FloatBuffer corners;

    private static final String VERTEX = "attribute vec2 at; varying vec2 uv; uniform mat4 m; uniform vec2 turn; uniform float side;\n"
        + "void main() { gl_Position = vec4(at.x, at.y * side, 0.0, 1.0); vec2 c = at * 0.5;\n"
        + "  uv = (m * vec4(turn.x * c.x + turn.y * c.y + 0.5, turn.x * c.y - turn.y * c.x + 0.5, 0.0, 1.0)).xy; }\n";
    private static final String FRAGMENT = "#extension GL_OES_EGL_image_external : require\nprecision mediump float; varying vec2 uv; uniform samplerExternalOES s;\n"
        + "void main() { gl_FragColor = vec4(texture2D(s, uv).rgb, 1.0); }\n";

    @Override
    public Surface surface(Size size, int turn, boolean front) {
        try {
            if (context == null) begin();
            EGL14.eglMakeCurrent(display, small, small, context);
            int[] t = new int[1];
            GLES20.glGenTextures(1, t, 0);
            texture = t[0];
            GLES20.glBindTexture(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, texture);
            GLES20.glTexParameteri(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES20.GL_TEXTURE_MIN_FILTER, GLES20.GL_LINEAR);
            GLES20.glTexParameteri(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES20.GL_TEXTURE_MAG_FILTER, GLES20.GL_LINEAR);
            taken = new SurfaceTexture(texture);
            taken.setDefaultBufferSize(size.getWidth(), size.getHeight());
            taken.setOnFrameAvailableListener(this::draw, handler);
            into = new Surface(taken);
            frame();
            return into;
        } catch (IllegalStateException | IllegalArgumentException e) {
            Log.e(Host.TAG, "camera", e);
            free();
            return null;
        }
    }

    private static void check(boolean ok, String what) { if (!ok) throw new IllegalStateException(what + " 0x" + Integer.toHexString(EGL14.eglGetError())); }

    private void begin() {
        display = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
        int[] v = new int[2];
        check(EGL14.eglInitialize(display, v, 0, v, 1), "eglInitialize");
        EGLConfig[] c = new EGLConfig[1];
        int[] want = {EGL14.EGL_RED_SIZE, 8, EGL14.EGL_GREEN_SIZE, 8, EGL14.EGL_BLUE_SIZE, 8, EGL14.EGL_ALPHA_SIZE, 8, EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT,
            EGL14.EGL_SURFACE_TYPE, EGL14.EGL_WINDOW_BIT | EGL14.EGL_PBUFFER_BIT, EGL14.EGL_NONE};
        check(EGL14.eglChooseConfig(display, want, 0, c, 0, 1, v, 0) && v[0] > 0, "eglChooseConfig");
        config = c[0];
        context = EGL14.eglCreateContext(display, config, EGL14.EGL_NO_CONTEXT, new int[] {EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE}, 0);
        small = EGL14.eglCreatePbufferSurface(display, config, new int[] {EGL14.EGL_WIDTH, 1, EGL14.EGL_HEIGHT, 1, EGL14.EGL_NONE}, 0);
        check(EGL14.eglMakeCurrent(display, small, small, context), "eglMakeCurrent");
        program = GLES20.glCreateProgram();
        for (int kind : new int[] {GLES20.GL_VERTEX_SHADER, GLES20.GL_FRAGMENT_SHADER}) {
            int s = GLES20.glCreateShader(kind);
            GLES20.glShaderSource(s, kind == GLES20.GL_VERTEX_SHADER ? VERTEX : FRAGMENT);
            GLES20.glCompileShader(s);
            GLES20.glAttachShader(program, s);
        }
        GLES20.glLinkProgram(program);
        int[] ok = new int[1];
        GLES20.glGetProgramiv(program, GLES20.GL_LINK_STATUS, ok, 0);
        if (ok[0] == 0) throw new IllegalStateException(GLES20.glGetProgramInfoLog(program));
        corners = ByteBuffer.allocateDirect(32).order(ByteOrder.nativeOrder()).asFloatBuffer().put(new float[] {-1, -1, 1, -1, -1, 1, 1, 1});
        int[] n = new int[2];
        GLES20.glGenFramebuffers(1, n, 0);
        GLES20.glGenTextures(1, n, 1);
        copyFrame = n[0];
        copyTexture = n[1];
    }

    /** The buffers for the picture as it stands now. */
    private void frame() {
        boolean across = (camera.turn - way + 360) % 180 == 90;
        int w = across ? camera.size.getHeight() : camera.size.getWidth(), h = across ? camera.size.getWidth() : camera.size.getHeight();
        if (reader != null && w == outW && h == outH) return;
        ImageReader old = reader;
        EGLSurface oldTarget = target;
        reader = ImageReader.newInstance(w, h, PixelFormat.RGBA_8888, BUFFERS, HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE | HardwareBuffer.USAGE_GPU_COLOR_OUTPUT);
        target = EGL14.eglCreateWindowSurface(display, config, reader.getSurface(), new int[] {EGL14.EGL_NONE}, 0);
        check(target != null && target != EGL14.EGL_NO_SURFACE, "eglCreateWindowSurface");
        outW = w;
        outH = h;
        EGL14.eglMakeCurrent(display, small, small, context);
        if (oldTarget != null) EGL14.eglDestroySurface(display, oldTarget);
        if (old != null) old.close();
    }

    private void free() {
        if (camera != null) camera.size = null;
        if (display != null && context != null) EGL14.eglMakeCurrent(display, small, small, context);
        if (target != null) EGL14.eglDestroySurface(display, target);
        if (reader != null) reader.close();
        if (into != null) into.release();
        if (taken != null) taken.release();
        if (texture != 0) GLES20.glDeleteTextures(1, new int[] {texture}, 0);
        target = null;
        reader = null;
        into = null;
        taken = null;
        texture = 0;
        outW = outH = 0;
    }

    private void draw(SurfaceTexture from) {
        if (from != taken || target == null) return;
        try {
            EGL14.eglMakeCurrent(display, target, target, context);
            from.updateTexImage();
            from.getTransformMatrix(matrix);
            quad(outW, outH, 1);
            // The renderer has no fence of this drawing, so it is done before the buffer goes there. This thread has nothing else to do.
            GLES20.glFinish();
            EGL14.eglSwapBuffers(display, target);
            Image i = reader.acquireLatestImage();
            if (i != null) {
                try (HardwareBuffer b = i.getHardwareBuffer()) { Host.picture(b, i, outW, outH); }
            }
            if (longest > 0 && Host.wantsFrame()) copy();
        } catch (IllegalStateException e) {
            // Every buffer is still looked at: the app draws slower than the camera sees.
            Log.d(Host.TAG, "camera " + e.getMessage());
        }
    }

    /** {@code side} is -1 to have the top row first when the program reads it, which it does from the bottom up. */
    private void quad(int w, int h, float side) {
        GLES20.glViewport(0, 0, w, h);
        GLES20.glUseProgram(program);
        GLES20.glActiveTexture(GLES20.GL_TEXTURE0);
        GLES20.glBindTexture(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, texture);
        int at = GLES20.glGetAttribLocation(program, "at");
        GLES20.glEnableVertexAttribArray(at);
        corners.position(0);
        GLES20.glVertexAttribPointer(at, 2, GLES20.GL_FLOAT, false, 0, corners);
        GLES20.glUniformMatrix4fv(GLES20.glGetUniformLocation(program, "m"), 1, false, matrix, 0);
        // The matrix makes it upright in the device; the display may stand another way.
        double a = Math.toRadians(way);
        GLES20.glUniform2f(GLES20.glGetUniformLocation(program, "turn"), (float) Math.cos(a), (float) Math.sin(a));
        GLES20.glUniform1f(GLES20.glGetUniformLocation(program, "side"), side);
        GLES20.glDrawArrays(GLES20.GL_TRIANGLE_STRIP, 0, 4);
    }

    private ByteBuffer copied;

    private void copy() {
        float scale = Math.min(1, (float) longest / Math.max(outW, outH));
        int w = Math.max(1, Math.round(outW * scale)), h = Math.max(1, Math.round(outH * scale));
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, copyTexture);
        GLES20.glTexImage2D(GLES20.GL_TEXTURE_2D, 0, GLES20.GL_RGBA, w, h, 0, GLES20.GL_RGBA, GLES20.GL_UNSIGNED_BYTE, null);
        GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, copyFrame);
        GLES20.glFramebufferTexture2D(GLES20.GL_FRAMEBUFFER, GLES20.GL_COLOR_ATTACHMENT0, GLES20.GL_TEXTURE_2D, copyTexture, 0);
        quad(w, h, -1);
        if (copied == null || copied.capacity() < w * h * 4) copied = ByteBuffer.allocateDirect(w * h * 4);
        GLES20.glReadPixels(0, 0, w, h, GLES20.GL_RGBA, GLES20.GL_UNSIGNED_BYTE, copied);
        GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, 0);
        Host.frameCopy(copied, w, h);
    }
}
