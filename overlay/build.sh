#!/usr/bin/env sh
set -eu

overlay_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build_dir="$overlay_dir/build"

cd "$overlay_dir"
cargo test --release
cargo build --release

mkdir -p "$build_dir"
tmp_bin="$build_dir/sladar-overlay.tmp.$$"
cp "$overlay_dir/target/release/sladar-overlay" "$tmp_bin"
chmod +x "$tmp_bin"
mv -f "$tmp_bin" "$build_dir/sladar-overlay"

printf '\nBuilt %s/sladar-overlay\n' "$build_dir"
