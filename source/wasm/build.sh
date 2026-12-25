#!/bin/bash
# TSUME fork: builds the WebAssembly engine inside the emscripten/emsdk:7.0.5 image (README.md; no network needed).
# Output: build-wasm/kh-tsume-<digest>.js and .wasm. <digest> is the first 16 hex digits of the sha256 of the .js and the
# .wasm put together. The same sources give the same bytes.
set -euo pipefail
cd "$(dirname "$0")/.."
export OUT=../build-wasm
export OBJ=$OUT/obj
rm -rf "$OUT"
mkdir -p "$OBJ"
SRC="types.cpp bitboard.cpp misc.cpp movegen.cpp position.cpp usi.cpp usi_option.cpp thread.cpp tt.cpp movepick.cpp
timeman.cpp book/book.cpp book/apery_book.cpp extra/bitop.cpp extra/long_effect.cpp extra/sfen_packer.cpp
extra/super_sort.cpp mate/mate.cpp mate/mate1ply_without_effect.cpp mate/mate1ply_with_effect.cpp mate/mate_solver.cpp
eval/evaluate_bona_piece.cpp eval/evaluate.cpp eval/evaluate_io.cpp eval/evaluate_mir_inv_tools.cpp
eval/material/evaluate_material.cpp testcmd/unit_test.cpp testcmd/mate_test_cmd.cpp testcmd/normal_test_cmd.cpp
testcmd/benchmark.cpp engine/user-engine/initial_estimation.cpp engine/user-engine/komoring_heights.cpp
engine/user-engine/user-search.cpp wasm/tsume_wasm.cpp"
export SIMD="-msimd128 -msse4.2"
export FLAGS="-std=c++17 -O3 -DNDEBUG -fno-exceptions -fno-rtti -fno-threadsafe-statics -D_LINUX -DNO_EXCEPTIONS
-DUSER_ENGINE -DTARGET_CPU=\"WASM\" -DUSE_MAKEFILE -DTSUME_SINGLE_THREAD -DUSE_SSE42 -DIS_64BIT
-D_mm_popcnt_u64=__builtin_popcountll -D_mm_popcnt_u32=__builtin_popcount -w"
compile() { em++ $FLAGS $SIMD -c "$1" -o "$OBJ/${1//\//_}.o"; }
export -f compile
printf '%s\n' $SRC | xargs -P "${JOBS:-2}" -I{} bash -c 'compile {}'
OBJS=""
for f in $SRC; do OBJS="$OBJS $OBJ/${f//\//_}.o"; done
em++ -O3 $SIMD $OBJS -o "$OUT/kh.js" -sMODULARIZE=1 -sEXPORT_NAME=KhTsume -sENVIRONMENT=worker,node \
  -sEXPORTED_RUNTIME_METHODS=ccall -sSTACK_SIZE=64MB -sINITIAL_MEMORY=128MB -sALLOW_MEMORY_GROWTH=1 \
  -sMAXIMUM_MEMORY=512MB --extern-post-js wasm/worker.js
DIGEST=$(cat "$OUT/kh.js" "$OUT/kh.wasm" | sha256sum | cut -c1-16)
mv "$OUT/kh.js" "$OUT/kh-tsume-$DIGEST.js"
mv "$OUT/kh.wasm" "$OUT/kh-tsume-$DIGEST.wasm"
rm -rf "$OBJ"
sha256sum "$OUT"/kh-tsume-*
