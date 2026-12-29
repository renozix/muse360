#!/usr/bin/env bash
# Mira si el compilador y xsdk están completos. Una línea por cosa: nombre|1 o 0|detalle.
X="${XSDK_ROOT:-$HOME/xsdk}"; T="${XSDK_TOOLCHAIN:-$HOME/xsdk-gcc}"
v="$("$T/bin/powerpc-xsdk-elf-g++" -dumpfullversion 2>/dev/null)"
case "$v" in
	15.*) echo "Compilador de la consola|1|GCC $v en $T" ;;
	"") echo "Compilador de la consola|0|no está en $T: se construye con tools/toolchain/build.sh de xsdk, o se indica en XSDK_TOOLCHAIN" ;;
	*) echo "Compilador de la consola|0|GCC $v, y las correcciones de cc.sh son para GCC 15" ;;
esac
missing=
for f in build/libxsdk.a src/xsdk.ld include/xsdk/kernel.h tools/gen_imports.py tools/elf2xex.py; do [ -f "$X/$f" ] || missing="$missing $f"; done
[ -z "$missing" ] && echo "xsdk|1|$X" || echo "xsdk|0|falta en $X:$missing. Descárgalo ahí y compílalo con make, o indica su carpeta en XSDK_ROOT"
missing=
for p in python3 make awk sed xargs; do command -v "$p" > /dev/null || missing="$missing $p"; done
[ -z "$missing" ] && echo "Programas de Linux|1|python3, make y los básicos" || echo "Programas de Linux|0|falta:$missing (sudo apt install)"
