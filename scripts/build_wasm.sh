#!/usr/bin/env bash
# Build the in-browser repair module and copy it into viewer/wasm/.
# Requires Emscripten 7.0.4 (the version CI pins) on PATH, usually via:
#   source /path/to/emsdk/emsdk_env.sh

set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"

if ! command -v emcmake >/dev/null 2>&1; then
  echo "emcmake is not on PATH. Install Emscripten 7.0.4 and source emsdk_env.sh." >&2
  exit 1
fi

build_dir=${MESHREADY_WASM_BUILD:-"$root/build-wasm"}
emcmake cmake -S "$root" -B "$build_dir" -DMESHREADY_WASM=ON -DCMAKE_BUILD_TYPE=Release
cmake --build "$build_dir" --parallel --target meshready_wasm

js="$build_dir/wasm/meshready.js"
wasm="$build_dir/wasm/meshready.wasm"
if [[ ! -f "$js" || ! -f "$wasm" ]]; then
  echo "expected $js and $wasm" >&2
  find "$build_dir" -name 'meshready.*' -print >&2 || true
  exit 1
fi

mkdir -p "$root/viewer/wasm"
cp "$js" "$wasm" "$root/viewer/wasm/"
echo "Copied viewer/wasm/meshready.js and viewer/wasm/meshready.wasm"
