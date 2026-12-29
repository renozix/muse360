#!/usr/bin/env bash
# Compila el C++ generado del juego y deja los objetos en $MUSE_LINUX_WORK/game/obj.
#   compile.sh <lista>
# Cada línea de la lista es <huella><tab><archivo><tab><optimización>. La huella cambia con todo lo que entra en ese objeto (la calcula
# el paso compile): si es la del objeto que ya hay, se salta. Lee CPP, SOURCE, GAME_CODE, HOOKS y NAMES además de lo habitual.
set -u
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"; runtime="$here/../runtime"
source "$runtime/flags.sh"; source "$runtime/workspace.sh"
out="$MUSE_LINUX_WORK/game"

if [ "$1" = --one ]; then            # lo llama xargs más abajo
	IFS=$'\t' read -r key name level <<< "$2"
	COMPAT="$runtime" XSDK="$XSDK_ROOT" read_flags "$runtime/flags/generated.flags"
	cc=g++; case "$name" in *.c) cc=gcc; flags=("${cflags[@]}") ;; esac
	# -w: il2cpp usa offsetof con todas sus clases, y los avisos taparían los errores.
	build() { bash "$runtime/cc.sh" $cc "$out/obj/$name.o" -w -fmax-errors=20 "${flags[@]}" "$level" "$@" -I"$GAME_CODE" -I"$HOOKS" -I"$NAMES" "$CPP/$name" > "$out/log/$name.log" 2>&1; }
	rm -f "$out/key/$name"
	# GCC 15.3 se cae con algún archivo al juntar accesos sin alinear; con -mstrict-align lo compila.
	build || { grep -q "internal compiler error" "$out/log/$name.log" && build -mstrict-align; } || { echo "FALLO $name"; exit 0; }
	printf '%s' "$key" > "$out/key/$name"
	echo "hecho $name"
	exit 0
fi

list="$1"; claim; mkdir -p "$out"/{obj,key,log}; renew "$out" obj key
# Fuera los objetos de archivos que ya no existen: el enlace los toma todos.
cut -f2 "$list" | LC_ALL=C sort > "$out/files.txt"
( cd "$out/obj" && find . -name '*.o' -printf '%f\n' ) | sed 's/\.o$//' | LC_ALL=C sort | LC_ALL=C comm -23 - "$out/files.txt" | while read -r name; do rm -f "$out/obj/$name.o" "$out/key/$name"; done
while IFS=$'\t' read -r key name level; do
	[ -f "$out/obj/$name.o" ] && [ "$(cat "$out/key/$name" 2>/dev/null)" = "$key" ] || printf '%s\t%s\t%s\n' "$key" "$name" "$level"
done < "$list" > "$out/pending.txt"
echo "por compilar: $(wc -l < "$out/pending.txt")"
xargs -d '\n' -r -a "$out/pending.txt" -P "$JOBS" -I{} nice bash "$here/compile.sh" --one {}
missing=0
while read -r name; do
	[ -f "$out/key/$name" ] && continue
	missing=$((missing + 1)); [ $missing -le 5 ] || continue
	echo "no compila $name:"; grep -m3 -E "error:|compiler error|Killed|cannot" "$out/log/$name.log" || tail -n 3 "$out/log/$name.log"
done < "$out/files.txt"
[ $missing -eq 0 ] || { echo "archivos que no compilan: $missing"; exit 1; }
echo "objetos: $(wc -l < "$out/files.txt")"
