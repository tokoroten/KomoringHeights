#!/bin/bash
# Build the KH fork. Usage: tsume-tools/build.sh win|linux [name]
#   win   : llvm-mingw clang++ (C:/tsume-data/toolchains), output build/win-<name>/kh-tsume.exe
#   linux : docker image kh-build:jammy (g++ 11), output build/linux-<name>/kh-tsume
# Runs at low priority (Windows: BELOW_NORMAL via the caller; Linux: nice + --cpus 4).
# Never run the upstream "make clean" without OBJDIR: its default OBJDIR is "..".
set -eu
PLAT=${1:?win|linux}
NAME=${2:-dev}
ROOT=${KH_ROOT:-$(cd "$(dirname "$0")/.." && pwd)}
JOBS=${JOBS:-4}
case "$PLAT" in
  win)
    OUT="$ROOT/build/win-$NAME"
    mkdir -p "$OUT"
    export PATH="/c/tsume-data/toolchains/llvm-mingw-20261117/llvm-mingw-20261117-ucrt-x86_64/bin:$PATH"
    cd "$ROOT/source"
    mingw32-make -j"$JOBS" normal COMPILER=clang++ TARGET_CPU=AVX2 YANEURAOU_EDITION=USER_ENGINE \
      OBJDIR="../build/win-$NAME/obj" TARGET="../build/win-$NAME/kh-tsume.exe" ${EXTRA:-} > "$OUT/build.log" 2>&1 \
      || { tail -40 "$OUT/build.log"; exit 1; }
    ls -l "$OUT/kh-tsume.exe"
    ;;
  linux)
    OUT="$ROOT/build/linux-$NAME"
    mkdir -p "$OUT"
    MSYS_NO_PATHCONV=1 docker run --rm --cpus 4 -v "$(cygpath -w "$ROOT"):/src" -w /src/source kh-build:jammy \
      nice -n 10 make -j"$JOBS" normal COMPILER=g++ TARGET_CPU=AVX2 YANEURAOU_EDITION=USER_ENGINE \
      OBJDIR="../build/linux-$NAME/obj" TARGET="../build/linux-$NAME/kh-tsume" ${EXTRA:-} > "$OUT/build.log" 2>&1 \
      || { tail -40 "$OUT/build.log"; exit 1; }
    ls -l "$OUT/kh-tsume"
    ;;
esac
