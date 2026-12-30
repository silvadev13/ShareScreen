// SPDX-License-Identifier: GPL-3.0-only
package dev.silvadev13.sharescreen;

import android.app.Activity;
import android.content.pm.ActivityInfo;
import android.graphics.Color;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Bundle;
import android.util.DisplayMetrics;
import android.view.Display;
import android.view.Gravity;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.TextView;

/** A tela do outro aparelho, em tela cheia. O decodificador desenha direto na Surface. */
public class PlayerActivity extends Activity implements SurfaceHolder.Callback {
    private SurfaceView video;
    private TextView stats;
    private WifiManager.WifiLock wifi;
    private int width, height;

    private native void start(android.view.Surface surface, String target, String code, int width, int height);
    private static native void stop();

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        WindowManager.LayoutParams p = getWindow().getAttributes();
        p.flags |= WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON;
        if (Build.VERSION.SDK_INT >= 28)
            p.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        p.preferredDisplayModeId = fastestMode();
        getWindow().setAttributes(p);

        FrameLayout root = new FrameLayout(this) {
            @Override
            protected void onMeasure(int w, int h) { // o vídeo inteiro, sem distorcer
                int maxW = View.MeasureSpec.getSize(w), maxH = View.MeasureSpec.getSize(h);
                if (width > 0) {
                    float k = Math.min((float) maxW / width, (float) maxH / height);
                    video.getLayoutParams().width = Math.round(width * k);
                    video.getLayoutParams().height = Math.round(height * k);
                }
                super.onMeasure(w, h);
            }
        };
        root.setBackgroundColor(Color.BLACK);
        video = new SurfaceView(this);
        video.getHolder().addCallback(this);
        root.addView(video, new FrameLayout.LayoutParams(-1, -1, Gravity.CENTER));

        int pad = Math.round(12 * getResources().getDisplayMetrics().density);
        stats = new TextView(this);
        stats.setTextColor(Color.WHITE);
        stats.setBackgroundColor(0x99000000);
        stats.setPadding(pad, pad / 2, pad, pad / 2);
        stats.setText("Conectando…");
        root.addView(stats, new FrameLayout.LayoutParams(-2, -2, Gravity.TOP | Gravity.CENTER_HORIZONTAL));
        root.setOnClickListener(v ->
                stats.setVisibility(stats.getVisibility() == View.VISIBLE ? View.GONE : View.VISIBLE));
        root.setContentDescription("Mostrar ou esconder o atraso");
        root.setFocusable(true); // o OK do controle da TV
        root.setDefaultFocusHighlightEnabled(false);
        setContentView(root);
        root.requestFocus();
        wifi = AppActivity.keepWifiAwake(this, Build.VERSION.SDK_INT >= 29
                ? WifiManager.WIFI_MODE_FULL_LOW_LATENCY : WifiManager.WIFI_MODE_FULL_HIGH_PERF);
    }

    private int fastestMode() {
        Display d = getWindowManager().getDefaultDisplay();
        Display.Mode now = d.getMode(), best = now;
        for (Display.Mode m : d.getSupportedModes())
            if (m.getPhysicalWidth() == now.getPhysicalWidth() && m.getPhysicalHeight() == now.getPhysicalHeight()
                    && m.getRefreshRate() > best.getRefreshRate() + 1) // de 59,94 para 60 a TV só piscaria
                best = m;
        return best.getModeId();
    }

    @Override
    public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (focused)
            getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                    | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                    | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
    }

    @Override
    public void surfaceCreated(SurfaceHolder h) {
        DisplayMetrics m = new DisplayMetrics();
        getWindowManager().getDefaultDisplay().getRealMetrics(m);
        boolean tv = MainActivity.isTv(this); // a única que não gira: ver video_fit()
        start(h.getSurface(), getIntent().getStringExtra("target"), getIntent().getStringExtra("code"),
                tv ? m.widthPixels : Math.min(m.widthPixels, m.heightPixels),
                tv ? m.heightPixels : Math.max(m.widthPixels, m.heightPixels));
    }

    @Override
    public void surfaceChanged(SurfaceHolder h, int format, int w, int ht) {
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder h) {
        stop(); // a Surface morre ao voltar daqui
    }

    @Override
    protected void onStop() {
        super.onStop();
        finish(); // não gasta rede nem bateria fora da tela
    }

    @Override
    protected void onDestroy() {
        wifi.release();
        super.onDestroy();
    }

    // chamados pelo C, na thread que recebe

    void onSize(int w, int h) {
        runOnUiThread(() -> {
            width = w;
            height = h;
            if (!MainActivity.isTv(this))
                setRequestedOrientation(w > h ? ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
                        : ActivityInfo.SCREEN_ORIENTATION_SENSOR_PORTRAIT);
            video.requestLayout();
        });
    }

    void onStats(String text) {
        runOnUiThread(() -> stats.setText(text));
    }

    void onEnd() {
        runOnUiThread(this::finish);
    }
}
