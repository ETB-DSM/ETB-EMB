#!/usr/bin/env bash
# Native build on the Pi. Install dependencies separately; never runs apt or sudo.
set -euo pipefail
ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
if [[ $(uname -m) != aarch64 || $(getconf LONG_BIT) != 64 ]]; then
    echo 'This ONNX package needs an ARM64 Linux userland (not a 32-bit OS).' >&2
    exit 1
fi
command -v g++ >/dev/null
command -v pkg-config >/dev/null
pkg-config --exists opencv4 libcurl
WORK=$(mktemp -d "$ROOT/.build.XXXXXXXX")
trap 'rm -rf -- "$WORK"' EXIT
read -r -a DEPS <<< "$(pkg-config --cflags opencv4 libcurl)"
CXX=(g++ -std=c++17 -O2 -Wall -Wextra -Werror -pthread
     -I"$ROOT/source/src" -isystem "$ROOT/source/vendor"
     -isystem "$ROOT/source/vendor/onnxruntime/include" "${DEPS[@]}")
"${CXX[@]}" -c "$ROOT/source/src/ocr.cpp" -o "$WORK/ocr.o"
LINK=(-lopencv_imgproc -lopencv_core -lcurl -ljpeg "$ROOT/lib/libonnxruntime.so.1"
      -Wl,-rpath,'$ORIGIN/native-lib')
"${CXX[@]}" "$ROOT/source/src/main.cpp" "$WORK/ocr.o" -o "$WORK/aicane" "${LINK[@]}"
"${CXX[@]}" "$ROOT/source/tests/hwtest.cpp" "$WORK/ocr.o" -o "$WORK/hwtest" "${LINK[@]}"
"${CXX[@]}" "$ROOT/source/tests/selftest.cpp" -o "$WORK/selftest"
"${CXX[@]}" "$ROOT/source/tests/runtime_test.cpp" -o "$WORK/runtime_test"
"$WORK/selftest"
"$WORK/runtime_test" "$WORK/config-test.json"
# Only ONNX uses a bundled library after a native rebuild. System OpenCV/curl/
# libstdc++ versions must not be shadowed by the old Ubuntu bundle.
mkdir -p "$ROOT/native-lib"
cp -- "$ROOT/lib/libonnxruntime.so.1" "$ROOT/native-lib/libonnxruntime.so.1"
for name in aicane hwtest selftest runtime_test; do
    chmod +x "$WORK/$name"
    mv -- "$WORK/$name" "$ROOT/$name"
done
echo 'Build and logic tests passed. config.json was preserved. Run hardware tests next.'
