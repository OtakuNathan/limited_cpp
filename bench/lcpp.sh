#!/usr/bin/env bash
# Link the checked value stages against the original benchmark's reference and sink.
set -euo pipefail
plugin=$(realpath "${1:-build/lcpp.so}")
cd "$(dirname "$0")"
out=$(mktemp -d)
echo "Results in $out"
cpu=${CPU:-$(python3 -c 'import os;print(min(os.sched_getaffinity(0)))')}
for mode in split lto; do
    opt=-fno-lto
    if [[ $mode == lto ]]; then opt=-flto; fi
    cc=(clang++-19 -std=c++14 -march=native -O3 -DNDEBUG "$opt" -I../include)
    for i in 1 2 3; do
        "${cc[@]}" -DLCPP_SEPARATE_VALUE -DSTAGE="$i" -c chain.cpp -o "$out/base-$i.o"
        if [[ $i != 3 ]]; then
            "${cc[@]}" @../cmake/warnings.rsp -fplugin="$plugin" -Xclang -add-plugin -Xclang lcpp \
              -fplugin-arg-lcpp-sdk="$PWD/../include" -fplugin-arg-lcpp-roots="$PWD/business" \
              -DSTAGE="$i" -c business/value.cpp -o "$out/value-$i.o"
        fi
    done
    "${cc[@]}" -DSEPARATE -I../../lease/lease main.cpp "$out"/*.o -o "$out/lcpp-$mode"
    objdump -dC "$out/lcpp-$mode" > "$out/lcpp-$mode.asm"
done
for n in 1 2 3 4 5; do
    for mode in split lto; do
        taskset -c "$cpu" "$out/lcpp-$mode" > "$out/lcpp-$mode-$n.csv"
    done
done
python3 report.py "$out"
