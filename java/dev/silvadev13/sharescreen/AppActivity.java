// SPDX-License-Identifier: GPL-3.0-only
package dev.silvadev13.sharescreen;

import android.Manifest;
import android.app.Activity;
import android.app.NativeActivity;
import android.content.Context;
import android.content.Intent;
import android.media.projection.MediaProjectionConfig;
import android.media.projection.MediaProjectionManager;
import android.net.wifi.WifiManager;
import android.os.Build;

/** A interface é toda em C; isto só pede ao Android o que o NDK não alcança. */
public class AppActivity extends NativeActivity {
    static {
        System.loadLibrary("sharescreen");
    }

    private static final int ASK_SCREEN = 1;
    private int fps, lines;

    // chamados pelo C, em outra thread

    void share(int fps, int lines) {
        runOnUiThread(() -> {
            this.fps = fps;
            this.lines = lines;
            if (Build.VERSION.SDK_INT >= 33) // só para a notificação com o botão Parar
                requestPermissions(new String[] { Manifest.permission.POST_NOTIFICATIONS }, 0);
            else
                askScreen();
        });
    }

    void stopSharing() {
        stopService(new Intent(this, ShareService.class));
    }

    void play(String target, String code) {
        startActivity(new Intent(this, PlayerActivity.class).putExtra("target", target).putExtra("code", code));
    }

    @Override
    public void onRequestPermissionsResult(int request, String[] names, int[] results) {
        askScreen(); // com ou sem a notificação
    }

    private void askScreen() {
        MediaProjectionManager m = getSystemService(MediaProjectionManager.class);
        startActivityForResult(Build.VERSION.SDK_INT >= 34
                ? m.createScreenCaptureIntent(MediaProjectionConfig.createConfigForDefaultDisplay())
                : m.createScreenCaptureIntent(), ASK_SCREEN);
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == ASK_SCREEN && result == Activity.RESULT_OK && data != null)
            startForegroundService(new Intent(this, ShareService.class).putExtra("data", data)
                    .putExtra("fps", fps).putExtra("lines", lines));
    }

    /** Sem isto o Wi-Fi cochila entre os quadros e atrasa dezenas de milissegundos. */
    static WifiManager.WifiLock keepWifiAwake(Context c, int mode) {
        WifiManager w = c.getApplicationContext().getSystemService(WifiManager.class);
        WifiManager.WifiLock lock = w.createWifiLock(mode, "sharescreen");
        lock.acquire();
        return lock;
    }
}
