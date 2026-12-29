#!/usr/bin/env bash
# Compilador de la consola con las correcciones que necesita GCC 15.3. Lo usan todos los pasos que compilan.
#   cc.sh <gcc|g++> <objeto> <opciones y fuente...>
# Lee XSDK_TOOLCHAIN (por defecto, $HOME/xsdk-gcc). Los textos con la ruta de una fuente pierden las carpetas MUSE_ROOT y MUSE_WORK,
# que son del equipo de cada uno. Si falla o se corta no deja un objeto a medias.
set -o pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cc="${XSDK_TOOLCHAIN:-$HOME/xsdk-gcc}/bin/powerpc-xsdk-elf-$1"; obj="$2"; shift 2
map=(); for p in "${MUSE_ROOT:-}" "${MUSE_WORK:-}"; do [ -z "$p" ] || map+=("-ffile-prefix-map=$p/="); done
# -fno-branch-count-reg: los bucles con contador de hardware salen mal calculados. -fno-strict-aliasing y -fsigned-char: como
# compila Unity. -ffp-contract=off: los mismos redondeos que en PC. -dp anota cada instrucción con su patrón, que es lo que lee dot64.sed.
"$cc" -pipe "$@" "${map[@]}" -fno-branch-count-reg -fno-strict-aliasing -fsigned-char -ffp-contract=off -dp -S -o - \
	| sed -E -f "$here/dot64.sed" | "$cc" -mcpu=cell -x assembler -c - -o "$obj.part" && mv -f "$obj.part" "$obj" || { rm -f "$obj" "$obj.part"; exit 1; }
