// Descodificador de Vorbis I. Los vectores son los de GCC: en la consola salen instrucciones VMX y en el PC las suyas.
#include "vorbis.h"
#include <math.h>
#include <string.h>

typedef float V4 __attribute__((vector_size(16)));
typedef int32_t I4 __attribute__((vector_size(16)));

namespace
{
enum { MAX_POSTS = 65, FAST_BITS = 10, LONGEST_CODE = 24, PASSES = 8 };

struct Book
{
	uint32_t entries, dims, fast_bits, long_count;
	uint32_t* fast;                                         // índice: bits tal como llegan. Valor: símbolo << 8 | longitud; 0 si es más largo
	uint32_t *long_code, *long_symbol;                      // los largos, por código alineado arriba y en orden
	uint8_t* long_length;
	float* vectors;                                         // entries * dims, o NULL
	uint8_t* digits;                                        // como libro de clases: entries * dims
};
struct Floor
{
	uint32_t partitions, posts, multiplier, range, amplitude_bits;
	uint8_t partition_class[32], class_dims[16], class_bits[16], class_master[16];
	int16_t class_book[16][8];
	uint16_t x[MAX_POSTS];
	uint8_t order[MAX_POSTS], low[MAX_POSTS], high[MAX_POSTS];
};
struct Residue
{
	uint32_t type, begin, end, partition, classes, class_book, passes;
	int16_t book[64][PASSES];
};
struct Mapping { uint8_t floor, residue; bool coupled; uint8_t magnitude, angle; };
struct Transform                                            // DCT-IV de half líneas con una FFT compleja de half / 2
{
	uint32_t half;
	float *twist_re, *twist_im;                             // half / 2
	float* first;                                           // giros de la primera etapa: 6 tandas de half / 8
	float* rest;                                            // 6 por mariposa en las demás
	float* window;                                          // pendiente de half muestras
};
}

struct VorbisSetup
{
	void* (*alloc)(size_t);
	void (*release)(void*);
	const char* error;
	uint32_t channels, rate, bytes, book_count, floor_count, residue_count, mapping_count, mode_count, mode_bits, memory_count;
	Book* books; Floor* floors; Residue* residues;
	Mapping mappings[64];
	struct { uint8_t flag, mapping; } modes[64];
	Transform transforms[2];
	float curve[256];                                       // de decibelios a ganancia
	void* memory[1600];
};

namespace
{
// ---- Bits, del menos significativo al más, en orden de bytes little-endian
struct Bits { const uint8_t* data; uint32_t at, end; };
inline uint32_t load_le(const uint8_t* p)
{
	uint32_t v;
	memcpy(&v, p, 4);
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	v = __builtin_bswap32(v);
#endif
	return v;
}
inline uint32_t peek(const Bits& b) { return load_le(b.data + (b.at >> 3)) >> (b.at & 7); }     // al menos 25 bits buenos
inline uint32_t take(Bits& b, uint32_t n)
{
	if (b.at + n > b.end) { b.at = b.end + 1; return 0; }
	const uint32_t v = peek(b) & ((1u << n) - 1);
	b.at += n;
	return v;
}
uint32_t take32(Bits& b) { const uint32_t low = take(b, 16); return low | take(b, 16) << 16; }
inline bool spent(const Bits& b) { return b.at > b.end; }
inline uint32_t bit_length(uint32_t v) { return v ? 32 - __builtin_clz(v) : 0; }
uint32_t reverse(uint32_t v)
{
	v = (v >> 1 & 0x55555555) | (v & 0x55555555) << 1;
	v = (v >> 2 & 0x33333333) | (v & 0x33333333) << 2;
	v = (v >> 4 & 0x0F0F0F0F) | (v & 0x0F0F0F0F) << 4;
	return __builtin_bswap32(v);
}

uint32_t __attribute__((noinline)) decode_long(const Book& k, uint32_t bits)
{
	const uint32_t key = reverse(bits);
	uint32_t a = 0, b = k.long_count;
	while (a < b) { const uint32_t m = (a + b) / 2; if (k.long_code[m] <= key) a = m + 1; else b = m; }
	if (a-- == 0) return 0;
	const uint32_t n = k.long_length[a];
	return ((k.long_code[a] ^ key) >> (32 - n)) == 0 ? k.long_symbol[a] << 8 | n : 0;
}
// Símbolo siguiente, o -1 si el paquete se acaba antes o el código no existe.
inline int32_t symbol(const Book& k, Bits& b)
{
	const uint32_t bits = peek(b);
	uint32_t e = k.fast[bits & ((1u << k.fast_bits) - 1)];
	if (__builtin_expect(e == 0, 0) && (e = decode_long(k, bits)) == 0) { b.at = b.end + 1; return -1; }
	b.at += e & 0xFF;
	return __builtin_expect(b.at > b.end, 0) ? -1 : (int32_t)(e >> 8);
}

// ---- Preparación
bool fail(VorbisSetup* s, const char* what) { if (s->error == NULL) s->error = what; return false; }
template<class T> T* make(VorbisSetup* s, size_t n)
{
	if (s->memory_count == sizeof(s->memory) / sizeof(s->memory[0])) { fail(s, "demasiadas tablas"); return NULL; }
	const size_t bytes = (n * sizeof(T) + 15) & ~(size_t)15;
	void* p = s->alloc(bytes ? bytes : 16);
	if (p == NULL) { fail(s, "sin memoria"); return NULL; }
	memset(p, 0, bytes);
	s->memory[s->memory_count++] = p; s->bytes += (uint32_t)bytes;
	return (T*)p;
}

bool make_codes(VorbisSetup* s, Book* k, const uint8_t* length, uint32_t longest)
{
	// Ramas del árbol que siguen libres. La especificación da a cada entrada el código más bajo que quede con su longitud.
	struct Branch { uint32_t code, depth; } branches[33];
	uint32_t branch_count = 1;
	branches[0].code = branches[0].depth = 0;
	uint32_t used = 0, deep = 0;
	for (uint32_t i = 0; i < k->entries; i++) if (length[i]) { used++; if (length[i] > FAST_BITS) deep++; }
	k->fast_bits = longest < FAST_BITS ? (longest ? longest : 1) : (uint32_t)FAST_BITS;
	k->fast = make<uint32_t>(s, (size_t)1 << k->fast_bits);
	k->long_code = make<uint32_t>(s, deep); k->long_symbol = make<uint32_t>(s, deep); k->long_length = make<uint8_t>(s, deep);
	if (s->error) return false;
	for (uint32_t i = 0; i < k->entries; i++)
	{
		const uint32_t n = length[i];
		if (n == 0) continue;
		uint32_t best = branch_count;
		for (uint32_t b = 0; b < branch_count; b++)
			if (branches[b].depth <= n && (best == branch_count || branches[b].code < branches[best].code)) best = b;
		if (best == branch_count) return fail(s, "codigos de mas en un libro");
		// Se baja por la izquierda hasta la longitud pedida; lo que queda a la derecha en cada nivel sigue libre.
		const uint32_t code = branches[best].code;
		uint32_t depth = branches[best].depth;
		branches[best] = branches[--branch_count];
		while (depth < n)
		{
			depth++;
			branches[branch_count].code = code | 1u << (32 - depth);
			branches[branch_count++].depth = depth;
		}
		if (n <= k->fast_bits) for (uint32_t j = reverse(code); j < 1u << k->fast_bits; j += 1u << n) k->fast[j] = i << 8 | n;
		else
		{
			uint32_t at = k->long_count++;
			for (; at > 0 && k->long_code[at - 1] > code; at--) { k->long_code[at] = k->long_code[at - 1]; k->long_symbol[at] = k->long_symbol[at - 1]; k->long_length[at] = k->long_length[at - 1]; }
			k->long_code[at] = code; k->long_symbol[at] = i; k->long_length[at] = (uint8_t)n;
		}
	}
	// Un libro con una sola entrada gasta un bit, valga lo que valga.
	if (used == 1 && longest == 1) k->fast[1] = k->fast[0];
	return true;
}

float unpack_float(uint32_t v)
{
	const float m = (float)(v & 0x1FFFFF);
	return ldexpf(v >> 31 ? -m : m, (int)(v >> 21 & 0x3FF) - 788);
}

bool read_book(VorbisSetup* s, Book* k, Bits& b)
{
	if (take(b, 24) != 0x564342) return fail(s, "marca de libro");
	k->dims = take(b, 16); k->entries = take(b, 24);
	if (spent(b) || k->entries == 0 || k->entries > 65536 || k->dims > 64) return fail(s, "tamano de libro");
	uint8_t* length = make<uint8_t>(s, k->entries);
	if (length == NULL) return false;
	uint32_t longest = 0;
	if (take(b, 1))
	{
		uint32_t n = take(b, 5) + 1;
		for (uint32_t i = 0; i < k->entries; n++)
		{
			const uint32_t run = take(b, bit_length(k->entries - i));
			if (spent(b) || run > k->entries - i || n > 32) return fail(s, "longitudes de libro");
			memset(length + i, (int)n, run); i += run;
			if (run) longest = n;
		}
	}
	else
	{
		const bool sparse = take(b, 1) != 0;
		for (uint32_t i = 0; i < k->entries; i++)
		{
			if (!sparse || take(b, 1)) length[i] = (uint8_t)(take(b, 5) + 1);
			if (length[i] > longest) longest = length[i];
		}
	}
	if (spent(b)) return fail(s, "libro cortado");
	if (longest > LONGEST_CODE) return fail(s, "codigo de mas de 24 bits");
	if (!make_codes(s, k, length, longest)) return false;
	const uint32_t lookup = take(b, 4);
	if (lookup == 0) return !spent(b) || fail(s, "libro cortado");
	if (lookup > 2 || k->dims == 0) return fail(s, "tabla de vectores");
	const float least = unpack_float(take32(b)), delta = unpack_float(take32(b));
	const uint32_t value_bits = take(b, 4) + 1;
	const bool chained = take(b, 1) != 0;
	uint32_t count = k->entries * k->dims;
	if (lookup == 1)
	{
		// Mayor entero cuya potencia dims no pasa de entries.
		for (count = 1;; count++)
		{
			uint64_t p = 1;
			for (uint32_t i = 0; i < k->dims && p <= k->entries; i++) p *= count + 1;
			if (p > k->entries) break;
		}
	}
	uint16_t* value = make<uint16_t>(s, count);
	k->vectors = make<float>(s, k->entries * k->dims);
	if (s->error) return false;
	for (uint32_t i = 0; i < count; i++) value[i] = (uint16_t)take(b, value_bits);
	if (spent(b)) return fail(s, "vectores cortados");
	for (uint32_t i = 0; i < k->entries; i++)
	{
		float last = 0;
		uint32_t rest = i;
		for (uint32_t d = 0; d < k->dims; d++)
		{
			const uint32_t m = lookup == 1 ? value[rest % count] : value[i * k->dims + d];
			rest /= count;
			const float v = (float)m * delta + least + last;
			k->vectors[i * k->dims + d] = v;
			if (chained) last = v;
		}
	}
	return true;
}

bool read_floor(VorbisSetup* s, Floor* f, Bits& b)
{
	if (take(b, 16) != 1) return fail(s, "suelo que no es de tipo 1");
	uint32_t classes = 0;
	f->partitions = take(b, 5);
	for (uint32_t i = 0; i < f->partitions; i++) { f->partition_class[i] = (uint8_t)take(b, 4); if (f->partition_class[i] >= classes) classes = f->partition_class[i] + 1u; }
	for (uint32_t i = 0; i < classes; i++)
	{
		f->class_dims[i] = (uint8_t)(take(b, 3) + 1); f->class_bits[i] = (uint8_t)take(b, 2);
		if (f->class_bits[i] && (f->class_master[i] = (uint8_t)take(b, 8)) >= s->book_count) return fail(s, "libro de suelo");
		for (uint32_t j = 0; j < 1u << f->class_bits[i]; j++) if ((f->class_book[i][j] = (int16_t)((int)take(b, 8) - 1)) >= (int)s->book_count) return fail(s, "libro de suelo");
	}
	static const uint16_t ranges[4] = { 256, 128, 86, 64 };
	f->multiplier = take(b, 2) + 1; f->range = ranges[f->multiplier - 1]; f->amplitude_bits = bit_length(f->range - 1);
	const uint32_t bits = take(b, 4);
	f->x[0] = 0; f->x[1] = (uint16_t)(1u << bits); f->posts = 2;
	for (uint32_t i = 0; i < f->partitions; i++)
		for (uint32_t j = 0; j < f->class_dims[f->partition_class[i]]; j++)
		{
			if (f->posts == MAX_POSTS) return fail(s, "puntos de suelo");
			f->x[f->posts++] = (uint16_t)take(b, bits);
		}
	if (spent(b)) return fail(s, "suelo cortado");
	for (uint32_t i = 0; i < f->posts; i++)
	{
		uint32_t at = i;
		for (; at > 0 && f->x[f->order[at - 1]] > f->x[i]; at--) f->order[at] = f->order[at - 1];
		if (at > 0 && f->x[f->order[at - 1]] == f->x[i]) return fail(s, "puntos de suelo repetidos");
		f->order[at] = (uint8_t)i;
	}
	for (uint32_t i = 2; i < f->posts; i++)
	{
		uint32_t low = 0, high = 1;
		for (uint32_t j = 0; j < i; j++)
		{
			if (f->x[j] < f->x[i] && f->x[j] > f->x[low]) low = j;
			if (f->x[j] > f->x[i] && f->x[j] < f->x[high]) high = j;
		}
		f->low[i] = (uint8_t)low; f->high[i] = (uint8_t)high;
	}
	return true;
}

bool read_residue(VorbisSetup* s, Residue* r, Bits& b)
{
	r->type = take(b, 16);
	if (r->type != 1 && r->type != 2) return fail(s, "tipo de residuo");
	r->begin = take(b, 24); r->end = take(b, 24); r->partition = take(b, 24) + 1; r->classes = take(b, 6) + 1; r->class_book = take(b, 8);
	if (spent(b) || r->class_book >= s->book_count || r->end < r->begin || r->partition < 8) return fail(s, "residuo");
	uint8_t cascade[64];
	for (uint32_t i = 0; i < r->classes; i++) { const uint32_t low = take(b, 3); cascade[i] = (uint8_t)(low | (take(b, 1) ? take(b, 5) << 3 : 0)); }
	for (uint32_t i = 0; i < r->classes; i++)
		for (uint32_t p = 0; p < PASSES; p++)
		{
			r->book[i][p] = -1;
			if (!(cascade[i] >> p & 1)) continue;
			const uint32_t k = take(b, 8);
			if (k >= s->book_count || s->books[k].vectors == NULL || r->partition % s->books[k].dims != 0) return fail(s, "libro de residuo");
			r->book[i][p] = (int16_t)k;
			if (p + 1 > r->passes) r->passes = p + 1;
		}
	Book& k = s->books[r->class_book];
	if (spent(b) || k.dims == 0 || k.dims > 16) return fail(s, "libro de clases");
	if (k.digits != NULL) return true;
	// Las clases de cada palabra, ya separadas: dividir en el camino de sonido es caro en esta CPU.
	if ((k.digits = make<uint8_t>(s, k.entries * k.dims)) == NULL) return false;
	for (uint32_t i = 0; i < k.entries; i++)
	{
		uint32_t v = i;
		for (uint32_t d = k.dims; d-- > 0; v /= r->classes) k.digits[i * k.dims + d] = (uint8_t)(v % r->classes);
	}
	return true;
}

bool make_transform(VorbisSetup* s, Transform* t, uint32_t half)
{
	const double pi = 3.14159265358979323846;
	const uint32_t n = half / 2;
	t->half = half;
	t->twist_re = make<float>(s, n); t->twist_im = make<float>(s, n); t->window = make<float>(s, half);
	t->first = make<float>(s, n / 4 * 6); t->rest = make<float>(s, n);
	if (s->error) return false;
	for (uint32_t i = 0; i < n; i++) { const double a = -pi * (8 * i + 1) / (8.0 * half); t->twist_re[i] = (float)cos(a); t->twist_im[i] = (float)sin(a); }
	for (uint32_t i = 0; i < half; i++) { const double v = sin(pi / 2 * (i + 0.5) / half); t->window[i] = (float)sin(pi / 2 * v * v); }
	for (uint32_t p = 0; p < n / 4; p++)
		for (uint32_t j = 1; j <= 3; j++) { const double a = -2 * pi * p * j / n; t->first[(j - 1) * 2 * (n / 4) + p] = (float)cos(a); t->first[((j - 1) * 2 + 1) * (n / 4) + p] = (float)sin(a); }
	float* w = t->rest;
	for (uint32_t m = n / 4; m >= 4; m /= 4)
		for (uint32_t p = 0; p < m / 4; p++)
			for (uint32_t j = 1; j <= 3; j++) { const double a = -2 * pi * p * j / m; *w++ = (float)cos(a); *w++ = (float)sin(a); }
	return true;
}

bool read_setup(VorbisSetup* s, const uint8_t* id, uint32_t id_size, const uint8_t* setup, uint32_t setup_size)
{
	if (id_size != 30 || id[0] != 1 || memcmp(id + 1, "vorbis", 6) != 0 || load_le(id + 7) != 0) return fail(s, "cabecera de identificacion");
	s->channels = id[11]; s->rate = load_le(id + 12);
	if (s->channels < 1 || s->channels > VORBIS_CHANNELS || s->rate == 0) return fail(s, "canales o frecuencia");
	const uint32_t small = 1u << (id[28] & 15), large = 1u << (id[28] >> 4);
	if (small < 128 || large < small || large > 2 * VORBIS_HALF_MAX) return fail(s, "tamano de bloque");
	if (setup_size < 8 || setup[0] != 5 || memcmp(setup + 1, "vorbis", 6) != 0) return fail(s, "cabecera de tablas");
	Bits b = { setup, 56, setup_size * 8 };
	s->book_count = take(b, 8) + 1;
	if ((s->books = make<Book>(s, s->book_count)) == NULL) return false;
	for (uint32_t i = 0; i < s->book_count; i++) if (!read_book(s, &s->books[i], b)) return false;
	for (uint32_t n = take(b, 6) + 1; n > 0; n--) if (take(b, 16) != 0) return fail(s, "transformadas de tiempo");
	s->floor_count = take(b, 6) + 1;
	if ((s->floors = make<Floor>(s, s->floor_count)) == NULL) return false;
	for (uint32_t i = 0; i < s->floor_count; i++) if (!read_floor(s, &s->floors[i], b)) return false;
	s->residue_count = take(b, 6) + 1;
	if ((s->residues = make<Residue>(s, s->residue_count)) == NULL) return false;
	for (uint32_t i = 0; i < s->residue_count; i++) if (!read_residue(s, &s->residues[i], b)) return false;
	s->mapping_count = take(b, 6) + 1;
	for (uint32_t i = 0; i < s->mapping_count; i++)
	{
		Mapping& m = s->mappings[i];
		if (take(b, 16) != 0) return fail(s, "tipo de mapa");
		if (take(b, 1)) return fail(s, "mapa con varios submapas");
		if (take(b, 1))
		{
			const uint32_t steps = take(b, 8) + 1, bits = bit_length(s->channels - 1);
			if (steps != 1 || s->channels != 2) return fail(s, "acoplamiento");
			m.coupled = true; m.magnitude = (uint8_t)take(b, bits); m.angle = (uint8_t)take(b, bits);
			if (m.magnitude == m.angle) return fail(s, "acoplamiento");
		}
		if (take(b, 2) != 0) return fail(s, "mapa");
		take(b, 8); m.floor = (uint8_t)take(b, 8); m.residue = (uint8_t)take(b, 8);
		if (m.floor >= s->floor_count || m.residue >= s->residue_count) return fail(s, "mapa");
	}
	s->mode_count = take(b, 6) + 1; s->mode_bits = bit_length(s->mode_count - 1);
	for (uint32_t i = 0; i < s->mode_count; i++)
	{
		s->modes[i].flag = (uint8_t)take(b, 1);
		if (take32(b) != 0) return fail(s, "modo");
		if ((s->modes[i].mapping = (uint8_t)take(b, 8)) >= s->mapping_count) return fail(s, "modo");
	}
	if (take(b, 1) != 1 || spent(b)) return fail(s, "tablas cortadas");
	for (uint32_t i = 0; i < 256; i++) s->curve[i] = (float)pow(10.0, ((double)i - 255) * 0.02734375);     // 140 dB en 256 pasos
	return make_transform(s, &s->transforms[0], small / 2) && make_transform(s, &s->transforms[1], large / 2);
}

// ---- Suelo
inline int32_t point(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t x)
{
	const int32_t dy = y1 - y0, off = (dy < 0 ? -dy : dy) * (x - x0) / (x1 - x0);
	return dy < 0 ? y0 - off : y0 + off;
}
// false: canal en silencio en este paquete.
bool read_curve(const VorbisSetup* s, const Floor& f, Bits& b, int32_t* y)
{
	if (!take(b, 1)) return false;
	y[0] = (int32_t)take(b, f.amplitude_bits); y[1] = (int32_t)take(b, f.amplitude_bits);
	uint32_t n = 2;
	for (uint32_t i = 0; i < f.partitions; i++)
	{
		const uint32_t c = f.partition_class[i], bits = f.class_bits[c];
		int32_t choice = 0;
		if (bits && (choice = symbol(s->books[f.class_master[c]], b)) < 0) return false;
		for (uint32_t j = 0; j < f.class_dims[c]; j++, choice >>= bits)
		{
			const int32_t k = f.class_book[c][choice & ((1 << bits) - 1)];
			if (k < 0) y[n++] = 0;
			else if ((y[n++] = symbol(s->books[k], b)) < 0) return false;
		}
	}
	return !spent(b);
}
void apply_curve(const VorbisSetup* s, const Floor& f, int32_t* y, float* line, uint32_t half)
{
	bool used[MAX_POSTS];
	used[0] = used[1] = true;
	for (uint32_t i = 2; i < f.posts; i++)
	{
		const uint32_t l = f.low[i], h = f.high[i];
		const int32_t guess = point(f.x[l], y[l], f.x[h], y[h], f.x[i]), up = (int32_t)f.range - guess, down = guess, v = y[i];
		used[i] = v != 0;
		if (v == 0) { y[i] = guess; continue; }
		used[l] = used[h] = true;
		const int32_t room = 2 * (up < down ? up : down);
		if (v >= room) y[i] = up > down ? v - down + guess : guess - v + up - 1;
		else y[i] = v & 1 ? guess - (v + 1) / 2 : guess + v / 2;
	}
	const int32_t scale = (int32_t)f.multiplier, end = (int32_t)half;
	int32_t x0 = 0, y0 = y[0] * scale;
	for (uint32_t i = 1; i <= f.posts && x0 < end; i++)
	{
		int32_t x1 = end, y1 = y0;
		if (i < f.posts) { const uint32_t o = f.order[i]; if (!used[o]) continue; x1 = f.x[o]; y1 = y[o] * scale; }
		const int32_t dy = y1 - y0, dx = x1 - x0, base = dy / dx, sign = dy < 0 ? -1 : 1, rest = (dy < 0 ? -dy : dy) - (base < 0 ? -base : base) * dx;
		const int32_t stop = x1 < end ? x1 : end;
		int32_t error = 0, v = y0;
		if (dy == 0) { const float g = s->curve[v & 255]; for (int32_t x = x0; x < stop; x++) line[x] *= g; }
		else for (int32_t x = x0; x < stop; x++)
		{
			line[x] *= s->curve[v & 255];
			error += rest; v += base;
			if (error >= dx) { error -= dx; v += sign; }
		}
		x0 = x1; y0 = y1;
	}
}

// ---- Residuo
template<int D> bool add_vectors(const Book& k, Bits& b, float* to, uint32_t n)
{
	Bits r = b;                                             // en registros: cada paso por memoria detiene esta CPU
	for (uint32_t i = 0; i < n; i += D)
	{
		const int32_t e = symbol(k, r);
		if (e < 0) { b = r; return false; }
		const float* v = k.vectors + (uint32_t)e * D;
		if (D >= 4) for (int j = 0; j < D; j += 4) *(V4*)(to + i + j) += *(const V4*)(v + j);
		else for (int j = 0; j < D; j++) to[i + j] += v[j];
	}
	b = r;
	return true;
}
bool add_partition(const Book& k, Bits& b, float* to, uint32_t n)
{
	if (((uintptr_t)to & 15) == 0) { if (k.dims == 8) return add_vectors<8>(k, b, to, n); if (k.dims == 4) return add_vectors<4>(k, b, to, n); }
	if (k.dims == 2) return add_vectors<2>(k, b, to, n);
	if (k.dims == 1) return add_vectors<1>(k, b, to, n);
	for (uint32_t i = 0; i < n; i += k.dims)
	{
		const int32_t e = symbol(k, b);
		if (e < 0) return false;
		for (uint32_t j = 0; j < k.dims; j++) to[i + j] += k.vectors[(uint32_t)e * k.dims + j];
	}
	return true;
}
// Si el paquete se acaba a la mitad vale lo leído hasta ahí.
void read_residue_lines(const VorbisSetup* s, const Residue& r, Bits& b, VorbisWork* w, float* const* to, uint32_t vectors, uint32_t size)
{
	const uint32_t begin = r.begin < size ? r.begin : size, end = r.end < size ? r.end : size, parts = (end - begin) / r.partition;
	const Book& words = s->books[r.class_book];
	for (uint32_t pass = 0; pass < r.passes; pass++)
		for (uint32_t p = 0; p < parts; p += words.dims)
		{
			if (pass == 0) for (uint32_t c = 0; c < vectors; c++)
			{
				const int32_t e = symbol(words, b);
				if (e < 0) return;
				for (uint32_t d = 0; d < words.dims && p + d < parts; d++) w->classes[c][p + d] = words.digits[(uint32_t)e * words.dims + d];
			}
			for (uint32_t i = p; i < p + words.dims && i < parts; i++)
				for (uint32_t c = 0; c < vectors; c++)
				{
					const int32_t k = r.book[w->classes[c][i]][pass];
					if (k >= 0 && !add_partition(s->books[k], b, to[c] + begin + i * r.partition, r.partition)) return;
				}
		}
}

// ---- Transformada
inline V4 splat(float v) { const V4 r = { v, v, v, v }; return r; }
#define SHUFFLE(a, b, i, j, k, l) __builtin_shuffle(a, b, (I4){ i, j, k, l })
inline void transpose(V4& a, V4& b, V4& c, V4& d)
{
	const V4 p = SHUFFLE(a, b, 0, 4, 1, 5), q = SHUFFLE(a, b, 2, 6, 3, 7), r = SHUFFLE(c, d, 0, 4, 1, 5), t = SHUFFLE(c, d, 2, 6, 3, 7);
	a = SHUFFLE(p, r, 0, 1, 4, 5); b = SHUFFLE(p, r, 2, 3, 6, 7); c = SHUFFLE(q, t, 0, 1, 4, 5); d = SHUFFLE(q, t, 2, 3, 6, 7);
}
struct Four { V4 re[4], im[4]; };
inline void butterfly(const V4* re, const V4* im, uint32_t step, Four& o, V4 r1, V4 i1, V4 r2, V4 i2, V4 r3, V4 i3)
{
	const V4 ar = re[0], ai = im[0], br = re[step], bi = im[step], cr = re[2 * step], ci = im[2 * step], dr = re[3 * step], di = im[3 * step];
	const V4 sr = ar + cr, si = ai + ci, mr = ar - cr, mi = ai - ci, tr = br + dr, ti = bi + di, jr = di - bi, ji = br - dr;      // j * (b - d)
	const V4 xr = mr - jr, xi = mi - ji, yr = sr - tr, yi = si - ti, zr = mr + jr, zi = mi + ji;
	o.re[0] = sr + tr; o.im[0] = si + ti;
	o.re[1] = xr * r1 - xi * i1; o.im[1] = xr * i1 + xi * r1;
	o.re[2] = yr * r2 - yi * i2; o.im[2] = yr * i2 + yi * r2;
	o.re[3] = zr * r3 - zi * i3; o.im[3] = zr * i3 + zi * r3;
}
// FFT de Stockham de base 4, sin reordenar; a y b son dos pares de n reales e imaginarios. Devuelve dónde quedó el resultado.
uint32_t fft(const Transform& t, float (*work)[VORBIS_HALF_MAX / 2])
{
	const uint32_t n = t.half / 2;
	uint32_t from = 0, stride = 4;
	{
		const V4 *re = (const V4*)work[0], *im = (const V4*)work[1], *w = (const V4*)t.first;
		V4 *tr = (V4*)work[2], *ti = (V4*)work[3];
		const uint32_t q = n / 16;                          // vectores por cuarto
		for (uint32_t p = 0; p < q; p++, re++, im++, w++, tr += 4, ti += 4)
		{
			Four o;
			butterfly(re, im, q, o, w[0], w[q], w[2 * q], w[3 * q], w[4 * q], w[5 * q]);
			transpose(o.re[0], o.re[1], o.re[2], o.re[3]); transpose(o.im[0], o.im[1], o.im[2], o.im[3]);
			for (int k = 0; k < 4; k++) { tr[k] = o.re[k]; ti[k] = o.im[k]; }
		}
		from = 2;
	}
	const float* w = t.rest;
	uint32_t m = n / 4;
	for (; m >= 4; m /= 4, stride *= 4, from ^= 2)
	{
		const V4 *re = (const V4*)work[from], *im = (const V4*)work[from + 1];
		V4 *tr = (V4*)work[from ^ 2], *ti = (V4*)work[(from ^ 2) + 1];
		const uint32_t row = stride / 4, quarter = m / 4 * row;
		for (uint32_t p = 0; p < m / 4; p++, w += 6, tr += 3 * row, ti += 3 * row)
		{
			const V4 r1 = splat(w[0]), i1 = splat(w[1]), r2 = splat(w[2]), i2 = splat(w[3]), r3 = splat(w[4]), i3 = splat(w[5]);
			for (uint32_t q = 0; q < row; q++, re++, im++, tr++, ti++)
			{
				Four o;
				butterfly(re, im, quarter, o, r1, i1, r2, i2, r3, i3);
				for (uint32_t k = 0; k < 4; k++) { tr[k * row] = o.re[k]; ti[k * row] = o.im[k]; }
			}
		}
	}
	if (m == 2)
	{
		const uint32_t h = n / 8;
		for (uint32_t c = 0; c < 2; c++)
		{
			const V4* a = (const V4*)work[from + c];
			V4* o = (V4*)work[(from ^ 2) + c];
			for (uint32_t i = 0; i < h; i++) { o[i] = a[i] + a[i + h]; o[i + h] = a[i] - a[i + h]; }
		}
		from ^= 2;
	}
	return from;
}
// line pasa de half líneas a su DCT-IV. De ella salen por simetría las 2 * half muestras del bloque.
void dct4(const Transform& t, float* line, float (*work)[VORBIS_HALF_MAX / 2])
{
	const uint32_t n = t.half / 8;                          // vectores por mitad
	const V4 *in = (const V4*)line, *wr = (const V4*)t.twist_re, *wi = (const V4*)t.twist_im;
	for (uint32_t i = 0; i < n; i++)
	{
		const V4 a = SHUFFLE(in[2 * i], in[2 * i + 1], 0, 2, 4, 6), b = SHUFFLE(in[2 * n - 1 - 2 * i], in[2 * n - 2 - 2 * i], 3, 1, 7, 5);
		((V4*)work[0])[i] = a * wr[i] - b * wi[i];
		((V4*)work[1])[i] = a * wi[i] + b * wr[i];
	}
	const uint32_t at = fft(t, work);
	const V4 *re = (const V4*)work[at], *im = (const V4*)work[at + 1];
	V4* out = (V4*)line;
	for (uint32_t i = 0; i < n; i++)
	{
		const uint32_t j = n - 1 - i;
		const V4 even = re[i] * wr[i] - im[i] * wi[i], other = re[j] * wi[j] + im[j] * wr[j];
		const V4 odd = -SHUFFLE(other, other, 3, 2, 1, 0);
		out[2 * i] = SHUFFLE(even, odd, 0, 4, 1, 5);
		out[2 * i + 1] = SHUFFLE(even, odd, 2, 6, 3, 7);
	}
}

inline V4 backwards(V4 v) { return SHUFFLE(v, v, 3, 2, 1, 0); }
// Une la cola del bloque anterior (half p) con el principio del actual (half c) y deja la suya. Ver las simetrías en dct4:
// la segunda mitad de un bloque es -tail del revés y -tail; la primera, la mitad alta de su DCT-IV y ella misma del revés y negada.
void overlap(const Transform& slope, float* tail, uint32_t p, const float* line, uint32_t c, float* out)
{
	const uint32_t m = slope.half, before = (p - m) / 2, after = (c - m) / 2;
	const V4 *w = (const V4*)slope.window, *b = (const V4*)(line + c - m / 2);
	V4* o = (V4*)out;
	for (uint32_t i = 0; i < before / 4; i++) *o++ = -backwards(((const V4*)tail)[p / 8 - 1 - i]);
	const uint32_t n = m / 8;
	for (uint32_t i = 0; i < n; i++)
	{
		const V4 a = backwards(((const V4*)tail)[n - 1 - i]), up = w[i], down = backwards(w[2 * n - 1 - i]);
		o[i] = b[i] * up - a * down;
		o[2 * n - 1 - i] = -backwards(a * up + b[i] * down);
	}
	o += 2 * n;
	for (uint32_t i = 0; i < after / 4; i++) *o++ = -backwards(((const V4*)(line + c))[-1 - (int32_t)(m / 8 + i)]);
	memcpy(tail, line, c / 2 * sizeof(float));
}
}

VorbisSetup* vorbis_open(const uint8_t* id, uint32_t id_size, const uint8_t* setup, uint32_t setup_size, void* (*alloc)(size_t), void (*release)(void*), const char** error)
{
	VorbisSetup* s = (VorbisSetup*)alloc(sizeof(VorbisSetup));
	if (s == NULL) { *error = "sin memoria"; return NULL; }
	memset((void*)s, 0, sizeof(*s));
	s->alloc = alloc; s->release = release; s->bytes = sizeof(*s);
	if (read_setup(s, id, id_size, setup, setup_size) && s->error == NULL) return s;
	*error = s->error ? s->error : "tablas";
	vorbis_close(s);
	return NULL;
}
void vorbis_close(VorbisSetup* s)
{
	if (s == NULL) return;
	for (uint32_t i = 0; i < s->memory_count; i++) s->release(s->memory[i]);
	s->release(s);
}
uint32_t vorbis_bytes(const VorbisSetup* s) { return s->bytes; }
uint32_t vorbis_channels(const VorbisSetup* s) { return s->channels; }
uint32_t vorbis_rate(const VorbisSetup* s) { return s->rate; }

uint32_t vorbis_packet_half(const VorbisSetup* s, uint8_t first)
{
	const uint32_t mode = first >> 1 & ((1u << s->mode_bits) - 1);
	return (first & 1) || mode >= s->mode_count ? 0 : s->transforms[s->modes[mode].flag].half;
}

int vorbis_decode(const VorbisSetup* s, VorbisState* state, VorbisWork* w, const uint8_t* packet, uint32_t size)
{
	Bits b = { packet, 0, size * 8 };
	const uint32_t kind = take(b, 1), mode = take(b, s->mode_bits);
	if (kind != 0 || spent(b) || mode >= s->mode_count) { state->half = 0; return -1; }
	const uint32_t flag = s->modes[mode].flag;
	if (flag) take(b, 2);                                   // formas de las pendientes: ya las dan los tamaños vecinos
	const Mapping& map = s->mappings[s->modes[mode].mapping];
	const Transform& t = s->transforms[flag];
	const Floor& floor = s->floors[map.floor];
	const Residue& residue = s->residues[map.residue];
	const uint32_t half = t.half, channels = s->channels;
	int32_t y[VORBIS_CHANNELS][MAX_POSTS];
	bool heard[VORBIS_CHANNELS] = { false, false }, wanted[VORBIS_CHANNELS];
	for (uint32_t c = 0; c < channels; c++) heard[c] = read_curve(s, floor, b, y[c]);
	for (uint32_t c = 0; c < channels; c++) wanted[c] = heard[c] || (map.coupled && (heard[0] || heard[1]));
	if (residue.type == 2 && channels == 2)
	{
		float* all = w->residue;
		memset(all, 0, 2 * half * sizeof(float));
		if (wanted[0] || wanted[1]) read_residue_lines(s, residue, b, w, &all, 1, 2 * half);
		V4 *l = (V4*)w->line[0], *r = (V4*)w->line[1];
		const V4* in = (const V4*)all;
		for (uint32_t i = 0; i < half / 4; i++) { l[i] = SHUFFLE(in[2 * i], in[2 * i + 1], 0, 2, 4, 6); r[i] = SHUFFLE(in[2 * i], in[2 * i + 1], 1, 3, 5, 7); }
	}
	else
	{
		float* to[VORBIS_CHANNELS];
		uint32_t n = 0;
		for (uint32_t c = 0; c < channels; c++) { memset(w->line[c], 0, half * sizeof(float)); if (wanted[c]) to[n++] = w->line[c]; }
		if (n) read_residue_lines(s, residue, b, w, to, n, half);
	}
	if (map.coupled && (wanted[0] || wanted[1]))
	{
		V4 *m = (V4*)w->line[map.magnitude], *a = (V4*)w->line[map.angle];
		const V4 zero = { 0, 0, 0, 0 };
		for (uint32_t i = 0; i < half / 4; i++)
		{
			const I4 positive = m[i] > zero, ahead = a[i] > zero;
			const V4 d = (V4)(((I4)a[i] & positive) | ((I4)(-a[i]) & ~positive)), whole = m[i];
			m[i] = whole + (V4)((I4)d & ~ahead);
			a[i] = whole - (V4)((I4)d & ahead);
		}
	}
	const uint32_t previous = state->half;
	const Transform& slope = previous == 0 || previous >= half ? t : (previous == s->transforms[0].half ? s->transforms[0] : s->transforms[1]);
	for (uint32_t c = 0; c < channels; c++)
	{
		if (heard[c]) { apply_curve(s, floor, y[c], w->line[c], half); dct4(t, w->line[c], w->fft); }
		else memset(w->line[c], 0, half * sizeof(float));
		if (previous) overlap(slope, state->tail[c], previous, w->line[c], half, w->out[c]);
		else memcpy(state->tail[c], w->line[c], half / 2 * sizeof(float));
	}
	state->half = half;
	return previous ? (int)(previous / 2 + half / 2) : 0;
}

void vorbis_pcm(const VorbisWork* w, uint32_t channels, uint32_t from, uint32_t n, int16_t* to)
{
	for (uint32_t c = 0; c < channels; c++)
	{
		const float* in = w->out[c] + from;
		int16_t* o = to + c;
		// Por tandas: en esta CPU un valor no pasa de coma flotante a entero sin ir por memoria, y leerlo enseguida la detiene.
		int32_t whole[64] __attribute__((aligned(16)));
		for (uint32_t i = 0; i < n; i += 64)
		{
			const uint32_t k = n - i < 64 ? n - i : 64;
			for (uint32_t j = 0; j < k; j++)
			{
				float v = in[i + j] * 32768.0f;
				v = v > 32767.0f ? 32767.0f : v < -32768.0f ? -32768.0f : v;
				whole[j] = (int32_t)(v + (v < 0 ? -0.5f : 0.5f));
			}
			for (uint32_t j = 0; j < k; j++, o += channels) *o = (int16_t)whole[j];
		}
	}
}
