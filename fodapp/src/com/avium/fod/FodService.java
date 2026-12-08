package com.avium.fod;

import android.app.KeyguardManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.Service;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.graphics.RadialGradient;
import android.graphics.Shader;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.provider.Settings;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;

public class FodService extends Service {

    private static final String CHANNEL = "fod";

    private WindowManager wm;
    private KeyguardManager km;
    private PowerManager pm;
    private CircleView circle;
    private WindowManager.LayoutParams lp;
    private boolean attached = false;
    private final Handler h = new Handler(Looper.getMainLooper());

    @Override
    public void onCreate() {
        super.onCreate();
        wm = (WindowManager) getSystemService(Context.WINDOW_SERVICE);
        km = (KeyguardManager) getSystemService(Context.KEYGUARD_SERVICE);
        pm = (PowerManager) getSystemService(Context.POWER_SERVICE);
        try {
            startForeground(1, buildNotification());
        } catch (Throwable ignored) {
        }
        h.postDelayed(tick, 400);
    }

    private int getInt(String key, int def) {
        try {
            return Settings.System.getInt(getContentResolver(), key, def);
        } catch (Throwable t) {
            return def;
        }
    }

    private Notification buildNotification() {
        NotificationManager nm = (NotificationManager) getSystemService(Context.NOTIFICATION_SERVICE);
        NotificationChannel ch = new NotificationChannel(CHANNEL, "FOD", NotificationManager.IMPORTANCE_MIN);
        ch.setShowBadge(false);
        ch.setSound(null, null);
        nm.createNotificationChannel(ch);
        return new Notification.Builder(this, CHANNEL)
                .setSmallIcon(android.R.drawable.ic_lock_idle_lock)
                .setContentTitle("屏下指纹指示灯")
                .setContentText("运行中")
                .setOngoing(true)
                .build();
    }

    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            try {
                update();
            } catch (Throwable ignored) {
            }
            h.postDelayed(this, 800);
        }
    };

    private void update() {
        boolean force = getInt("fod_force", 0) == 1;
        boolean screenOff = pm != null && !pm.isInteractive();
        boolean locked = km != null && km.isKeyguardLocked();
        boolean want = force || (screenOff && locked);

        if (want && !attached) {
            attach();
        } else if (!want && attached) {
            detach();
        }
        if (attached) {
            int cx = getInt("fod_x", 540);
            int cy = getInt("fod_y", 1864);
            int size = getInt("fod_size", 190);
            if (lp.x != cx - size / 2 || lp.y != cy - size / 2
                    || lp.width != size || lp.height != size) {
                lp.x = cx - size / 2;
                lp.y = cy - size / 2;
                lp.width = size;
                lp.height = size;
                try {
                    wm.updateViewLayout(circle, lp);
                } catch (Throwable ignored) {
                }
            }
            int permille = getInt("fod_brightness_permille", 255);
            float b = permille <= 0 ? WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE : Math.min(1.0f, permille / 255.0f);
            if (lp.screenBrightness != b) {
                lp.screenBrightness = b;
                try {
                    wm.updateViewLayout(circle, lp);
                } catch (Throwable ignored) {
                }
            }
        }
    }

    private void attach() {
        int cx = getInt("fod_x", 540);
        int cy = getInt("fod_y", 1864);
        int size = getInt("fod_size", 190);
        int permille = getInt("fod_brightness_permille", 255);

        if (circle == null) {
            circle = new CircleView(this);
            lp = new WindowManager.LayoutParams(
                    size, size,
                    WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY,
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
    public int onStartCommand(Intent intent, int flags, int startId) {
        return START_STICKY;
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    @Override
    public void onDestroy() {
        detach();
        h.removeCallbacksAndMessages(null);
        super.onDestroy();
    }

    static class CircleView extends View {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);

        CircleView(Context c) {
            super(c);
            setLayerType(LAYER_TYPE_HARDWARE, null);
        }

        @Override
        protected void onSizeChanged(int w, int hh, int ow, int oh) {
            float r = Math.min(w, hh) / 2f;
            paint.setShader(new RadialGradient(w / 2f, hh / 2f, r,
                    new int[]{0xFFFFFFFF, 0xFFFFFFFF, 0x99FFFFFF, 0x00FFFFFF},
                    new float[]{0f, 0.70f, 0.88f, 1f},
                    Shader.TileMode.CLAMP));
        }

        @Override
        protected void onDraw(Canvas canvas) {
            canvas.drawCircle(getWidth() / 2f, getHeight() / 2f,
                    Math.min(getWidth(), getHeight()) / 2f, paint);
        }
    }
}
