package dev.zrowui.host;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Matrix;
import android.graphics.SurfaceTexture;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.Size;
import android.view.Gravity;
import android.view.Surface;
import android.view.TextureView;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.ImageButton;
import android.widget.LinearLayout;
import android.widget.TextView;

/** The camera, a line of words and a way out. Ends with the text of the first QR code it can read. */
public final class HostScanner extends Activity implements TextureView.SurfaceTextureListener, HostCamera.Ear {
    private TextureView picture;
    private HandlerThread thread;
    private HostCamera camera;
    private Size size = new Size(1, 1);
    private int turn;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().setStatusBarColor(Color.TRANSPARENT);
        getWindow().setNavigationBarColor(Color.TRANSPARENT);
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
        float d = getResources().getDisplayMetrics().density;
        FrameLayout all = new FrameLayout(this);
        all.setBackgroundColor(Color.BLACK);
        picture = new TextureView(this);
        picture.setSurfaceTextureListener(this);
        all.addView(picture);
        LinearLayout top = new LinearLayout(this);
        top.setGravity(Gravity.CENTER_VERTICAL);
        top.setBackgroundColor(0x99000000);
        ImageButton close = new ImageButton(this);
        close.setImageResource(android.R.drawable.ic_menu_close_clear_cancel);
        close.setBackgroundColor(Color.TRANSPARENT);
        close.setContentDescription(getText(android.R.string.cancel));
        close.setOnClickListener(v -> finish());
        top.addView(close, new LinearLayout.LayoutParams(Math.round(56 * d), Math.round(56 * d)));
        TextView words = new TextView(this);
        words.setText(getIntent().getStringExtra("title"));
        words.setTextColor(Color.WHITE);
        words.setTextSize(17);
        top.addView(words, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        top.setOnApplyWindowInsetsListener((v, i) -> { v.setPadding(i.getSystemWindowInsetLeft(), i.getSystemWindowInsetTop(), Math.round(16 * d), 0); return i; });
        all.addView(top, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.TOP));
        setContentView(all);
    }

    @Override
    protected void onResume() {
        super.onResume();
        thread = new HandlerThread("zrowui.scan");
        thread.start();
        camera = new HostCamera(new Handler(thread.getLooper()), this);
        camera.wantsCodes = camera.anySide = true;
        if (picture.isAvailable()) open();
    }

    @Override
    protected void onPause() {
        HostCamera c = camera;
        new Handler(thread.getLooper()).post(c::close);
        thread.quitSafely();
        super.onPause();
    }

    private void open() { HostCamera c = camera; new Handler(thread.getLooper()).post(() -> c.open(false)); }

    @Override
    public Surface surface(Size s, int turned, boolean front) {
        SurfaceTexture t = picture.getSurfaceTexture();
        if (t == null || isFinishing()) return null;
        t.setDefaultBufferSize(s.getWidth(), s.getHeight());
        runOnUiThread(() -> { size = s; turn = turned; fill(); });
        return new Surface(t);
    }

    @Override public void runs() {}
    @Override public void ends(String why) { finish(); }
    @Override public void code(String s) { setResult(RESULT_OK, new Intent().putExtra("code", s)); finish(); }

    /** The picture of the camera covers the view and stands upright, however the device is held. */
    private void fill() {
        int turned = getWindowManager().getDefaultDisplay().getRotation() * 90;
        float w = picture.getWidth(), h = picture.getHeight();
        boolean across = (turn - turned + 360) % 180 == 90;
        float pw = across ? size.getHeight() : size.getWidth(), ph = across ? size.getWidth() : size.getHeight();
        float scale = Math.max(w / pw, h / ph);
        Matrix m = new Matrix();
        // The view has already put the picture into itself as if the device were held upright.
        m.setRotate(-turned, w / 2, h / 2);
        if (turned % 180 == 90) m.postScale(ph * scale / h, pw * scale / w, w / 2, h / 2);
        else m.postScale(pw * scale / w, ph * scale / h, w / 2, h / 2);
        picture.setTransform(m);
    }

    @Override public void onSurfaceTextureAvailable(SurfaceTexture t, int w, int h) { if (thread != null) open(); }
    @Override public void onSurfaceTextureSizeChanged(SurfaceTexture t, int w, int h) { fill(); }
    @Override public boolean onSurfaceTextureDestroyed(SurfaceTexture t) { return true; }
    @Override public void onSurfaceTextureUpdated(SurfaceTexture t) {}
}
