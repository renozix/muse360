#!/usr/bin/env bash
# Compila el motor, el programa del juego y lo generado a partir de ellos, y deja la lista de objetos en $MUSE_LINUX_WORK/engine/objects.rsp.
#   engine.sh
# Lee ENGINE, GAME_CODE, GEN y SOURCE además de lo habitual. Repetirlo compila solo lo que cambia.
set -u
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$here/../runtime/workspace.sh"; claim
out="$MUSE_LINUX_WORK/engine"; mkdir -p "$out/src" "$out/obj"; renew "$out" obj; cd "$out" || exit 1
# make no admite espacios en las rutas, y la carpeta del repositorio puede tenerlos: se llega a todo por enlaces.
link() { ln -sfn "$1" "src/$2"; }
link "$ENGINE" engine; link "$GAME_CODE" game; link "$GEN" gen; link "$SOURCE" runtime; link "$(cd "$here/../runtime" && pwd)" compat; link "$XSDK_ROOT" xsdk
source "$here/../runtime/flags.sh"
SOURCE=src/runtime COMPAT=src/compat XSDK=src/xsdk read_flags src/compat/flags/runtime.flags
flags+=(-Wall -Wextra -Wno-unused-parameter -Wno-invalid-offsetof -Werror=missing-declarations
	-Isrc/engine/include -Isrc/engine -Isrc/gen -Isrc/engine/bridge -Isrc/game --embed-dir=src/gen)
printf '%s\n' "${flags[@]}" > flags.new
cmp -s flags.new flags.txt && rm flags.new || mv flags.new flags.txt
# Cada pieza del motor es una carpeta; sus pruebas están en carpetas tests, que no entran.
src="$(cd src && ls game/*.cpp engine/*/*.cpp gen/*.gen.cpp | LC_ALL=C sort)" || exit 1
make -k -s -j "$JOBS" -f "$here/engine.mk" SRC="$(echo $src)" FLAGS=flags.txt RUNTIME=src/compat || exit 1
printf "$out/obj/%s.o\n" $src > objects.rsp
echo "objetos: $(wc -l < objects.rsp)"
