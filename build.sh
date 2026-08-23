#!/usr/bin/env bash
set -euo pipefail

GCC="$(command -v gcc 2>/dev/null || true)"
if [ -z "${GCC}" ]; then
  localappdata="${LOCALAPPDATA:-${USERPROFILE}/AppData/Local}"
  localappdata="${localappdata//\\//}"
  for candidate in "${localappdata}"/Microsoft/WinGet/Packages/BrechtSanders.WinLibs.POSIX.MSVCRT*/mingw64/bin/gcc.exe; do
    if [ -f "${candidate}" ]; then GCC="${candidate}"; break; fi
  done
fi
if [ -z "${GCC}" ]; then
  echo "[ERROR] 未找到 gcc，请先安装 MinGW-w64：" >&2
  echo "  winget install BrechtSanders.WinLibs.POSIX.MSVCRT -e --accept-source-agreements --accept-package-agreements" >&2
  exit 1
fi

mkdir -p build
"${GCC}" -O2 -std=c11 -Wall -Wextra -o build/eggy-shot.exe src/eggy_shot.c src/stb_image_write.c -lgdi32 -ldwmapi -lshell32
echo "[OK] build/eggy-shot.exe (gcc: ${GCC})"
