#!/usr/bin/env bash
# Compila o PPSSPP como biblioteca (libretro) para Windows, no Linux. Resultado: <pasta>/heroes3
#   scripts/ppsspp_windows.sh <pasta>
# Precisa de: git, cmake, ninja, nasm, g++-mingw-w64-x86-64-posix.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; OUT="$(realpath -m "$1")"; mkdir -p "$OUT/shim" "$OUT/shimlib"
if [ ! -d "$OUT/src" ]; then
  git clone --depth 1 -b v2.0.2 https://github.com/hrydgard/ppsspp.git "$OUT/src"
  git -C "$OUT/src" submodule update --init --recursive --depth 1
  git -C "$OUT/src" apply "$ROOT/third_party/ppsspp/amaterasu.patch"
fi
# o mingw guarda os cabecalhos em minusculas
H=/usr/share/mingw-w64/include; L=/usr/x86_64-w64-mingw32/lib
grep -rhoE "#\s*include\s*<[A-Za-z0-9_/.]*[A-Z][A-Za-z0-9_/.]*>" "$OUT"/src/{Common,Core,GPU,Windows,libretro,ext/vma,UI} --include=*.h --include=*.cpp --include=*.c | sed 's/.*<\(.*\)>/\1/' | sort -u | while read -r f; do
  l=$(echo "$f" | tr A-Z a-z); if [ -f "$H/$l" ] && [ ! -f "$H/$f" ]; then echo "#include <$l>" > "$OUT/shim/$f"; fi
done
ln -sf "$L/libversion.a" "$OUT/shimlib/libVersion.a"
cmake -S "$OUT/src" -B "$OUT/win" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
  -DCMAKE_C_COMPILER=x86_64-w64-mingw32-gcc-posix -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-g++-posix -DCMAKE_RC_COMPILER=x86_64-w64-mingw32-windres \
  -DCMAKE_FIND_ROOT_PATH=/usr/x86_64-w64-mingw32 -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY \
  -DCMAKE_C_FLAGS="-I$OUT/shim" -DCMAKE_CXX_FLAGS="-I$OUT/shim" \
  -DCMAKE_SHARED_LINKER_FLAGS="-L$OUT/shimlib -static -static-libgcc -static-libstdc++ -s" \
  -DCMAKE_CXX_STANDARD_LIBRARIES="-lkernel32 -luser32 -lgdi32 -lwinspool -lshell32 -lole32 -loleaut32 -luuid -lcomdlg32 -ladvapi32 -lwinmm -lws2_32" \
  -DLIBRETRO=ON -DUSE_DISCORD=OFF -DUSE_MINIUPNPC=OFF
ninja -C "$OUT/win" ppsspp_libretro
p="$OUT/heroes3"; mkdir -p "$p/PPSSPP"
cp "$(find "$OUT/win" -name ppsspp_libretro.dll | head -1)" "$p/"
cp -r "$OUT/win/assets/." "$p/PPSSPP/"
rm -r "$p/PPSSPP/debugger" "$p/PPSSPP/upload" "$p/PPSSPP/ui_images" "$p/PPSSPP/themes"
mkdir -p "$p/base"; cp "$ROOT/third_party/ppsspp/textures.ini" "$p/base/"; cp "$ROOT/third_party/realesrgan/hd.modelo" "$p/"
