#include "ttf.h"
#include <math.h>
#include <string.h>

// ---- Lectura acotada
static uint32_t paged(const TtfFace* f, uint32_t at)
{
	if (f->near == NULL || f->near_index != at >> 16 || f->near_epoch != *f->pages->epoch)
	{
		f->near = f->pages->block(f->pages, at >> 16);
		f->near_index = at >> 16; f->near_epoch = *f->pages->epoch;
		if (f->near == NULL) return 0;
	}
	return f->near[at & 0xFFFF];
}
static inline uint32_t u8(const TtfFace* f, uint32_t at) { return at >= f->size ? 0 : f->data ? f->data[at] : paged(f, at); }
static inline uint32_t u16(const TtfFace* f, uint32_t at) { return at < f->size && f->size - at >= 2 ? u8(f, at) << 8 | u8(f, at + 1) : 0; }
static inline int32_t s16(const TtfFace* f, uint32_t at) { return (int16_t)u16(f, at); }
static inline uint32_t u32(const TtfFace* f, uint32_t at) { return u16(f, at) << 16 | u16(f, at + 2); }

static uint32_t table(const TtfFace* f, uint32_t directory, const char* tag, uint32_t* size)
{
	uint32_t n = u16(f, directory + 4);
	for (uint32_t i = 0; i < n; i++)
	{
		uint32_t at = directory + 12 + 16 * i;
		if (at + 16 > f->size) break;
		if (u8(f, at) != (uint8_t)tag[0] || u8(f, at + 1) != (uint8_t)tag[1] || u8(f, at + 2) != (uint8_t)tag[2] || u8(f, at + 3) != (uint8_t)tag[3]) continue;
		uint32_t where = u32(f, at + 8), length = u32(f, at + 12);
		if (where >= f->size) break;
		if (size) *size = length < f->size - where ? length : f->size - where;
		return where;
	}
	if (size) *size = 0;
	return 0;
}

static void open_cmap(TtfFace* f, uint32_t at)
{
	int best = 0;
	for (uint32_t i = 0, n = u16(f, at + 2); i < n; i++)
	{
		uint32_t platform = u16(f, at + 4 + 8 * i), encoding = u16(f, at + 6 + 8 * i), sub = at + u32(f, at + 8 + 8 * i), format = u16(f, sub);
		if (format != 0 && format != 4 && format != 6 && format != 12) continue;
		int score = platform == 3 && encoding == 10 ? 6 : platform == 0 && format == 12 ? 5 : platform == 3 && encoding == 1 ? 4 : platform == 0 ? 3 : platform == 3 && encoding == 0 ? 2 : platform == 1 ? 1 : 0;
		if (score <= best) continue;
		best = score; f->cmap = sub; f->cmap_format = format; f->symbol = score == 2;
	}
}

// ---- CFF: indices y diccionarios
struct Index { uint32_t count, width, offsets, base, end; };
static Index cff_index(const TtfFace* f, uint32_t at)
{
	Index x = { u16(f, at), 0, 0, 0, at + 2 };
	if (x.count == 0) return x;
	x.width = u8(f, at + 2); x.offsets = at + 3; x.base = x.offsets + (x.count + 1) * x.width - 1;
	uint32_t last = 0;
	for (uint32_t i = 0; i < x.width; i++) last = last << 8 | u8(f, x.offsets + x.count * x.width + i);
	x.end = x.base + last;
	return x;
}
static bool cff_item(const TtfFace* f, const Index& x, uint32_t i, uint32_t* at, uint32_t* end)
{
	if (i >= x.count || x.width == 0 || x.width > 4) return false;
	uint32_t a = 0, b = 0;
	for (uint32_t k = 0; k < x.width; k++) { a = a << 8 | u8(f, x.offsets + i * x.width + k); b = b << 8 | u8(f, x.offsets + (i + 1) * x.width + k); }
	*at = x.base + a; *end = x.base + b;
	return a >= 1 && a <= b && b <= f->size && *end <= f->size;
}
// Busca un operador (12 x va como 1200 + x) y devuelve cuantos operandos enteros llevaba.
static uint32_t cff_find(const TtfFace* f, uint32_t at, uint32_t end, uint32_t wanted, int32_t* values, uint32_t room)
{
	int32_t stack[48]; uint32_t n = 0;
	while (at < end)
	{
		uint32_t b = u8(f, at++);
		if (b <= 21)
		{
			uint32_t op = b == 12 ? 1200 + u8(f, at++) : b;
			if (op == wanted) { if (n > room) n = room; memcpy(values, stack, n * sizeof(int32_t)); return n; }
			n = 0; continue;
		}
		int32_t v = 0;
		if (b == 28) { v = s16(f, at); at += 2; }
		else if (b == 29) { v = (int32_t)u32(f, at); at += 4; }
		else if (b == 30) { while (at < end) { uint32_t c = u8(f, at++); if ((c & 15) == 15 || c >> 4 == 15) break; } }   // real: no hace falta su valor
		else if (b >= 32 && b <= 246) v = (int32_t)b - 139;
		else if (b >= 247 && b <= 250) v = ((int32_t)b - 247) * 256 + (int32_t)u8(f, at++) + 108;
		else if (b >= 251 && b <= 254) v = -((int32_t)b - 251) * 256 - (int32_t)u8(f, at++) - 108;
		if (n < 48) stack[n++] = v;
	}
	return 0;
}
static uint32_t cff_private_subrs(const TtfFace* f, uint32_t dict, uint32_t end)
{
	int32_t v[2], s;
	if (cff_find(f, dict, end, 18, v, 2) != 2 || v[0] <= 0 || v[1] <= 0) return 0;
	uint32_t at = f->cff + (uint32_t)v[1];
	return cff_find(f, at, at + (uint32_t)v[0], 19, &s, 1) == 1 ? at + (uint32_t)s : 0;
}
static bool open_cff(TtfFace* f)
{
	Index names = cff_index(f, f->cff + u8(f, f->cff + 2)), tops = cff_index(f, names.end), strings = cff_index(f, tops.end);
	uint32_t at, end; int32_t v;
	if (!cff_item(f, tops, 0, &at, &end) || cff_find(f, at, end, 17, &v, 1) != 1) return false;
	f->global_subrs = strings.end; f->charstrings = f->cff + (uint32_t)v;
	if (cff_find(f, at, end, 1236, &v, 1) == 1) f->fd_array = f->cff + (uint32_t)v;
	if (cff_find(f, at, end, 1237, &v, 1) == 1) f->fd_select = f->cff + (uint32_t)v;
	if (!f->fd_array) f->local_subrs = cff_private_subrs(f, at, end);
	return cff_index(f, f->charstrings).count != 0;
}
static uint32_t cff_locals(const TtfFace* f, uint32_t glyph)
{
	if (!f->fd_array) return f->local_subrs;
	uint32_t at = f->fd_select, fd = 0, dict, end;
	if (u8(f, at) == 0) fd = u8(f, at + 1 + glyph);
	else if (u8(f, at) == 3)
	{
		uint32_t lo = 0, hi = u16(f, at + 1);
		while (hi - lo > 1) { uint32_t mid = (lo + hi) / 2; if (u16(f, at + 3 + 3 * mid) <= glyph) lo = mid; else hi = mid; }
		fd = u8(f, at + 5 + 3 * lo);
	}
	return cff_item(f, cff_index(f, f->fd_array), fd, &dict, &end) ? cff_private_subrs(f, dict, end) : 0;
}

static bool open_tables(TtfFace* f)
{
	if (f->size < 12) return false;
	uint32_t directory = u32(f, 0) == 0x74746366 ? u32(f, 12) : 0, version = u32(f, directory);
	if (version != 0x00010000 && version != 0x4F54544F && version != 0x74727565) return false;
	uint32_t head = table(f, directory, "head", NULL), hhea = table(f, directory, "hhea", NULL), maxp = table(f, directory, "maxp", NULL), os2_size, post_size;
	uint32_t cmap = table(f, directory, "cmap", NULL), os2 = table(f, directory, "OS/2", &os2_size), post = table(f, directory, "post", &post_size), kern = table(f, directory, "kern", NULL);
	if (!head || !hhea || !maxp || !cmap) return false;
	f->units = u16(f, head + 18); f->long_loca = u16(f, head + 50) != 0; f->glyphs = u16(f, maxp + 4);
	f->ascent = s16(f, hhea + 4); f->descent = s16(f, hhea + 6); f->gap = s16(f, hhea + 8); f->metrics = u16(f, hhea + 34);
	f->hmtx = table(f, directory, "hmtx", &f->hmtx_size); f->glyf = table(f, directory, "glyf", &f->glyf_size); f->loca = table(f, directory, "loca", &f->loca_size); f->cff = table(f, directory, "CFF ", &f->cff_size);
	if (!f->units || !f->hmtx || !f->metrics) return false;
	if (os2 && os2_size >= 78)
	{
		if (!f->ascent && !f->descent) { f->ascent = s16(f, os2 + 68); f->descent = s16(f, os2 + 70); f->gap = s16(f, os2 + 72); }
		f->sub_size = s16(f, os2 + 12); f->sub_offset = s16(f, os2 + 16); f->super_size = s16(f, os2 + 20); f->super_offset = s16(f, os2 + 24);
		f->strike_size = s16(f, os2 + 26); f->strike = s16(f, os2 + 28);
		if (os2_size >= 96 && u16(f, os2) >= 2) { f->x_height = s16(f, os2 + 86); f->cap_height = s16(f, os2 + 88); }
	}
	if (post && post_size >= 12) { f->underline = s16(f, post + 8); f->underline_size = s16(f, post + 10); }
	open_cmap(f, cmap);
	if (kern && u16(f, kern) == 0)
		for (uint32_t i = 0, n = u16(f, kern + 2), at = kern + 4; i < n; i++)
		{
			uint32_t coverage = u16(f, at + 4);
			if (coverage >> 8 == 0 && (coverage & 7) == 1) { f->kern = at + 14; f->kern_pairs = u16(f, at + 6); break; }
			at += u16(f, at + 2);
		}
	if (f->glyf && f->loca) return f->cmap != 0;
	f->is_cff = true;
	return f->cmap && f->cff && open_cff(f);
}
bool ttf_open(TtfFace* f, const uint8_t* data, uint32_t size) { memset((void*)f, 0, sizeof *f); f->data = data; f->size = size; return data != NULL && open_tables(f); }
bool ttf_open_paged(TtfFace* f, TtfPages* pages, uint32_t size) { memset((void*)f, 0, sizeof *f); f->pages = pages; f->size = size; return open_tables(f); }

uint32_t ttf_glyph(const TtfFace* f, uint32_t c)
{
	uint32_t at = f->cmap, g = 0;
	if (f->symbol && c < 0x100) c += 0xF000;
	if (f->cmap_format == 0) g = c < 256 ? u8(f, at + 6 + c) : 0;
	else if (f->cmap_format == 6) { uint32_t first = u16(f, at + 6); g = c >= first && c - first < u16(f, at + 8) ? u16(f, at + 10 + 2 * (c - first)) : 0; }
	else if (f->cmap_format == 12)
	{
		uint32_t lo = 0, hi = u32(f, at + 12);
		while (lo < hi)
		{
			uint32_t mid = lo + (hi - lo) / 2, p = at + 16 + 12 * mid;
			if (c < u32(f, p)) hi = mid; else if (c > u32(f, p + 4)) lo = mid + 1; else { g = u32(f, p + 8) + c - u32(f, p); break; }
		}
	}
	else if (c <= 0xFFFF)
	{
		uint32_t n = u16(f, at + 6) / 2, lo = 0, hi = n, ends = at + 14, starts = ends + 2 * n + 2, deltas = starts + 2 * n, ranges = deltas + 2 * n;
		while (lo < hi) { uint32_t mid = (lo + hi) / 2; if (u16(f, ends + 2 * mid) < c) lo = mid + 1; else hi = mid; }
		if (lo < n && u16(f, starts + 2 * lo) <= c)
		{
			uint32_t range = u16(f, ranges + 2 * lo), delta = u16(f, deltas + 2 * lo);
			g = range == 0 ? c : u16(f, ranges + 2 * lo + range + 2 * (c - u16(f, starts + 2 * lo)));
			if (g || range == 0) g = (g + delta) & 0xFFFF;
		}
	}
	return g < f->glyphs ? g : 0;
}

// Datos de un glifo de glyf, o false si esta vacio o danado.
static bool glyf_data(const TtfFace* f, uint32_t glyph, uint32_t* from, uint32_t* to)
{
	uint32_t width = f->long_loca ? 4 : 2, at = f->loca + glyph * width;
	if (glyph >= f->glyphs || (glyph + 2) * width > f->loca_size) return false;
	uint32_t a = f->long_loca ? u32(f, at) : 2 * u16(f, at), b = f->long_loca ? u32(f, at + 4) : 2 * u16(f, at + 2);
	*from = f->glyf + a; *to = f->glyf + b;
	return b <= f->glyf_size && b >= a + 10;
}
static uint32_t component(const TtfFace* f, uint32_t p, uint32_t* flags, uint32_t* child)
{
	*flags = u16(f, p); *child = u16(f, p + 2);
	return p + 4 + (*flags & 1 ? 4 : 2) + (*flags & 8 ? 2 : *flags & 64 ? 4 : *flags & 128 ? 8 : 0);
}
// Un compuesto puede tomar el avance y el origen de una de sus partes. El origen es donde cae el borde que dice hmtx:
// el contorno se corre para que su caja empiece en ese margen.
static void metrics(const TtfFace* f, uint32_t glyph, int32_t* origin, int32_t* advance)
{
	uint32_t from = 0, to = 0; bool some = !f->is_cff && glyf_data(f, glyph, &from, &to);
	for (int depth = 0; some && depth < 8 && s16(f, from) < 0; depth++)
	{
		uint32_t p = from + 10, flags = 32, child, use = 0;
		while (flags & 32 && p + 4 <= to) { p = component(f, p, &flags, &child); if (flags & 512) use = child + 1; }
		if (!use) break;
		glyph = use - 1; some = glyf_data(f, glyph, &from, &to);
	}
	uint32_t last = f->metrics - 1; int32_t bearing = s16(f, glyph < f->metrics ? f->hmtx + 4 * glyph + 2 : f->hmtx + 4 * f->metrics + 2 * (glyph - f->metrics));
	*advance = (int32_t)u16(f, f->hmtx + 4 * (glyph < last ? glyph : last)); *origin = some ? s16(f, from + 2) - bearing : 0;
}
int32_t ttf_advance(const TtfFace* f, uint32_t glyph, int32_t size)
{
	int32_t scale = ttf_scale(f, size), origin, advance; metrics(f, glyph, &origin, &advance);
	return ttf_apply(origin + advance, scale) - ttf_apply(origin, scale);
}

int32_t ttf_kerning(const TtfFace* f, uint32_t left, uint32_t right)
{
	uint32_t key = left << 16 | right, lo = 0, hi = f->kern_pairs;
	while (lo < hi) { uint32_t mid = (lo + hi) / 2, k = u32(f, f->kern + 6 * mid); if (k == key) return s16(f, f->kern + 6 * mid + 4); if (k < key) lo = mid + 1; else hi = mid; }
	return 0;
}

int32_t ttf_scale(const TtfFace* f, int32_t size) { return (int32_t)((((int64_t)size << 22) + f->units / 2) / f->units); }
int32_t ttf_apply(int32_t v, int32_t scale) { int64_t p = (int64_t)v * scale; return (int32_t)(p < 0 ? -((-p + 0x8000) >> 16) : (p + 0x8000) >> 16); }

// ---- Contornos
template<class T> static bool grow(T** data, uint32_t* room, uint32_t need)
{
	if (need <= *room) return true;
	uint32_t n = *room ? *room * 2 : 64;
	if (n < need) n = need;
	T* p = (T*)ttf_memory(*data, n * sizeof(T));
	if (!p) return false;
	*data = p; *room = n;
	return true;
}
static void add_point(TtfShape* s, float x, float y, int kind)
{
	if (s->failed || !grow(&s->points, &s->room, s->count + 1)) { s->failed = true; return; }
	TtfPoint* p = &s->points[s->count++]; p->x = x; p->y = y; p->kind = kind;
}
static void end_contour(TtfShape* s)
{
	uint32_t from = s->contours ? s->ends[s->contours - 1] : 0;
	if (s->count <= from) return;
	if (!grow(&s->ends, &s->contour_room, s->contours + 1)) { s->failed = true; return; }
	s->ends[s->contours++] = s->count;
}
void ttf_shape_free(TtfShape* s)
{
	ttf_memory(s->points, 0); ttf_memory(s->ends, 0); ttf_memory(s->lines, 0);
	memset(s, 0, sizeof *s);
}

static bool glyf_shape(const TtfFace* f, uint32_t glyph, int32_t scale, int depth, TtfShape* s)
{
	uint32_t p = 0, end = 0;
	if (glyph >= f->glyphs || depth > 8) return false;
	if (!glyf_data(f, glyph, &p, &end)) return end <= p;
	int32_t contours = s16(f, p); p += 10;
	if (contours >= 0)
	{
		uint32_t ends = p, n = contours ? u16(f, p + 2 * contours - 2) + 1 : 0, first = s->count;
		p += 2 * contours; p += 2 + u16(f, p);
		if (!contours) return true;
		// Las marcas van repetidas: primera pasada para saber donde empiezan las x y las y.
		uint32_t flags = p, x_bytes = 0;
		for (uint32_t i = 0; i < n;)
		{
			if (p >= end) return false;
			uint32_t flag = u8(f, p++), times = flag & 8 ? u8(f, p++) + 1 : 1;
			x_bytes += times * (flag & 2 ? 1 : flag & 16 ? 0 : 2); i += times;
		}
		uint32_t px = p, py = p + x_bytes, k = 0; int32_t x = 0, y = 0;
		if (py > end) return false;
		for (uint32_t i = 0; i < n;)
		{
			uint32_t flag = u8(f, flags++), times = flag & 8 ? u8(f, flags++) + 1 : 1;
			for (; times && i < n; times--, i++)
			{
				if (flag & 2) x += flag & 16 ? (int32_t)u8(f, px++) : -(int32_t)u8(f, px++); else if (!(flag & 16)) { x += s16(f, px); px += 2; }
				if (flag & 4) y += flag & 32 ? (int32_t)u8(f, py++) : -(int32_t)u8(f, py++); else if (!(flag & 32)) { y += s16(f, py); py += 2; }
				add_point(s, (float)ttf_apply(x, scale), (float)ttf_apply(y, scale), flag & 1 ? TTF_ON : TTF_QUADRATIC);
				while (k < (uint32_t)contours && i == u16(f, ends + 2 * k)) { end_contour(s); k++; }
			}
		}
		return !s->failed && s->count == first + n;
	}
	uint32_t flags;
	do
	{
		if (p + 4 > end) return false;
		uint32_t child, first = s->count, next = component(f, p, &flags, &child); p += 4;
		int32_t a, b; float m[4] = { 1, 0, 0, 1 };
		if (flags & 1) { a = flags & 2 ? s16(f, p) : (int32_t)u16(f, p); b = flags & 2 ? s16(f, p + 2) : (int32_t)u16(f, p + 2); p += 4; }
		else { a = flags & 2 ? (int8_t)u8(f, p) : (int32_t)u8(f, p); b = flags & 2 ? (int8_t)u8(f, p + 1) : (int32_t)u8(f, p + 1); p += 2; }
		if (flags & 8) m[0] = m[3] = s16(f, p) / 16384.0f;
		else if (flags & 64) { m[0] = s16(f, p) / 16384.0f; m[3] = s16(f, p + 2) / 16384.0f; }
		else if (flags & 128) { for (int i = 0; i < 4; i++) m[i] = s16(f, p + 2 * i) / 16384.0f; }
		p = next;
		if (!glyf_shape(f, child, scale, depth + 1, s)) return false;
		if (flags & (8 | 64 | 128))
			for (uint32_t i = first; i < s->count; i++) { TtfPoint* q = &s->points[i]; float x = q->x, y = q->y; q->x = floorf(x * m[0] + y * m[2] + 0.5f); q->y = floorf(x * m[1] + y * m[3] + 0.5f); }
		float dx, dy;
		if (flags & 2)
		{
			float fx = (float)a, fy = (float)b;
			if ((flags & 0x1800) == 0x0800) { fx *= sqrtf(m[0] * m[0] + m[1] * m[1]); fy *= sqrtf(m[2] * m[2] + m[3] * m[3]); }
			dx = (float)ttf_apply((int32_t)fx, scale); dy = (float)ttf_apply((int32_t)fy, scale);
		}
		else
		{
			if ((uint32_t)a >= first || first + (uint32_t)b >= s->count) return false;
			dx = s->points[a].x - s->points[first + b].x; dy = s->points[a].y - s->points[first + b].y;
		}
		for (uint32_t i = first; i < s->count; i++) { s->points[i].x += dx; s->points[i].y += dy; }
	} while (flags & 32);
	return true;
}

// Programa de un caracter CFF (Type 2). Los numeros van en float: los originales son enteros o de 16.16.
struct Pen
{
	const TtfFace* f; TtfShape* s; Index globals, locals; float scale, x, y, stack[48]; uint32_t n, hints, steps; bool width_done, finished;
	void to(int kind) { add_point(s, floorf(x * scale + 0.5f), floorf(y * scale + 0.5f), kind); }
	void move(float dx, float dy) { end_contour(s); x += dx; y += dy; to(TTF_ON); }
	void line(float dx, float dy) { x += dx; y += dy; to(TTF_ON); }
	void curve(float a, float b, float c, float d, float e, float g) { x += a; y += b; to(TTF_CUBIC); x += c; y += d; to(TTF_CUBIC); x += e; y += g; to(TTF_ON); }
	// El ancho opcional va delante del primer operador: se quita si sobra un operando.
	void drop(bool extra) { if (!width_done && extra && n) { memmove(stack, stack + 1, --n * sizeof(float)); } width_done = true; }
};
static bool run(Pen* q, uint32_t at, uint32_t end, int depth)
{
	const TtfFace* f = q->f; float* v = q->stack;
	if (depth > 10) return false;
	while (at < end && !q->finished)
	{
		if (++q->steps > 200000 || q->s->failed) return false;
		uint32_t b = u8(f, at++), i = 0, n;
		if (b >= 32 || b == 28)
		{
			float x;
			if (b == 28) { x = (float)s16(f, at); at += 2; }
			else if (b <= 246) x = (float)b - 139;
			else if (b <= 250) x = ((float)b - 247) * 256 + u8(f, at++) + 108;
			else if (b <= 254) x = -((float)b - 251) * 256 - u8(f, at++) - 108;
			else { x = (float)(int32_t)u32(f, at) / 65536.0f; at += 4; }
			if (q->n < 48) v[q->n++] = x;
			continue;
		}
		switch (b)
		{
		case 1: case 3: case 18: case 23: q->drop(q->n & 1); q->hints += q->n / 2; q->n = 0; break;
		case 19: case 20: q->drop(q->n & 1); q->hints += q->n / 2; q->n = 0; at += (q->hints + 7) / 8; break;
		case 21: q->drop(q->n > 2); if (q->n >= 2) q->move(v[0], v[1]); q->n = 0; break;
		case 22: q->drop(q->n > 1); if (q->n) q->move(v[0], 0); q->n = 0; break;
		case 4: q->drop(q->n > 1); if (q->n) q->move(0, v[0]); q->n = 0; break;
		case 5: for (; i + 2 <= q->n; i += 2) q->line(v[i], v[i + 1]); q->n = 0; break;
		case 6: case 7: for (bool h = b == 6; i < q->n; i++, h = !h) if (h) q->line(v[i], 0); else q->line(0, v[i]); q->n = 0; break;
		case 8: for (; i + 6 <= q->n; i += 6) q->curve(v[i], v[i + 1], v[i + 2], v[i + 3], v[i + 4], v[i + 5]); q->n = 0; break;
		case 24: for (; i + 8 <= q->n; i += 6) q->curve(v[i], v[i + 1], v[i + 2], v[i + 3], v[i + 4], v[i + 5]); if (i + 2 <= q->n) q->line(v[i], v[i + 1]); q->n = 0; break;
		case 25: for (; i + 8 <= q->n; i += 2) q->line(v[i], v[i + 1]); if (i + 6 <= q->n) q->curve(v[i], v[i + 1], v[i + 2], v[i + 3], v[i + 4], v[i + 5]); q->n = 0; break;
		case 26: { float d = 0; if (q->n & 1) d = v[i++]; for (; i + 4 <= q->n; i += 4, d = 0) q->curve(d, v[i], v[i + 1], v[i + 2], 0, v[i + 3]); q->n = 0; break; }
		case 27: { float d = 0; if (q->n & 1) d = v[i++]; for (; i + 4 <= q->n; i += 4, d = 0) q->curve(v[i], d, v[i + 1], v[i + 2], v[i + 3], 0); q->n = 0; break; }
		case 30: case 31:
			for (bool h = b == 31; i + 4 <= q->n; i += 4, h = !h)
			{
				float last = q->n - i == 5 ? v[i + 4] : 0;
				if (h) q->curve(v[i], 0, v[i + 1], v[i + 2], last, v[i + 3]); else q->curve(0, v[i], v[i + 1], v[i + 2], v[i + 3], last);
			}
			q->n = 0; break;
		case 10: case 29:
		{
			const Index& x = b == 10 ? q->locals : q->globals; uint32_t from, to;
			if (!q->n) return false;
			int32_t k = (int32_t)v[--q->n] + (x.count < 1240 ? 107 : x.count < 33900 ? 1131 : 32768);
			if (k < 0 || !cff_item(f, x, (uint32_t)k, &from, &to) || !run(q, from, to, depth + 1)) return false;
			break;
		}
		case 11: return true;
		case 14: q->drop(q->n & 1); q->finished = true; break;
		case 12:
			n = u8(f, at++);
			if (n == 35 && q->n >= 12) { q->curve(v[0], v[1], v[2], v[3], v[4], v[5]); q->curve(v[6], v[7], v[8], v[9], v[10], v[11]); }
			else if (n == 34 && q->n >= 7) { q->curve(v[0], 0, v[1], v[2], v[3], 0); q->curve(v[4], 0, v[5], -v[2], v[6], 0); }
			else if (n == 36 && q->n >= 9) { q->curve(v[0], v[1], v[2], v[3], v[4], 0); q->curve(v[5], 0, v[6], v[7], v[8], -(v[1] + v[3] + v[7])); }
			else if (n == 37 && q->n >= 11)
			{
				float dx = v[0] + v[2] + v[4] + v[6] + v[8], dy = v[1] + v[3] + v[5] + v[7] + v[9]; bool flat = fabsf(dx) > fabsf(dy);
				q->curve(v[0], v[1], v[2], v[3], v[4], v[5]); q->curve(v[6], v[7], v[8], v[9], flat ? v[10] : -dx, flat ? -dy : v[10]);
			}
			else return false;       // aritmetica de fuentes multiples: no sale en las de los datos
			q->n = 0; break;
		default: return false;
		}
	}
	return true;
}

bool ttf_shape(const TtfFace* f, uint32_t glyph, int32_t size, TtfShape* s)
{
	s->count = s->contours = s->line_count = 0; s->failed = false;
	int32_t scale = ttf_scale(f, size); bool ok;
	if (f->is_cff)
	{
		Pen q; memset(&q, 0, sizeof q); uint32_t at, end, locals = cff_locals(f, glyph);
		q.f = f; q.s = s; q.scale = scale / 65536.0f; q.globals = cff_index(f, f->global_subrs); if (locals) q.locals = cff_index(f, locals);
		ok = cff_item(f, cff_index(f, f->charstrings), glyph, &at, &end) && run(&q, at, end, 0);
		end_contour(s);
	}
	else
	{
		int32_t origin, advance; metrics(f, glyph, &origin, &advance);
		ok = glyf_shape(f, glyph, scale, 0, s);
		for (uint32_t i = 0; i < s->count; i++) s->points[i].x -= (float)ttf_apply(origin, scale);
	}
	ok = ok && !s->failed;
	if (!ok) s->count = s->contours = 0;
	for (uint32_t i = 0; i < s->count; i++) { s->points[i].x /= 64; s->points[i].y /= 64; }
	return ok;
}

// Engordar es mover cada lado hacia fuera y volver a cortar cada pareja de lados vecinos. Con n1 y n2 las normales de los dos, el
// corte está en p + half * (n1 + n2) / (1 + n1 . n2). En una punta muy cerrada ese corte se iría lejos: el divisor no baja de 0,5,
// así que ningún punto se mueve más de 2 * half.
namespace
{
// Normal del lado que va de a hacia b, a la izquierda. Falso si los dos puntos coinciden.
bool normal(const TtfPoint& a, const TtfPoint& b, TtfPoint* out)
{
	const float x = b.x - a.x, y = b.y - a.y, length = sqrtf(x * x + y * y);
	if (length == 0) return false;
	out->x = -y / length; out->y = x / length;
	return true;
}
}
void ttf_embolden(TtfShape* s, float strength)
{
	const float half = strength / 2;
	// El signo del área dice hacia qué lado giran los contornos de fuera: TrueType y CFF lo hacen al revés.
	float area = 0;
	for (uint32_t c = 0, from = 0; c < s->contours; from = s->ends[c++])
		for (uint32_t i = from; i < s->ends[c]; i++)
		{
			const TtfPoint a = s->points[i], b = s->points[i + 1 < s->ends[c] ? i + 1 : from];
			area += a.x * b.y - b.x * a.y;
		}
	const float reach = area > 0 ? -half : half;
	for (uint32_t c = 0, from = 0; c < s->contours; from = s->ends[c++])
	{
		const uint32_t n = s->ends[c] - from;
		TtfPoint* p = s->points + from;
		if (n == 0) continue;
		// Los puntos se cambian en su sitio: del primero hace falta el valor de antes para cerrar el contorno.
		const TtfPoint first = p[0];
		TtfPoint before = first;
		before.x = before.y = 0;
		for (uint32_t i = n; i-- > 1;) if (normal(p[i], first, &before)) break;
		for (uint32_t i = 0; i < n; i++)
		{
			TtfPoint after = before;                                                    // un punto repetido hereda la normal
			for (uint32_t k = i + 1; k <= n; k++) if (normal(p[i], k < n ? p[k] : first, &after)) break;
			const float both = 1 + before.x * after.x + before.y * after.y, scale = reach / (both > 0.5f ? both : 0.5f);
			p[i].x += (before.x + after.x) * scale + half;
			p[i].y += (before.y + after.y) * scale + half;
			before = after;
		}
	}
}
void ttf_slant(TtfShape* s, float shear) { for (uint32_t i = 0; i < s->count; i++) s->points[i].x += s->points[i].y * shear; }

bool ttf_box(const TtfShape* s, float b[4])
{
	b[0] = b[1] = b[2] = b[3] = 0;
	for (uint32_t i = 0; i < s->count; i++)
	{
		float x = s->points[i].x, y = s->points[i].y;
		if (i == 0 || x < b[0]) b[0] = x;
		if (i == 0 || x > b[2]) b[2] = x;
		if (i == 0 || y < b[1]) b[1] = y;
		if (i == 0 || y > b[3]) b[3] = y;
	}
	return s->count != 0;
}

static void add_line(TtfShape* s, float x0, float y0, float x1, float y1)
{
	if (x0 == x1 && y0 == y1) return;
	if (!grow(&s->lines, &s->line_room, s->line_count + 1)) { s->failed = true; return; }
	TtfLine* l = &s->lines[s->line_count++]; l->x0 = x0; l->y0 = y0; l->x1 = x1; l->y1 = y1;
}
static uint32_t pieces(float deviation) { float n = ceilf(sqrtf(deviation)); return n < 1 ? 1 : n > 64 ? 64 : (uint32_t)n; }
void ttf_flatten(TtfShape* s)
{
	s->line_count = 0;
	for (uint32_t c = 0, from = 0; c < s->contours; from = s->ends[c++])
	{
		const TtfPoint* p = s->points + from; uint32_t n = s->ends[c] - from, start = 0;
		if (n < 2) continue;
		// Dos puntos de control seguidos llevan en medio uno del contorno que no esta escrito.
		TtfPoint first; first.kind = TTF_ON;
		while (start < n && p[start].kind != TTF_ON) start++;
		if (start < n) first = p[start]; else { start = 0; first.x = (p[0].x + p[n - 1].x) / 2; first.y = (p[0].y + p[n - 1].y) / 2; first.kind = TTF_QUADRATIC; }
		bool implied = first.kind != TTF_ON; float x = first.x, y = first.y;
		for (uint32_t i = implied ? 0 : 1; i < (implied ? n : n + 1);)
		{
			const TtfPoint& a = p[(start + i) % n];
			if (a.kind == TTF_ON) { add_line(s, x, y, a.x, a.y); x = a.x; y = a.y; i++; continue; }
			if (a.kind == TTF_QUADRATIC)
			{
				const TtfPoint& b = p[(start + i + 1) % n]; float ex, ey;
				if (implied && i + 1 == n) { ex = first.x; ey = first.y; i++; }
				else if (b.kind == TTF_ON) { ex = b.x; ey = b.y; i += 2; }
				else { ex = (a.x + b.x) / 2; ey = (a.y + b.y) / 2; i++; }
				float dx = x - 2 * a.x + ex, dy = y - 2 * a.y + ey, x0 = x, y0 = y; uint32_t k = pieces(sqrtf(dx * dx + dy * dy) * 16);
				for (uint32_t j = 1; j <= k; j++)
				{
					float t = (float)j / k, u = 1 - t, qx = j == k ? ex : u * u * x0 + 2 * u * t * a.x + t * t * ex, qy = j == k ? ey : u * u * y0 + 2 * u * t * a.y + t * t * ey;
					add_line(s, x, y, qx, qy); x = qx; y = qy;
				}
				continue;
			}
			const TtfPoint &b = p[(start + i + 1) % n], &e = p[(start + i + 2) % n]; i += 3;
			float ax = x - 2 * a.x + b.x, ay = y - 2 * a.y + b.y, bx = a.x - 2 * b.x + e.x, by = a.y - 2 * b.y + e.y, da = ax * ax + ay * ay, db = bx * bx + by * by, x0 = x, y0 = y;
			uint32_t k = pieces(sqrtf(da > db ? da : db) * 48);
			for (uint32_t j = 1; j <= k; j++)
			{
				float t = (float)j / k, u = 1 - t, w0 = u * u * u, w1 = 3 * u * u * t, w2 = 3 * u * t * t, w3 = t * t * t;
				float qx = j == k ? e.x : w0 * x0 + w1 * a.x + w2 * b.x + w3 * e.x, qy = j == k ? e.y : w0 * y0 + w1 * a.y + w2 * b.y + w3 * e.y;
				add_line(s, x, y, qx, qy); x = qx; y = qy;
			}
		}
	}
}

// ---- Dibujo. Cada tramo suma en su celda la parte del pixel que deja a su derecha; la suma corrida de la fila es la cobertura.
void ttf_raster(const TtfShape* s, int32_t ox, int32_t oy, uint32_t w, uint32_t h, bool mono, uint8_t* out, uint32_t pitch)
{
	uint32_t row = w + 2; float* sum = (float*)ttf_memory(NULL, row * h * sizeof(float));
	for (uint32_t y = 0; y < h; y++) memset(out + y * pitch, 0, w);
	if (!sum) return;
	memset(sum, 0, row * h * sizeof(float));
	for (uint32_t i = 0; i < s->line_count; i++)
	{
		float x0 = s->lines[i].x0 - ox, y0 = s->lines[i].y0 - oy, x1 = s->lines[i].x1 - ox, y1 = s->lines[i].y1 - oy, sign = 1;
		if (y0 == y1) continue;
		if (y0 > y1) { float t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; sign = -1; }
		float slope = (x1 - x0) / (y1 - y0); int32_t first = (int32_t)floorf(y0), last = (int32_t)ceilf(y1);
		if (first < 0) first = 0;
		if (last > (int32_t)h) last = (int32_t)h;
		for (int32_t y = first; y < last; y++)
		{
			float a = y0 > y ? y0 : (float)y, b = y1 < y + 1 ? y1 : (float)(y + 1);
			if (b <= a) continue;
			float xa = x0 + (a - y0) * slope, xb = x0 + (b - y0) * slope, total = b - a; float* to = sum + y * row;
			if (xa > xb) { float t = xa; xa = xb; xb = t; }
			if (xa < 0) xa = 0;
			if (xb < xa) xb = xa;
			if (xb > w) { xb = (float)w; if (xa > xb) xa = xb; }
			float span = xb - xa;
			for (int32_t c = (int32_t)xa;; c++)
			{
				float right = xb < c + 1 ? xb : (float)(c + 1), part = span > 0 ? (right - xa) / span * total : total, middle = (xa + right) / 2 - c;
				to[c] += sign * part * (1 - middle); to[c + 1] += sign * part * middle;
				total -= part; span -= right - xa; xa = right;
				if (xa >= xb || total <= 0) break;
			}
		}
	}
	for (uint32_t y = 0; y < h; y++)
	{
		float v = 0;
		for (uint32_t x = 0; x < w; x++)
		{
			v += sum[y * row + x]; float c = fabsf(v);
			out[y * pitch + x] = mono ? (c >= 0.5f ? 255 : 0) : c >= 1 ? 255 : (uint8_t)(c * 255 + 0.5f);
		}
	}
	ttf_memory(sum, 0);
}

void ttf_distance(const TtfShape* s, int32_t ox, int32_t oy, uint32_t w, uint32_t h, float spread, uint8_t* out, uint32_t pitch)
{
	float* best = (float*)ttf_memory(NULL, w * h * sizeof(float)); int16_t* turns = (int16_t*)ttf_memory(NULL, (w + 1) * h * sizeof(int16_t));
	for (uint32_t y = 0; y < h; y++) memset(out + y * pitch, 0, w);
	if (!best || !turns) { ttf_memory(best, 0); ttf_memory(turns, 0); return; }
	for (uint32_t i = 0; i < w * h; i++) best[i] = spread * spread;
	memset(turns, 0, (w + 1) * h * sizeof(int16_t));
	for (uint32_t i = 0; i < s->line_count; i++)
	{
		// Los centros de los pixeles quedan en enteros.
		float x0 = s->lines[i].x0 - ox - 0.5f, y0 = s->lines[i].y0 - oy - 0.5f, dx = s->lines[i].x1 - s->lines[i].x0, dy = s->lines[i].y1 - s->lines[i].y0, x1 = x0 + dx, y1 = y0 + dy, inverse = 1 / (dx * dx + dy * dy);
		int32_t ax = (int32_t)ceilf((x0 < x1 ? x0 : x1) - spread), bx = (int32_t)floorf((x0 > x1 ? x0 : x1) + spread), ay = (int32_t)ceilf((y0 < y1 ? y0 : y1) - spread), by = (int32_t)floorf((y0 > y1 ? y0 : y1) + spread);
		if (ax < 0) ax = 0;
		if (ay < 0) ay = 0;
		if (bx >= (int32_t)w) bx = (int32_t)w - 1;
		if (by >= (int32_t)h) by = (int32_t)h - 1;
		for (int32_t y = ay; y <= by; y++)
		{
			float py = y - y0, px = ax - x0; float* to = best + y * w;
			for (int32_t x = ax; x <= bx; x++, px += 1)
			{
				float t = (px * dx + py * dy) * inverse; t = t < 0 ? 0 : t > 1 ? 1 : t;
				float ex = px - t * dx, ey = py - t * dy, d = ex * ex + ey * ey;
				if (d < to[x]) to[x] = d;
			}
		}
		int32_t lo = (int32_t)ceilf(y0 < y1 ? y0 : y1), hi = (int32_t)ceilf(y0 < y1 ? y1 : y0);
		if (lo < 0) lo = 0;
		if (hi > (int32_t)h) hi = (int32_t)h;
		for (int32_t y = lo; y < hi; y++) { float x = ceilf(x0 + (y - y0) * dx / dy); int32_t c = x < 0 ? 0 : x > (float)w ? (int32_t)w : (int32_t)x; turns[y * (w + 1) + c] += dy > 0 ? 1 : -1; }
	}
	for (uint32_t y = 0; y < h; y++)
	{
		int32_t turn = 0;
		for (uint32_t x = 0; x < w; x++)
		{
			turn += turns[y * (w + 1) + x]; float d = sqrtf(best[y * w + x]) / (2 * spread), v = turn ? 0.5f + d : 0.5f - d;
			out[y * pitch + x] = (uint8_t)(v * 255 + 0.5f);
		}
	}
	ttf_memory(best, 0); ttf_memory(turns, 0);
}
