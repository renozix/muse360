// Hash128, PropertyName, Random y los colores en texto.
#include "player.h"

// ---- SpookyHash V2, de Bob Jenkins (dominio público): es lo que documenta Unity para Hash128.Compute. Sus palabras son
// little-endian, así que se arman byte a byte.
namespace
{
const uint64_t spooky_const = 0xdeadbeefdeadbeefull;
inline uint64_t rotate(uint64_t x, int k) { return x << k | x >> (64 - k); }
inline uint64_t read_le(const uint8_t* p, uint32_t n) { uint64_t v = 0; while (n-- > 0) v = v << 8 | p[n]; return v; }

void short_mix(uint64_t h[4])
{
	static const uint8_t turn[12] = { 50, 52, 30, 41, 54, 48, 38, 37, 62, 34, 5, 36 };
	for (int i = 0; i < 12; i++)
	{
		uint64_t& x = h[(i + 2) & 3];
		x = rotate(x, turn[i]) + h[(i + 3) & 3];
		h[i & 3] ^= x;
	}
}
void short_end(uint64_t h[4])
{
	static const uint8_t turn[11] = { 15, 52, 26, 51, 28, 9, 47, 54, 32, 25, 63 };
	for (int i = 0; i < 11; i++)
	{
		uint64_t &x = h[(i + 2) & 3], &y = h[(i + 3) & 3];
		y ^= x;
		x = rotate(x, turn[i]);
		y += x;
	}
}
void spooky_short(const uint8_t* p, uint32_t size, uint64_t* first, uint64_t* second)
{
	uint64_t h[4] = { *first, *second, spooky_const, spooky_const };
	uint32_t left = size & 31;
	if (size > 15)
	{
		for (uint32_t n = size / 32; n-- > 0; p += 32)
		{
			h[2] += read_le(p, 8); h[3] += read_le(p + 8, 8);
			short_mix(h);
			h[0] += read_le(p + 16, 8); h[1] += read_le(p + 24, 8);
		}
		if (left >= 16) { h[2] += read_le(p, 8); h[3] += read_le(p + 8, 8); short_mix(h); p += 16; left -= 16; }
	}
	h[3] += (uint64_t)size << 56;
	if (left == 0) { h[2] += spooky_const; h[3] += spooky_const; }
	else { h[2] += read_le(p, left < 8 ? left : 8); if (left > 8) h[3] += read_le(p + 8, left - 8); }
	short_end(h);
	*first = h[0]; *second = h[1];
}
}

void hash_spooky(const void* data, uint32_t size, uint64_t* first, uint64_t* second)
{
	enum { WORDS = 12, BLOCK = 96 };
	const uint8_t* p = (const uint8_t*)data;
	if (size < BLOCK * 2) { spooky_short(p, size, first, second); return; }
	uint64_t h[WORDS], w[WORDS];
	for (int i = 0; i < WORDS; i++) h[i] = i % 3 == 0 ? *first : i % 3 == 1 ? *second : spooky_const;
	static const uint8_t mix[WORDS] = { 11, 32, 43, 31, 17, 28, 39, 57, 55, 54, 22, 46 }, last[WORDS] = { 44, 15, 34, 21, 38, 33, 10, 13, 38, 53, 42, 54 };
	uint32_t left = size;
	for (; left >= BLOCK; left -= BLOCK, p += BLOCK)
		for (int i = 0; i < WORDS; i++)
		{
			h[i] += read_le(p + i * 8, 8);
			h[(i + 2) % WORDS] ^= h[(i + 10) % WORDS];
			h[(i + 11) % WORDS] ^= h[i];
			h[i] = rotate(h[i], mix[i]);
			h[(i + 11) % WORDS] += h[(i + 1) % WORDS];
		}
	uint8_t tail[BLOCK] = { 0 };
	memcpy(tail, p, left);
	tail[BLOCK - 1] = (uint8_t)left;
	for (int i = 0; i < WORDS; i++) { w[i] = read_le(tail + i * 8, 8); h[i] += w[i]; }
	for (int round = 0; round < 3; round++)
		for (int i = 0; i < WORDS; i++)
		{
			h[(i + 11) % WORDS] += h[(i + 1) % WORDS];
			h[(i + 2) % WORDS] ^= h[(i + 11) % WORDS];
			h[(i + 1) % WORDS] = rotate(h[(i + 1) % WORDS], last[i]);
		}
	*first = h[0]; *second = h[1];
}

// ---- Hash128. El texto escribe cada palabra en el orden de bytes de un PC, con la cifra alta de cada byte delante.
void muse_Hash128_Compute_Injected(Il2CppString* hashString, MuseHash128* ret)
{
	char* text = muse_string_dup(hashString, MUSE_MEM_MISC);
	uint64_t a = 0, b = 0;
	hash_spooky(text, (uint32_t)strlen(text), &a, &b);
	muse_free(text);
	ret->m_u32_0 = (uint32_t)a; ret->m_u32_1 = (uint32_t)(a >> 32); ret->m_u32_2 = (uint32_t)b; ret->m_u32_3 = (uint32_t)(b >> 32);
}
Il2CppString* muse_Hash128_Internal_Hash128ToString_Injected(MuseHash128* hash128)
{
	static const char digits[] = "0123456789abcdef";
	const uint32_t words[4] = { hash128->m_u32_0, hash128->m_u32_1, hash128->m_u32_2, hash128->m_u32_3 };
	char text[33];
	for (int i = 0; i < 16; i++)
	{
		const uint32_t v = words[i / 4] >> (8 * (i % 4)) & 0xFF;
		text[i * 2] = digits[v >> 4]; text[i * 2 + 1] = digits[v & 15];
	}
	text[32] = 0;
	return muse_string_new(text);
}
static int hex_digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
void muse_Hash128_Parse_Injected(Il2CppString* hashString, MuseHash128* ret)
{
	uint32_t words[4] = { 0, 0, 0, 0 };
	char text[40];
	muse_string_utf8(hashString, text, sizeof(text));
	// Uno corto vale por sus primeras cifras; una letra que no es hexadecimal cuenta como cero.
	for (int i = 0; i < 32 && text[i] != 0; i++)
	{
		const int v = hex_digit(text[i]);
		if (v > 0) words[i / 8] |= (uint32_t)v << (8 * (i / 2 % 4) + (i % 2 ? 0 : 4));
	}
	ret->m_u32_0 = words[0]; ret->m_u32_1 = words[1]; ret->m_u32_2 = words[2]; ret->m_u32_3 = words[3];
}

void muse_PropertyNameUtils_PropertyNameFromString_Injected(Il2CppString* name, MusePropertyName* ret)
{
	char* text = muse_string_dup(name, MUSE_MEM_MISC);
	ret->id = text[0] ? (int32_t)muse_hash32(text, (uint32_t)strlen(text), false) : 0;
	muse_free(text);
}

// ---- Random: xorshift128 (George Marsaglia, «Xorshift RNGs», 2003), que es el generador que se conoce de Unity. C# no puede fijar la semilla en esta compilación.
namespace
{
uint32_t random_state[4];
uint32_t random_next()
{
	uint32_t* s = random_state;
	if (s[0] == 0 && s[1] == 0 && s[2] == 0 && s[3] == 0)
	{
		s[0] = (uint32_t)muse_time_us();
		for (int i = 1; i < 4; i++) s[i] = s[i - 1] * 1812433253u + 1;
	}
	uint32_t t = s[0];
	t ^= t << 11; t ^= t >> 8;
	s[0] = s[1]; s[1] = s[2]; s[2] = s[3];
	return s[3] ^= s[3] >> 19 ^ t;
}
inline float random_unit() { return (float)(random_next() & 0x7FFFFF) / 8388607.0f; }      // de 0 a 1, los dos incluidos
}
float muse_Random_get_value() { ONLY_MAIN(); return random_unit(); }
float muse_Random_Range(float min, float max) { ONLY_MAIN(); const float t = random_unit(); return min * t + max * (1 - t); }
int32_t muse_Random_RandomRangeInt(int32_t min, int32_t max)
{
	ONLY_MAIN();
	if (min == max) return min;
	const uint32_t n = random_next();
	return min < max ? (int32_t)((uint32_t)min + n % ((uint32_t)max - (uint32_t)min)) : (int32_t)((uint32_t)min - n % ((uint32_t)min - (uint32_t)max));
}

// ---- Los nombres son los del texto enriquecido de Unity.
bool muse_ColorUtility_DoTryParseHtmlColor(Il2CppString* htmlString, MuseColor32* color)
{
	static const struct { char name[10]; uint32_t rgb; } named[] = { { "red", 0xff0000 }, { "cyan", 0x00ffff }, { "blue", 0x0000ff }, { "darkblue", 0x0000a0 }, { "lightblue", 0xadd8e6 }, { "purple", 0x800080 },
		{ "yellow", 0xffff00 }, { "lime", 0x00ff00 }, { "fuchsia", 0xff00ff }, { "white", 0xffffff }, { "silver", 0xc0c0c0 }, { "grey", 0x808080 }, { "black", 0x000000 }, { "orange", 0xffa500 }, { "brown", 0xa52a2a },
		{ "maroon", 0x800000 }, { "green", 0x008000 }, { "olive", 0x808000 }, { "navy", 0x000080 }, { "teal", 0x008080 }, { "aqua", 0x00ffff }, { "magenta", 0xff00ff } };
	char text[16];
	const uint32_t n = muse_string_utf8(htmlString, text, sizeof(text));
	uint32_t rgba = 0;
	bool ok = false;
	if (text[0] == '#' && (n == 4 || n == 5 || n == 7 || n == 9))
	{
		ok = true;
		const bool one = n <= 5;
		for (uint32_t i = 1; i < n; i++)
		{
			const int v = hex_digit(text[i]);
			if (v < 0) { ok = false; break; }
			rgba = one ? rgba << 8 | (uint32_t)v * 17 : rgba << 4 | (uint32_t)v;
		}
		if (n == 4 || n == 7) rgba = rgba << 8 | 0xFF;
	}
	else if (n < sizeof(text))
	{
		for (char* p = text; *p; p++) if (*p >= 'A' && *p <= 'Z') *p += 32;
		for (size_t i = 0; i < sizeof(named) / sizeof(named[0]); i++) if (!strcmp(named[i].name, text)) { rgba = named[i].rgb << 8 | 0xFF; ok = true; }
	}
	if (!ok) rgba = 0xFFFFFFFFu;
	color->r = (uint8_t)(rgba >> 24); color->g = (uint8_t)(rgba >> 16); color->b = (uint8_t)(rgba >> 8); color->a = (uint8_t)rgba;
	return ok;
}
