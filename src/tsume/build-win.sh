#!/bin/bash
# Build with llvm-mingw when CMake is not available. Usage: src/tsume/build-win.sh NAME [extra compiler flags]
# Output: build/NAME/toki.exe and build/NAME/toki-batch.exe. "-UNDEBUG" as an extra flag turns the assertions on.
set -eu
NAME=${1:?name}; shift
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
export PATH="${LLVM_MINGW:?the bin folder of llvm-mingw}:$PATH"
cd "$ROOT"
OUT="build/$NAME"
mkdir -p "$OUT/obj"
ID=${TOKI_ENGINE_ID:-$(git describe --always --dirty --abbrev=8)}
# board.hpp uses std::abs without <cstdlib>, which libc++ does not forgive.
FLAGS="-std=c++20 -include cstdlib -O3 -DNDEBUG -mavx2 -mbmi2 -Wall -Wextra $*"
rm -f "$OUT"/*.exe "$OUT"/obj/*.o
compile() { clang++ $FLAGS "${@:2}" -c "$1" -o "$OUT/obj/$(basename "$1" .cpp).o"; }
export -f compile; export FLAGS OUT ID
ls src/*.cpp src/tsume/*.cpp | grep -v tsume/wasm.cpp | xargs -P "${JOBS:-6}" -I{} bash -c '
    case {} in src/usi.cpp) compile {} -DTOKI_CP932;;
               src/tsume/batch.cpp) compile {} "-DTOKI_ENGINE_ID=\"$ID\"";; *) compile {};; esac'
CORE=$(ls "$OUT"/obj/*.o | grep -v -E '/(usi|batch|session|tree|escapes|flaws|route|idle|check_depth)\.o$')
LINK="-static -Wl,--stack,33554432"
clang++ $LINK -o "$OUT/toki.exe" "$OUT/obj/usi.o" $CORE
clang++ $LINK -o "$OUT/toki-batch.exe" "$OUT/obj/batch.o" "$OUT/obj/session.o" "$OUT/obj/tree.o" "$OUT/obj/escapes.o" "$OUT/obj/flaws.o" "$OUT/obj/route.o" "$OUT/obj/idle.o" "$OUT/obj/check_depth.o" $CORE
# The failures of the search on purpose, see tests/tsume/faults.cpp.
clang++ $FLAGS -DTOKI_FAULTS -c src/dfpn.cpp -o "$OUT/obj/faulty_dfpn.o"
clang++ $FLAGS $LINK -DTOKI_FAULTS tests/tsume/faults.cpp -o "$OUT/faults.exe" "$OUT/obj/faulty_dfpn.o" \
    $(ls "$OUT"/obj/*.o | grep -v -E '/(usi|batch|dfpn|faulty_dfpn)\.o$')
ls -l "$OUT"/*.exe
