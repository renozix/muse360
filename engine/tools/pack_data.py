# Junta lo horneado en un solo archivo con índice, datos.mdp: en la consola abrir un archivo es lento y así se abre uno.
#   pack_data.py <carpeta con tipos.mue y d/> <carpeta de salida>
# Formato, todo big-endian: MDP1, u32 versión 1, u32 entradas, u32 tamaño; entradas ordenadas {u64 huella, u32 posición, u32 tamaño};
# después cada archivo, en múltiplos de 2048 (los recursos ya van alineados a eso dentro del suyo).
import glob, os, struct, sys


def fnv(t):
    h = 0xcbf29ce484222325
    for x in t: h = (h ^ x) * 0x100000001b3 & (1 << 64) - 1
    return h


def main():
    de, a = sys.argv[1:3]; os.makedirs(a, exist_ok=True); fin = os.path.join(a, 'datos.mdp')
    lista = [(int(os.path.basename(r)[:16], 16), r) for r in glob.glob(os.path.join(de, 'd', '*', '*.mub'))] + [(fnv(b'tipos.mue'), os.path.join(de, 'tipos.mue'))]
    lista.sort(); assert len({h for h, _ in lista}) == len(lista), 'huellas repetidas'
    p = 16 + 16 * len(lista); tabla = b''
    for h, r in lista: p = p + 2047 & ~2047; t = os.path.getsize(r); tabla += struct.pack('>QII', h, p, t); p += t
    # FATX no admite archivos de 4 GB, y las posiciones de lectura de la consola tienen signo.
    if p >= 1 << 31: sys.exit('no cabe en un archivo: %d bytes' % p)
    with open(fin + '.parte', 'wb') as f:
        f.write(b'MDP1' + struct.pack('>III', 1, len(lista), p) + tabla)
        for _, r in lista:
            f.write(bytes(-f.tell() % 2048))
            with open(r, 'rb') as g:
                while b := g.read(1 << 20): f.write(b)
        assert f.tell() == p
    os.replace(fin + '.parte', fin); print('archivos', len(lista), 'bytes', p)


main()
