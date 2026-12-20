#!/usr/bin/env bash
# =============================================================================
# AOSP13 X86 Player — 构建脚本 / Build script
#
#   Linux / macOS（交叉编译到 Windows x64，使用 Zig 自带的 mingw-w64 工具链）
#   $ ./build.sh
#
#   Windows（用 MinGW-w64 原生编译）
#   > gcc -O2 -municode -o AospX86Player.exe src\aosp13_player.c ^
#         -lcomctl32 -lcomdlg32 -luser32 -lgdi32 -lshell32 -lole32 -lshlwapi ^
#         -Wl,--subsystem,windows -Wl,-e,mainCRTStartup
#
#   产物：AospX86Player.exe（约 280 KB，无运行时依赖）
# =============================================================================
set -euo pipefail
cd "$(dirname "$0")"

SRC="src/aosp13_player.c"
OUT="AospX86Player.exe"

# 1) 生成图标资源（可选，仅用于快捷方式；失败不影响编译）
if command -v python3 >/dev/null 2>&1; then
  python3 tools/make_resources.py || echo "[warn] 资源生成失败，跳过"
fi

# 2) 选择编译器
if command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then
  CC="x86_64-w64-mingw32-gcc"
  echo "[build] 使用 $CC"
  $CC -O2 -finput-charset=UTF-8 -o "$OUT" "$SRC" \
      -lcomctl32 -lcomdlg32 -luser32 -lgdi32 -lshell32 -lole32 -lshlwapi \
      -Wl,--subsystem,windows -Wl,-e,mainCRTStartup
elif python3 -c "import ziglang" >/dev/null 2>&1; then
  echo "[build] 使用 ziglang 交叉工具链（pip install ziglang）"
  python3 -m ziglang cc -target x86_64-windows-gnu -O2 -finput-charset=UTF-8 -o "$OUT" "$SRC" \
      -lcomctl32 -lcomdlg32 -luser32 -lgdi32 -lshell32 -lole32 -lshlwapi \
      -Wl,--subsystem,windows -Wl,-e,mainCRTStartup
else
  echo "[error] 未找到可用编译器：请安装 mingw-w64 或 pip install ziglang" >&2
  exit 1
fi

# 3) 修正 PE 子系统为 GUI（zig / 部分 MinGW 组合不支持 -mwindows）
if command -v python3 >/dev/null 2>&1; then
  python3 tools/patch_subsystem.py "$OUT" || true
fi

ls -la "$OUT"
echo "[build] 完成。注意：AospX86Player.exe.manifest 必须与 exe 放在同一目录（启用 Vista+ 视觉样式）。"
