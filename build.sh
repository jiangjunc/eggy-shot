#!/usr/bin/env bash
# eggy-shot build script (MinGW-w64 / MSYS2 / Git Bash).
#
#   bash build.sh              # 快速构建（-O2，迭代用）
#   bash build.sh --release    # 发布构建（-Os + LTO + strip，最小体积）
#   bash build.sh --clean      # 清理构建产物
#   bash build.sh --test       # 构建后跑内建自检
#   bash build.sh --split      # 关掉单编译单元，逐文件编译（查警告用）
#
set -euo pipefail

MODE="fast"
RUN_TEST=0
CLEAN=0
SPLIT=0

for arg in "$@"; do
  case "$arg" in
    --release|--size|--min) MODE="release" ;;
    --fast) MODE="fast" ;;
    --test) RUN_TEST=1 ;;
    --split) SPLIT=1 ;;
    --clean) CLEAN=1 ;;
    -h|--help)
      sed -n '2,8p' "$0"
      exit 0
      ;;
    *)
      echo "[ERROR] 未知参数: $arg" >&2
      exit 1
      ;;
  esac
done

ROOT="$(cd "$(dirname "$0")" && pwd)"
cd "$ROOT"

if [ "$CLEAN" = "1" ]; then
  rm -rf build
  echo "[OK] 已清理 build/"
  exit 0
fi

is_mingw_target() {
  [ -n "${1:-}" ] && "$1" -dumpmachine 2>/dev/null | grep -q mingw
}

find_gcc() {
  # 交叉编译环境（Linux/CI）优先用 mingw 前缀的 gcc
  if is_mingw_target "$(command -v x86_64-w64-mingw32-gcc 2>/dev/null)"; then
    command -v x86_64-w64-mingw32-gcc
    return 0
  fi
  # 原生 Windows 工具链
  if is_mingw_target "$(command -v gcc 2>/dev/null)"; then
    command -v gcc
    return 0
  fi
  local localappdata="${LOCALAPPDATA:-${USERPROFILE:-}/AppData/Local}"
  localappdata="${localappdata//\\//}"
  local candidate
  for candidate in \
    ./mingw64/bin/gcc.exe \
    ../mingw64/bin/gcc.exe \
    "$localappdata"/Microsoft/WinGet/Packages/BrechtSanders.WinLibs.POSIX.MSVCRT*/mingw64/bin/gcc.exe \
    /c/msys64/ucrt64/bin/gcc.exe \
    /c/msys64/mingw64/bin/gcc.exe; do
    if [ -f "$candidate" ]; then
      echo "$candidate"
      return 0
    fi
  done
  return 1
}

GCC="${EGGY_GCC:-}"
if [ -n "$GCC" ] && ! is_mingw_target "$GCC"; then
  echo "[ERROR] EGGY_GCC 指向的编译器不是 mingw 目标: $GCC" >&2
  exit 1
fi
[ -n "$GCC" ] || GCC="$(find_gcc || true)"
if [ -z "$GCC" ]; then
  echo "[ERROR] 未找到 gcc，请安装 MinGW-w64：" >&2
  echo "  winget install BrechtSanders.WinLibs.POSIX.MSVCRT -e --accept-source-agreements --accept-package-agreements" >&2
  exit 1
fi

mkdir -p build
SOURCES=(src/es_build.c)
if [ "$SPLIT" = "1" ]; then
  SOURCES=(src/es_main.c src/es_util.c src/es_window.c src/es_capture.c
           src/es_image.c src/es_record.c src/stb_image_write.c)
  echo "[INFO] 逐文件编译（--split）"
fi
LIBS=(-lgdi32 -ldwmapi -lshell32 -luser32)

if [ "$MODE" = "release" ]; then
  FLAGS=(-Os -std=c11 -pipe -Wall -Wextra
         -flto -ffunction-sections -fdata-sections -fmerge-all-constants
         -fno-ident -fno-asynchronous-unwind-tables -fno-unwind-tables
         -Wl,--gc-sections,--no-insert-timestamp -Wl,--build-id=none -s)
  echo "[INFO] 发布构建: -Os + LTO + gc-sections + strip"
else
  FLAGS=(-O2 -std=c11 -pipe -Wall -Wextra
         -Wl,--no-insert-timestamp -s)
  echo "[INFO] 快速构建: -O2"
fi

START_NS="$(date +%s%N 2>/dev/null || echo 0)"
"$GCC" "${FLAGS[@]}" -o build/eggy-shot.exe "${SOURCES[@]}" "${LIBS[@]}"
END_NS="$(date +%s%N 2>/dev/null || echo 0)"

if [ "$START_NS" != "0" ] && [ "$END_NS" != "0" ]; then
  echo "[INFO] 编译+链接耗时: $(( (END_NS - START_NS) / 1000000 )) ms"
fi

SIZE_BYTES="$(stat -c%s build/eggy-shot.exe 2>/dev/null || wc -c < build/eggy-shot.exe)"
SIZE_KB="$(awk -v b="$SIZE_BYTES" 'BEGIN { printf "%.1f", b/1024 }')"
echo "[OK] build/eggy-shot.exe  ${SIZE_BYTES} 字节 (${SIZE_KB} KB)  gcc=${GCC}"

if [ "$RUN_TEST" = "1" ]; then
  ./build/eggy-shot.exe --self-test
fi
