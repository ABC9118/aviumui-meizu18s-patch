package com.avium.fod;

import android.accessibilityservice.AccessibilityService;
import android.app.KeyguardManager;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.view.accessibility.AccessibilityEvent;

public class FodA11y extends AccessibilityService {

    private WindowManager wm;
    private KeyguardManager km;
    private RingView circle;
    private WindowManager.LayoutParams lp;
    private boolean attached = false;

    private volatile boolean armed = true;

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
        h.postDelayed(tick, 100);
    }

    private int getInt(String key, int def) {
        try {
            return Settings.System.getInt(getContentResolver(), key, def);
        } catch (Throwable t) {
            return def;
        }
    }

    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            try {
                update();
            } catch (Throwable ignored) {
            }
            h.postDelayed(this, 100);
        }
    };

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
        int cx = getInt("fod_x", 540);
        int cy = getInt("fod_y", 1864);
        int size = getInt("fod_size", 190);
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
        int cx = getInt("fod_x", 540);
        int cy = getInt("fod_y", 1864);
        int size = getInt("fod_size", 190);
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
