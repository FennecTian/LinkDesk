package org.linkdesk.app;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;

/** Qt 引擎初始化失败时，用 Activity 的主线程显示原因；关闭后退出此次启动。 */
public final class StartupError {
    private StartupError() {}

    public static boolean show(Context context, String message) {
        if (!(context instanceof Activity)) return false;
        Activity activity = (Activity) context;
        activity.runOnUiThread(() -> {
            if (activity.isFinishing() || activity.isDestroyed()) return;
            new AlertDialog.Builder(activity).setTitle(activity.getApplicationInfo().loadLabel(activity.getPackageManager()))
                    .setMessage(message).setPositiveButton(android.R.string.ok, null)
                    .setOnDismissListener(dialog -> activity.finish()).show();
        });
        return true;
    }
}
