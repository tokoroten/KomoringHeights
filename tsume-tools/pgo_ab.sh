#!/bin/bash
# Measurement 2 (2026-11-30): normal vs PGO Linux build, alternating, 3 rounds each, 1 thread, same questions.
# Waits for measurement 1 to finish first (its driver.log ends with all-done).
until grep -q all-done /c/tsume-data/kh-fork-1130/m1/driver.log 2>/dev/null; do sleep 30; done
D=/c/tsume-data/kh-fork-1130/m2
cp /c/tsume-data/kh-fork-1130/m1/q.jsonl $D/q.jsonl
for r in 1 2 3; do
  for b in bench pgo; do
    MSYS_NO_PATHCONV=1 docker run --rm --cpus 2 -v E:/GitHub/KomoringHeights:/src -v C:/tsume-data/kh-fork-1130/m2:/data kh-build:jammy \
      bash -c "TIMEFORMAT='%U %S %R'; time nice -n 10 /src/build/linux-$b/kh-tsume 'tsume-batch hash=1024 nodes=20000000 in=/data/q.jsonl out=/data/ab_${b}_$r.jsonl' , quit > /dev/null" \
      > $D/ab_${b}_$r.time 2>&1
    echo "$b $r $(tail -1 $D/ab_${b}_$r.time)"
  done
done
echo ab-done
