#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Build the evaluator with its trace ring and put it where the site and the
# Node scripts look for it:
#   playground/dist-wasm/phronesis-playground.{js,wasm,data}
#
# Needs emcc and node on PATH next to what `meson setup build` needs. The
# build itself is playground/wasm/meson.build, configured in build-playground/.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD="$ROOT/build-playground"
DIST="$ROOT/playground/dist-wasm"

options=(-Dplayground=true -Dplayground_trace=true)
if [[ -f "$BUILD/build.ninja" ]]; then
	meson setup --reconfigure "${options[@]}" "$BUILD" "$ROOT"
else
	meson setup "${options[@]}" "$BUILD" "$ROOT"
fi
meson compile -C "$BUILD" playground-wasm

mkdir -p "$DIST"
cp "$BUILD"/playground/wasm/{phronesis-playground.{js,wasm,data},package.json} "$DIST/"
echo "OK: $DIST" >&2
ls -la "$DIST"
