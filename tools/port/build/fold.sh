#!/usr/bin/env bash
# Enlaza el programa, junta las funciones iguales, lo enlaza otra vez, lo comprueba y escribe el .xex.
#   fold.sh <identificador> <nombre> <salida.xex>
# Trabaja en $MUSE_LINUX_WORK/program. El programa con símbolos queda en game.elf: symbols.py lo usa para leer los fallos de la consola.
set -u
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"; work="$MUSE_LINUX_WORK"
P="$XSDK_TOOLCHAIN/bin/powerpc-xsdk-elf-"
id="$1"; name="$2"; xex="$3"
source "$here/../runtime/workspace.sh"; claim
mkdir -p "$work/program"; cd "$work/program" || exit 1
for step in game/files.txt:compile engine/objects.rsp:engine runtime/objects.rsp:runtime; do
	[ -f "$work/${step%:*}" ] || { echo "faltan objetos: repite con build --from ${step#*:}"; exit 1; }
done

# El orden cambia el tamaño: fold.py junta por zonas del programa. Este, sin mirar signos ni mayúsculas, deja 0,3 MB menos que el de siempre.
awk '{ key = tolower($0); gsub(/[^a-z0-9]/, "", key); print key "\t" $0 }' "$work/game/files.txt" | LC_ALL=C sort | cut -f2 > order.txt

# link <salida.elf> <carpeta con los objetos del juego>. Escribe link.log y termina con lo que diga el enlazador.
link() {
	sed "s#.*#$2/&.o#" order.txt > game.rsp
	local stubs=(); [ -f stubs.o ] && stubs=(stubs.o)
	# El registro de xsdk pasa antes por el del motor (engine/player/log.cpp).
	"${P}g++" -mcpu=cell -fno-pic -static -nostdlib -T "$XSDK_ROOT/src/xsdk.ld" -Wl,--gc-sections -Wl,--wrap=xsdk_log_write \
		@"$work/engine/objects.rsp" @game.rsp @"$work/runtime/objects.rsp" ${stubs[@]+"${stubs[@]}"} -o "$1" \
		-Wl,--start-group -lstdc++ "$XSDK_ROOT/build/libxsdk.a" -lc -lm -lgcc -Wl,--end-group > link.log 2>&1
}
failed() { echo "no enlaza:"; grep -E "undefined reference|multiple definition|error|cannot find|No such file" link.log | sort -u | cut -c1-220 | head -20; exit 1; }

# El primer enlace dice qué funciones nativas pide el juego que aquí no existen; stubs.sh se niega si alguna es nuestra.
rm -rf stubs.o stubs.c game.elf plain.elf folded
if ! link plain.elf "$work/game/obj"; then
	grep -q "undefined reference" link.log && ! grep -q "multiple definition" link.log || failed
	bash "$here/../runtime/stubs.sh" link.log stubs.c || exit 1
	"${P}gcc" -mcpu=cell -fno-pic -O2 -I"$XSDK_ROOT/include" -c stubs.c -o stubs.o || exit 1
	link plain.elf "$work/game/obj" || failed
fi
python3 "$here/fold.py" fold plain.elf "$work/game/obj" folded || exit 1
link game.elf "$PWD/folded" || failed
python3 "$here/fold.py" check plain.elf game.elf || { echo "el programa plegado no equivale al original"; exit 1; }
rm -rf folded plain.elf
python3 "$XSDK_ROOT/tools/elf2xex.py" --title-id "$id" --title-name "$name" game.elf "$xex" > /dev/null || { echo "no se pudo escribir el .xex"; exit 1; }
echo "programa: $(stat -c %s "$xex") bytes"
