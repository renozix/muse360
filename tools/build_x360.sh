#!/usr/bin/env bash
# Compila Muse360 para Xbox 360 con el toolchain de xsdk: el juego y el programa
# de mediciones. Deja en local/x360/muse360 y local/x360/muse360_probe lo que
# hay que copiar a la consola.
#
# Corre en Linux (o en WSL; desde Windows lo llama tools/build_x360.ps1).
# Variables opcionales:
#   XSDK_ROOT             copia de xsdk ya compilada con make ($HOME/xsdk)
#   XSDK_TOOLCHAIN        toolchain de xsdk ($HOME/xsdk-gcc)
#   MUSE360_X360_BUILD   carpeta de compilación ($HOME/muse360-build/x360)
set -euo pipefail

repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
xsdk="${XSDK_ROOT:-$HOME/xsdk}"
toolchain="${XSDK_TOOLCHAIN:-$HOME/xsdk-gcc}"
build="${MUSE360_X360_BUILD:-$HOME/muse360-build/x360}"
source_dir="$repo/runtime/plat/x360"
out="$repo/local/x360/muse360_probe"
game_out="$repo/local/x360/muse360"

fail() {
	echo "build_x360: $1" >&2
	exit 1
}

[ -f "$xsdk/cmake/xsdk.cmake" ] || fail "no hay una copia de xsdk en $xsdk (variable XSDK_ROOT)"
[ -f "$xsdk/build/libxsdk.a" ] || fail "xsdk no está compilado: falta $xsdk/build/libxsdk.a (ejecuta make allí)"
[ -x "$toolchain/bin/powerpc-xsdk-elf-g++" ] || fail "no hay toolchain en $toolchain (variable XSDK_TOOLCHAIN)"

[ -f "$repo/local/demo/demo.mpk" ] || fail "falta local/demo/demo.mpk: genera el pack con el subcomando demo del conversor"

# Si algo falla no debe quedar un juego de archivos viejo con aspecto de actual.
mkdir -p "$out" "$game_out"
rm -f "$out/muse360_probe.xex" "$out/demo.mpk" "$out/LEEME.txt" "$out/muse360_probe.log"
rm -f "$game_out/muse360.xex" "$game_out/demo.mpk" "$game_out/LEEME.txt" "$game_out/muse360.log" "$game_out/muse360.cfg"

cmake -S "$source_dir" -B "$build" -G Ninja \
	-DCMAKE_TOOLCHAIN_FILE="$xsdk/cmake/xsdk.cmake" \
	-DXSDK_TOOLCHAIN="$toolchain" \
	-DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build "$build"

cp "$build/probe/muse360_probe.xex" "$out/muse360_probe.xex"
cp "$source_dir/probe/LEEME.txt" "$out/LEEME.txt"
cp "$build/muse360.xex" "$game_out/muse360.xex"
cp "$source_dir/LEEME.txt" "$game_out/LEEME.txt"
cp "$repo/local/demo/demo.mpk" "$game_out/demo.mpk"
# Desfases medidos en la consola de este equipo, si alguien los dejó anotados.
if [ -f "$repo/local/x360/console/muse360.cfg" ]; then
	cp "$repo/local/x360/console/muse360.cfg" "$game_out/muse360.cfg"
fi
# El pack de demostración lo genera el conversor (subcomando demo) en local/demo.
cp "$repo/local/demo/demo.mpk" "$out/demo.mpk"
# El ejemplo más simple de xsdk, por si el programa propio no arranca: dice si el
# fallo es de xsdk en esa consola o de Muse360.
if [ -f "$xsdk/build/samples/hello/hello.xex" ]; then
	mkdir -p "$repo/local/x360/xsdk_hello"
	cp "$xsdk/build/samples/hello/hello.xex" "$repo/local/x360/xsdk_hello/hello.xex"
fi
echo "build_x360: listo en $out y $game_out"
ls -l "$out" "$game_out"
