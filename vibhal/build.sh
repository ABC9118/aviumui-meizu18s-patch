#!/usr/bin/env bash
set -eux

AH="${1:-$ANDROID_HOME}"
NDK="$AH/ndk/27.0.12077973"
AIDL="$AH/build-tools/35.0.0/aidl"
SRC=aidl_src

BASE="https://android.googlesource.com/platform/hardware/interfaces/+/refs/heads/main/vibrator/aidl/aidl_api/android.hardware.vibrator/2/android/hardware/vibrator"
mkdir -p "$SRC/android/hardware/vibrator"
for f in IVibrator Effect EffectStrength CompositeEffect CompositePrimitive PrimitivePwle ActivePwle Braking BrakingPwle IVibratorCallback; do
    curl -sSL "$BASE/$f.aidl?format=TEXT" | base64 -d > "$SRC/android/hardware/vibrator/$f.aidl"
done

mkdir -p gen
for f in "$SRC"/android/hardware/vibrator/*.aidl; do
    "$AIDL" --lang=ndk --structured --stability=vintf -I "$SRC" -h gen -o gen "$f"
done

BM=$(find "$NDK" -name binder_manager.h 2>/dev/null | head -1)
echo "binder_manager.h -> ${BM:-NOT_FOUND}"
EXTRA=""
if [ -n "$BM" ]; then
    EXTRA="-I$(dirname "$(dirname "$BM")")"
fi
echo "EXTRA=$EXTRA"

CXX="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android33-clang++"
"$CXX" -std=c++17 -O2 -fPIE -pie -DNDEBUG -static-libstdc++ $EXTRA \
    -I gen -I "$SRC" \
    vibhal/main.cpp $(find gen -name '*.cpp') \
    -lbinder_ndk -llog -o vibhal-arm64

echo "=== result ==="
file vibhal-arm64
"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf" -d vibhal-arm64 | head -20
