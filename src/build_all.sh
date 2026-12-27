#!/usr/bin/env bash
# Builds every platform and refreshes bin/, share/ and SHA256SUMS of the repo.
#
#   ANDROID_NDK=/path/to/android-ndk-r28c ./build_all.sh PIPER1_GPL_DIR
#
# PIPER1_GPL_DIR: checkout of github.com/OHF-Voice/piper1-gpl at the commit in README.
set -euo pipefail

PIPER="${1:?usage: build_all.sh PIPER1_GPL_DIR}"
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/.." && pwd)"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
TARGETS="x86_64 aarch64 android-aarch64 android-armv7l android-x86_64 windows-x86_64"

"$HERE/build.sh" "$PIPER" data "$OUT/data"
for t in $TARGETS; do
  echo ">>> $t"
  "$HERE/build.sh" "$PIPER" "$t" "$OUT/$t" > "$OUT/$t.log" 2>&1 || { tail -30 "$OUT/$t.log"; exit 1; }
done

rm -rf "$REPO/bin" "$REPO/share/espeak-ng-data"
mkdir -p "$REPO/bin" "$REPO/share"
cp -r "$OUT/data/share/espeak-ng-data" "$REPO/share/"
for t in $TARGETS; do
  mkdir -p "$REPO/bin/$t"
  for f in "$OUT/$t"/*; do
    gzip -9 -n -c "$f" > "$REPO/bin/$t/$(basename "$f").gz"
  done
done

cd "$REPO"
{
  find bin -type f -name '*.gz' -print0 | LC_ALL=C sort -z | xargs -0 sha256sum
  find share -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum
} > SHA256SUMS
echo "files: $(wc -l < SHA256SUMS)"
