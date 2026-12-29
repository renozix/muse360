#!/usr/bin/env bash
# Compila para la consola libil2cpp, sus externos y la capa de compatibilidad, y deja los objetos en $MUSE_LINUX_WORK/runtime.
#   build.sh <carpeta con libil2cpp y external, ya con los cambios> <lista de objetos>
# Lee XSDK_ROOT, XSDK_TOOLCHAIN, MUSE_LINUX_WORK, MUSE_WORK y JOBS. Repetirlo compila solo lo que falta o lo que es más viejo que sus fuentes.
# Quien enlaza usa $MUSE_LINUX_WORK/runtime/objects.rsp; la lista del segundo argumento es una copia de ese archivo.
set -u
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$here/flags.sh"; source "$here/workspace.sh"
export XSDK_ROOT="${XSDK_ROOT:-$HOME/xsdk}" XSDK_TOOLCHAIN="${XSDK_TOOLCHAIN:-$HOME/xsdk-gcc}"
COMPAT="$here"; XSDK="$XSDK_ROOT"

if [ "$1" = --one ]; then            # build.sh --one <salida> <fuentes> <archivo>: lo llama xargs más abajo
	out="$2"; SOURCE="$3"; name="$4"; obj="$out/obj/$name.o"; log="$out/log/$name.log"
	case "$name" in compat/*) file="$here/${name#compat/}" ;; *) file="$SOURCE/$name" ;; esac
	mkdir -p "$(dirname "$obj")" "$(dirname "$log")"
	read_flags "$here/flags/runtime.flags"
	case "$name" in
		*.c) bash "$here/cc.sh" gcc "$obj" -fmax-errors=20 "${cflags[@]}" "$file" ;;
		*) bash "$here/cc.sh" g++ "$obj" -fmax-errors=20 "${flags[@]}" -Wno-invalid-offsetof "$file" ;;
	esac > "$log" 2>&1 && exit 0
	echo "no compila $name:"; grep -m5 -E "error|Error" "$log" || tail -n 5 "$log"
	exit 1
fi

SOURCE="$1"; list="$2"; claim; out="$MUSE_LINUX_WORK/runtime"
mkdir -p "$out/obj" "$out/log" "$out/imports"; renew "$out" obj
# Todo libil2cpp y lo mismo que il2cpp.exe compila de sus externos: bdwgc entra entero por extra/gc.c.
( cd "$SOURCE" && { find libil2cpp -name '*.cpp'; echo external/bdwgc/extra/gc.c; echo external/bdwgc/extra/krait_signal_handler.c
	find external/zlib -maxdepth 1 -name '*.c'; echo external/xxHash/xxhash.c; echo external/xamarin-android/xamarin_getifaddrs.c
	echo compat/xenon_gc.c; echo compat/xenon_os.cpp; } | LC_ALL=C sort ) > "$out/files.txt"

# Un encabezado o una opción cambian todo; un .c de bdwgc, solo su objeto.
newest() { find "$@" -type f -printf '%T@ %p\n' | sort -n | tail -n 1 | cut -d' ' -f2-; }
common="$(newest "$here/include" "$here/flags/runtime.flags" "$here/flags.sh" "$here/cc.sh" "$here/dot64.sed")"
header="$(find "$SOURCE" -name '*.h' -type f -printf '%T@ %p\n' | sort -n | tail -n 1 | cut -d' ' -f2-)"
collector="$(newest "$SOURCE/external/bdwgc")"
while read -r name; do
	obj="$out/obj/$name.o"
	case "$name" in compat/*) file="$here/${name#compat/}" ;; */bdwgc/*) file="$collector" ;; *) file="$SOURCE/$name" ;; esac
	[ -f "$obj" ] && [ "$obj" -nt "$file" ] && [ "$obj" -nt "$common" ] && [ "$obj" -nt "$header" ] || printf '%s\n' "$name"
done < "$out/files.txt" > "$out/pending.txt"
echo "libil2cpp: $(wc -l < "$out/files.txt") archivos, $(wc -l < "$out/pending.txt") por compilar"
xargs -d '\n' -r -a "$out/pending.txt" -P "${JOBS:-4}" -I{} bash "$here/build.sh" --one "$out" "$SOURCE" {} || exit 1

# Las dos funciones del kernel que xsdk no importa.
rm -f "$out"/imports/*
python3 "$XSDK/tools/gen_imports.py" "$here/imports.txt" "$out/imports" > /dev/null || exit 1
for i in "$out"/imports/*.S; do "$XSDK_TOOLCHAIN/bin/powerpc-xsdk-elf-gcc" -mcpu=cell -Wa,-mregnames -c "$i" -o "${i%.S}.o" || exit 1; done

{ sed "s#.*#$out/obj/&.o#" "$out/files.txt"; ls "$out"/imports/*.o; } > "$out/objects.rsp"
cp "$out/objects.rsp" "$list"
echo "$(wc -l < "$list") objetos en $out"
