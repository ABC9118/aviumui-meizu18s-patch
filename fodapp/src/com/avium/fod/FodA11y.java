package com.avium.fod;

import android.accessibilityservice.AccessibilityService;
import android.app.KeyguardManager;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.res.Configuration;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.util.Log;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.view.accessibility.AccessibilityEvent;

import java.util.concurrent.TimeUnit;

public class FodA11y extends AccessibilityService {

    private static final String TAG = "AviumFod";

    /** 设置里的 fod_x / fod_y / fod_size 都以这块屏的 1080p 为基准，实际使用时按宽度等比缩放 */
    private static final int BASE_WIDTH = 1080;
    private static final int BASE_DENSITY = 480;

    private static final long TICK_MS = 100;
    /** 启动或分辨率切换后，等系统稳定一下再检查 */
    private static final long SETTLE_MS = 800;
    /** 失败后的单次重试间隔 */
    private static final long RETRY_MS = 20000;

    private WindowManager wm;
    private KeyguardManager km;
    private RingView circle;
    private WindowManager.LayoutParams lp;
    private boolean attached = false;

    private volatile boolean armed = true;

    /** 已经确认生效的密度，避免重复执行 wm density */
    private volatile int appliedDensity = -1;

    private BroadcastReceiver screenReceiver;
    private final Handler h = new Handler(Looper.getMainLooper());

    @Override
    protected void onServiceConnected() {
        super.onServiceConnected();
        wm = (WindowManager) getSystemService(Context.WINDOW_SERVICE);
        km = (KeyguardManager) getSystemService(Context.KEYGUARD_SERVICE);

        screenReceiver = new BroadcastReceiver() {
            @Override
            public void onReceive(Context context, Intent intent) {
                String a = intent == null ? "" : intent.getAction();
                if (Intent.ACTION_USER_PRESENT.equals(a)) {
                    armed = false;
                    detach();
                } else if (Intent.ACTION_SCREEN_OFF.equals(a)) {
                    armed = true;
                    detach();
                }
                try {
                    update();
                } catch (Throwable ignored) {
                }
            }
        };
        IntentFilter f = new IntentFilter();
        f.addAction(Intent.ACTION_USER_PRESENT);
        f.addAction(Intent.ACTION_SCREEN_ON);
        f.addAction(Intent.ACTION_SCREEN_OFF);
        try {
            registerReceiver(screenReceiver, f, Context.RECEIVER_NOT_EXPORTED);
        } catch (Throwable ignored) {
        }

        h.removeCallbacksAndMessages(null);
        h.postDelayed(tick, TICK_MS);
        // 开机 / 服务启动时自检一次
        scheduleCheck(0);
    }

    /** 分辨率（屏幕尺寸）变化时系统会回调这里，就在这里检查一次 */
    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        scheduleCheck(SETTLE_MS);
        try {
            update();
        } catch (Throwable ignored) {
        }
    }

    private void scheduleCheck(long delay) {
        h.removeCallbacks(check);
        h.postDelayed(check, delay);
    }

    private final Runnable check = new Runnable() {
        @Override
        public void run() {
            boolean ok = false;
            try {
                ok = syncDensity();
            } catch (Throwable t) {
                Log.w(TAG, "density check failed", t);
            }
            if (!ok) {
                // 没成功（例如 root 还没授权）只重试一次
                h.removeCallbacks(this);
                h.postDelayed(this, RETRY_MS);
            }
        }
    };

    private int getInt(String key, int def) {
        try {
            return Settings.System.getInt(getContentResolver(), key, def);
        } catch (Throwable t) {
            return def;
        }
    }

    private int screenWidth() {
        try {
            int w = getResources().getDisplayMetrics().widthPixels;
            return w > 0 ? w : BASE_WIDTH;
        } catch (Throwable t) {
            return BASE_WIDTH;
        }
    }

    private float uiScale() {
        return screenWidth() / (float) BASE_WIDTH;
    }

    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            try {
                update();
            } catch (Throwable ignored) {
            }
            h.postDelayed(this, TICK_MS);
        }
    };

    // ---------- 分辨率联动：密度 ----------

    private static boolean densityOk(int forced, int target) {
        if (target == BASE_DENSITY) {
            return forced == -1 || forced == BASE_DENSITY;
        }
        return forced == target;
    }

    private int forcedDensity() {
        try {
            return Settings.Secure.getInt(getContentResolver(), "display_density_forced", -1);
        } catch (Throwable t) {
            return -1;
        }
    }

    /** 返回 true 表示当前分辨率对应的密度已经正确（或不需要改） */
    private boolean syncDensity() {
        if (getInt("fod_density_guard", 1) == 0) {
            return true;
        }
        int w = screenWidth();
        int target = Math.round(BASE_DENSITY * (float) w / BASE_WIDTH);
        if (target == appliedDensity) {
            return true;
        }
        if (densityOk(forcedDensity(), target)) {
            appliedDensity = target;
            return true;
        }
        String cmd = target == BASE_DENSITY ? "wm density reset" : "wm density " + target;
        runRoot(cmd);
        if (densityOk(forcedDensity(), target)) {
            appliedDensity = target;
            Log.i(TAG, "density -> " + target + " (width=" + w + ")");
            return true;
        }
        Log.w(TAG, "density set failed target=" + target + " forced=" + forcedDensity());
        return false;
    }

    private boolean runRoot(String cmd) {
        Process p = null;
        try {
            p = Runtime.getRuntime().exec(new String[]{"/system/bin/sh", "-c", "su -c '" + cmd + "'"});
            boolean done = p.waitFor(10, TimeUnit.SECONDS);
            int rc = done ? p.exitValue() : -1;
            if (!done) {
                try {
                    p.destroy();
                } catch (Throwable ignored) {
                }
            }
            return rc == 0;
        } catch (Throwable t) {
            Log.w(TAG, "root exec failed: " + cmd, t);
            return false;
        } finally {
            if (p != null) {
                try {
                    p.getInputStream().close();
                    p.getErrorStream().close();
                } catch (Throwable ignored) {
                }
            }
        }
    }

    // ---------- 亮圈 ----------

    private void update() {
        boolean force = getInt("fod_force", 0) == 1;

        boolean locked = false;
        if (km != null) {
            boolean secure = false;
            try {
                secure = km.isDeviceSecure();
            } catch (Throwable ignored) {
            }
            boolean deviceLocked = true;
            try {
                deviceLocked = km.isDeviceLocked();
            } catch (Throwable ignored) {
            }
            locked = km.isKeyguardLocked() && (secure ? deviceLocked : true);
        }

        boolean want = force || (armed && locked);
        if (!want && attached) {
            detach();
        }
        if (want && !attached) {
            attach();
        }
        if (!attached) {
            return;
        }
        float s = uiScale();
        int cx = Math.round(getInt("fod_x", 540) * s);
        int cy = Math.round(getInt("fod_y", 1864) * s);
        int size = Math.round(getInt("fod_size", 190) * s);
        int permille = getInt("fod_brightness_permille", 0);
        float b = permille <= 0
                ? WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE
                : Math.min(1.0f, permille / 255.0f);

        boolean moved = lp.x != cx - size / 2 || lp.y != cy - size / 2
                || lp.width != size || lp.height != size;
        boolean bl = lp.screenBrightness != b;
        if (moved || bl) {
            lp.width = size;
            lp.height = size;
            lp.x = cx - size / 2;
            lp.y = cy - size / 2;
            lp.screenBrightness = b;
            try {
                wm.updateViewLayout(circle, lp);
            } catch (Throwable ignored) {
            }
        }
    }

    private void attach() {
        float s = uiScale();
        int cx = Math.round(getInt("fod_x", 540) * s);
        int cy = Math.round(getInt("fod_y", 1864) * s);
        int size = Math.round(getInt("fod_size", 190) * s);
        int permille = getInt("fod_brightness_permille", 0);

        if (circle == null) {
            circle = new RingView(this);
            lp = new WindowManager.LayoutParams(
                    size, size,
                    WindowManager.LayoutParams.TYPE_ACCESSIBILITY_OVERLAY,
                    WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                            | WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE
                            | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                            | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS,
                    PixelFormat.TRANSLUCENT);
            lp.gravity = Gravity.TOP | Gravity.START;
            lp.alpha = 1.0f;
        }
        lp.width = size;
        lp.height = size;
        lp.x = cx - size / 2;
        lp.y = cy - size / 2;
        lp.screenBrightness = permille <= 0
                ? WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE
                : Math.min(1.0f, permille / 255.0f);
        try {
            wm.addView(circle, lp);
            attached = true;
        } catch (Throwable t) {
            attached = false;
        }
    }

    private void detach() {
        try {
            wm.removeViewImmediate(circle);
        } catch (Throwable ignored) {
        }
        attached = false;
    }

    @Override
    public void onAccessibilityEvent(AccessibilityEvent event) {
        try {
            update();
        } catch (Throwable ignored) {
        }
    }

    @Override
    public void onInterrupt() {
    }

    @Override
    public void onDestroy() {
        detach();
        try {
            if (screenReceiver != null) {
                unregisterReceiver(screenReceiver);
            }
        } catch (Throwable ignored) {
        }
        h.removeCallbacksAndMessages(null);
        super.onDestroy();
    }

    /** 单个大圆环，内部全透明 */
    static class RingView extends View {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);

        RingView(Context c) {
            super(c);
            setLayerType(LAYER_TYPE_HARDWARE, null);
            paint.setStyle(Paint.Style.STROKE);
        }

        @Override
        protected void onDraw(Canvas canvas) {
            float c = getWidth() / 2f;
            float r = Math.min(getWidth(), getHeight()) / 2f;

            paint.setColor(0x40FFFFFF);
            paint.setStrokeWidth(r * 0.18f);
            canvas.drawCircle(c, c, r * 0.84f, paint);

            paint.setColor(0xFFF2F6FD);
            paint.setStrokeWidth(r * 0.075f);
            canvas.drawCircle(c, c, r * 0.84f, paint);
        }
    }
}
