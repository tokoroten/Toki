#!/bin/bash
# WebAssembly build of toki-batch with Emscripten (em++ on the PATH, tried with 7.0.5): build/wasm/toki.js and toki.wasm.
# Usage: [TOKI_ENGINE_ID=..] [JOBS=8] src/tsume/build-wasm.sh [OUTDIR]
# Without a local Emscripten, from the root of the repository:
#   docker run --rm -v "$PWD:/src" -w /src emscripten/emsdk:7.0.5 bash src/tsume/build-wasm.sh
set -eu
cd "$(dirname "$0")/../.."
OUT=${1:-build/wasm}
mkdir -p "$OUT/obj"
FLAGS="-std=c++20 -include cstdlib -O3 -DNDEBUG -fwasm-exceptions -msimd128"
ID=${TOKI_ENGINE_ID:-$(git describe --always --dirty 2>/dev/null || echo unknown)}
compile() { em++ $FLAGS "${@:2}" -c "$1" -o "$OUT/obj/$(basename "$1" .cpp).o"; }
export -f compile; export FLAGS OUT ID
rm -f "$OUT"/obj/*.o
ls src/*.cpp src/tsume/*.cpp | grep -v -E '/(usi|batch)\.cpp$' | xargs -P "${JOBS:-8}" -I{} bash -c '
    case {} in src/tsume/wasm.cpp) compile {} "-DTOKI_ENGINE_ID=\"$ID\"";; *) compile {};; esac'
# The stack is that of the native program. Long mates recurse deeply. It must
# come first in memory: an overflow then ends in a trap, where it would
# otherwise run into the static data and could spoil an answer unseen.
# Whoever links the objects anew needs these flags, too.
em++ -O3 -fwasm-exceptions -msimd128 -Wl,--stack-first "$OUT"/obj/*.o -o "$OUT/toki.js" -sMODULARIZE=1 -sEXPORT_NAME=Toki \
    -sENVIRONMENT=worker,node -sEXPORTED_RUNTIME_METHODS=ccall,HEAPU8 -sSTACK_SIZE=32MB -sINITIAL_MEMORY=64MB \
    -sALLOW_MEMORY_GROWTH=1 -sMAXIMUM_MEMORY=512MB
ls -l "$OUT"/toki.*
