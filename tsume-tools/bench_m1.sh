#!/bin/bash
# Measurement 1 (2026-11-30): bench200 wrong checks, 1 thread, hash x budget. Three hash sizes in parallel per budget.
cd /c/tsume-data/kh-fork-1130/m1 || exit 1
EXE=E:/GitHub/KomoringHeights/build/win-bench/kh-tsume.exe
for B in 10000000 20000000; do
  for H in 256 1024 4096; do
    python /e/GitHub/KomoringHeights/tsume-tools/measure_run.py $EXE "tsume-batch hash=$H nodes=$B in=q.jsonl out=run_h${H}_b${B}.jsonl" sum_h${H}_b${B}.json > log_h${H}_b${B}.txt 2>&1 &
  done
  wait
done
echo all-done
