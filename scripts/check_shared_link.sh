#!/usr/bin/env bash
# Product link-line contract for libphronesis.so (not an inventory dump).
#
# Embedders open this shared object and call Cap'n Policyd methods
# (phronesis_check_shell, …). The .so must:
#   - export product Cap'n entries
#   - NEEDED the Cap'n pure-C runtime (libcapnp_c)
#   - not NEEDED a peer/socket host stack (nng, libuv, systemd, libcap)
#   - not carry the playground's trace ring (-DPHRONESIS_TRACE)
#
# Visibility of other symbols is compile-time (gnu_symbol_visibility=hidden
# + PHRONESIS_API). This script does not re-list internals.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${PHRONESIS_BUILD_DIR:-$ROOT/build}"

SO=
if [[ -e "$BUILD/libphronesis.so" ]]; then
	SO="$BUILD/libphronesis.so"
elif compgen -G "$BUILD/libphronesis.so.*" >/dev/null; then
	SO=$(ls -1 "$BUILD"/libphronesis.so.* | head -1)
fi
if [[ -L "${SO:-}" ]]; then
	target=$(readlink "$SO")
	if [[ "$target" != /* ]]; then
		SO="$(dirname "$SO")/$target"
	else
		SO="$target"
	fi
fi
if [[ -z "${SO:-}" || ! -f "$SO" ]]; then
	echo "error: no libphronesis shared library under $BUILD" >&2
	exit 1
fi

PATH="${PATH:-/usr/bin:/bin}:/usr/bin:/bin"

mapfile -t needed < <(
	readelf -d "$SO" 2>/dev/null | sed -n 's/.*Shared library: \[\(.*\)\]/\1/p' || true
)
if [[ ${#needed[@]} -eq 0 ]]; then
	mapfile -t needed < <(
		readelf -d "$SO" 2>/dev/null | tr -d '[]' | awk '$2 == "(NEEDED)" { print $NF }' || true
	)
fi

have_capnp=
for soname in "${needed[@]}"; do
	case "$soname" in
	libnng.so* | libuv.so* | libsystemd.so* | libcap.so.*)
		echo "error: shared lib must not NEEDED $soname (in-process Cap'n FFI, not a peer daemon)" >&2
		exit 1
		;;
	libcapnp_c.so*)
		have_capnp=1
		;;
	esac
done
if [[ -z "$have_capnp" ]]; then
	echo "error: shared lib must NEEDED libcapnp_c.so (c-capnproto)" >&2
	exit 1
fi

# Dynamic export of product Cap'n methods (default-visibility).
syms=$(nm -D --defined-only "$SO" 2>/dev/null || nm -D "$SO" 2>/dev/null || true)
need_export() {
	case "$syms" in
	*" T $1"* | *" D $1"* | *" T _$1"*) return 0 ;;
	*)
		echo "error: $1 not exported from $SO" >&2
		exit 1
		;;
	esac
}
need_export phronesis_status
need_export phronesis_check_shell
need_export phronesis_check_seat
need_export phronesis_check_audio

# The ring names its pack function in read-only data, which strip keeps.
if grep -qaF 'trace-span-argv' "$SO"; then
	echo "error: $SO has the trace ring, which only the playground evaluator gets" >&2
	exit 1
fi

echo "ok: $SO — Policyd Cap'n methods exported, libcapnp_c NEEDED, no peer host stack, no trace ring"
