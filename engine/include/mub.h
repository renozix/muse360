// Lectura del formato .mub (datos horneados) y .mue (esquemas). Descripción completa en data/FORMAT.md.
// Sin dependencias, sin excepciones y sin reservar memoria: el que llama lee el archivo y da los búferes.
// Todos los números se leen byte a byte en big-endian, así que vale igual en la consola y en el PC.
#ifndef MUSE_MUB_H
#define MUSE_MUB_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static inline uint16_t mub_u16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }
static inline uint32_t mub_u32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static inline uint64_t mub_u64(const uint8_t* p) { return (uint64_t)mub_u32(p) << 32 | mub_u32(p + 4); }

enum MubOp { MUB_U8 = 1, MUB_I8, MUB_U16, MUB_I16, MUB_U32, MUB_I32, MUB_U64, MUB_I64, MUB_F32, MUB_F64, MUB_BOOL, MUB_STRING, MUB_BYTES, MUB_ARRAY, MUB_STRUCT, MUB_PPTR };
enum { MUB_HEADER = 96, MUB_SERIES = 64, MUB_OBJECT = 24, MUB_TYPE = 56, MUB_EXTERNAL = 32, MUB_BLOCK = 8, MUB_RESOURCE = 80, MUB_CONTAINER = 32, MUB_PRELOAD = 16, MUB_NODE = 16, MUB_SCHEMA = 24, MUB_BLOCK_SIZE = 65536 };
enum { MUB_VARIABLE = 0xFFFF, MUB_NODE_ALIGN = 1, MUB_RES_LZ4 = 0x8000 };

struct MubFile { const uint8_t* meta; uint32_t meta_size, file_size; };           // meta: primeros meta_size bytes del archivo
struct MubObject { int64_t path_id; uint32_t offset, size; uint16_t type; int32_t resource; };
struct MubNode { uint8_t op, level, flags; uint16_t subtree, fixed; const char* name; const char* type; };
struct MubSchemas { const uint8_t* data; uint32_t size; };

static inline uint32_t mub_head(const MubFile* f, uint32_t at) { return mub_u32(f->meta + at); }
static inline const char* mub_string(const MubFile* f, uint32_t at) { return (const char*)f->meta + mub_head(f, 80) + at; }

// Comprueba la magia, la versión y que las tablas caben. No calcula el CRC.
static inline bool mub_open(MubFile* f, const uint8_t* meta, uint32_t size)
{
    static const struct { uint8_t at, width; } tab[] = { {40, 64}, {48, 8}, {56, 80}, {64, 32}, {72, 16}, {80, 1} };
    if (size < MUB_HEADER || memcmp(meta, "MUB1", 4) != 0 || mub_u32(meta + 4) != 1) return false;
    f->meta = meta; f->file_size = mub_u32(meta + 8); f->meta_size = mub_u32(meta + 12);
    if (f->meta_size > size) return false;
    for (size_t i = 0; i < sizeof tab / sizeof tab[0]; ++i)
        if ((uint64_t)mub_u32(meta + tab[i].at) + (uint64_t)mub_u32(meta + tab[i].at + 4) * tab[i].width > f->meta_size) return false;
    return true;
}
// La tabla de precarga solo le sirve al PC: la consola cierra los lotes por referencias. Es de las tablas mayores, así que quien abre un
// archivo puede no traerla. Con la cabecera leída, dice dónde empieza y cuántos bytes ocupa. Da 0 si está vacía o si los números no son
// los de siempre (justo delante de las cadenas, que cierran los metadatos): entonces se leen enteros y mub_open decide.
static inline uint32_t mub_preload(const uint8_t* head, uint32_t* at)
{
    const uint32_t meta = mub_u32(head + 12), strings = mub_u32(head + 80); const uint64_t bytes = (uint64_t)mub_u32(head + 76) * MUB_PRELOAD;
    *at = mub_u32(head + 72);
    if (*at < MUB_HEADER || *at + bytes != strings || (uint64_t)strings + mub_u32(head + 84) != meta) return 0;
    return (uint32_t)bytes;
}
// Deja la cabecera como si el archivo no tuviera precarga. En memoria las cadenas ya van en at, en su lugar. El CRC deja de valer, y los
// campos 24 y 28 del contenedor no apuntan a nada.
static inline void mub_drop_preload(uint8_t* head, uint32_t at, uint32_t bytes)
{
    const uint32_t meta = mub_u32(head + 12) - bytes;
    for (int i = 0; i < 4; ++i) { head[12 + i] = (uint8_t)(meta >> (24 - 8 * i)); head[76 + i] = 0; head[80 + i] = (uint8_t)(at >> (24 - 8 * i)); }
}
static inline const uint8_t* mub_series(const MubFile* f, uint32_t i) { return f->meta + mub_head(f, 40) + i * MUB_SERIES; }
static inline const uint8_t* mub_type(const MubFile* f, const uint8_t* series, uint32_t i) { return f->meta + mub_u32(series + 20) + i * MUB_TYPE; }
static inline const uint8_t* mub_external(const MubFile* f, const uint8_t* series, uint32_t i) { return f->meta + mub_u32(series + 28) + i * MUB_EXTERNAL; }
static inline const uint8_t* mub_resource(const MubFile* f, int32_t i) { return f->meta + mub_head(f, 56) + (uint32_t)i * MUB_RESOURCE; }

static inline MubObject mub_object(const MubFile* f, const uint8_t* series, uint32_t i)
{
    const uint8_t* p = f->meta + mub_u32(series + 12) + i * MUB_OBJECT; MubObject o;
    o.path_id = (int64_t)mub_u64(p); o.offset = mub_u32(p + 8); o.size = mub_u32(p + 12); o.type = mub_u16(p + 16); o.resource = (int32_t)mub_u32(p + 20);
    return o;
}
// Búsqueda binaria por pathID (con signo). Devuelve el índice o -1.
static inline int32_t mub_find(const MubFile* f, const uint8_t* series, int64_t path_id)
{
    int32_t a = 0, b = (int32_t)mub_u32(series + 16) - 1; const uint8_t* t = f->meta + mub_u32(series + 12);
    while (a <= b) { int32_t m = (a + b) / 2; int64_t v = (int64_t)mub_u64(t + m * MUB_OBJECT); if (v == path_id) return m; if (v < path_id) a = m + 1; else b = m - 1; }
    return -1;
}

// Bloque LZ4 estándar. Devuelve false si los datos no dan exactamente out_size bytes.
static inline bool mub_lz4(const uint8_t* in, uint32_t in_size, uint8_t* out, uint32_t out_size)
{
    const uint8_t* const ie = in + in_size; uint8_t* const o0 = out; uint8_t* const oe = out + out_size;
    while (in < ie) {
        uint32_t tok = *in++, n = tok >> 4, c;
        if (n == 15) do { if (in >= ie) return false; c = *in++; n += c; } while (c == 255);
        if (n > (uint32_t)(ie - in) || n > (uint32_t)(oe - out)) return false;
        memcpy(out, in, n); out += n; in += n;
        if (in == ie) return out == oe;
        if (ie - in < 2) return false;
        uint32_t d = in[0] | (uint32_t)in[1] << 8; in += 2;
        n = tok & 15;
        if (n == 15) do { if (in >= ie) return false; c = *in++; n += c; } while (c == 255);
        n += 4;
        if (d == 0 || d > (uint32_t)(out - o0) || n > (uint32_t)(oe - out)) return false;
        const uint8_t* s = out - d;
        if (d >= n) { memcpy(out, s, n); out += n; } else while (n--) *out++ = *s++;
    }
    return false;
}
// Bloque i de una serie: dónde está en el archivo, cuánto ocupa y cuánto mide suelto.
static inline void mub_block(const MubFile* f, const uint8_t* series, uint32_t i, uint32_t* at, uint32_t* packed, bool* lz4, uint32_t* loose)
{
    const uint8_t* p = f->meta + mub_head(f, 48) + (mub_u32(series + 36) + i) * MUB_BLOCK; uint32_t s = mub_u32(p + 4), left = mub_u32(series + 44) - i * MUB_BLOCK_SIZE;
    *at = mub_u32(p); *packed = s & 0x7FFFFFFF; *lz4 = (s >> 31) != 0; *loose = left < 65536u ? left : 65536u;
}

// Esquema por clave: primer nodo y cuántos hay. Devuelve la clase de Unity o -1 si no está.
static inline int32_t mub_schema(const MubSchemas* s, uint64_t key, uint32_t* first, uint32_t* count)
{
    const uint8_t* t = s->data + mub_u32(s->data + 20); int32_t a = 0, b = (int32_t)mub_u32(s->data + 16) - 1;
    while (a <= b) {
        int32_t m = (a + b) / 2; const uint8_t* p = t + m * MUB_SCHEMA; uint64_t v = mub_u64(p);
        if (v == key) { *first = mub_u32(p + 12); *count = mub_u32(p + 16); return (int32_t)mub_u32(p + 8); }
        if (v < key) a = m + 1; else b = m - 1;
    }
    return -1;
}
static inline MubNode mub_node(const MubSchemas* s, uint32_t i)
{
    const uint8_t* p = s->data + mub_u32(s->data + 28) + i * MUB_NODE; const char* c = (const char*)s->data + mub_u32(s->data + 32); MubNode n;
    n.op = p[0]; n.level = p[1]; n.flags = p[2]; n.subtree = mub_u16(p + 4); n.fixed = mub_u16(p + 6); n.name = c + mub_u32(p + 8); n.type = c + mub_u32(p + 12);
    return n;
}
static inline uint32_t mub_width(uint8_t op) { static const uint8_t w[] = {0, 1, 1, 2, 2, 4, 4, 8, 8, 4, 8, 1, 0, 0, 0, 0, 12}; return op < sizeof w ? w[op] : 0; }

// Avanza sobre el nodo i. Devuelve la posición siguiente, o 0xFFFFFFFF si los datos no cuadran.
// Para llenar un objeto administrado se recorren los hijos de la raíz con esta función y se atienden los campos que existan.
static inline uint32_t mub_skip(const MubSchemas* s, uint32_t i, const uint8_t* b, uint32_t p, uint32_t size)
{
    const uint32_t bad = 0xFFFFFFFFu; const MubNode n = mub_node(s, i); uint32_t w = mub_width(n.op);
    if (p > size) return bad;
    if (n.fixed != MUB_VARIABLE && (p & 3) == 0) return size - p < n.fixed ? bad : p + n.fixed;
    if (w) { if (size - p < w) return bad; p += w; }
    else if (n.op == MUB_STRUCT) { for (uint32_t j = i + 1; j < i + n.subtree; j += mub_node(s, j).subtree) if ((p = mub_skip(s, j, b, p, size)) == bad) return bad; }
    else {
        if (size - p < 4) return bad;
        uint32_t c = mub_u32(b + p); p += 4;
        if (n.op == MUB_ARRAY) { if (c > size) return bad; while (c--) if ((p = mub_skip(s, i + 1, b, p, size)) == bad) return bad; }
        else { if (size - p < c) return bad; p += c; }
    }
    if (n.flags & MUB_NODE_ALIGN) { p = (p + 3) & ~3u; if (p > size) return bad; }
    return p;
}
#endif
