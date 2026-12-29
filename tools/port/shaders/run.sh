#!/usr/bin/env bash
# Corre en Linux un módulo de muse_port/shaders, que necesita el compilador o el simulador de xsdk: run.sh compile|check <argumentos>
# Con ready solo comprueba que están los dos.
set -eu
module="$1"
shift
library="$XSDK_ROOT/build/host/libxsc.so"
[ -f "$library" ] || { echo "falta $library: compila xsdk con make en su carpeta"; exit 1; }
[ -x "$XSDK_TOOLCHAIN/bin/glslang" ] || { echo "falta $XSDK_TOOLCHAIN/bin/glslang: indica en XSDK_TOOLCHAIN la carpeta del compilador de xsdk"; exit 1; }
[ "$module" != ready ] || { echo listo; exit 0; }
export PYTHONPATH="$MUSE_ROOT/tools/port" PYTHONDONTWRITEBYTECODE=1
exec python3 -m "muse_port.shaders.$module" "$@"
