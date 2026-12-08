#!/system/bin/sh
# 在 PackageManager 扫描静态 RRO 之前，把 overlay APK 合并挂载进 /system/product/overlay
# 注：本内核 overlayfs 不可用（mount -t overlay 返回 EINVAL），故采用“全量拷贝 + bind mount”
MODDIR=${0%/*}
SRC_APK="$MODDIR/system/product/overlay/AviumBrightnessOverlay.apk"
STAGE=/data/adb/avium_brightness/stage
REAL=/data/adb/avium_brightness/real
TARGET=/system/product/overlay

is_mounted() { awk -v t="$1" '$2==t {found=1} END {exit !found}' /proc/mounts; }

[ -f "$SRC_APK" ] || exit 0
[ -d "$TARGET" ] || exit 0

mkdir -p "$STAGE" "$REAL"

# 先把原始目录映射到稳定路径，之后才能从里面复制未被覆盖的内容
is_mounted "$REAL" || mount --bind "$TARGET" "$REAL" 2>/dev/null

rm -rf "$STAGE"/* 2>/dev/null
cp -a "$REAL"/. "$STAGE"/ 2>/dev/null
cp -f "$SRC_APK" "$STAGE"/AviumBrightnessOverlay.apk
find "$STAGE" -name '*.apk' -exec chmod 0644 {} + 2>/dev/null
chcon -R u:object_r:system_file:s0 "$STAGE" 2>/dev/null

is_mounted "$TARGET" && umount "$TARGET" 2>/dev/null
mount --bind "$STAGE" "$TARGET" 2>/dev/null

exit 0
