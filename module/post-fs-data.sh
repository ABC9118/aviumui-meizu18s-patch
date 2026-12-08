#!/system/bin/sh
# 在 PackageManager 扫描静态 RRO 之前，把 overlay APK 绑定挂载进 /system/product/overlay
MODDIR=${0%/*}
APKDIR="$MODDIR/system/product/overlay"
STAGE=/data/adb/avium_brightness/stage
REAL=/data/adb/avium_brightness/real
TARGET=/system/product/overlay

[ -d "$APKDIR" ] || exit 0
[ -d "$TARGET" ] || exit 0

is_mounted() {
  awk -v t="$1" '$2==t {found=1} END {exit !found}' /proc/mounts
}

mkdir -p "$STAGE" "$REAL"

# 先把原始目录映射到一个稳定路径，之后才能从里面复制原始 APK
is_mounted "$REAL" || mount --bind "$TARGET" "$REAL" 2>/dev/null

rm -f "$STAGE"/*.apk 2>/dev/null
cp -f "$REAL"/*.apk "$STAGE"/ 2>/dev/null
cp -f "$APKDIR"/*.apk "$STAGE"/ 2>/dev/null
chmod 0644 "$STAGE"/*.apk 2>/dev/null
chcon u:object_r:system_file:s0 "$STAGE" 2>/dev/null
chcon u:object_r:system_file:s0 "$STAGE"/*.apk 2>/dev/null

is_mounted "$TARGET" && umount "$TARGET" 2>/dev/null
mount --bind "$STAGE" "$TARGET" 2>/dev/null

exit 0
