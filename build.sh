#!/usr/bin/env bash
set -euo pipefail

Config="${1:-MinSizeRel}"
Target="${2:-Linux}"

case "$Config" in Debug|Release|MinSizeRel) ;; *)
  echo "Usage: $0 [Debug|Release|MinSizeRel] [Linux|Windows]" >&2; exit 1 ;;
esac
case "$Target" in Linux|Windows) ;; *)
  echo "Usage: $0 [Debug|Release|MinSizeRel] [Linux|Windows]" >&2; exit 1 ;;
esac

RepoRoot="$(cd "$(dirname "$0")" && pwd)"
case "$Target" in
  Windows) Triple=x86_64-windows-gnu; Binary=tinyfm.exe ;;
  Linux)   Triple=x86_64-linux-gnu;   Binary=tinyfm ;;
esac
BuildDir="$RepoRoot/build/$Triple-$(echo "$Config" | tr '[:upper:]' '[:lower:]')"

command -v zig >/dev/null || { echo "Zig not found on PATH (https://ziglang.org/)." >&2; exit 1; }
chmod +x "$RepoRoot"/cmake/zig-cc "$RepoRoot"/cmake/zig-ar "$RepoRoot"/cmake/zig-ranlib

Generator="Unix Makefiles"
MakeProgram=()
if command -v ninja >/dev/null; then
  Generator=Ninja
  MakeProgram=(-DCMAKE_MAKE_PROGRAM="$(command -v ninja)")
fi

cmake -S "$RepoRoot" -B "$BuildDir" -G "$Generator" \
  --toolchain "$RepoRoot/cmake/zig.cmake" \
  -DTINYFM_ZIG_TARGET="$Triple" \
  "${MakeProgram[@]}" \
  -DCMAKE_BUILD_TYPE="$Config"

cmake --build "$BuildDir"
echo "Built $BuildDir/$Binary"
