#!/usr/bin/env bash
# Escribe funciones vacías para lo que el enlace no encuentra: bibliotecas nativas que el juego declara y que no existen en la consola.
#   stubs.sh <símbolos> <stubs.c>
# <símbolos> es el registro del enlazador (undefined reference to `nombre') o una lista con un nombre por línea. La lista sale de cada juego y no
# se publica. Cada función anota que se la llamó y devuelve 0.
#
# Solo vale para nombres de C ajenos. Si falta un símbolo de C++ o uno nuestro (del motor, de libil2cpp o de xsdk) el enlace está mal, y una función
# vacía lo escondería: en ese caso no escribe nada, los enumera y termina con error.
set -u
if grep -q "undefined reference" "$1"; then names="$(sed -nE "s/.*undefined references? to \`(.*)'.*/\\1/p" "$1")"; else names="$(tr -d '\r' < "$1")"; fi
names="$(printf '%s\n' "$names" | grep . | LC_ALL=C sort -u)"
ours="$(printf '%s\n' "$names" | grep -vE '^[A-Za-z_][A-Za-z0-9_]*$|^$'; printf '%s\n' "$names" | grep -E '^(_Z|_*(muse|xenon|xsdk|il2cpp|GC)_)')"
if [ -n "$ours" ]; then
	echo "faltan símbolos que no son de una biblioteca nativa del juego:"; printf '%s\n' "$ours" | sort -u | head -20
	exit 1
fi
{	echo '/* Generado por stubs.sh: funciones nativas externas que no existen en la consola. */'
	echo '#include "xsdk/log.h"'
	echo 'unsigned muse_stub_calls;'
	echo '#define STUB(n) long long n(void); long long n(void) { if (muse_stub_calls++ < 40) xsdk_log_write("sustituto: %s", #n); return 0; }'
	[ -z "$names" ] || printf 'STUB(%s)\n' $names
} > "$2"
echo "funciones vacías: $(grep -c '^STUB' "$2")"
