#!/usr/bin/env bash
# Gera o pacote do Montador para Windows (nao contem nada do jogo). Roda no Linux.
#   scripts/pacote_windows.sh [pasta de saida]
# Precisa de: cmake, ninja, python3 com pip, binutils-mingw-w64 (windres), curl, unzip, zip.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$(realpath -m "${1:-$ROOT/build/pacote}")"
DEPS="${AMATERASU_DEPS:-$ROOT/build/deps}"
ZIG_VERSION=0.17.1
ZIG_SHA256=69c3dfc3aff6a297ec4017aa904782c0e450eb988982d7f675d83edce27526fb
SDL_VERSION=2.32.10
WGPU_VERSION=v29.0.1.1
mkdir -p "$DEPS"

[ ! -e "$OUT/Amaterasu" ] || { echo "ja existe: $OUT/Amaterasu (apague ou escolha outra pasta)" >&2; exit 1; }

# compilador portatil: o mesmo zig monta as bibliotecas aqui e o jogo no Windows
if [ ! -d "$DEPS/zig-linux" ]; then
  python3 -m pip install --quiet --no-deps --target "$DEPS/zig-linux" "ziglang==$ZIG_VERSION"
fi
if [ ! -d "$DEPS/zig-win" ]; then
  python3 -m pip download --quiet --no-deps --platform win_amd64 --only-binary=:all: -d "$DEPS" "ziglang==$ZIG_VERSION"
  echo "$ZIG_SHA256  $DEPS/ziglang-$ZIG_VERSION-py3-none-win_amd64.whl" | sha256sum -c -
  unzip -q "$DEPS/ziglang-$ZIG_VERSION-py3-none-win_amd64.whl" -d "$DEPS/zig-win"
fi
if [ ! -d "$DEPS/SDL2-$SDL_VERSION" ]; then
  curl -fL "https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VERSION/SDL2-devel-$SDL_VERSION-mingw.tar.gz" | tar xz -C "$DEPS"
fi
if [ ! -d "$DEPS/wgpu-win" ]; then
  curl -fL -o "$DEPS/wgpu-win.zip" "https://github.com/gfx-rs/wgpu-native/releases/download/$WGPU_VERSION/wgpu-windows-x86_64-gnu-release.zip"
  unzip -q "$DEPS/wgpu-win.zip" -d "$DEPS/wgpu-win"
fi
SDL="$DEPS/SDL2-$SDL_VERSION/x86_64-w64-mingw32"
WGPU="$DEPS/wgpu-win"

wrap="$DEPS/bin"; mkdir -p "$wrap"
zig="$DEPS/zig-linux/ziglang/zig"
printf '#!/bin/sh\nexec "%s" cc -target x86_64-windows-gnu "$@"\n' "$zig" > "$wrap/cc"
printf '#!/bin/sh\nexec "%s" c++ -target x86_64-windows-gnu "$@"\n' "$zig" > "$wrap/c++"
printf '#!/bin/sh\nexec "%s" ar "$@"\n' "$zig" > "$wrap/ar"
printf '#!/bin/sh\nexec "%s" ranlib "$@"\n' "$zig" > "$wrap/ranlib"
chmod +x "$wrap"/*
build="$ROOT/build/montador"
mkdir -p "$build/vazio"
cmake -S "$ROOT" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
  -DCMAKE_C_COMPILER="$wrap/cc" -DCMAKE_CXX_COMPILER="$wrap/c++" -DCMAKE_AR="$wrap/ar" -DCMAKE_RANLIB="$wrap/ranlib" -DCMAKE_RC_COMPILER=x86_64-w64-mingw32-windres \
  -DPS2_WGPU_DIR="$WGPU" -DSDL2_DIR="$SDL/lib/cmake/SDL2" -DPS2_HOST_OBJECTS=ON > /dev/null
ninja -C "$build" ps2runtime ps2host eerecomp vurecomp montador

p="$OUT/Amaterasu"
mkdir -p "$p/motor/obj" "$p/motor/lib" "$p/motor/sistema" "$p/creditos"
cp "$build/Amaterasu.exe" "$ROOT/montador/LEIA-ME.txt" "$ROOT/montador/README.txt" "$ROOT/montador/recomplauncher.json" "$p/"
cp "$SDL/bin/SDL2.dll" "$p/motor/"
cp "$WGPU/lib/wgpu_native.dll" "$p/motor/"
cp "$build/eerecomp.exe" "$build/vurecomp.exe" "$ROOT/montador/vu1_receita.txt" "$p/motor/"
cp -r "$ROOT/runtime/include" "$p/motor/include"
cp "$build/libps2runtime.a" "$SDL/lib/libSDL2.dll.a" "$WGPU/lib/libwgpu_native.dll.a" "$p/motor/lib/"
find "$build/CMakeFiles/ps2host.dir" \( -name '*.obj' -o -name '*.res' \) | while read -r o; do n=$(basename "$o"); cp "$o" "$p/motor/obj/${n%.*}.o"; done
# bibliotecas do sistema (crt, libc++ e importacoes do Windows) que o zig montou: o Montador so junta
printf 'int main() { return 0; }\n' > "$build/vazio/v.cpp"
"$wrap/c++" -O3 -mwindows -v "$build/vazio/v.cpp" -o "$build/vazio/v.exe" \
  -lkernel32 -luser32 -lgdi32 -lwinspool -lshell32 -lole32 -loleaut32 -luuid -lcomdlg32 -ladvapi32 -lwinmm -limm32 -lsetupapi -lversion 2>&1 \
  | grep '^lld-link ' | tr ' ' '\n' | grep -E '/o/[0-9a-f]+/.*\.(lib|obj)$' | grep -v '/v\.obj$' | while read -r lib; do cp "$lib" "$p/motor/sistema/"; done
[ -f "$p/motor/sistema/crt2.obj" ] || { echo "nao encontrei as bibliotecas do sistema" >&2; exit 1; }
# do compilador vai so o que a montagem usa
z="$DEPS/zig-win/ziglang"
mkdir -p "$p/compilador/lib/libc/include" "$p/compilador/lib/libcxx" "$p/compilador/lib/libcxxabi" "$p/compilador/lib/libunwind"
cp "$z/zig.exe" "$z/LICENSE" "$p/compilador/"
cp -r "$z/lib/include" "$p/compilador/lib/"
cp -r "$z/lib/libc/include/any-windows-any" "$p/compilador/lib/libc/include/"
cp "$z/lib/libc/mingw/COPYING" "$p/creditos/LICENSE_mingw_w64.txt"
for l in libcxx libcxxabi libunwind; do cp -r "$z/lib/$l/include" "$z/lib/$l/LICENSE.TXT" "$p/compilador/lib/$l/"; done
cp "$z/LICENSE" "$p/creditos/LICENSE_zig.txt"
cp "$ROOT/LICENSE" "$p/creditos/LICENSE_PS2_Web_Recomp.txt"
cp "$ROOT/third_party/imgui/LICENSE.txt" "$p/creditos/LICENSE_Dear_ImGui.txt"
cp "$ROOT/third_party/xxhash/LICENSE" "$p/creditos/LICENSE_xxHash.txt"
cp "$ROOT/third_party/smaa/LICENSE.txt" "$p/creditos/LICENSE_SMAA.txt"
cp "$ROOT/montador/licencas/"* "$p/creditos/"
cp -r "$ROOT/traducao" "$p/"
# expansao Heroes 3: PPSSPP compilado por scripts/ppsspp_windows.sh
if [ -d "$DEPS/heroes3" ]; then
  cp -r "$DEPS/heroes3" "$p/motor/"
  mkdir -p "$p/creditos/PPSSPP"
  cp "$ROOT/third_party/realesrgan/LICENSE.txt" "$p/creditos/LICENSE_Real-ESRGAN.txt"
  cp "$ROOT/third_party/ppsspp/"* "$ROOT/scripts/ppsspp_windows.sh" "$p/creditos/PPSSPP/"
fi
VERSION=$(sed -n 's/.*AMATERASU_VERSAO "\(.*\)"/\1/p' "$ROOT/host/versao.hpp")
(cd "$OUT" && zip -q -r -9 "Amaterasu-$VERSION-Windows-x64.zip" Amaterasu)
sha256sum "$OUT/Amaterasu-$VERSION-Windows-x64.zip"
