#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
case "$*" in
    ""|--lto) ;;
    *) echo "Usage: $0 [--lto]" >&2; exit 2 ;;
esac
out=${OUT:-$(mktemp -d)}
mkdir -p "$out"
echo "Results in $out"
cpu=${CPU:-$(python3 -c 'import os;print(min(os.sched_getaffinity(0)))')}
flags=(-std=c++14 -O3 -march=native -DNDEBUG -Icompat -I.. -I../../lease/lease)
echo "CPU $cpu ${flags[*]}" > "$out/environment.txt"
lscpu >> "$out/environment.txt"
bins=()
for c in g++ clang++-19; do
    "$c" --version >> "$out/environment.txt"
    modes=(inline split)
    if [[ ${1:-} == --lto ]]; then
        modes=(split lto)
        if [[ $c == clang++-19 ]]; then modes+=(thin); else modes+=(aligned); fi
    fi
    for mode in "${modes[@]}"; do
        bin="$out/$c-$mode"
        bins+=("$bin")
        case "$mode" in
            inline|split) opt=(-fno-lto) ;;
            lto) opt=(-flto) ;;
            aligned) opt=(-flto -falign-loops=64) ;;
            thin) opt=(-flto=thin) ;;
        esac
        echo "$c-$mode ${opt[*]}" >> "$out/environment.txt"
        if [[ $mode == inline ]]; then
            "$c" "${flags[@]}" "${opt[@]}" main.cpp -o "$bin"
        else
            for i in 1 2 3; do
                "$c" "${flags[@]}" "${opt[@]}" -DSTAGE="$i" -c chain.cpp -o "$out/$i.o"
            done
            "$c" "${flags[@]}" "${opt[@]}" -DSEPARATE main.cpp "$out"/{1,2,3}.o -o "$bin"
        fi
    done
done
for bin in "${bins[@]}"; do
    echo "$bin"
    objdump -dC --no-show-raw-insn "$bin" > "$bin.asm"
done
if [[ ${1:-} == --lto ]]; then
    # Repeat across process launches as well as within each sample batch.
    for n in 1 2 3 4 5; do
        for bin in "${bins[@]}"; do
            taskset -c "$cpu" "$bin" > "$bin-$n.csv"
        done
    done
else
    for bin in "${bins[@]}"; do
        taskset -c "$cpu" "$bin" > "$bin.csv"
    done
fi
python3 report.py "$out"
