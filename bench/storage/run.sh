#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
out=$(mktemp -d)
echo "Results in $out"
cpu=${CPU:-$(python3 -c 'import os;print(min(os.sched_getaffinity(0)))')}
for mode in split lto; do
  flags=-fno-lto
  if [[ $mode == lto ]]; then flags=-flto; fi
  clang++-19 -std=c++14 -O3 -march=native -DNDEBUG "$flags" main.cpp -o "$out/$mode"
  objdump -dC "$out/$mode" >"$out/$mode.asm"
done
for n in 1 2 3 4 5; do
  for mode in split lto; do
    taskset -c "$cpu" "$out/$mode" >"$out/$mode-$n.csv"
  done
done
python3 ../report.py "$out"
