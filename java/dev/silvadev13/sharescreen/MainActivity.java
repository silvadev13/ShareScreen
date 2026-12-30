// SPDX-License-Identifier: GPL-3.0-only
package dev.silvadev13.sharescreen;

import android.app.Activity;
import android.app.UiModeManager;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.os.Bundle;

/** Escolhe a interface: o VulkUI precisa de Vulkan, que quase nenhuma Fire TV tem, e de toque. */
public class MainActivity extends Activity {
    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        boolean vulkan = getPackageManager().hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_VERSION);
        startActivity(new Intent(this, isTv(this) || !vulkan ? TvActivity.class : AppActivity.class));
        finish();
    }

    static boolean isTv(Context c) {
        return c.getSystemService(UiModeManager.class).getCurrentModeType() == Configuration.UI_MODE_TYPE_TELEVISION;
    }
}
