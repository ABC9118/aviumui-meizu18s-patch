#!/usr/bin/env bash
set -eux

AH="${1:-$ANDROID_HOME}"
NDK="$AH/ndk/27.0.12077973"
AIDL="$AH/build-tools/35.0.0/aidl"
SRC=aidl_src

# fetch TEXT-wrapped file from googlesource, base64-decode, fail if empty
fetch_b64() {
    url="$1"; out="$2"
    for i in 1 2 3 4 5 6; do
        if curl -fsSL --retry 3 --retry-delay 2 "$url" | base64 -d > "$out" && [ -s "$out" ]; then
            return 0
        fi
        echo "retry $i: $url" >&2
        sleep 3
    done
    echo "FETCH FAILED: $url" >&2
    exit 1
}

BASE="https://android.googlesource.com/platform/hardware/interfaces/+/refs/heads/main/vibrator/aidl/aidl_api/android.hardware.vibrator/2/android/hardware/vibrator"
mkdir -p "$SRC/android/hardware/vibrator"
for f in IVibrator Effect EffectStrength CompositeEffect CompositePrimitive PrimitivePwle ActivePwle Braking BrakingPwle IVibratorCallback; do
    fetch_b64 "$BASE/$f.aidl?format=TEXT" "$SRC/android/hardware/vibrator/$f.aidl"
done

mkdir -p gen
for f in "$SRC"/android/hardware/vibrator/*.aidl; do
    "$AIDL" --lang=ndk --structured --stability=vintf -I "$SRC" -h gen -o gen "$f"
done

# NDK does not ship libbinder_ndk headers; pull them from AOSP (official source)
NB="https://android.googlesource.com/platform/frameworks/native/+/refs/heads/main/libs/binder/ndk"
mkdir -p binder_inc/android
fetch_headers() {
    dir="$1"; shift
    for h in "$@"; do
        fetch_b64 "$NB/$dir/android/$h?format=TEXT" "binder_inc/android/$h"
    done
}
fetch_headers include_ndk binder_ibinder.h binder_parcel.h binder_status.h persistable_bundle.h
fetch_headers include_platform binder_manager.h binder_process.h binder_parcel_platform.h binder_ibinder_platform.h binder_stability.h binder_shell.h binder_rpc.h binder_libbinder.h
fetch_headers include_cpp binder_auto_utils.h binder_enums.h binder_interface_utils.h binder_parcel_utils.h binder_parcelable_utils.h binder_to_string.h persistable_bundle_aidl.h binder_internal_logging.h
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
