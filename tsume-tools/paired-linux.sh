#!/bin/bash
# Paired, interleaved A/B (2026-12-01): for each chunk of questions, run A and B back to back, alternating which
# goes first; record user+sys CPU of each run. Runs inside kh-build:jammy (/src = fork, /data = m2 dir).
# Usage: paired-linux.sh <label> <binA> "<argsA>" <binB> "<argsB>"
set -u
LABEL=$1; A=$2; AA=$3; B=$4; BA=$5
OUT=/data/paired-$LABEL; mkdir -p $OUT; : > $OUT/times.tsv
TIMEFORMAT='%U %S %R'
i=0
for c in /data/chunks/c_*; do
  n=$(basename $c)
  if [ $((i % 2)) -eq 0 ]; then order="A B"; else order="B A"; fi
  for side in $order; do
    if [ $side = A ]; then bin=$A; args=$AA; else bin=$B; args=$BA; fi
    t=$( { time nice -n 10 $bin "tsume-batch $args in=$c out=$OUT/${n}_$side.jsonl" , quit > /dev/null 2>&1 ; } 2>&1 )
    echo -e "$n\t$side\t$t" >> $OUT/times.tsv
  done
  i=$((i + 1))
done
echo done
