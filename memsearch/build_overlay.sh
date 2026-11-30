#!/bin/bash
# Bangun library native (libmemsearch.so) -> universal/lib/<abi>/ dan kompilasi Java -> out/dex/classes.dex
# Setiap tahap yang gagal menulis ringkasan error ke anotasi GitHub Actions (::error).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
M="$ROOT/memsearch"; OUT="$M/out"
rm -rf "$OUT"; mkdir -p "$OUT"

run() {  # run <judul> <perintah...>
  local title="$1"; shift
  local log="$OUT/step.log"
  if "$@" > "$log" 2>&1; then cat "$log"; return 0; fi
  cat "$log"
  local msg
  msg="$( { grep -E 'error|Error|undefined|cannot' "$log" | head -n 10; echo '---'; tail -n 6 "$log"; } | cut -c1-300 | awk '{printf "%s%%0A", $0}')"
  echo "::error title=${title}::${msg}"
  exit 1
}

NDK="${ANDROID_NDK_LATEST_HOME:-${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-}}}"
SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}"
echo "NDK=$NDK"; echo "SDK=$SDK"
[ -n "$NDK" ] && [ -n "$SDK" ] || { echo "Set ANDROID_NDK_HOME dan ANDROID_HOME"; exit 1; }

built=0
for abi in arm64-v8a armeabi-v7a x86_64 x86; do
  [ -d "$ROOT/universal/lib/$abi" ] || continue
  echo "=== native: $abi ==="
  run "cmake configure $abi" cmake -S "$M/jni" -B "$OUT/$abi" \
    -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI="$abi" -DANDROID_PLATFORM=android-21 -DANDROID_STL=c++_static \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_SHARED_LINKER_FLAGS="-Wl,-z,max-page-size=16384"
  run "kompilasi native $abi" cmake --build "$OUT/$abi" -j
  cp "$OUT/$abi/libmemsearch.so" "$ROOT/universal/lib/$abi/"
  built=$((built+1))
done
[ "$built" -gt 0 ] || { echo "universal/lib tidak punya ABI yang dikenal"; ls "$ROOT/universal/lib" || true; exit 1; }

BT="$(ls -d "$SDK"/build-tools/* | sort -V | tail -1)"
AJ="$(ls -d "$SDK"/platforms/android-* | grep -E 'android-[0-9]+$' | sort -V | tail -1)/android.jar"
echo "build-tools: $BT"; echo "android.jar: $AJ"

echo "=== java ==="
mkdir -p "$OUT/stubs" "$OUT/classes" "$OUT/dex"
run "javac stub" javac -encoding UTF-8 --release 8 -cp "$AJ" -d "$OUT/stubs" $(find "$M/stubs" -name '*.java')
run "javac memsearch" javac -encoding UTF-8 --release 8 -cp "$AJ:$OUT/stubs" -d "$OUT/classes" $(find "$M/java" -name '*.java')
echo "=== d8 ==="
run "d8" "$BT/d8" --release --min-api 21 --lib "$AJ" --classpath "$OUT/stubs" \
  --output "$OUT/dex" $(find "$OUT/classes" -name '*.class')
ls -l "$OUT/dex"
