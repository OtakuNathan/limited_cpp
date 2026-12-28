#!/usr/bin/env bash
# Exercise the same business scope under optimized and instrumented builds.
set -euo pipefail
cd "$(dirname "$0")/.."
plugin=$(realpath "${1:-build/lcpp.so}")
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
files=(examples/demo.cpp examples/lease_ff.cpp examples/swap.cpp examples/defer.cpp examples/storage/lifetime.cpp examples/interop/inspect.cpp)
if [[ -f ../smgen/include/jacquard/machine.hpp ]]; then
  files+=(examples/jacquard_lease_ff.cpp)
fi
for std in 14 20; do
  for mode in debug release; do
    flags=(-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all)
    if [[ $mode == release ]]; then flags=(-O3 -DNDEBUG); fi
    echo "Checking C++$std $mode"
    for file in "${files[@]}"; do
      clang++-19 -std=c++"$std" "${flags[@]}" @cmake/warnings.rsp \
        -pthread -fno-exceptions -DFLUX_FOUNDRY_NO_EXCEPTION_STRICT=1 \
        -Iinclude -I../lease/lease -isystem ../flux_foundry -I../smgen/include \
        -fplugin="$plugin" -Xclang -add-plugin -Xclang lcpp \
        -fplugin-arg-lcpp-sdk="$PWD/include" -fplugin-arg-lcpp-roots="$PWD/examples" \
        -fplugin-arg-lcpp-{allocate,construct,destroy,deallocate}="$PWD/examples/storage" \
        -fplugin-arg-lcpp-unsafe-reinterpret="$PWD/examples/interop" \
        "$file" -o "$out/example"
      "$out/example"
    done
    for metrics in -DEXAMPLE_METRICS -UEXAMPLE_METRICS; do
      clang++-19 -std=c++"$std" "${flags[@]}" "$metrics" @cmake/warnings.rsp \
        -fplugin="$plugin" -Xclang -add-plugin -Xclang lcpp \
        -fplugin-arg-lcpp-sdk="$PWD/include" -fplugin-arg-lcpp-roots="$PWD/examples/metrics" \
        -c examples/metrics/process.cpp -o "$out/process.o"
      clang++-19 -std=c++"$std" "${flags[@]}" "$metrics" -pthread \
        examples/metrics/trusted/main.cpp "$out/process.o" -o "$out/metrics"
      "$out/metrics"
    done
    clang++-19 -std=c++"$std" "${flags[@]}" bench/storage/main.cpp -o "$out/storage"
    "$out/storage" >/dev/null
  done
done
