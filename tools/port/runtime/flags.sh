# Para incluir con source: read_flags <archivo .flags> deja sus opciones en flags (C++) y cflags (C).
# Lee SOURCE, COMPAT, XSDK y CPP para los nombres entre arrobas.
read_flags() {
	local f lines
	mapfile -t lines < <(tr -d '\r' < "$1" | grep -vE '^[[:space:]]*(#|$)')
	flags=() cflags=()
	for f in "${lines[@]}"; do
		f="${f//@SOURCE@/"${SOURCE:-}"}"; f="${f//@COMPAT@/"${COMPAT:-}"}"; f="${f//@XSDK@/"${XSDK:-}"}"; f="${f//@CPP@/"${CPP:-}"}"
		flags+=("$f")
		case "$f" in -std=*|-fno-rtti|-fno-threadsafe-statics) ;; *) cflags+=("$f") ;; esac
	done
}
