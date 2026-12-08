#!/system/bin/sh
# Magisk late_start service: 兜底启用静态 RRO
MODDIR=${0%/*}

until [ "$(getprop sys.boot_completed)" = "1" ]; do
  sleep 3
done

sleep 5
cmd overlay enable-exclusive --user 0 com.avium.meizu18s.brightness 2>/dev/null
