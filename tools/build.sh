#!/usr/bin/env bash
# The normal Linux build. Makes sure tools/rexglue/linux-amd64 holds the ReXGlue runtime and GPU plugin this branch's
# patches need for the configuration, building them with tools/build-patched-rexruntime.sh when it does not (git and
# network access the first time), then configures and builds the matching preset into out/build/<preset>.
#
#   tools/build.sh                  linux-amd64-release
#   tools/build.sh relwithdebinfo   linux-amd64-relwithdebinfo (or debug)
#
# Run tools/codegen.sh first. See docs/linux.md.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SDK="$ROOT/tools/rexglue/linux-amd64"
PATCHED="$ROOT/tools/build-patched-rexruntime.sh"

fail() { echo "ERROR: $*" >&2; exit 1; }

case "${1:-release}" in
  release) CONFIG=Release ;;
  relwithdebinfo) CONFIG=RelWithDebInfo ;;
  debug) CONFIG=Debug ;;
  *) fail "usage: $0 [release|relwithdebinfo|debug]" ;;
esac
PRESET="linux-amd64-${1:-release}"
[ "$(uname -s)" = Linux ] || fail "builds on Linux only"
[ -d "$SDK/lib/cmake/rexglue" ] || fail "missing $SDK (run tools/codegen.sh first)"
[ -f "$ROOT/generated/default/sources.cmake" ] || fail "generated/default is missing (run tools/codegen.sh first)"
# skip_msr (the manifest) is only safe while every interrupt-disabled site is a lone atomic. The sites are the game's
# own code, the same on every platform; the check is PowerShell, so it runs here when pwsh is installed.
if command -v pwsh >/dev/null 2>&1; then
  pwsh -NoProfile -File "$ROOT/tools/check-interrupt-atomics.ps1" || fail "tools/check-interrupt-atomics.ps1 failed"
else
  echo "== pwsh not found: tools/check-interrupt-atomics.ps1 skipped (the Windows build runs it)"
fi

if ! bash "$PATCHED" --check "$SDK" --config "$CONFIG"; then
  echo "== Preparing the ReXGlue runtime and GPU plugin for this branch ($CONFIG)"
  bash "$PATCHED" "$SDK" --config "$CONFIG"
fi

cd "$ROOT"
cmake --preset "$PRESET"
cmake --build --preset "$PRESET"
echo "Built out/build/$PRESET/geometry_wars_retro_evolved_2"
