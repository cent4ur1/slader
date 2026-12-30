#!/usr/bin/env sh
set -eu

overlay_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build_dir="$overlay_dir/build"

cmake -S "$overlay_dir" -B "$build_dir"
cmake --build "$build_dir"
ctest --test-dir "$build_dir" --output-on-failure

printf '\nBuilt %s/sladar-overlay\n' "$build_dir"
