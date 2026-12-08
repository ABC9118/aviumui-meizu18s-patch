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

# NDK does not ship libbinder_ndk headers; pull them from AOSP (official source)
BINDER_BASE="https://android.googlesource.com/platform/frameworks/native/+/refs/heads/main/libs/binder/ndk/include/android"
mkdir -p binder_inc/android
curl -sSL "$BINDER_BASE/?format=JSON" > binder_list.json || true
head -c 300 binder_list.json || true
echo
LIST=$(tr '}' '\n' < binder_list.json | grep -o '"name"[[:space:]]*:[[:space:]]*"[^"]*\.h"' | sed -E 's/.*"([^"]*)"$/\1/' | sort -u)
echo "LIST=$LIST"
for h in $LIST; do
    curl -fsSL "$BINDER_BASE/$h?format=TEXT" 2>/dev/null | base64 -d > "binder_inc/android/$h" || echo "SKIP $h"
done
wc -c binder_inc/android/*.h

CXX="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android33-clang++"
"$CXX" -std=c++17 -O2 -fPIE -pie -DNDEBUG -static-libstdc++ \
    -Ibinder_inc \
    -I gen -I "$SRC" \
    vibhal/main.cpp $(find gen -name '*.cpp') \
    -lbinder_ndk -llog -o vibhal-arm64

echo "=== result ==="
file vibhal-arm64
"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf" -d vibhal-arm64 | head -20
