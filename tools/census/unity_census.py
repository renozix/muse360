#!/usr/bin/env python3
"""Censo de AssetBundles UnityFS sin dependencias externas.

Lee solo metadatos (cabeceras, tabla de tipos, tabla de objetos) de los bundles
de una instalación propia de un juego Unity y resume qué contiene: grupos de
bundles, compresión, clases de objeto, formatos de textura y audio.

No extrae ni copia contenido del juego. Sirve para planear el conversor.

Uso:
    python unity_census.py <carpeta_con_bundles> [--per-group 12] [--deep NOMBRE ...]
                           [--json salida.json] [--full]
"""
import argparse
import collections
import json
import lzma
import os
import struct
import sys
import time
from concurrent.futures import ProcessPoolExecutor

# Tabla de cadenas comunes de Unity: los offsets son la suma acumulada de
# len(cadena) + 1, así que basta con la lista en orden.
_COMMON_LIST = [
    "AABB", "AnimationClip", "AnimationCurve", "AnimationState", "Array", "Base",
    "BitField", "bitset", "bool", "char", "ColorRGBA", "Component", "data", "deque",
    "double", "dynamic_array", "FastPropertyName", "first", "float", "Font",
    "GameObject", "Generic Mono", "GradientNEW", "GUID", "GUIStyle", "int", "list",
    "long long", "map", "Matrix4x4f", "MdFour", "MonoBehaviour", "MonoScript",
    "m_ByteSize", "m_Curve", "m_EditorClassIdentifier", "m_EditorHideFlags",
    "m_Enabled", "m_ExtensionPtr", "m_GameObject", "m_Index", "m_IsArray",
    "m_IsStatic", "m_MetaFlag", "m_Name", "m_ObjectHideFlags", "m_PrefabInternal",
    "m_PrefabParentObject", "m_Script", "m_StaticEditorFlags", "m_Type", "m_Version",
    "Object", "pair", "PPtr<Component>", "PPtr<GameObject>", "PPtr<Material>",
    "PPtr<MonoBehaviour>", "PPtr<MonoScript>", "PPtr<Object>", "PPtr<Prefab>",
    "PPtr<Sprite>", "PPtr<TextAsset>", "PPtr<Texture>", "PPtr<Texture2D>",
    "PPtr<Transform>", "Prefab", "Quaternionf", "Rectf", "RectInt", "RectOffset",
    "second", "set", "short", "size", "SInt16", "SInt32", "SInt64", "SInt8",
    "staticvector", "string", "TextAsset", "TextMesh", "Texture", "Texture2D",
    "Transform", "TypelessData", "UInt16", "UInt32", "UInt64", "UInt8",
    "unsigned int", "unsigned long long", "unsigned short", "vector", "Vector2f",
    "Vector3f", "Vector4f", "m_ScriptingClassIdentifier", "Gradient", "Type*",
    "int2_storage", "int3_storage", "BoundsInt", "m_CorrespondingSourceObject",
    "m_PrefabInstance", "m_PrefabAsset", "FileSize", "Hash128",
]
COMMON = {}
_off = 0
for _s in _COMMON_LIST:
    COMMON[_off] = _s
    _off += len(_s) + 1
_BY_NAME = {v: k for k, v in COMMON.items()}
assert _BY_NAME["m_Name"] == 427 and _BY_NAME["string"] == 840 and _BY_NAME["vector"] == 981

CLASS_NAMES = {
    1: "GameObject", 4: "Transform", 20: "Camera", 21: "Material", 23: "MeshRenderer",
    28: "Texture2D", 33: "MeshFilter", 43: "Mesh", 48: "Shader", 49: "TextAsset",
    74: "AnimationClip", 82: "AudioSource", 83: "AudioClip", 84: "RenderTexture",
    91: "AnimatorController", 95: "Animator", 96: "TrailRenderer", 102: "TextMesh",
    111: "Animation", 114: "MonoBehaviour", 115: "MonoScript", 120: "LineRenderer",
    128: "Font", 137: "SkinnedMeshRenderer", 142: "AssetBundle", 150: "PreloadData",
    152: "MovieTexture", 198: "ParticleSystem", 199: "ParticleSystemRenderer",
    212: "SpriteRenderer", 213: "Sprite", 221: "AnimatorOverrideController",
    222: "CanvasRenderer", 223: "Canvas", 224: "RectTransform", 225: "CanvasGroup",
    290: "AssetBundleManifest", 329: "VideoClip", 328: "VideoPlayer",
    331: "SpriteMask", 687078895: "SpriteAtlas", 1839735485: "Tilemap",
}
TEXTURE_FORMATS = {
    1: "Alpha8", 2: "ARGB4444", 3: "RGB24", 4: "RGBA32", 5: "ARGB32", 7: "RGB565",
    9: "R16", 10: "DXT1", 12: "DXT5", 13: "RGBA4444", 14: "BGRA32", 17: "RGBAHalf",
    20: "RGBAFloat", 24: "BC6H", 25: "BC7", 26: "BC4", 27: "BC5",
    28: "DXT1Crunched", 29: "DXT5Crunched", 34: "ETC_RGB4", 47: "ETC2_RGBA8",
    48: "ASTC_4x4", 49: "ASTC_5x5", 50: "ASTC_6x6", 62: "RG16", 63: "R8",
    64: "ETC_RGB4Crunched", 65: "ETC2_RGBA8Crunched",
}
AUDIO_FORMATS = {0: "PCM", 1: "Vorbis", 2: "ADPCM", 3: "MP3", 4: "VAG", 5: "HEVAG",
                 6: "XMA", 7: "AAC", 8: "GCADPCM", 9: "ATRAC9"}
AUDIO_LOAD = {0: "DecompressOnLoad", 1: "CompressedInMemory", 2: "Streaming"}

PRIMS = {
    "SInt8": "b", "UInt8": "B", "char": "B", "bool": "?",
    "short": "h", "SInt16": "h", "UInt16": "H", "unsigned short": "H",
    "int": "i", "SInt32": "i", "unsigned int": "I", "UInt32": "I", "Type*": "I",
    "long long": "q", "SInt64": "q", "UInt64": "Q", "unsigned long long": "Q",
    "FileSize": "Q", "float": "f", "double": "d",
}


def lz4_block(src, usize):
    dst = bytearray()
    i, n = 0, len(src)
    while i < n:
        tok = src[i]
        i += 1
        ll = tok >> 4
        if ll == 15:
            while True:
                b = src[i]
                i += 1
                ll += b
                if b != 255:
                    break
        dst += src[i:i + ll]
        i += ll
        if i >= n:
            break
        off = src[i] | (src[i + 1] << 8)
        i += 2
        ml = tok & 15
        if ml == 15:
            while True:
                b = src[i]
                i += 1
                ml += b
                if b != 255:
                    break
        ml += 4
        start = len(dst) - off
        if off >= ml:
            dst += dst[start:start + ml]
        else:
            pat = bytes(dst[start:])
            dst += (pat * (ml // off + 1))[:ml]
    if len(dst) != usize:
        raise ValueError("LZ4: tamaño %d != %d" % (len(dst), usize))
    return bytes(dst)


def lzma_raw(src, usize):
    props = src[0]
    lc, rem = props % 9, props // 9
    lp, pb = rem % 5, rem // 5
    dict_size = struct.unpack_from("<I", src, 1)[0]
    dec = lzma.LZMADecompressor(lzma.FORMAT_RAW, filters=[{
        "id": lzma.FILTER_LZMA1, "dict_size": dict_size, "lc": lc, "lp": lp, "pb": pb}])
    return dec.decompress(src[5:], usize)


def decompress(raw, usize, kind):
    if kind == 0:
        return raw
    if kind == 1:
        return lzma_raw(raw, usize)
    if kind in (2, 3):
        return lz4_block(raw, usize)
    raise ValueError("compresión desconocida %d" % kind)


def cstr(buf, pos):
    end = buf.index(b"\0", pos)
    return buf[pos:end].decode("utf-8", "replace"), end + 1


class Bundle:
    """Índice de un archivo UnityFS: bloques y nodos, con lectura por rango."""

    def __init__(self, path):
        self.path = path
        with open(path, "rb") as f:
            head = f.read(512)
            sig, p = cstr(head, 0)
            if sig != "UnityFS":
                raise ValueError("no es UnityFS: %r" % sig)
            self.version = struct.unpack_from(">I", head, p)[0]
            p += 4
            self.player, p = cstr(head, p)
            self.revision, p = cstr(head, p)
            self.size, csize, usize, self.flags = struct.unpack_from(">qIII", head, p)
            p += 20
            if self.version >= 7:
                p = (p + 15) & ~15
            if self.flags & 0x80:
                f.seek(self.size - csize)
            else:
                f.seek(p)
            info = decompress(f.read(csize), usize, self.flags & 0x3F)
            self._base = p if self.flags & 0x80 else p + csize
        q = 16
        n = struct.unpack_from(">i", info, q)[0]
        q += 4
        self.blocks = []
        for _ in range(n):
            self.blocks.append(struct.unpack_from(">IIH", info, q))
            q += 10
        n = struct.unpack_from(">i", info, q)[0]
        q += 4
        self.nodes = []
        for _ in range(n):
            off, size, fl = struct.unpack_from(">qqI", info, q)
            q += 20
            name, q = cstr(info, q)
            self.nodes.append((off, size, fl, name))
        self.usize = sum(b[0] for b in self.blocks)
        self.block_kinds = sorted({b[2] & 0x3F for b in self.blocks})
        self.data_start = None

    def _read(self, f, base, offset, length):
        out = []
        upos, cpos = 0, base
        end = offset + length
        for u, c, fl in self.blocks:
            if upos + u > offset and upos < end:
                f.seek(cpos)
                out.append(decompress(f.read(c), u, fl & 0x3F))
                first = upos if len(out) == 1 else first
            if upos >= end:
                break
            upos += u
            cpos += c
        data = b"".join(out)
        return data[offset - first: offset - first + length]

    def read(self, offset, length):
        """Lee [offset, offset+length) del flujo descomprimido."""
        with open(self.path, "rb") as f:
            if self.data_start is None:
                # Algunas revisiones alinean el inicio de datos a 16 bytes.
                cands = [self._base, (self._base + 15) & ~15]
                for cand in dict.fromkeys(cands):
                    try:
                        probe = self._read(f, cand, self.main_node()[0], 20)
                        ver = struct.unpack_from(">I", probe, 8)[0]
                        if 5 <= ver <= 40:
                            self.data_start = cand
                            break
                    except Exception:
                        continue
                if self.data_start is None:
                    raise ValueError("no se pudo ubicar el inicio de datos")
            return self._read(f, self.data_start, offset, length)

    def main_node(self):
        for node in self.nodes:
            if not node[3].endswith((".resS", ".resource")):
                return node
        raise ValueError("bundle sin archivo serializado")


class Reader:
    def __init__(self, buf, endian, pos=0):
        self.buf, self.e, self.pos = buf, endian, pos

    def u(self, fmt):
        v = struct.unpack_from(self.e + fmt, self.buf, self.pos)
        self.pos += struct.calcsize(self.e + fmt)
        return v[0] if len(v) == 1 else v

    def align(self, n=4):
        self.pos = (self.pos + n - 1) & ~(n - 1)

    def cstr(self):
        s, self.pos = cstr(self.buf, self.pos)
        return s


Node = collections.namedtuple("Node", "level is_array type name size meta")


class SerializedFile:
    """Metadatos de un archivo serializado: tipos (con typetree) y objetos."""

    def __init__(self, bundle):
        off, size, _, self.name = bundle.main_node()
        self.node_off = off
        head = bundle.read(off, 48)
        msize, fsize, self.version, doff = struct.unpack_from(">IIII", head, 0)
        endian = head[16]
        hlen = 20
        if self.version >= 22:
            msize = struct.unpack_from(">I", head, 20)[0]
            fsize, doff = struct.unpack_from(">qq", head, 24)
            hlen = 48
        self.data_offset = doff
        self.endian = ">" if endian else "<"
        r = Reader(bundle.read(off + hlen, msize), self.endian)
        v = self.version
        self.unity = r.cstr() if v >= 7 else ""
        self.platform = r.u("i") if v >= 8 else 0
        self.has_typetree = bool(r.u("?")) if v >= 13 else False
        self.types = []
        for _ in range(r.u("i")):
            cid = r.u("i")
            if v >= 16:
                r.u("B")
            if v >= 17:
                r.u("h")
            if v >= 13:
                if (v < 16 and cid < 0) or (v >= 16 and cid == 114):
                    r.pos += 16
                r.pos += 16
            nodes = None
            if self.has_typetree:
                ncount, ssize = r.u("ii")
                nlen = 32 if v >= 19 else 24
                raw = r.buf[r.pos:r.pos + ncount * nlen]
                r.pos += ncount * nlen
                strs = r.buf[r.pos:r.pos + ssize]
                r.pos += ssize
                nodes = []
                for i in range(ncount):
                    _ver, lvl, flags, toff, noff, bsz, _idx, meta = struct.unpack_from(
                        self.endian + "HBBIIiii", raw, i * nlen)
                    nodes.append(Node(lvl, flags & 1, self._s(strs, toff),
                                      self._s(strs, noff), bsz, meta))
                if v >= 21:
                    deps = r.u("i")
                    r.pos += 4 * deps
            self.types.append((cid, nodes))
        self.objects = []
        for _ in range(r.u("i")):
            r.align(4)
            path_id = r.u("q") if v >= 14 else r.u("i")
            start = r.u("q") if v >= 22 else r.u("I")
            size, tid = r.u("Ii")
            self.objects.append((path_id, start, size, tid))

    @staticmethod
    def _s(local, off):
        if off & 0x80000000:
            return COMMON.get(off & 0x7FFFFFFF, "?%d" % (off & 0x7FFFFFFF))
        return cstr(local, off)[0]


def read_tree(nodes, i, r):
    """Lee un valor genérico según el typetree. Devuelve (valor, siguiente_indice)."""
    node = nodes[i]
    j = i + 1
    while j < len(nodes) and nodes[j].level > node.level:
        j += 1
    align = node.meta & 0x4000
    t = node.type
    if t in PRIMS and j == i + 1:
        val = r.u(PRIMS[t])
    elif t == "string":
        n = r.u("i")
        raw = r.buf[r.pos:r.pos + n]
        r.pos += n
        val = {"len": n, "head": raw[:96]}
        align = True
    elif t == "TypelessData":
        n = r.u("i")
        r.pos += n
        val = {"bytes": n}
        align = True
    elif i + 1 < j and nodes[i + 1].is_array:
        arr = nodes[i + 1]
        align = align or (arr.meta & 0x4000)
        n = r.u("i")
        elem = i + 3
        en = nodes[elem]
        if en.type in PRIMS and (elem + 1 == j):
            r.pos += n * struct.calcsize(PRIMS[en.type])
            val = {"count": n, "of": en.type}
        else:
            first = []
            for k in range(n):
                item, _ = read_tree(nodes, elem, r)
                if k < 3:
                    first.append(item)
            val = {"count": n, "of": en.type, "first": first}
    else:
        val = {}
        k = i + 1
        while k < j:
            name = nodes[k].name
            val[name], k = read_tree(nodes, k, r)
    if align:
        r.align(4)
    return val, j


def text(v):
    if isinstance(v, dict) and "head" in v:
        return v["head"].decode("utf-8", "replace")
    return str(v)


def group_of(filename):
    base = os.path.basename(filename)
    return base.split("_assets_")[0] if "_assets_" in base else base.rsplit(".", 1)[0]


def scan_one(path):
    """Censo ligero de un bundle: cabecera + tabla de tipos/objetos."""
    out = {"file": os.path.basename(path), "fsize": os.path.getsize(path)}
    try:
        b = Bundle(path)
        out.update(usize=b.usize, revision=b.revision, fmt=b.version,
                   kinds=b.block_kinds, nodes=[n[3].rsplit(".", 1)[-1] if "." in n[3]
                                               else "serialized" for n in b.nodes])
        sf = SerializedFile(b)
        counts = collections.Counter()
        for _pid, _start, _size, tid in sf.objects:
            counts[sf.types[tid][0]] += 1
        out.update(sver=sf.version, typetree=sf.has_typetree, platform=sf.platform,
                   classes=dict(counts))
    except Exception as exc:  # se informa, no se oculta
        out["error"] = "%s: %s" % (type(exc).__name__, exc)
    return out


def deep_one(path, limit_mb=96):
    """Lee objetos con typetree y resume formatos. No guarda contenido."""
    b = Bundle(path)
    lines = ["== %s (%.1f MB en disco, %.1f MB descomprimido, rev %s)" % (
        os.path.basename(path), os.path.getsize(path) / 1e6, b.usize / 1e6, b.revision)]
    lines.append("   nodos: " + ", ".join("%s[%d]" % (n[3], n[1]) for n in b.nodes))
    if b.usize > limit_mb * 1e6:
        lines.append("   (omitido: supera %d MB)" % limit_mb)
        return lines
    sf = SerializedFile(b)
    lines.append("   serializado v%d, typetree=%s, plataforma=%d, objetos=%d" % (
        sf.version, sf.has_typetree, sf.platform, len(sf.objects)))
    if not sf.has_typetree:
        lines.append("   sin typetree: MonoBehaviour no legible sin DLLs")
        return lines
    node = b.main_node()
    data = b.read(node[0], node[1])
    shown = collections.Counter()
    mono_shapes = {}
    for _pid, start, size, tid in sf.objects:
        cid, nodes = sf.types[tid]
        cname = CLASS_NAMES.get(cid, "class%d" % cid)
        if cid not in (28, 83, 49, 114, 115, 213, 687078895, 43, 74):
            continue
        shown[cname] += 1
        if shown[cname] > 6 and cid != 114:
            continue
        r = Reader(data, sf.endian, sf.data_offset + start)
        try:
            v, _ = read_tree(nodes, 0, r)
        except Exception as exc:
            lines.append("   %s: error de lectura %s" % (cname, exc))
            continue
        name = text(v.get("m_Name", ""))
        if cid == 28:
            sd = v.get("m_StreamData", {})
            lines.append("   Texture2D %-34s %dx%d %s mips=%s datos=%s stream=%s" % (
                name[:34], v.get("m_Width"), v.get("m_Height"),
                TEXTURE_FORMATS.get(v.get("m_TextureFormat"), v.get("m_TextureFormat")),
                v.get("m_MipCount"), v.get("image data", {}).get("bytes"),
                sd.get("size")))
        elif cid == 83:
            res = v.get("m_Resource", {})
            lines.append("   AudioClip %-34s %sch %sHz %sbit %.1fs %s %s recurso=%s" % (
                name[:34], v.get("m_Channels"), v.get("m_Frequency"),
                v.get("m_BitsPerSample"), v.get("m_Length", 0.0),
                AUDIO_FORMATS.get(v.get("m_CompressionFormat"), v.get("m_CompressionFormat")),
                AUDIO_LOAD.get(v.get("m_LoadType"), v.get("m_LoadType")), res.get("m_Size")))
        elif cid == 49:
            s = v.get("m_Script", {})
            head = "".join(chr(c) if 32 <= c < 127 else "." for c in s.get("head", b"")[:56])
            lines.append("   TextAsset %-34s %d bytes inicio=%r" % (name[:34], s.get("len", 0), head))
        elif cid == 115:
            lines.append("   MonoScript %s.%s (%s)" % (text(v.get("m_Namespace", "")),
                                                    text(v.get("m_ClassName", "")),
                                                    text(v.get("m_AssemblyName", ""))))
        elif cid == 114:
            fields = tuple("%s:%s" % (n.name, n.type) for n in nodes if n.level == 1)
            key = fields[4:] if len(fields) > 4 else fields
            if key not in mono_shapes:
                mono_shapes[key] = [0, name, size]
            mono_shapes[key][0] += 1
        elif cid in (213, 687078895, 43, 74) and shown[cname] <= 2:
            lines.append("   %s %s (%d bytes)" % (cname, name[:40], size))
    for key, (count, name, size) in mono_shapes.items():
        lines.append("   MonoBehaviour x%d (ej. %r, %d bytes) campos: %s" % (
            count, name[:30], size, ", ".join(key)[:900]))
    lines.append("   totales: " + ", ".join("%s=%d" % kv for kv in sorted(shown.items())))
    return lines


def pick(files, per_group):
    groups = collections.defaultdict(list)
    for f in files:
        groups[group_of(f)].append(f)
    chosen = []
    for g, items in groups.items():
        items.sort()
        if per_group and len(items) > per_group:
            step = len(items) / per_group
            items = [items[int(k * step)] for k in range(per_group)]
        chosen.extend(items)
    return groups, chosen


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("folder")
    ap.add_argument("--per-group", type=int, default=12,
                    help="bundles muestreados por grupo (0 = todos)")
    ap.add_argument("--full", action="store_true", help="censo completo, sin muestreo")
    ap.add_argument("--deep", nargs="*", default=[],
                    help="subcadenas de nombre de bundle para inspección detallada")
    ap.add_argument("--top", type=int, default=45, help="grupos a listar")
    ap.add_argument("--json", help="guardar resultado en JSON")
    ap.add_argument("--workers", type=int, default=max(2, (os.cpu_count() or 4) - 2))
    args = ap.parse_args()
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

    t0 = time.time()
    files = [os.path.join(dp, f) for dp, _dn, fn in os.walk(args.folder)
             for f in fn if f.endswith(".bundle")]
    if not files:
        sys.exit("no se encontraron .bundle en " + args.folder)
    groups, chosen = pick(files, 0 if args.full else args.per_group)
    print("bundles: %d (%.2f GB) en %d grupos; muestreados: %d" % (
        len(files), sum(os.path.getsize(f) for f in files) / 1e9, len(groups), len(chosen)))

    with ProcessPoolExecutor(args.workers) as ex:
        results = list(ex.map(scan_one, chosen, chunksize=8))

    errors = [r for r in results if "error" in r]
    ok = [r for r in results if "error" not in r]
    print("leídos: %d, con error: %d (%.0f s)" % (len(ok), len(errors), time.time() - t0))
    for r in errors[:8]:
        print("  ERROR %s -> %s" % (r["file"], r["error"]))

    for label, key in (("revisión Unity", "revision"), ("formato UnityFS", "fmt"),
                       ("versión serializada", "sver"), ("typetree", "typetree"),
                       ("plataforma", "platform")):
        print("%s: %s" % (label, dict(collections.Counter(r[key] for r in ok))))
    print("compresión de bloques: %s" % dict(collections.Counter(
        tuple(r["kinds"]) for r in ok)))

    classes = collections.Counter()
    for r in ok:
        for cid, n in r["classes"].items():
            classes[cid] += n
    print("\nobjetos por clase (muestra):")
    for cid, n in classes.most_common(28):
        print("  %-26s %d" % (CLASS_NAMES.get(cid, "class%d" % cid), n))

    per_group = collections.defaultdict(lambda: {"n": 0, "bytes": 0})
    for f in files:
        g = per_group[group_of(f)]
        g["n"] += 1
        g["bytes"] += os.path.getsize(f)
    sample_classes = collections.defaultdict(collections.Counter)
    for r in ok:
        for cid, n in r["classes"].items():
            sample_classes[group_of(r["file"])][CLASS_NAMES.get(cid, "class%d" % cid)] += n
    print("\ngrupos por tamaño en disco:")
    ranked = sorted(per_group.items(), key=lambda kv: -kv[1]["bytes"])
    for g, st in ranked[:args.top]:
        top = ", ".join("%s=%d" % kv for kv in sample_classes[g].most_common(4))
        print("  %-34s %5d bundles %8.1f MB  %s" % (g[:34], st["n"], st["bytes"] / 1e6, top))
    rest = ranked[args.top:]
    if rest:
        print("  (otros %d grupos: %d bundles, %.1f MB)" % (
            len(rest), sum(s["n"] for _g, s in rest), sum(s["bytes"] for _g, s in rest) / 1e6))

    for pat in args.deep:
        hits = sorted(f for f in files if pat in os.path.basename(f))
        if not hits:
            print("\n(sin bundles que contengan %r)" % pat)
            continue
        print()
        try:
            print("\n".join(deep_one(hits[0])))
        except Exception as exc:
            print("== %s: ERROR %s: %s" % (os.path.basename(hits[0]), type(exc).__name__, exc))

    if args.json:
        with open(args.json, "w", encoding="utf-8") as fh:
            json.dump({"groups": {g: s for g, s in per_group.items()}, "bundles": results},
                      fh, indent=1)
        print("\nJSON: %s" % args.json)
    print("\ntiempo total: %.0f s" % (time.time() - t0))


if __name__ == "__main__":
    main()
