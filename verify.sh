#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
build=${BUILD_DIR:-build}
mkdir -p "$build"
if [[ ! -f /usr/lib/llvm-19/include/clang/Frontend/FrontendPluginRegistry.h &&
      ! -f $build/sdk/usr/lib/llvm-19/include/clang/Frontend/FrontendPluginRegistry.h ]]; then
    # Fetch the exact matching Debian headers locally, without installing packages.
    (
        cd "$build"
        version=$(dpkg-query -W -f='${Version}' clang-19)
        apt-get download "libclang-19-dev=$version"
        for package in libclang-19-dev_*.deb; do
            if [[ $(dpkg-deb -f "$package" Version) == "$version" ]]; then
                dpkg-deb -x "$package" sdk
                break
            fi
        done
    )
fi
cmake -S . -B "$build" -G Ninja -DCMAKE_CXX_COMPILER=clang++-19
cmake --build "$build"
ctest --test-dir "$build" --output-on-failure
