#!/bin/bash
# Run the upstream unit tests (source/engine/user-engine/tests) of a worktree.
# Usage: tsume-tools/test-upstream.sh <worktree root> win|linux <log>
#   win   : llvm-mingw clang++ (libc++)
#   linux : docker kh-build:jammy g++ (libstdc++)
# OBJDIR must keep 4 directory levels below the root, as upstream's default does: the Makefile writes
# objects to $(OBJDIR)/../../../<file>.o, so a shallow OBJDIR puts objects outside the tree.
set -eu
ROOT=${1:?root}; PLAT=${2:?win|linux}; LOG=${3:?log}
case "$PLAT" in
  win)
    export PATH="/c/tsume-data/toolchains/llvm-mingw-20261117/llvm-mingw-20261117-ucrt-x86_64/bin:$PATH"
    cd "$ROOT/source/engine/user-engine/tests"
    nice -n 10 mingw32-make -j4 kh-test COMPILER=clang++ OBJDIR=../../../../test_obj_win/source/engine/user-engine/tests > "$LOG" 2>&1
    ./kh-test.exe >> "$LOG" 2>&1
    rm -f kh-test.exe
    ;;
  linux)
    MSYS_NO_PATHCONV=1 docker run --rm --cpus 4 -v "$(cygpath -w "$ROOT"):/src" -w /src kh-build:jammy \
      sh -c 'CXX=g++ nice -n 10 source/engine/user-engine/tests/run-test' > "$LOG" 2>&1
    rm -f "$ROOT/source/engine/user-engine/tests/kh-test"
    ;;
esac
grep -E "PASSED|FAILED" "$LOG" | tail -5
