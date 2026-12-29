# Corrige las comparaciones incluidas de 64 bits. La consola corre en modo de 32 bits: una instrucción con punto deja en cr0 la
# comparación de la mitad baja. Con -dp GCC anota el patrón; si es de 64 bits (...di...) se repite la comparación entera.
# No hace falta tras ext*. (el signo ya está extendido) ni tras andi. (el resultado es menor de 2^16).
# Las escrituras condicionales (stwcx., stdcx.) usan cr0 para decir si se hicieron: no se tocan.
/^\t(ext[a-z]+\.|andi\.|st[bhwd]cx\.)/b
/^\t[a-z]+\. +[0-9]+,.*# [0-9]+\t\[c=[0-9]+ l=[0-9]+\] +[*a-z0-9_]*di/{
p
s/^\t[a-z]+\. +([0-9]+),.*$/\tcmpdi 0,\1,0\t# muse_dot64/
}
