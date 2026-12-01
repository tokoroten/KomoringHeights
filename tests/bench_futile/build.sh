#!/bin/bash
# Build the two engines of the benchmark: the upstream base (merge-base, no FutileInterposition option) and this
# branch. macOS (Apple clang) and Linux (clang++ or g++). Usage:
#   tests/bench_futile/build.sh [out-dir]          # default out-dir: tests/bench_futile/bin
# Environment: BASE_COMMIT (default f1627f48), COMPILER (default clang++), TARGET_CPU (default: OTHER on arm64,
# AVX2 on x86_64), JOBS (default: number of CPUs).
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=$(mkdir -p "${1:-$ROOT/tests/bench_futile/bin}" && cd "${1:-$ROOT/tests/bench_futile/bin}" && pwd)
BASE_COMMIT=${BASE_COMMIT:-f1627f48}
COMPILER=${COMPILER:-clang++}
case "$(uname -m)" in
  arm64|aarch64) TARGET_CPU=${TARGET_CPU:-OTHER} ;;
  *) TARGET_CPU=${TARGET_CPU:-AVX2} ;;
esac
JOBS=${JOBS:-$( (sysctl -n hw.ncpu 2>/dev/null || nproc) )}

build() {  # <source root> <name>
  local src=$1 name=$2
  # OBJDIR は必ず指定する（Makefile の既定の OBJDIR は ".." で、make clean がソースの外を消す）
  make -C "$src/source" -j"$JOBS" normal COMPILER="$COMPILER" TARGET_CPU="$TARGET_CPU" YANEURAOU_EDITION=USER_ENGINE \
    OBJDIR="$OUT/obj-$name" TARGET="$OUT/kh-$name" > "$OUT/build-$name.log" 2>&1 \
    || { tail -40 "$OUT/build-$name.log"; exit 1; }
  echo "built $OUT/kh-$name"
}

# この枝（FutileInterposition=None / AllDrops / Classical）
build "$ROOT" new
# 比べる元（upstream の merge-base）。一時的な worktree で作り、終わったら消す
BASE_DIR=$(mktemp -d)
git -C "$ROOT" worktree add --detach "$BASE_DIR/src" "$BASE_COMMIT" > /dev/null
build "$BASE_DIR/src" base
git -C "$ROOT" worktree remove --force "$BASE_DIR/src"
rmdir "$BASE_DIR" 2>/dev/null || true

for b in "$OUT/kh-new" "$OUT/kh-base"; do
  (shasum -a 256 "$b" 2>/dev/null || sha256sum "$b")
done
