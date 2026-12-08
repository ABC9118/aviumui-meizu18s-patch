package com.avium.fod;

import android.accessibilityservice.AccessibilityService;
import android.app.KeyguardManager;
import android.content.Context;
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
    private RippleView circle;
    private WindowManager.LayoutParams lp;
    private boolean attached = false;
    private final Handler h = new Handler(Looper.getMainLooper());

    @Override
    protected void onServiceConnected() {
        super.onServiceConnected();
        wm = (WindowManager) getSystemService(Context.WINDOW_SERVICE);
        km = (KeyguardManager) getSystemService(Context.KEYGUARD_SERVICE);
        h.removeCallbacksAndMessages(null);
        h.postDelayed(tick, 300);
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
            h.postDelayed(this, 700);
        }
    };

    private void update() {
        boolean force = getInt("fod_force", 0) == 1;
        boolean locked = km != null && km.isKeyguardLocked();
        boolean want = force || locked;

        if (want && !attached) {
            attach();
        } else if (!want && attached) {
            detach();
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
            circle = new RippleView(this);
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
            wm.removeView(circle);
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
        h.removeCallbacksAndMessages(null);
        super.onDestroy();
    }

    /** 水波样式：三层同心圆 + 中心亮点 */
    static class RippleView extends View {
        private final Paint stroke = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);

        RippleView(Context c) {
            super(c);
            setLayerType(LAYER_TYPE_HARDWARE, null);
            stroke.setStyle(Paint.Style.STROKE);
            fill.setStyle(Paint.Style.FILL);
        }

        @Override
        protected void onDraw(Canvas canvas) {
            float c = getWidth() / 2f;
            float r = Math.min(getWidth(), getHeight()) / 2f;

            stroke.setStrokeWidth(r * 0.055f);
            stroke.setColor(0xFFE9EFF8);
            canvas.drawCircle(c, c, r * 0.86f, stroke);

            stroke.setStrokeWidth(r * 0.045f);
            stroke.setColor(0xE6E9EFF8);
            canvas.drawCircle(c, c, r * 0.63f, stroke);

            stroke.setStrokeWidth(r * 0.038f);
            stroke.setColor(0xB3E9EFF8);
            canvas.drawCircle(c, c, r * 0.43f, stroke);

            fill.setColor(0xFFE9EFF8);
            canvas.drawCircle(c, c, r * 0.14f, fill);
        }
    }
}
