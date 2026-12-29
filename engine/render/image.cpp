// PNG (todas las profundidades, con y sin entrelazado) y JPEG secuencial, para ImageConversion.
#include "render.h"
#include "zlib.h"

namespace
{
uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

void* z_get(void*, unsigned n, unsigned size) { return muse_alloc(n * size, MUSE_MEM_TEXTURE); }
void z_drop(void*, void* p) { muse_free(p); }

// ---- PNG
struct Png { uint32_t w, h; int depth, color, interlace; const uint8_t* palette; uint32_t palette_count; const uint8_t* trns; uint32_t trns_size; };

bool png_unfilter(uint8_t* row, const uint8_t* up, uint32_t bytes, uint32_t step, int filter)
{
	for (uint32_t i = 0; i < bytes; i++)
	{
		const int a = i >= step ? row[i - step] : 0, b = up ? up[i] : 0, c = up && i >= step ? up[i - step] : 0;
		int v = 0;
		switch (filter)
		{
			case 0: return true;
			case 1: v = a; break;
			case 2: v = b; break;
			case 3: v = (a + b) >> 1; break;
			case 4: { const int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c); v = pa <= pb && pa <= pc ? a : pb <= pc ? b : c; break; }
			default: return false;
		}
		row[i] += v;
	}
	return true;
}

void png_texel(const Png& g, const uint8_t* row, uint32_t x, uint8_t* o)
{
	const int d = g.depth;
	const int channels = g.color == 2 ? 3 : g.color == 4 ? 2 : g.color == 6 ? 4 : 1;
	uint32_t s[4];                                   // 8 bits altos; los de menos de 8 tal cual
	uint32_t full[4];
	for (int k = 0; k < channels; k++)
	{
		if (d == 8) s[k] = full[k] = row[x * channels + k];
		else if (d == 16) { const uint8_t* p = row + (x * channels + k) * 2; s[k] = p[0]; full[k] = p[0] << 8 | p[1]; }
		else { const uint32_t bit = x * d; s[k] = full[k] = row[bit >> 3] >> (8 - d - (bit & 7)) & ((1 << d) - 1); }
	}
	o[3] = 255;
	if (g.color == 3)
	{
		const uint32_t i = s[0];
		for (int k = 0; k < 3; k++) o[k] = i < g.palette_count ? g.palette[i * 3 + k] : 0;
		if (i < g.trns_size) o[3] = g.trns[i];
		return;
	}
	if (channels < 3) { o[0] = o[1] = o[2] = d < 8 ? s[0] * 255 / ((1 << d) - 1) : s[0]; if (channels == 2) o[3] = s[1]; }
	else { for (int k = 0; k < channels; k++) o[k] = s[k]; }
	if (g.color == 0 && g.trns_size >= 2 && full[0] == (uint32_t)(g.trns[0] << 8 | g.trns[1])) o[3] = 0;
	if (g.color == 2 && g.trns_size >= 6)
	{
		bool same = true;
		for (int k = 0; k < 3; k++) same = same && full[k] == (uint32_t)(g.trns[k * 2] << 8 | g.trns[k * 2 + 1]);
		if (same) o[3] = 0;
	}
}

uint8_t* png_decode(const uint8_t* data, uint32_t size, int32_t* width, int32_t* height, bool* alpha)
{
	Png g;
	memset(&g, 0, sizeof(g));
	z_stream z;
	memset(&z, 0, sizeof(z));
	z.zalloc = z_get;
	z.zfree = z_drop;
	uint8_t *raw = NULL, *out = NULL;
	uint32_t raw_size = 0, channels = 0;
	bool open = false, ended = false;
	static const uint8_t ax[7] = { 0, 4, 0, 2, 0, 1, 0 }, ay[7] = { 0, 0, 4, 0, 2, 0, 1 }, sx[7] = { 8, 8, 4, 4, 2, 2, 1 }, sy[7] = { 8, 8, 8, 4, 4, 2, 2 };
	for (uint32_t at = 8; !ended && size - at >= 12; )
	{
		const uint32_t n = be32(data + at), kind = be32(data + at + 4);
		const uint8_t* body = data + at + 8;
		if (n > size - at - 12) break;
		at += n + 12;
		if (kind == 0x49484452 && n >= 13)          // IHDR
		{
			g.w = be32(body); g.h = be32(body + 4); g.depth = body[8]; g.color = body[9]; g.interlace = body[12];
			channels = g.color == 2 ? 3 : g.color == 4 ? 2 : g.color == 6 ? 4 : 1;
			const bool depth_ok = g.depth == 8 || (g.depth == 16 && g.color != 3) || ((g.depth == 1 || g.depth == 2 || g.depth == 4) && (g.color == 0 || g.color == 3));
			if (g.w == 0 || g.h == 0 || g.w > 8192 || g.h > 8192 || !depth_ok || g.color > 6 || g.color == 1 || g.color == 5 || g.interlace > 1) return NULL;
			for (int p = 0; p < (g.interlace ? 7 : 1); p++)
			{
				const uint32_t w = g.interlace ? (g.w + sx[p] - 1 - ax[p]) / sx[p] : g.w, h = g.interlace ? (g.h + sy[p] - 1 - ay[p]) / sy[p] : g.h;
				if (w && h) raw_size += h * (1 + (w * channels * g.depth + 7) / 8);
			}
			raw = (uint8_t*)muse_try_alloc(raw_size, MUSE_MEM_TEXTURE);
			if (raw == NULL || inflateInit(&z) != Z_OK) { muse_free(raw); return NULL; }
			open = true;
			z.next_out = raw;
			z.avail_out = raw_size;
		}
		else if (kind == 0x504C5445) { g.palette = body; g.palette_count = n / 3; }
		else if (kind == 0x74524E53) { g.trns = body; g.trns_size = n; }
		else if (kind == 0x49444154 && open)
		{
			z.next_in = (Bytef*)body;
			z.avail_in = n;
			const int e = inflate(&z, Z_NO_FLUSH);
			if (e != Z_OK && e != Z_STREAM_END && e != Z_BUF_ERROR) break;
		}
		else if (kind == 0x49454E44) ended = true;
	}
	bool ok = open && z.total_out == raw_size;
	if (open) inflateEnd(&z);
	if (ok) out = (uint8_t*)muse_try_alloc(g.w * g.h * 4, MUSE_MEM_TEXTURE);
	ok = ok && out;
	uint8_t* row = raw;
	for (int p = 0; ok && p < (g.interlace ? 7 : 1); p++)
	{
		const uint32_t w = g.interlace ? (g.w + sx[p] - 1 - ax[p]) / sx[p] : g.w, h = g.interlace ? (g.h + sy[p] - 1 - ay[p]) / sy[p] : g.h;
		if (w == 0 || h == 0) continue;
		const uint32_t bytes = (w * channels * g.depth + 7) / 8, step = channels * g.depth >= 8 ? channels * g.depth / 8 : 1;
		const uint8_t* up = NULL;
		for (uint32_t y = 0; y < h && ok; y++)
		{
			ok = png_unfilter(row + 1, up, bytes, step, row[0]);
			up = row + 1;
			for (uint32_t x = 0; x < w; x++)
			{
				const uint32_t px = g.interlace ? ax[p] + x * sx[p] : x, py = g.interlace ? ay[p] + y * sy[p] : y;
				png_texel(g, up, x, out + ((g.h - 1 - py) * g.w + px) * 4);
			}
			row += bytes + 1;
		}
	}
	muse_free(raw);
	if (!ok) { muse_free(out); return NULL; }
	*width = g.w;
	*height = g.h;
	*alpha = g.color == 4 || g.color == 6 || g.trns_size;
	return out;
}

// ---- JPEG secuencial de 8 bits (SOF0 y SOF1), con submuestreo y reinicios
struct Huffman { uint8_t count[17]; uint8_t value[256]; int32_t first[18], base[17]; bool set; };
struct Component { int id, h, v, table, dc, ac, last; uint32_t stride, rows; uint8_t* plane; };
struct Jpeg
{
	const uint8_t *at, *end;
	uint32_t bits; int have; bool marker, bad;
	uint16_t quant[4][64];
	Huffman dc[4], ac[4];
	Component c[3];
	int components;
	uint32_t w, h;
};
const uint8_t zigzag[64] = { 0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63 };

int jpeg_bit(Jpeg* j)
{
	if (j->have == 0)
	{
		uint8_t b = 0;                               // tras una marca se rellena con ceros
		if (!j->marker && j->at < j->end)
		{
			b = *j->at++;
			if (b == 0xFF) { if (j->at < j->end && *j->at == 0) j->at++; else { j->at--; j->marker = true; b = 0; } }
		}
		j->bits = b;
		j->have = 8;
	}
	return j->bits >> --j->have & 1;
}
int jpeg_symbol(Jpeg* j, const Huffman* t)
{
	int32_t code = 0;
	for (int n = 1; n <= 16; n++)
	{
		code = code << 1 | jpeg_bit(j);
		if (code - t->first[n] < t->count[n] && code >= t->first[n]) return t->value[t->base[n] + code - t->first[n]];
	}
	j->bad = true;
	return 0;
}
int jpeg_extend(Jpeg* j, int n)
{
	int v = 0;
	for (int i = 0; i < n; i++) v = v << 1 | jpeg_bit(j);
	return n && v < 1 << (n - 1) ? v - (1 << n) + 1 : v;
}
// Transformada inversa separable, directa por la tabla de cosenos.
void jpeg_inverse(const float* in, uint8_t* to, uint32_t stride)
{
	static float table[8][8];
	if (table[0][0] == 0)
		for (int x = 0; x < 8; x++) for (int u = 0; u < 8; u++) table[x][u] = (float)(__builtin_cos((2 * x + 1) * u * 3.14159265358979 / 16) * (u ? 0.5 : 0.35355339059327));
	float half[64];
	for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) { float s = 0; for (int u = 0; u < 8; u++) s += in[y * 8 + u] * table[x][u]; half[y * 8 + x] = s; }
	for (int x = 0; x < 8; x++) for (int y = 0; y < 8; y++)
	{
		float s = 128.5f;
		for (int v = 0; v < 8; v++) s += half[v * 8 + x] * table[y][v];
		to[y * stride + x] = s < 0 ? 0 : s > 255 ? 255 : (uint8_t)s;
	}
}
bool jpeg_scan(Jpeg* j, uint32_t restart)
{
	int hm = 1, vm = 1;
	for (int i = 0; i < j->components; i++) { if (j->c[i].h > hm) hm = j->c[i].h; if (j->c[i].v > vm) vm = j->c[i].v; }
	const uint32_t mw = (j->w + hm * 8 - 1) / (hm * 8), mh = (j->h + vm * 8 - 1) / (vm * 8);
	for (int i = 0; i < j->components; i++)
	{
		Component& c = j->c[i];
		c.stride = mw * c.h * 8;
		c.rows = mh * c.v * 8;
		c.plane = (uint8_t*)muse_try_alloc(c.stride * c.rows, MUSE_MEM_TEXTURE);
		if (c.plane == NULL || !j->dc[c.dc].set || !j->ac[c.ac].set) return false;
	}
	uint32_t left = restart;
	for (uint32_t m = 0; m < mw * mh && !j->bad; m++)
	{
		if (restart && left == 0)
		{
			j->have = 0;
			j->marker = false;
			while (j->at + 1 < j->end && !(j->at[0] == 0xFF && j->at[1] >= 0xD0 && j->at[1] <= 0xD7)) j->at++;
			j->at += 2;
			for (int i = 0; i < j->components; i++) j->c[i].last = 0;
			left = restart;
		}
		left--;
		for (int i = 0; i < j->components; i++)
			for (int b = 0; b < j->c[i].h * j->c[i].v; b++)
			{
				Component& c = j->c[i];
				float block[64] = { 0 };
				c.last += jpeg_extend(j, jpeg_symbol(j, &j->dc[c.dc]) & 15);
				block[0] = (float)c.last * j->quant[c.table][0];
				for (int k = 1; k < 64; k++)
				{
					const int s = jpeg_symbol(j, &j->ac[c.ac]), run = s >> 4, n = s & 15;
					if (n == 0) { if (run != 15) break; k += 15; continue; }
					k += run;
					if (k > 63) { j->bad = true; break; }
					block[zigzag[k]] = (float)jpeg_extend(j, n) * j->quant[c.table][k];
				}
				const uint32_t x = (m % mw * c.h + b % c.h) * 8, y = (m / mw * c.v + b / c.h) * 8;
				jpeg_inverse(block, c.plane + y * c.stride + x, c.stride);
			}
	}
	return !j->bad;
}
uint8_t clamp8(float v) { return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)(v + 0.5f); }

uint8_t* jpeg_decode(const uint8_t* data, uint32_t size, int32_t* width, int32_t* height)
{
	Jpeg* j = (Jpeg*)muse_alloc(sizeof(Jpeg), MUSE_MEM_TEXTURE);
	const uint8_t *p = data + 2, *end = data + size;
	uint32_t restart = 0;
	bool ok = false;
	while (end - p >= 4)
	{
		if (*p != 0xFF) { p++; continue; }
		const int kind = p[1];
		if (kind == 0xFF) { p++; continue; }
		if (kind == 0 || (kind >= 0xD0 && kind <= 0xD8)) { p += 2; continue; }
		const uint32_t n = p[2] << 8 | p[3];
		const uint8_t *b = p + 4, *e = p + 2 + n;
		if (n < 2 || e > end) break;
		if (kind == 0xDB)
			while (b < e)
			{
				const int wide = *b >> 4, i = *b & 3;
				if (e - ++b < 64 * (wide ? 2 : 1)) break;
				for (int k = 0; k < 64; k++) { j->quant[i][k] = wide ? b[0] << 8 | b[1] : *b; b += wide ? 2 : 1; }
			}
		else if (kind == 0xC4)
			while (e - b >= 17)
			{
				Huffman& t = (*b >> 4 ? j->ac : j->dc)[*b & 3];
				b++;
				int32_t total = 0, code = 0;
				for (int i = 1; i <= 16; i++) { t.count[i] = *b++; t.base[i] = total; t.first[i] = code; total += t.count[i]; code = (code + t.count[i]) << 1; }
				if (total > 256 || e - b < total) break;
				memcpy(t.value, b, total);
				b += total;
				t.set = true;
			}
		else if (kind == 0xC0 || kind == 0xC1)
		{
			if (e - b < 6 || b[0] != 8) break;
			j->h = b[1] << 8 | b[2]; j->w = b[3] << 8 | b[4]; j->components = b[5];
			if ((j->components != 1 && j->components != 3) || e - b < 6 + j->components * 3 || j->w == 0 || j->h == 0 || j->w > 8192 || j->h > 8192) { j->components = 0; break; }
			for (int i = 0; i < j->components; i++)
			{
				Component& c = j->c[i];
				c.id = b[6 + i * 3]; c.h = b[7 + i * 3] >> 4; c.v = b[7 + i * 3] & 15; c.table = b[8 + i * 3] & 3;
				if (c.h < 1 || c.h > 4 || c.v < 1 || c.v > 4) { j->components = 0; break; }
			}
			if (j->components == 1) j->c[0].h = j->c[0].v = 1;
		}
		else if (kind > 0xC1 && kind <= 0xCF && kind != 0xC8 && kind != 0xCC) { muse_warn_once("LoadImage: JPEG progresivo o aritmético sin soporte", NULL); break; }
		else if (kind == 0xDD && n >= 4) restart = b[0] << 8 | b[1];
		else if (kind == 0xDA)
		{
			if (j->components == 0 || e - b < 1 + j->components * 2 || b[0] != j->components) break;
			for (int i = 0; i < j->components; i++)
				for (int k = 0; k < j->components; k++) if (j->c[k].id == b[1 + i * 2]) { j->c[k].dc = b[2 + i * 2] >> 4 & 3; j->c[k].ac = b[2 + i * 2] & 3; }
			j->at = e;
			j->end = end;
			ok = jpeg_scan(j, restart);
			break;
		}
		p = e;
	}
	uint8_t* out = ok ? (uint8_t*)muse_try_alloc(j->w * j->h * 4, MUSE_MEM_TEXTURE) : NULL;
	if (out)
	{
		const Component* c = j->c;
		int hm = 1, vm = 1;
		for (int i = 0; i < j->components; i++) { if (c[i].h > hm) hm = c[i].h; if (c[i].v > vm) vm = c[i].v; }
		for (uint32_t y = 0; y < j->h; y++)
		{
			uint8_t* o = out + (j->h - 1 - y) * j->w * 4;
			for (uint32_t x = 0; x < j->w; x++, o += 4)
			{
				float s[3] = { 0, 128, 128 };
				for (int i = 0; i < j->components; i++) s[i] = c[i].plane[y * c[i].v / vm * c[i].stride + x * c[i].h / hm];
				o[0] = clamp8(s[0] + 1.402f * (s[2] - 128));
				o[1] = clamp8(s[0] - 0.344136f * (s[1] - 128) - 0.714136f * (s[2] - 128));
				o[2] = clamp8(s[0] + 1.772f * (s[1] - 128));
				o[3] = 255;
			}
		}
		*width = j->w;
		*height = j->h;
	}
	for (int i = 0; i < 3; i++) muse_free(j->c[i].plane);
	muse_free(j);
	return out;
}

void put32(uint8_t* p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
uint8_t* png_chunk(uint8_t* p, const char* kind, uint32_t size)
{
	put32(p, size);
	memcpy(p + 4, kind, 4);
	put32(p + 8 + size, crc32(crc32(0, NULL, 0), p + 4, size + 4));
	return p + 12 + size;
}
}

uint8_t* image_decode(const uint8_t* data, uint32_t size, int32_t* width, int32_t* height, bool* alpha)
{
	static const uint8_t png[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
	*alpha = false;
	if (size > 33 && memcmp(data, png, 8) == 0) return png_decode(data, size, width, height, alpha);
	if (size > 4 && data[0] == 0xFF && data[1] == 0xD8) return jpeg_decode(data, size, width, height);
	return NULL;
}

uint8_t* image_encode_png(const uint8_t* rgba, int32_t width, int32_t height, uint32_t* size)
{
	const uint32_t row = width * 4 + 1;
	uLong room = compressBound(row * height);
	uint8_t* raw = (uint8_t*)muse_try_alloc(row * height, MUSE_MEM_TEXTURE);
	uint8_t* out = raw ? (uint8_t*)muse_try_alloc(room + 64, MUSE_MEM_TEXTURE) : NULL;
	if (out == NULL) { muse_free(raw); return NULL; }
	for (int32_t y = 0; y < height; y++) memcpy(raw + y * row + 1, rgba + (height - 1 - y) * width * 4, width * 4);
	static const uint8_t head[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
	memcpy(out, head, 8);
	put32(out + 16, width);
	put32(out + 20, height);
	out[24] = 8; out[25] = 6; out[26] = out[27] = out[28] = 0;
	uint8_t* p = png_chunk(out + 8, "IHDR", 13);
	const int e = compress2(p + 8, &room, raw, row * height, 6);
	muse_free(raw);
	if (e != Z_OK) { muse_free(out); return NULL; }
	p = png_chunk(p, "IDAT", (uint32_t)room);
	p = png_chunk(p, "IEND", 0);
	*size = (uint32_t)(p - out);
	return out;
}
