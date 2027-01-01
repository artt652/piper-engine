#!/usr/bin/env bash
# Builds libpiper (piper1-gpl, espeak-ng linked in) and piper_cli for one platform.
#
#   ./build.sh PIPER1_GPL_DIR TARGET OUT_DIR
#
# TARGET: data | x86_64 | aarch64 | android-aarch64 | android-armv7l |
#         android-x86_64 | windows-x86_64
#   data  host build, only to produce share/espeak-ng-data (platform independent)
#
# Needs cmake >= 3.26, git, curl, unzip, patchelf, llvm-strip (or $STRIP);
# zig for Linux/Windows targets (pip install ziglang: python3 -m ziglang);
# ANDROID_NDK for android-* targets.
set -euo pipefail

PIPER="$(cd "${1:?usage: build.sh PIPER1_GPL_DIR TARGET OUT_DIR}" && pwd)"
TARGET="${2:?}"
OUT="${3:?}"
HERE="$(cd "$(dirname "$0")" && pwd)"
CACHE="${CACHE:-$HERE/../.cache}"
ORT=1.22.0
API=24
ZIG="${ZIG:-python3 -m ziglang}"
GLIBC=2.27

mkdir -p "$CACHE" "$OUT"
OUT="$(cd "$OUT" && pwd)"

fetch() {
  local name="$1" url="$2" sha="$3"
  if [ ! -f "$CACHE/$name" ] || ! echo "$sha  $CACHE/$name" | sha256sum -c --status; then
    curl -fsSL -o "$CACHE/$name.part" "$url"
    echo "$sha  $CACHE/$name.part" | sha256sum -c --status || { echo "sha256 mismatch: $name" >&2; exit 1; }
    mv "$CACHE/$name.part" "$CACHE/$name"
  fi
}

R="https://github.com/microsoft/onnxruntime/releases/download/v$ORT"
ort_tgz() {
  fetch "onnxruntime-$1-$ORT.tgz" "$R/onnxruntime-$1-$ORT.tgz" "$2"
  tar -xzf "$CACHE/onnxruntime-$1-$ORT.tgz" -C "$work"
  ORT_DIR="$work/onnxruntime-$1-$ORT"
}
ort_android() {
  fetch "onnxruntime-android-$ORT.aar" \
    "https://repo1.maven.org/maven2/com/microsoft/onnxruntime/onnxruntime-android/$ORT/onnxruntime-android-$ORT.aar" \
    04a4617a9c797cf49225595e45b5546081cb34c86ac817581141577d3b7dbfe2
  ORT_DIR="$work/onnxruntime-android-$1"
  mkdir -p "$ORT_DIR/include" "$ORT_DIR/lib"
  unzip -q -o "$CACHE/onnxruntime-android-$ORT.aar" "headers/*" "jni/$1/libonnxruntime.so" -d "$work/aar"
  cp "$work/aar/headers/"*.h "$ORT_DIR/include/"
  cp "$work/aar/jni/$1/libonnxruntime.so" "$ORT_DIR/lib/"
}

# Fixed path: espeak-ng bakes its install path into the library (reproducible builds).
work=/tmp/piper-engine-build
rm -rf "$work"
mkdir -p "$work"
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/src"
cp -r "$PIPER/libpiper" "$work/src/libpiper"
cp "$PIPER/setup.py" "$work/src/"
rm -rf "$work/src/libpiper/build" "$work/src/libpiper/inst" "$work/src/libpiper/lib"
for p in "$HERE"/patches/*.patch "$HERE/libpiper-cross.patch"; do
  patch -s -p1 --no-backup-if-mismatch -d "$work/src" < "$p"
done
MAP="-ffile-prefix-map=$work=/build"

zig_toolchain() {
  local sys="$1" proc="$2" triple="$3" tc="$work/tc"
  mkdir -p "$tc"
  for t in cc c++; do
    printf '#!/bin/sh\nexec %s %s -target %s %s "$@"\n' "$ZIG" "$t" "$triple" "$MAP" > "$tc/$t"
  done
  for t in ar ranlib; do printf '#!/bin/sh\nexec %s %s "$@"\n' "$ZIG" "$t" > "$tc/$t"; done
  chmod +x "$tc"/*
  cat > "$tc/toolchain.cmake" <<EOF
set(CMAKE_SYSTEM_NAME $sys)
set(CMAKE_SYSTEM_PROCESSOR $proc)
set(CMAKE_C_COMPILER $tc/cc)
set(CMAKE_CXX_COMPILER $tc/c++)
set(CMAKE_AR $tc/ar CACHE FILEPATH "")
set(CMAKE_RANLIB $tc/ranlib CACHE FILEPATH "")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
EOF
  CMAKE_TC=(-DCMAKE_TOOLCHAIN_FILE="$tc/toolchain.cmake")
  CXX=("$tc/c++")
}

CMAKE_TC=()
case "$TARGET" in
  data)            ort_tgz linux-x64 8344d55f93d5bc5021ce342db50f62079daf39aaafb5d311a451846228be49b3 ;;
  x86_64)          ort_tgz linux-x64 8344d55f93d5bc5021ce342db50f62079daf39aaafb5d311a451846228be49b3
                   zig_toolchain Linux x86_64 "x86_64-linux-gnu.$GLIBC" ;;
  aarch64)         ort_tgz linux-aarch64 bb76395092d150b52c7092dc6b8f2fe4d80f0f3bf0416d2f269193e347e24702
                   zig_toolchain Linux aarch64 "aarch64-linux-gnu.$GLIBC" ;;
  windows-x86_64)  fetch "onnxruntime-win-x64-$ORT.zip" "$R/onnxruntime-win-x64-$ORT.zip" \
                     174c616efc0271194488642a72f1a514e01487da4dfe84c49296d66e40ebe0da
                   unzip -q -o "$CACHE/onnxruntime-win-x64-$ORT.zip" -d "$work"
                   ORT_DIR="$work/onnxruntime-win-x64-$ORT"
                   zig_toolchain Windows AMD64 x86_64-windows-gnu ;;
  android-*)
    NDK="${ANDROID_NDK:?set ANDROID_NDK}"
    case "$TARGET" in
      android-aarch64) ABI=arm64-v8a;   TRIPLE=aarch64-linux-android ;;
      android-armv7l)  ABI=armeabi-v7a; TRIPLE=armv7a-linux-androideabi ;;
      android-x86_64)  ABI=x86_64;      TRIPLE=x86_64-linux-android ;;
      *) echo "unknown target $TARGET" >&2; exit 1 ;;
    esac
    ort_android "$ABI"
    CMAKE_TC=(-DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake"
              -DANDROID_ABI="$ABI" -DANDROID_PLATFORM="android-$API" -DANDROID_STL=c++_static -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=BOTH -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=BOTH
              -DCMAKE_C_FLAGS_INIT="$MAP" -DCMAKE_CXX_FLAGS_INIT="$MAP"
              "-DCMAKE_SHARED_LINKER_FLAGS=-Wl,-z,max-page-size=16384 -static-libstdc++")
    CXX=("$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/clang++" "--target=$TRIPLE$API" $MAP) ;;
  *) echo "unknown target $TARGET" >&2; exit 1 ;;
esac

B="$work/src/libpiper/build"
I="$work/inst"
cmake -S "$work/src/libpiper" -B "$B" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$I" \
  -DONNXRUNTIME_DIR="$ORT_DIR" -DCLANG_FORMAT=/usr/bin/false "${CMAKE_TC[@]}" > "$work/cmake.log" 2>&1 \
  || { tail -40 "$work/cmake.log"; exit 1; }
cmake --build "$B" --target piper -j"$(nproc)" > "$work/build.log" 2>&1 || { tail -40 "$work/build.log"; exit 1; }

case "$TARGET" in
  android-*) STRIP="${STRIP:-$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip}" ;;
  *)         STRIP="${STRIP:-llvm-strip}" ;;
esac
if [ "$TARGET" = data ]; then
  cmake --build "$B" --target espeak_ng_external -j"$(nproc)" > /dev/null
  rm -rf "$OUT/share/espeak-ng-data"
  mkdir -p "$OUT/share"
  cp -r "$B/espeak_ng-install/share/espeak-ng-data" "$OUT/share/"
  exit 0
fi

INC="$work/src/libpiper/include"
case "$TARGET" in
  windows-*)
    DLL="$(find "$B" -name 'libpiper.dll' -o -name 'piper.dll' | head -1)"
    IMP="$(find "$B" -name 'libpiper.dll.a' -o -name 'piper.lib' -o -name 'libpiper.a' | head -1)"
    "${CXX[@]}" -O2 -std=c++17 -municode -I"$INC" "$HERE/piper_cli.cpp" "$IMP" -o "$OUT/piper_cli.exe"
    cp "$DLL" "$ORT_DIR/lib/onnxruntime.dll" "$OUT/"
    rm -f "$OUT/"*.pdb
    "$STRIP" "$OUT/piper_cli.exe" "$OUT/$(basename "$DLL")" ;;
  *)
    cp "$B/libpiper.so" "$OUT/"
    case "$TARGET" in
      android-*) cp "$ORT_DIR/lib/libonnxruntime.so" "$OUT/" ;;
      *)         cp "$ORT_DIR/lib/libonnxruntime.so.$ORT" "$OUT/libonnxruntime.so.1" ;;
    esac
    extra=()
    case "$TARGET" in android-*) extra=(-Wl,-z,max-page-size=16384 -static-libstdc++) ;; esac
    "${CXX[@]}" -O2 -std=c++17 -I"$INC" "$HERE/piper_cli.cpp" -L"$OUT" -lpiper \
      '-Wl,-rpath,$ORIGIN' "${extra[@]}" -o "$OUT/piper_cli"
    patchelf --set-rpath '$ORIGIN' "$OUT/libpiper.so"
    "$STRIP" "$OUT/piper_cli" "$OUT/libpiper.so" ;;
esac
ls -la "$OUT"
