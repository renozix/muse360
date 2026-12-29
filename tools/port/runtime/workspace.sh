#!/usr/bin/env bash
# Para incluir con source: cuida la carpeta de trabajo de Linux. Ejecutado, escribe la huella del compilador y de xsdk.
# Lee MUSE_LINUX_WORK, MUSE_WORK, XSDK_ROOT y XSDK_TOOLCHAIN.
toolchain() {
	stat -c '%s %Y' "$XSDK_TOOLCHAIN"/bin/powerpc-xsdk-elf-{gcc,as} "$XSDK_TOOLCHAIN"/libexec/gcc/*/*/cc1{,plus} \
		"$XSDK_ROOT"/build/libxsdk.a "$XSDK_ROOT"/src/xsdk.ld "$XSDK_ROOT"/build/host/libxsc.so 2>&1 | sha256sum | cut -c1-64
}
# Los objetos de dos copias del repositorio no se pueden mezclar: la carpeta es de quien la usa primero. Tiene que empezar vacía, porque
# aquí se borran objetos: así nunca se toca nada ajeno.
claim() {
	local file="$MUSE_LINUX_WORK/owner.txt"
	mkdir -p "$MUSE_LINUX_WORK" || exit 1
	if [ ! -f "$file" ]; then
		[ -z "$(ls -A "$MUSE_LINUX_WORK")" ] || { echo "$MUSE_LINUX_WORK no está vacía y no se sabe de quién es. Bórrala si no guarda nada tuyo, o indica otra en MUSE_LINUX_WORK"; exit 1; }
		printf '%s\n' "$MUSE_WORK" > "$file"
	fi
	[ "$(cat "$file")" = "$MUSE_WORK" ] && return
	echo "$MUSE_LINUX_WORK guarda los objetos de otra copia ($(cat "$file")). Indica otra carpeta en MUSE_LINUX_WORK o, si esa copia ya no existe, borra la carpeta entera"
	exit 1
}
# renew <carpeta> <subcarpetas>: con otro compilador u otro xsdk no vale nada de lo anterior, y se vacían.
renew() {
	local folder="$1" now sub file; shift
	for file in "$XSDK_TOOLCHAIN/bin/powerpc-xsdk-elf-gcc" "$XSDK_ROOT/build/libxsdk.a"; do      # una ruta mal escrita no es otro compilador
		[ -f "$file" ] || { echo "falta $file: revisa XSDK_ROOT y XSDK_TOOLCHAIN"; exit 1; }
	done
	now="$(toolchain)"
	[ "$now" = "$(cat "$folder/toolchain.txt" 2>/dev/null)" ] && return
	for sub; do rm -rf "${folder:?}/$sub"; mkdir -p "$folder/$sub"; done
	printf '%s\n' "$now" > "$folder/toolchain.txt"
}
if [ "${BASH_SOURCE[0]}" = "$0" ]; then toolchain; fi
