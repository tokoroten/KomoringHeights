#!/bin/bash
# PGO build of the fork with g++ in docker (Makefile profgen -> training -> profuse), 2026-11-30.
# Usage (inside kh-build:jammy, /src = fork, /data = dir with train.jsonl): pgo-linux.sh <name>
set -eu
NAME=${1:-pgo}
O=../build/linux-$NAME
cd /src/source
ARGS="COMPILER=g++ TARGET_CPU=AVX2 YANEURAOU_EDITION=USER_ENGINE OBJDIR=$O/obj TARGET=$O/kh-tsume"
rm -rf "$O"; mkdir -p "$O"
nice -n 10 make -j4 profgen $ARGS > "$O/profgen.log" 2>&1
nice -n 10 "$O/kh-tsume" "tsume-batch hash=1024 nodes=20000000 in=/data/train.jsonl out=/data/train_out.jsonl" , quit > "$O/train.log" 2>&1
echo "gcda files: $(find "$O/obj" -name '*.gcda' | wc -l)"
find "$O/obj" -name '*.o' -delete
rm -f "$O/kh-tsume"
nice -n 10 make -j4 profuse-keep $ARGS > "$O/profuse.log" 2>&1
ls -l "$O/kh-tsume"
sha256sum "$O/kh-tsume"
