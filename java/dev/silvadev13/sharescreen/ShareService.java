// SPDX-License-Identifier: GPL-3.0-only
package dev.silvadev13.sharescreen;

import android.app.Activity;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.content.res.Configuration;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.media.projection.MediaProjection;
import android.media.projection.MediaProjectionManager;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.util.DisplayMetrics;
import android.view.Display;
import android.view.Surface;

/** Mantém a captura viva enquanto outros apps estão na frente. */
public class ShareService extends Service {
    private static final String STOP = "stop";

    private MediaProjection projection;
    private VirtualDisplay mirror;
    private WifiManager.WifiLock wifi;
    private WifiManager.MulticastLock multicast;

    private native void start(int fps, int lines, String name);
    private static native void stop();
    private static native void rotated();

    @Override
    public int onStartCommand(Intent intent, int flags, int id) {
        if (intent == null || STOP.equals(intent.getAction()) || projection != null) {
            if (projection == null || intent != null && STOP.equals(intent.getAction()))
                stopSelf();
            return START_NOT_STICKY;
        }
        if (Build.VERSION.SDK_INT >= 29)
            startForeground(1, notification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION);
        else
            startForeground(1, notification());
        projection = getSystemService(MediaProjectionManager.class)
                .getMediaProjection(Activity.RESULT_OK, intent.<Intent>getParcelableExtra("data"));
        if (projection == null) {
            stopSelf();
            return START_NOT_STICKY;
        }
        projection.registerCallback(new MediaProjection.Callback() {
            @Override
            public void onStop() { // pelo próprio Android
                stopSelf();
            }
        }, new Handler(Looper.getMainLooper()));

        wifi = AppActivity.keepWifiAwake(this, WifiManager.WIFI_MODE_FULL_HIGH_PERF);
        multicast = getApplicationContext().getSystemService(WifiManager.class).createMulticastLock("sharescreen");
        multicast.acquire(); // para ouvir quem procura na rede
        start(intent.getIntExtra("fps", 0), intent.getIntExtra("lines", 0), Build.MODEL);
        return START_NOT_STICKY;
    }

    private Notification notification() {
        getSystemService(NotificationManager.class).createNotificationChannel(new NotificationChannel(
                "share", "Transmitindo a tela", NotificationManager.IMPORTANCE_LOW));
        PendingIntent stop = PendingIntent.getService(this, 0,
                new Intent(this, ShareService.class).setAction(STOP), PendingIntent.FLAG_IMMUTABLE);
        PendingIntent open = PendingIntent.getActivity(this, 0,
                new Intent(this, AppActivity.class).setFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP),
                PendingIntent.FLAG_IMMUTABLE);
        return new Notification.Builder(this, "share")
                // o vapk não compila a classe R
                .setSmallIcon(getResources().getIdentifier("ic_share", "drawable", getPackageName()))
                .setContentTitle("Transmitindo a tela")
                .setContentIntent(open)
                .setOngoing(true)
                .addAction(new Notification.Action.Builder(null, "Parar", stop).build())
                .build();
    }

    // chamados pelo C, na thread que transmite

    /** Largura, altura, dpi e Hz da tela, como ela está agora. */
    int[] screen() {
        Display d = getSystemService(DisplayManager.class).getDisplay(Display.DEFAULT_DISPLAY);
        DisplayMetrics m = new DisplayMetrics();
        d.getRealMetrics(m);
        return new int[] { m.widthPixels, m.heightPixels, m.densityDpi, Math.round(d.getRefreshRate()) };
    }

    /** O Android 14 só deixa criar um espelho por permissão: depois ele muda de tamanho. */
    void attach(Surface surface, int width, int height, int dpi) {
        if (mirror == null) {
            mirror = projection.createVirtualDisplay("sharescreen", width, height, dpi,
                    DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR, surface, null,
                    new Handler(Looper.getMainLooper()));
        } else {
            mirror.resize(width, height, dpi);
            mirror.setSurface(surface);
        }
    }

    void detach() {
        if (mirror != null)
            mirror.setSurface(null);
    }

    @Override
    public void onConfigurationChanged(Configuration c) {
        super.onConfigurationChanged(c);
        rotated();
    }

    @Override
    public void onDestroy() {
        stop(); // espera a thread do C terminar
        if (mirror != null)
            mirror.release();
        if (projection != null)
            projection.stop();
        if (wifi != null)
            wifi.release();
        if (multicast != null)
            multicast.release();
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
