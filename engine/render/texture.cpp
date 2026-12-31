// Texture, Texture2D, Cubemap, matrices de texturas y RenderTexture.
// Los bytes de CPU están en el formato que se sube (storage), así que lo que cambia C# no se convierte al aplicar.
#include "render.h"

// ---- Formatos
namespace
{
struct FormatRow { int16_t format, storage, linear, srgb; };     // TextureFormat, RFormat, GraphicsFormat sin y con sRGB
// 53 a 55 están libres en el GraphicsFormat público: aquí distinguen los formatos que allí no tienen número.
const FormatRow formats[] = {
	{ 1, RFORMAT_A8, 54, 54 }, { 2, RFORMAT_ARGB4, 67, 67 }, { 3, RFORMAT_RGBA8, 7, 3 }, { 4, RFORMAT_RGBA8, 8, 4 }, { 5, RFORMAT_ARGB8, 53, 55 },
	{ 7, RFORMAT_RGB565, 68, 68 }, { 9, RFORMAT_R32F, 21, 21 }, { 10, RFORMAT_DXT1, 97, 96 }, { 12, RFORMAT_DXT5, 101, 100 }, { 13, RFORMAT_ARGB4, 66, 66 },
	{ 14, RFORMAT_BGRA8, 59, 57 }, { 15, RFORMAT_R32F, 45, 45 }, { 16, RFORMAT_RGBA16F, 46, 46 }, { 17, RFORMAT_RGBA16F, 48, 48 }, { 18, RFORMAT_R32F, 49, 49 },
	{ 19, RFORMAT_RGBA16F, 50, 50 }, { 20, RFORMAT_RGBA16F, 52, 52 }, { 22, 0, 73, 73 }, { 24, 0, 106, 106 }, { 25, 0, 109, 108 }, { 26, 0, 102, 102 }, { 27, 0, 104, 104 },
	{ 28, 0, 97, 96 }, { 29, 0, 101, 100 }, { 62, RFORMAT_RGBA8, 6, 2 }, { 63, RFORMAT_R8, 5, 1 }, { 72, RFORMAT_RGBA16F, 22, 22 }, { 73, RFORMAT_RGBA16F, 23, 23 }, { 74, RFORMAT_RGBA16F, 24, 24 },
	{ 34, 0, 118, 118 }, { 45, 0, 120, 119 }, { 46, 0, 122, 121 }, { 47, 0, 124, 123 }, { 48, 0, 130, 129 }, { 49, 0, 132, 131 }, { 50, 0, 134, 133 }, { 51, 0, 136, 135 }, { 52, 0, 138, 137 }, { 53, 0, 140, 139 }
};
struct TargetRow { int8_t format; uint8_t linear, srgb; };       // RenderTextureFormat y GraphicsFormat
const TargetRow targets[] = {
	{ 0, 8, 4 }, { 2, 48, 48 }, { 4, 68, 68 }, { 5, 67, 67 }, { 6, 72, 72 }, { 7, 8, 4 }, { 8, 75, 75 }, { 9, 74, 74 }, { 10, 24, 24 }, { 11, 52, 52 }, { 12, 50, 50 }, { 13, 46, 46 }, { 14, 49, 49 }, { 15, 45, 45 },
	{ 16, 5, 1 }, { 17, 44, 44 }, { 18, 42, 42 }, { 19, 41, 41 }, { 20, 59, 57 }, { 22, 74, 74 }, { 23, 22, 22 }, { 25, 6, 2 }, { 28, 21, 21 }
};
const FormatRow* row_of(int32_t format) { for (const FormatRow& r : formats) if (r.format == format) return &r; return NULL; }
const FormatRow* row_of_graphics(int32_t g) { for (const FormatRow& r : formats) if (r.linear == g || r.srgb == g) return &r; return NULL; }
int target_storage(int32_t g)
{
	switch (g)
	{
		case 45: case 49: case 21: case 41: return RFORMAT_R32F;
		case 24: case 44: case 46: case 48: case 50: case 52: case 22: case 42: return RFORMAT_RGBA16F;
		case 73: case 74: return RFORMAT_RGB10A2F;
	}
	return RFORMAT_RGBA8;
}

float from_half(uint16_t h)
{
	const int e = h >> 10 & 31, m = h & 1023;
	const float v = e == 0 ? m * 5.9604644775390625e-8f : e == 31 ? 65504.0f : __builtin_ldexpf((float)(m | 1024), e - 25);
	return h & 0x8000 ? -v : v;
}
uint16_t to_half(float f)
{
	union { float f; uint32_t u; } b;
	b.f = f;
	const uint16_t sign = b.u >> 16 & 0x8000;
	const int e = (int)(b.u >> 23 & 255) - 112;
	if (e >= 31) return sign | 0x7BFF;
	if (e <= 0) return e < -10 ? sign : (uint16_t)(sign | ((b.u & 0x7FFFFF) | 0x800000) >> (14 - e));
	return sign | (uint16_t)(e << 10) | (b.u >> 13 & 1023);
}
inline float unit(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
inline uint32_t quantum(float v, uint32_t top) { return (uint32_t)(unit(v) * top + 0.5f); }
inline bool is_block(int storage) { return storage == RFORMAT_DXT1 || storage == RFORMAT_DXT5; }
uint32_t texel_bytes(int storage)
{
	switch (storage)
	{
		case RFORMAT_A8: case RFORMAT_R8: return 1;
		case RFORMAT_ARGB4: case RFORMAT_RGB565: return 2;
		case RFORMAT_RGBA16F: return 8;
	}
	return 4;
}
int32_t mip_count(int32_t w, int32_t h) { int32_t n = 1; while (w > 1 || h > 1) { w >>= 1; h >>= 1; n++; } return n; }
inline uint32_t at_mip(uint32_t v, int mip) { v >>= mip; return v ? v : 1; }

void color565(uint16_t c, float* o) { o[0] = (c >> 11) / 31.0f; o[1] = (c >> 5 & 63) / 63.0f; o[2] = (c & 31) / 31.0f; o[3] = 1; }
void block_texel(const uint8_t* b, bool alpha, uint32_t x, uint32_t y, float* o)
{
	const uint16_t* w = (const uint16_t*)b;           // palabras ya en el orden de la consola
	float a = 1;
	if (alpha)
	{
		const uint32_t a0 = w[0] & 255, a1 = w[0] >> 8;
		const uint64_t bits = (uint64_t)w[1] | (uint64_t)w[2] << 16 | (uint64_t)w[3] << 32;
		const uint32_t i = (uint32_t)(bits >> 3 * (y * 4 + x)) & 7;
		uint32_t v = i == 0 ? a0 : i == 1 ? a1 : a0 > a1 ? ((8 - i) * a0 + (i - 1) * a1) / 7 : i < 6 ? ((6 - i) * a0 + (i - 1) * a1) / 5 : i == 6 ? 0 : 255;
		a = v / 255.0f;
		w += 4;
	}
	float c[4][4];
	color565(w[0], c[0]);
	color565(w[1], c[1]);
	const bool four = alpha || w[0] > w[1];
	for (int k = 0; k < 3; k++)
	{
		c[2][k] = four ? (2 * c[0][k] + c[1][k]) / 3 : (c[0][k] + c[1][k]) / 2;
		c[3][k] = four ? (c[0][k] + 2 * c[1][k]) / 3 : 0;
	}
	const uint32_t i = (w[2 + (y >> 1)] >> ((y & 1) * 8 + x * 2)) & 3;
	memcpy(o, c[i], 12);
	o[3] = alpha ? a : !four && i == 3 ? 0 : 1;
}
}

int texture_storage(int32_t format) { const FormatRow* r = row_of(format); return r ? r->storage : 0; }
uint32_t texture_row(int storage, uint32_t width) { return is_block(storage) ? (width + 3) / 4 * (storage == RFORMAT_DXT1 ? 8 : 16) : width * texel_bytes(storage); }
uint32_t texture_level(int storage, uint32_t width, uint32_t height) { return texture_row(storage, width) * (is_block(storage) ? (height + 3) / 4 : height); }

static bool texture_restore(TextureData* t);

uint8_t* texture_pixels(TextureData* t, int slice, int mip, uint32_t* width, uint32_t* height)
{
	texture_restore(t);
	uint32_t face = 0, before = 0;
	for (int i = 0; i < t->mips; i++)
	{
		const uint32_t n = texture_level(t->storage, at_mip(t->width, i), at_mip(t->height, i));
		if (i < mip) before += n;
		face += n;
	}
	if (width) *width = at_mip(t->width, mip);
	if (height) *height = at_mip(t->height, mip);
	return t->pixels && mip >= 0 && mip < t->mips && slice >= 0 && slice < t->slices ? t->pixels + face * slice + before : NULL;
}

void texel_get(const uint8_t* level, int storage, uint32_t width, uint32_t x, uint32_t y, float* o)
{
	if (is_block(storage)) { const uint32_t n = storage == RFORMAT_DXT1 ? 8 : 16; block_texel(level + texture_row(storage, width) * (y / 4) + x / 4 * n, n == 16, x & 3, y & 3, o); return; }
	const uint8_t* p = level + (y * width + x) * texel_bytes(storage);
	o[0] = o[1] = o[2] = 0;
	o[3] = 1;
	switch (storage)
	{
		case RFORMAT_RGBA8: for (int k = 0; k < 4; k++) o[k] = p[k] * (1 / 255.0f); break;
		case RFORMAT_ARGB8: o[3] = p[0] * (1 / 255.0f); for (int k = 0; k < 3; k++) o[k] = p[k + 1] * (1 / 255.0f); break;
		case RFORMAT_BGRA8: o[3] = p[3] * (1 / 255.0f); for (int k = 0; k < 3; k++) o[k] = p[2 - k] * (1 / 255.0f); break;
		case RFORMAT_ARGB4: { const uint16_t v = *(const uint16_t*)p; o[3] = (v >> 12) / 15.0f; o[0] = (v >> 8 & 15) / 15.0f; o[1] = (v >> 4 & 15) / 15.0f; o[2] = (v & 15) / 15.0f; break; }
		case RFORMAT_RGB565: color565(*(const uint16_t*)p, o); break;
		case RFORMAT_A8: o[0] = o[1] = o[2] = 1; o[3] = *p * (1 / 255.0f); break;    // Unity lee blanco con ese alfa
		case RFORMAT_R8: o[0] = *p * (1 / 255.0f); break;
		case RFORMAT_RGBA16F: for (int k = 0; k < 4; k++) o[k] = from_half(((const uint16_t*)p)[k]); break;
		case RFORMAT_R32F: o[0] = *(const float*)p; break;
	}
}
void texel_set(uint8_t* level, int storage, uint32_t width, uint32_t x, uint32_t y, const float* c)
{
	if (is_block(storage)) return;
	uint8_t* p = level + (y * width + x) * texel_bytes(storage);
	switch (storage)
	{
		case RFORMAT_RGBA8: for (int k = 0; k < 4; k++) p[k] = quantum(c[k], 255); break;
		case RFORMAT_ARGB8: p[0] = quantum(c[3], 255); for (int k = 0; k < 3; k++) p[k + 1] = quantum(c[k], 255); break;
		case RFORMAT_BGRA8: p[3] = quantum(c[3], 255); for (int k = 0; k < 3; k++) p[2 - k] = quantum(c[k], 255); break;
		case RFORMAT_ARGB4: *(uint16_t*)p = quantum(c[3], 15) << 12 | quantum(c[0], 15) << 8 | quantum(c[1], 15) << 4 | quantum(c[2], 15); break;
		case RFORMAT_RGB565: *(uint16_t*)p = quantum(c[0], 31) << 11 | quantum(c[1], 63) << 5 | quantum(c[2], 31); break;
		case RFORMAT_A8: *p = quantum(c[3], 255); break;
		case RFORMAT_R8: *p = quantum(c[0], 255); break;
		case RFORMAT_RGBA16F: for (int k = 0; k < 4; k++) ((uint16_t*)p)[k] = to_half(c[k]); break;
		case RFORMAT_R32F: *(float*)p = c[0]; break;
	}
}

// ---- Memoria. Las que el juego no lee desde C# se pueden volver a traer de su archivo: con poca memoria se dejan sin cargar
// hasta que se dibujan, y se sueltan las que llevan más tiempo sin verse. La imagen es la misma.
namespace
{
enum { SPARE = 72 << 20, KEEP = 56 << 20, TIGHT = 24 << 20, BIG = 192 << 10, SMALL = 24 << 10, DRAW_KEEP = 3 << 20, OLD = 300, OLD_SMALL = 1200, OLD_SCENE = 120, ROOM = 256 };
uint32_t stress;                                     // prueba: fotogramas entre una suelta de todas y la siguiente
bool starved;                                        // una carga dejó texturas sin traer
struct { uint32_t skipped, loaded, dropped, late_us, worst_us; } traffic;

void source_forget(TextureData* t)
{
	if (t->sourced) muse_file_close(t->source.file);
	t->sourced = false;
}

// Suelta de la más vieja a la más nueva hasta dejar libre lo pedido. Las que aún no se han visto se traerían otra vez enseguida: solo
// caen si unseen lo pide y ya no queda otra cosa.
struct Candidate { RTexture handle; uint32_t age; };
struct Candidates { Candidate list[ROOM]; uint32_t count, age, least; bool unseen; } candidates;

// least: el tamaño de la menor que se puede soltar. Las pequeñas son cientos y cada una cuesta una lectura: solo si lo demás no basta.
void make_room(size_t wanted, uint32_t age, bool unseen, uint32_t least = BIG)
{
	// Las pequeñas comparten bloques de 256 KB: soltarlas deja huecos que el sistema no cuenta como libres. Por eso se para también
	// al haber soltado lo que faltaba, con 2 MB de más para que alguno de esos bloques quede vacío y se devuelva.
	const size_t before = muse_memory_free();
	if (before >= wanted) return;
	const size_t enough = wanted - before + (least < BIG ? 2u << 20 : 0u);
	size_t released = 0;
	for (int pass = 0; pass < (unseen ? 2 : 1) && released < enough && muse_memory_free() < wanted; pass++)
	{
		candidates.count = 0;
		candidates.age = age;
		candidates.unseen = pass == 1;
		candidates.least = least;
		muse_object_each(MUSE_CLASS_Texture, [](MuseObject* o, void* user) {
			TextureData* t = (TextureData*)o;
			Candidates* c = (Candidates*)user;
			if (!t->sourced || t->pixels != NULL || render_texture_bytes(t->handle) < c->least) return true;
			const uint32_t a = render_texture_age(t->handle);
			if (a <= c->age || (render_texture_seen(t->handle) == 0) != c->unseen) return true;
			if (c->count == ROOM && c->list[ROOM - 1].age >= a) return true;      // llena: se quedan las más viejas
			uint32_t i = c->count < ROOM ? c->count++ : ROOM - 1;
			for (; i > 0 && c->list[i - 1].age < a; i--) c->list[i] = c->list[i - 1];
			c->list[i].handle = t->handle;
			c->list[i].age = a;
			return true;
		}, &candidates);
		for (uint32_t i = 0; i < candidates.count && released < enough && muse_memory_free() < wanted; i++)
		{
			const uint32_t bytes = render_texture_bytes(candidates.list[i].handle);
			if (render_texture_drop(candidates.list[i].handle)) { traffic.dropped++; released += bytes; }
		}
	}
}
}

void texture_needed(const void* texture)
{
	TextureData* t = (TextureData*)texture;
	if (t == NULL) return;
	if (t->pixels != NULL)                           // ya releída para C#, pero su subida no cupo
	{
		const uint32_t same = t->update_count;
		texture_upload(t);
		t->update_count = same;
		return;
	}
	if (!t->sourced) return;
	const int64_t begin = muse_time_us();
	make_room(t->bytes * 2 + TIGHT, 2, true);
	// Las pequeñas, solo si sin ellas no cabría: primero las que no se ven hace un segundo.
	make_room(t->bytes * 2 + DRAW_KEEP, 60, true, SMALL);
	make_room(t->bytes * 2 + DRAW_KEEP, 2, false, SMALL);
	// Con la reserva de las cargas, 8 MB, una textura de 256 KB se quedaba en gris toda la canción teniendo 8 libres. Lo que se está
	// viendo va antes: basta con que quepan la copia de paso, la de la GPU y un resto.
	t->pixels = (uint8_t*)muse_try_alloc_keep(t->bytes, MUSE_MEM_TEXTURE, t->bytes + DRAW_KEEP);
	if (t->pixels == NULL) { muse_warn_once("textura: sin memoria para traerla al dibujar", NULL); return; }
	const uint32_t count = t->update_count;
	if (muse_resource_read(&t->source, 0, t->pixels, t->bytes)) texture_upload(t);
	else muse_warn_once("textura: recurso ilegible al dibujar", NULL);
	t->update_count = count;                         // el contenido es el mismo de antes
	muse_free(t->pixels);
	t->pixels = NULL;
	const uint32_t us = (uint32_t)(muse_time_us() - begin);
	traffic.loaded++; traffic.late_us += us;
	if (us > traffic.worst_us) traffic.worst_us = us;
}

// Una legible se suelta tras subirla, como las demás. La primera vez que alguien toca sus bytes se relee y ya se queda.
static bool texture_restore(TextureData* t)
{
	if (t->pixels != NULL) return true;
	if (!t->readable || !t->sourced) return false;
	make_room(t->bytes * 2 + TIGHT, 2, true);
	uint8_t* p = (uint8_t*)muse_try_alloc_keep(t->bytes, MUSE_MEM_TEXTURE, t->bytes + DRAW_KEEP);
	if (p == NULL) { muse_warn_once("textura: sin memoria para releerla", NULL); return false; }
	if (!muse_resource_read(&t->source, 0, p, t->bytes)) { muse_free(p); muse_warn_once("textura: recurso ilegible al releerla", NULL); return false; }
	t->pixels = p;
	source_forget(t);                                // desde ahora puede cambiar: ni se suelta ni se relee
	const uint32_t count = t->update_count;
	texture_upload(t);                               // por si estaba soltada de la GPU
	t->update_count = count;
	return true;
}

void muse_texture_stress(uint32_t every) { stress = every; }
void muse_texture_traffic(uint32_t* loaded, uint32_t* us, uint32_t* dropped) { *loaded = traffic.loaded; *us = traffic.late_us; *dropped = traffic.dropped; }

void muse_texture_maintain()
{
	if (stress != 0 && muse_clock.frame % stress == 0)
	{
		// Las que se están viendo son demasiado recientes para soltarlas: se finge que no hacen falta y se espera a la GPU.
		render_textures_forget_age();
		muse_object_each(MUSE_CLASS_Texture, [](MuseObject* o, void*) {
			TextureData* t = (TextureData*)o;
			if (t->sourced && t->pixels == NULL && t->handle != 0 && render_texture_drop(t->handle)) traffic.dropped++;
			return true;
		}, NULL);
	}
	if (__atomic_exchange_n(&starved, false, __ATOMIC_ACQ_REL)) make_room(KEEP + (8 << 20), OLD_SCENE, false);
	else if (muse_clock.frame % 30 == 0 && muse_memory_free() < KEEP)
	{
		make_room(KEEP + (8 << 20), OLD, false);
		// Una canción con dos escenarios guardaba hasta el final las piezas del primero, unos 17 MB de texturas pequeñas.
		if (muse_memory_free() < TIGHT) make_room(TIGHT + (8 << 20), OLD_SMALL, false, SMALL);
	}
}

void texture_traffic()
{
	MUSE_LOG("texturas a demanda: sin traer al cargar=%u, traidas al dibujar=%u (%u ms en total, la peor %u ms), soltadas=%u", (unsigned)traffic.skipped, (unsigned)traffic.loaded,
		(unsigned)(traffic.late_us / 1000), (unsigned)(traffic.worst_us / 1000), (unsigned)traffic.dropped);
}

// ---- Vida
bool texture_setup(TextureData* t, int dimension, int32_t width, int32_t height, int32_t slices, int32_t mips, int32_t format, int storage)
{
	if (width <= 0 || height <= 0 || width > 8192 || height > 8192 || slices <= 0 || storage == 0) return false;
	if (t->handle && !t->borrowed) { render_texture_destroy(t->handle); resource_epoch++; }
	t->handle = 0;
	source_forget(t);
	muse_free(t->pixels);
	t->pixels = NULL;
	const int32_t full = mip_count(width, height);
	t->dimension = dimension;
	t->width = width;
	t->height = height;
	t->slices = slices;
	t->mips = mips <= 0 || mips > full ? full : mips;
	t->format = format;
	t->storage = storage;
	uint32_t face = 0;
	for (int i = 0; i < t->mips; i++) face += texture_level(storage, at_mip(width, i), at_mip(height, i));
	t->bytes = face * slices;
	t->pixels = (uint8_t*)muse_try_alloc(t->bytes, MUSE_MEM_TEXTURE);
	if (t->pixels == NULL) muse_warn_once("textura: sin memoria para los texeles", NULL);
	return t->pixels != NULL;
}

static bool texture_handle_create(TextureData* t)
{
	if (t->handle) return true;
	if (t->is_target) return target_create(t);
	if (t->width <= 0 || t->storage == 0) return false;
	drawing_open();
	RTextureDesc d;
	memset(&d, 0, sizeof(d));
	d.kind = t->dimension;
	d.format = t->storage;
	d.width = t->width;
	d.height = t->height;
	d.depth = t->slices;
	d.mips = t->mips;
	d.filter = t->filter;
	d.wrap_u = t->wrap_u;
	d.wrap_v = t->wrap_v;
	d.anisotropy = t->anisotropy;
	d.linear_layout = t->linear;
	d.on_demand = t->sourced;
	d.owner = t;
	t->handle = render_texture_create(&d);
	if (t->handle) resource_epoch++; else muse_warn_once("textura: el dibujo no la pudo crear", NULL);
	return t->handle != 0;
}

void texture_upload(TextureData* t)
{
	if (!texture_handle_create(t) || t->pixels == NULL) return;
	for (int s = 0; s < t->slices; s++)
		for (int m = 0; m < t->mips; m++)
		{
			uint32_t w, h;
			const uint8_t* p = texture_pixels(t, s, m, &w, &h);
			render_texture_upload(t->handle, s, m, p, texture_row(t->storage, w));
		}
	t->update_count++;
}
static void drop_pixels(TextureData* t) { muse_free(t->pixels); t->pixels = NULL; }

void texture_mipmaps(TextureData* t)
{
	if (t->pixels == NULL || is_block(t->storage)) return;
	for (int s = 0; s < t->slices; s++)
		for (int m = 1; m < t->mips; m++)
		{
			uint32_t w, h, sw, sh;
			uint8_t* to = texture_pixels(t, s, m, &w, &h);
			const uint8_t* from = texture_pixels(t, s, m - 1, &sw, &sh);
			const uint32_t dx = sw > 1, dy = sh > 1;
			const bool bytes = t->storage == RFORMAT_RGBA8 || t->storage == RFORMAT_BGRA8 || t->storage == RFORMAT_ARGB8;
			for (uint32_t y = 0; y < h; y++)
				for (uint32_t x = 0; x < w; x++)
				{
					if (bytes)
					{
						const uint8_t* a = from + (y * 2 * dy * sw + x * 2 * dx) * 4;
						const uint8_t *b = a + dx * 4, *c = a + dy * sw * 4, *d = c + dx * 4;
						for (int k = 0; k < 4; k++) to[k] = (a[k] + b[k] + c[k] + d[k] + 2) >> 2;
						to += 4;
						continue;
					}
					float v[4], sum[4] = { 0, 0, 0, 0 };
					for (int i = 0; i < 4; i++)
					{
						texel_get(from, t->storage, sw, x * 2 * dx + (i & 1) * dx, y * 2 * dy + (i >> 1) * dy, v);
						for (int k = 0; k < 4; k++) sum[k] += v[k] * 0.25f;
					}
					texel_set(to, t->storage, w, x, y, sum);
				}
		}
}

RTexture muse_texture_handle(MuseId id)
{
	TextureData* t = muse_ref<TextureData>(id);
	if (t == NULL || !muse_type_is(t->type, MUSE_CLASS_Texture)) return 0;
	if (t->handle == 0 && texture_handle_create(t) && !t->is_target) texture_upload(t);
	return t->handle;
}

// ---- Tipos
static bool read_texture(MuseObject* o, MuseReader* r)
{
	TextureData* t = (TextureData*)o;
	t->name = muse_read_string(r, MUSE_MEM_TEXTURE);
	muse_read_i32(r); muse_read_bool(r); muse_read_align(r);
	t->width = muse_read_i32(r);
	t->height = muse_read_i32(r);
	muse_read_i32(r);
	t->format = muse_read_i32(r);
	t->mips = muse_read_i32(r);
	t->readable = muse_read_bool(r);
	read_skip(r, 3); muse_read_align(r);
	muse_read_i32(r);
	t->slices = muse_read_i32(r);
	t->dimension = muse_read_i32(r);
	t->filter = muse_read_i32(r);
	t->anisotropy = muse_read_i32(r);
	muse_read_f32(r);
	t->wrap_u = muse_read_i32(r); t->wrap_v = muse_read_i32(r); t->wrap_w = muse_read_i32(r);
	muse_read_i32(r);
	t->srgb = muse_read_i32(r) == 1;
	read_skip_bytes(r);
	read_skip(r, 8);
	read_skip_bytes(r);
	if (t->type->class_id == MUSE_CLASS_Cubemap)
		for (uint32_t n = muse_read_count(r, 12); n--; ) muse_read_reference(r);
	if (r->failed) return false;

	MuseResource res;
	if (r->resource < 0 || r->series == NULL || !muse_resource_get(r->series, r->resource, &res)) return true;     // las hay de verdad sin contenido
	// Formato horneado a RFormat: 1 DXT1, 5 DXT5, 6 palabra ARGB, 7 ARGB de 4 bits, 8 alfa.
	static const uint8_t baked[9] = { 0, RFORMAT_DXT1, 0, 0, 0, RFORMAT_DXT5, RFORMAT_ARGB8, RFORMAT_ARGB4, RFORMAT_A8 };
	t->storage = res.format < sizeof(baked) ? baked[res.format] : 0;
	uint32_t face = 0;
	for (int i = 0; i < t->mips; i++) face += texture_level(t->storage, at_mip(t->width, i), at_mip(t->height, i));
	t->bytes = face * t->slices;
	if (t->storage == 0 || t->bytes != res.loose) { muse_warn_once("textura: recurso con formato o tamaño inesperado", NULL); t->storage = 0; return true; }
	if (muse_file_keep(res.file)) { t->source = res; t->sourced = true; }
	const bool room = !t->sourced || muse_memory_free() >= t->bytes * 2 + SPARE;
	t->pixels = room ? (uint8_t*)muse_try_alloc(t->bytes, MUSE_MEM_TEXTURE) : NULL;
	if (t->pixels == NULL)
	{
		if (!t->sourced) { muse_warn_once("textura: sin memoria para el recurso", NULL); return true; }
		__atomic_fetch_add(&traffic.skipped, 1u, __ATOMIC_RELAXED);
		__atomic_store_n(&starved, true, __ATOMIC_RELEASE);
		return true;
	}
	if (!muse_resource_read(&res, 0, t->pixels, t->bytes)) { drop_pixels(t); muse_warn_once("textura: recurso ilegible", NULL); }
	t->loose = t->sourced || !t->readable;
	return true;
}
static void construct_texture(MuseObject* o)
{
	TextureData* t = (TextureData*)o;
	t->filter = RFILTER_BILINEAR;
	t->anisotropy = 1;
	t->slices = t->mips = 1;
	t->dimension = RTEXTURE_2D;
}
static void awake_texture(MuseObject* o, int reason)
{
	TextureData* t = (TextureData*)o;
	if (t->pixels == NULL || t->is_target) return;
	texture_upload(t);
	if (t->loose) drop_pixels(t);
	t->loose = false;
}
static void clone_texture(MuseObject* to, const MuseObject* from, const MuseRemap*)
{
	TextureData* t = (TextureData*)to;
	const TextureData* s = (const TextureData*)from;
	memcpy((char*)t + sizeof(MuseObject), (const char*)s + sizeof(MuseObject), sizeof(TextureData) - sizeof(MuseObject));
	t->handle = 0;
	t->borrowed = t->temporary = t->lent = false;
	t->pixels = NULL;
	t->sourced = s->sourced && muse_file_keep(s->source.file);
	if (s->pixels == NULL && t->sourced) return;       // se traerá al dibujarla
	if (s->pixels == NULL) { if (!s->is_target) muse_warn_once("textura: se copia una sin datos de CPU", NULL); return; }
	t->pixels = (uint8_t*)muse_alloc(t->bytes, MUSE_MEM_TEXTURE);
	memcpy(t->pixels, s->pixels, t->bytes);
	texture_upload(t);
}
static MuseId active_target;
static void destruct_texture(MuseObject* o)
{
	TextureData* t = (TextureData*)o;
	if (active_target == t->id) active_target = 0;
	if (t->handle && !t->borrowed) { render_texture_destroy(t->handle); resource_epoch++; }
	t->handle = 0;
	source_forget(t);
	drop_pixels(t);
}

// La que sale en los datos: solo su forma. La memoria se pide la primera vez que alguien la usa.
static bool read_target(MuseObject* o, MuseReader* r)
{
	TextureData* t = (TextureData*)o;
	t->name = muse_read_string(r, MUSE_MEM_TEXTURE);
	muse_read_i32(r);
	muse_read_bool(r); muse_read_align(r);
	MuseRenderTextureDescriptor& d = t->target;
	t->width = d.width = muse_read_i32(r);
	t->height = d.height = muse_read_i32(r);
	d.msaaSamples = muse_read_i32(r);
	d.mipCount = muse_read_i32(r);                   // -1: sin fijar; los niveles de la textura son los que ya puso construct_texture
	d._depthBufferBits = muse_read_i32(r) & 3;
	d._graphicsFormat = muse_read_i32(r);
	const bool mips = muse_read_bool(r), generate = muse_read_bool(r), srgb = muse_read_bool(r), scaled = muse_read_bool(r), many = muse_read_bool(r);
	muse_read_bool(r); muse_read_align(r);
	d._flags = 128 | (mips ? 1 : 0) | (generate ? 2 : 0) | (srgb ? 4 : 0) | (scaled ? 1024 : 0) | (many ? 2048 : 0);
	t->filter = muse_read_i32(r);
	t->anisotropy = muse_read_i32(r);
	muse_read_f32(r);
	t->wrap_u = muse_read_i32(r); t->wrap_v = muse_read_i32(r); t->wrap_w = muse_read_i32(r);
	t->dimension = d.dimension = muse_read_i32(r);
	d.volumeDepth = muse_read_i32(r);
	t->is_target = true;
	return !r->failed;
}
static MuseTypeInfo type_texture = { MUSE_CLASS_Texture, "Texture", NULL, sizeof(TextureData), MUSE_TYPE_ABSTRACT | MUSE_TYPE_ASSET, "UnityEngine.CoreModule", "UnityEngine", 0, construct_texture, NULL, awake_texture, clone_texture, NULL, NULL, destruct_texture };
#define TEXTURE_TYPE(var, id, name, key, read) static MuseTypeInfo var = { id, name, NULL, sizeof(TextureData), MUSE_TYPE_ASSET, "UnityEngine.CoreModule", "UnityEngine", key, NULL, read, NULL, NULL, NULL, NULL, NULL };
TEXTURE_TYPE(type_texture2d, MUSE_CLASS_Texture2D, "Texture2D", 0xd5512f6cc7ca11dfull, read_texture)
TEXTURE_TYPE(type_cubemap, MUSE_CLASS_Cubemap, "Cubemap", 0xb61e582c3023f4d0ull, read_texture)
TEXTURE_TYPE(type_target, CLASS_RenderTexture, "RenderTexture", 0x9a538c99adfd2747ull, read_target)
TEXTURE_TYPE(type_texture3d, CLASS_Texture3D, "Texture3D", 0, NULL)
TEXTURE_TYPE(type_array, CLASS_Texture2DArray, "Texture2DArray", 0, NULL)
TEXTURE_TYPE(type_cube_array, CLASS_CubemapArray, "CubemapArray", 0, NULL)
void texture_types()
{
	type_add(&type_texture, MUSE_CLASS_Object);
	MuseTypeInfo* all[] = { &type_texture2d, &type_cubemap, &type_target, &type_texture3d, &type_array, &type_cube_array };
	for (MuseTypeInfo* t : all) type_add(t, MUSE_CLASS_Texture);
}

// ---- Texturas del motor
MuseTexture* muse_texture_new(int32_t width, int32_t height, int format, bool mips, const char* name)
{
	TextureData* t = (TextureData*)muse_object_new(&type_texture2d, 0);
	construct_texture(t);
	int32_t declared = 4;
	for (const FormatRow& r : formats) if (r.storage == format) { declared = r.format; break; }
	if (format == RFORMAT_RGBA8) declared = 4;
	t->readable = true;
	t->linear = !mips;
	muse_object_publish(t);
	if (name) muse_object_set_name(t, name);
	texture_setup(t, RTEXTURE_2D, width, height, 1, mips ? -1 : 1, declared, format);
	return t;
}
void muse_texture_write(MuseTexture* texture, int32_t x, int32_t y, int32_t width, int32_t height, const uint8_t* pixels, uint32_t pitch)
{
	TextureData* t = (TextureData*)texture;
	if (is_block(t->storage) || x < 0 || y < 0 || width <= 0 || height <= 0 || x + width > t->width || y + height > t->height) return;
	const uint32_t n = texel_bytes(t->storage);
	texture_restore(t);                              // lo escrito solo estaría en la GPU y se perdería al soltarla
	if (t->pixels) for (int32_t i = 0; i < height; i++) memcpy(t->pixels + ((y + i) * t->width + x) * n, pixels + i * pitch, width * n);
	if (t->handle == 0) { texture_upload(t); return; }
	// Filas enteras desde la copia: un trozo suelto obligaría a leer antes la memoria de la GPU, que en la consola va a 21 MB/s.
	if (t->pixels) render_texture_update(t->handle, 0, y, t->width, height, t->pixels + (size_t)y * t->width * n, t->width * n);
	else render_texture_update(t->handle, x, y, width, height, pixels, pitch);
	t->update_count++;
}
MuseTexture* muse_texture_builtin(int which)
{
	static MuseId ids[4];
	static const uint8_t colors[4][4] = { { 255, 255, 255, 255 }, { 0, 0, 0, 0 }, { 128, 128, 128, 128 }, { 128, 128, 255, 255 } };
	static const char* const names[4] = { "UnityWhite", "UnityBlack", "UnityGrey", "UnityNormalMap" };
	if (which < 0 || which > 3) return NULL;
	MuseTexture* t = muse_ref<MuseTexture>(ids[which]);
	if (t) return t;
	TextureData* d = (TextureData*)muse_texture_new(4, 4, RFORMAT_RGBA8, false, names[which]);
	d->flags |= 61;                                  // HideAndDontSave: la limpieza de recursos la respeta
	for (int i = 0; i < 16 && d->pixels; i++) memcpy(d->pixels + i * 4, colors[which], 4);
	texture_upload(d);
	ids[which] = d->id;
	return d;
}

// ---- RenderTexture
const uint8_t target_depth_bits[4] = { 0, 16, 24, 24 };                              // el descriptor guarda el índice, no los bits
bool target_create(TextureData* t)
{
	if (t->handle) return true;
	drawing_open();
	const MuseRenderTextureDescriptor& d = t->target;
	RTargetDesc r;
	r.width = t->width = d.width;
	r.height = t->height = d.height;
	r.format = t->storage = d._graphicsFormat ? target_storage(d._graphicsFormat) : (int)RFORMAT_D24S8;
	r.depth_bits = target_depth_bits[d._depthBufferBits & 3];
	r.samples = d.msaaSamples > 0 ? d.msaaSamples : 1;
	r.filter = t->filter;
	r.wrap = t->wrap_u;
	if (d.width <= 0 || d.height <= 0) return false;
	t->handle = render_target_create(&r);
	if (t->handle) resource_epoch++; else muse_warn_once("RenderTexture: el dibujo no la pudo crear", NULL);
	return t->handle != 0;
}
static TextureData* target_new()
{
	TextureData* t = (TextureData*)muse_object_new(&type_target, 0);
	construct_texture(t);
	t->is_target = true;
	t->wrap_u = t->wrap_v = t->wrap_w = RWRAP_CLAMP;
	t->target.msaaSamples = t->target.volumeDepth = 1;
	t->target.dimension = RTEXTURE_2D;
	t->target._graphicsFormat = 8;
	t->target._flags = 2 | 128;                      // AutoGenerateMips y AllowVerticalFlip
	muse_object_publish(t);
	return t;
}
void target_activate(MuseId target) { active_target = target; }
TextureData* target_active() { return muse_ref<TextureData>(active_target); }
TextureData* target_borrow(int which, RTexture handle)
{
	static MuseId ids[2];
	TextureData* t = muse_ref<TextureData>(ids[which]);
	if (t == NULL) { t = target_new(); t->borrowed = true; t->flags |= 61; ids[which] = t->id; }
	t->handle = handle;
	RTextureDesc d;
	if (render_texture_desc(handle, &d)) { t->width = t->target.width = d.width; t->height = t->target.height = d.height; t->storage = d.format; t->target._graphicsFormat = d.format == RFORMAT_RGBA16F ? 48 : d.format == RFORMAT_RGB10A2F ? 74 : 8; }
	return t;
}

// RGB24 y RG16 se guardan a cuatro canales: los que no tienen se fijan al escribir.
static void color_set(const TextureData* t, uint8_t* level, uint32_t width, uint32_t x, uint32_t y, const float* c)
{
	const float v[4] = { c[0], c[1], t->format == 62 ? 0 : c[2], t->format == 62 || t->format == 3 ? 1 : c[3] };
	texel_set(level, t->storage, width, x, y, v);
}

extern "C" {
void muse_RenderTexture_Internal_Create(Il2CppObject* rt) { muse_managed_bind(target_new(), rt); }
bool muse_RenderTexture_Create(Il2CppObject* self) { return target_create(muse_self<TextureData>(self)); }
bool muse_RenderTexture_IsCreated(Il2CppObject* self) { return muse_self<TextureData>(self)->handle != 0; }
void muse_RenderTexture_Release(Il2CppObject* self)
{
	TextureData* t = muse_self<TextureData>(self);
	if (t->handle && !t->borrowed) { render_texture_destroy(t->handle); resource_epoch++; t->handle = 0; }
}

// Las temporales son objetos RenderTexture que se reutilizan si el descriptor coincide; tras 15 fotogramas sin uso se destruyen.
static MuseArray<MuseId> pool;
Il2CppObject* muse_RenderTexture_GetTemporary_Internal_Injected(MuseRenderTextureDescriptor* desc)
{
	TextureData* found = NULL;
	for (uint32_t i = 0; i < pool.count; )
	{
		TextureData* t = muse_ref<TextureData>(pool[i]);
		if (t == NULL) { pool.remove_swap(i); continue; }
		if (!t->lent && found == NULL && memcmp(&t->target, desc, sizeof(*desc)) == 0) found = t;
		else if (!t->lent && muse_clock.frame - t->last_frame > 15) { pool.remove_swap(i); muse_object_destroy_now(t, true); continue; }
		i++;
	}
	if (found == NULL)
	{
		found = target_new();
		found->temporary = true;
		found->target = *desc;
		found->width = desc->width;
		found->height = desc->height;
		found->flags |= 61;
		muse_object_set_name(found, "TempBuffer");
		pool.push(found->id, MUSE_MEM_TEXTURE);
	}
	found->lent = true;
	found->filter = RFILTER_BILINEAR;
	found->wrap_u = found->wrap_v = found->wrap_w = RWRAP_CLAMP;
	if (found->handle) render_texture_sampler(found->handle, found->filter, found->wrap_u, found->wrap_v, found->anisotropy);
	target_create(found);
	return muse_managed(found);
}
void muse_RenderTexture_ReleaseTemporary(Il2CppObject* temp)
{
	TextureData* t = muse_argument<TextureData>(temp);
	if (t == NULL || !t->temporary) return;
	if (active_target == t->id) active_target = 0;
	t->lent = false;
	t->last_frame = muse_clock.frame;
}
Il2CppObject* muse_RenderTexture_GetActive() { return muse_managed_id(active_target); }
void muse_RenderTexture_SetActive(Il2CppObject* rt) { active_target = muse_id(muse_argument<TextureData>(rt)); }
void muse_RenderTexture_GetColorBuffer_Injected(Il2CppObject* self, MuseRenderBuffer* ret) { TextureData* t = muse_self<TextureData>(self); ret->m_RenderTextureInstanceID = t->id; ret->m_BufferPtr = (intptr_t)muse_texture_handle(t->id); }
void muse_RenderTexture_GetDepthBuffer_Injected(Il2CppObject* self, MuseRenderBuffer* ret) { muse_RenderTexture_GetColorBuffer_Injected(self, ret); }
void muse_RenderTexture_GetDescriptor_Injected(Il2CppObject* self, MuseRenderTextureDescriptor* ret) { *ret = muse_self<TextureData>(self)->target; }

#define TARGET_GET(name, field) int32_t muse_RenderTexture_get_##name(Il2CppObject* self) { return muse_self<TextureData>(self)->target.field; }
// Un cambio con la textura ya creada no vale en Unity: hay que soltarla antes.
#define TARGET_SET(name, field) void muse_RenderTexture_set_##name(Il2CppObject* self, int32_t value) \
	{ TextureData* t = muse_self<TextureData>(self); if (t->handle && t->target.field != value) { muse_warn_once("RenderTexture: cambio ignorado, ya está creada", #name); return; } t->target.field = value; }
TARGET_GET(antiAliasing, msaaSamples) TARGET_GET(dimension, dimension) TARGET_GET(graphicsFormat, _graphicsFormat) TARGET_GET(height, height) TARGET_GET(width, width) TARGET_GET(volumeDepth, volumeDepth)
TARGET_SET(antiAliasing, msaaSamples) TARGET_SET(dimension, dimension) TARGET_SET(graphicsFormat, _graphicsFormat) TARGET_SET(volumeDepth, volumeDepth) TARGET_SET(stencilFormat, stencilFormat)
int32_t muse_RenderTexture_get_depth(Il2CppObject* self) { return target_depth_bits[muse_self<TextureData>(self)->target._depthBufferBits & 3]; }
void muse_RenderTexture_set_depth(Il2CppObject* self, int32_t value) { TextureData* t = muse_self<TextureData>(self); if (t->handle == 0) t->target._depthBufferBits = value <= 0 ? 0 : value <= 16 ? 1 : 2; }
void muse_RenderTexture_set_width(Il2CppObject* self, int32_t value) { TextureData* t = muse_self<TextureData>(self); if (t->handle == 0) t->width = t->target.width = value; }
void muse_RenderTexture_set_height(Il2CppObject* self, int32_t value) { TextureData* t = muse_self<TextureData>(self); if (t->handle == 0) t->height = t->target.height = value; }
void muse_RenderTexture_set_memorylessMode(Il2CppObject* self, int32_t value) { muse_self<TextureData>(self)->target.memoryless = value; }
static void target_flag(Il2CppObject* self, int32_t flag, bool on) { TextureData* t = muse_self<TextureData>(self); t->target._flags = on ? t->target._flags | flag : t->target._flags & ~flag; }
bool muse_RenderTexture_get_useMipMap(Il2CppObject* self) { return muse_self<TextureData>(self)->target._flags & 1; }
bool muse_RenderTexture_get_sRGB(Il2CppObject* self) { return muse_self<TextureData>(self)->target._flags & 4; }
void muse_RenderTexture_set_useMipMap(Il2CppObject* self, bool value) { target_flag(self, 1, value); }
void muse_RenderTexture_set_autoGenerateMips(Il2CppObject* self, bool value) { target_flag(self, 2, value); }
void muse_RenderTexture_SetSRGBReadWrite(Il2CppObject* self, bool srgb) { target_flag(self, 4, srgb); }
void muse_RenderTexture_set_enableRandomWrite(Il2CppObject* self, bool value) { target_flag(self, 16, value); }
void muse_RenderTexture_set_useDynamicScale(Il2CppObject* self, bool value) { target_flag(self, 1024, value); }
void muse_RenderTexture_set_bindTextureMS(Il2CppObject* self, bool value) { target_flag(self, 2048, value); }

// ---- Texture
int32_t muse_Texture_GetDataWidth(Il2CppObject* self) { return muse_self<TextureData>(self)->width; }
int32_t muse_Texture_GetDataHeight(Il2CppObject* self) { return muse_self<TextureData>(self)->height; }
int32_t muse_Texture_GetDimension(Il2CppObject* self) { return muse_self<TextureData>(self)->dimension; }
int32_t muse_Texture_get_mipmapCount(Il2CppObject* self) { return muse_self<TextureData>(self)->mips; }
int32_t muse_Texture_get_anisoLevel(Il2CppObject* self) { return muse_self<TextureData>(self)->anisotropy; }
int32_t muse_Texture_get_filterMode(Il2CppObject* self) { return muse_self<TextureData>(self)->filter; }
bool muse_Texture_get_isReadable(Il2CppObject* self) { return muse_self<TextureData>(self)->readable; }
int32_t muse_Texture_get_wrapMode(Il2CppObject* self) { return muse_self<TextureData>(self)->wrap_u; }
int32_t muse_Texture_get_wrapModeU(Il2CppObject* self) { return muse_self<TextureData>(self)->wrap_u; }
int32_t muse_Texture_get_wrapModeV(Il2CppObject* self) { return muse_self<TextureData>(self)->wrap_v; }
int32_t muse_Texture_get_wrapModeW(Il2CppObject* self) { return muse_self<TextureData>(self)->wrap_w; }
void muse_Texture_get_texelSize_Injected(Il2CppObject* self, MuseVector2* ret) { TextureData* t = muse_self<TextureData>(self); ret->x = t->width ? 1.0f / t->width : 0; ret->y = t->height ? 1.0f / t->height : 0; }
static void sampler(TextureData* t) { if (t->handle) render_texture_sampler(t->handle, t->filter, t->wrap_u, t->wrap_v, t->anisotropy); }
void muse_Texture_set_filterMode(Il2CppObject* self, int32_t value) { TextureData* t = muse_self<TextureData>(self); t->filter = value; sampler(t); }
void muse_Texture_set_anisoLevel(Il2CppObject* self, int32_t value) { TextureData* t = muse_self<TextureData>(self); t->anisotropy = value; sampler(t); }
void muse_Texture_set_wrapMode(Il2CppObject* self, int32_t value) { TextureData* t = muse_self<TextureData>(self); t->wrap_u = t->wrap_v = t->wrap_w = value; sampler(t); }
void muse_Texture_set_wrapModeU(Il2CppObject* self, int32_t value) { TextureData* t = muse_self<TextureData>(self); t->wrap_u = value; sampler(t); }
void muse_Texture_set_wrapModeV(Il2CppObject* self, int32_t value) { TextureData* t = muse_self<TextureData>(self); t->wrap_v = value; sampler(t); }
void muse_Texture_set_wrapModeW(Il2CppObject* self, int32_t value) { muse_self<TextureData>(self)->wrap_w = value; }
void muse_Texture_set_mipMapBias(Il2CppObject* self, float value) { muse_self<TextureData>(self); if (value != 0) muse_warn_once("Texture.mipMapBias no llega al dibujo", NULL); }

// ---- Creación desde C#
static bool create(Il2CppObject* mono, MuseTypeInfo* type, int dimension, int32_t w, int32_t h, int32_t slices, int32_t mips, int32_t graphics, int32_t flags)
{
	const FormatRow* f = row_of_graphics(graphics);
	if (f == NULL || f->storage == 0 || w <= 0 || h <= 0 || w > 8192 || h > 8192) { muse_warn_once("textura: formato o tamaño sin soporte en marcha", NULL); return false; }
	TextureData* t = (TextureData*)muse_object_new(type, 0);
	construct_texture(t);
	t->readable = true;
	t->srgb = graphics == f->srgb && f->srgb != f->linear;
	muse_object_publish(t);
	if (!texture_setup(t, dimension, w, h, slices, mips, f->format, f->storage)) { muse_object_destroy_now(t, true); return false; }
	muse_managed_bind(t, mono);
	return true;
}
bool muse_Texture2D_Internal_CreateImpl(Il2CppObject* mono, int32_t w, int32_t h, int32_t mips, int32_t format, int32_t flags, intptr_t nativeTex) { return create(mono, &type_texture2d, RTEXTURE_2D, w, h, 1, mips, format, flags); }
bool muse_Cubemap_Internal_CreateImpl(Il2CppObject* mono, int32_t ext, int32_t mips, int32_t format, int32_t flags, intptr_t nativeTex) { return create(mono, &type_cubemap, RTEXTURE_CUBE, ext, ext, 6, mips, format, flags); }
bool muse_Texture3D_Internal_CreateImpl(Il2CppObject* mono, int32_t w, int32_t h, int32_t d, int32_t mips, int32_t format, int32_t flags) { return create(mono, &type_texture3d, RTEXTURE_3D, w, h, d, 1, format, flags); }
bool muse_Texture2DArray_Internal_CreateImpl(Il2CppObject* mono, int32_t w, int32_t h, int32_t d, int32_t mips, int32_t format, int32_t flags) { return create(mono, &type_array, RTEXTURE_ARRAY, w, h, d, mips, format, flags); }
bool muse_CubemapArray_Internal_CreateImpl(Il2CppObject* mono, int32_t ext, int32_t count, int32_t mips, int32_t format, int32_t flags) { return create(mono, &type_cube_array, RTEXTURE_ARRAY, ext, ext, count * 6, mips, format, flags); }
bool muse_Cubemap_get_isReadable(Il2CppObject* self) { return muse_self<TextureData>(self)->readable; }
bool muse_CubemapArray_get_isReadable(Il2CppObject* self) { return muse_self<TextureData>(self)->readable; }
bool muse_Texture2DArray_get_isReadable(Il2CppObject* self) { return muse_self<TextureData>(self)->readable; }
bool muse_Texture3D_get_isReadable(Il2CppObject* self) { return muse_self<TextureData>(self)->readable; }
bool muse_Texture2D_get_isReadable(Il2CppObject* self) { return muse_self<TextureData>(self)->readable; }
int32_t muse_Texture2DArray_get_allSlices() { return -1; }
int32_t muse_Texture2D_get_format(Il2CppObject* self) { return muse_self<TextureData>(self)->format; }
Il2CppObject* muse_Texture2D_get_whiteTexture() { return muse_managed(muse_texture_builtin(0)); }
Il2CppObject* muse_Texture2D_get_normalTexture() { return muse_managed(muse_texture_builtin(3)); }
Il2CppObject* muse_Texture2D_get_blackTexture() { return muse_managed(muse_texture_builtin(1)); }

static void apply(Il2CppObject* self, bool mips, bool close)
{
	TextureData* t = muse_self<TextureData>(self);
	if (mips) texture_mipmaps(t);
	texture_upload(t);
	if (close) { t->readable = false; drop_pixels(t); }
}
void muse_Texture2D_ApplyImpl(Il2CppObject* self, bool updateMipmaps, bool makeNoLongerReadable) { apply(self, updateMipmaps, makeNoLongerReadable); }
void muse_Texture3D_ApplyImpl(Il2CppObject* self, bool updateMipmaps, bool makeNoLongerReadable) { apply(self, updateMipmaps, makeNoLongerReadable); }
void muse_Cubemap_ApplyImpl(Il2CppObject* self, bool updateMipmaps, bool makeNoLongerReadable) { apply(self, updateMipmaps, makeNoLongerReadable); }
void muse_CubemapArray_ApplyImpl(Il2CppObject* self, bool updateMipmaps, bool makeNoLongerReadable) { apply(self, updateMipmaps, makeNoLongerReadable); }

// ---- Texeles
static void put_colors(TextureData* t, int slice, int mip, int32_t x, int32_t y, int32_t w, int32_t h, Il2CppArray* values)
{
	if (values == NULL) muse_throw_null(NULL);
	uint32_t mw, mh;
	uint8_t* level = texture_pixels(t, slice, mip, &mw, &mh);
	if (level == NULL || is_block(t->storage)) { muse_warn_once("SetPixels: textura sin datos de CPU o comprimida", NULL); return; }
	if (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > (int32_t)mw || y + h > (int32_t)mh || il2cpp_array_length(values) < (uint32_t)(w * h)) muse_throw_argument("SetPixels");
	const MuseColor* c = muse_items<MuseColor>(values);
	for (int32_t j = 0; j < h; j++) for (int32_t i = 0; i < w; i++) color_set(t, level, mw, x + i, y + j, &c++->r);
}
void muse_Texture2D_SetPixelsImpl(Il2CppObject* self, int32_t x, int32_t y, int32_t w, int32_t h, Il2CppArray* pixel, int32_t miplevel, int32_t frame) { put_colors(muse_self<TextureData>(self), 0, miplevel, x, y, w, h, pixel); }
void muse_CubemapArray_SetPixels(Il2CppObject* self, Il2CppArray* colors, int32_t face, int32_t arrayElement, int32_t miplevel) { TextureData* t = muse_self<TextureData>(self); put_colors(t, arrayElement * 6 + face, miplevel, 0, 0, at_mip(t->width, miplevel), at_mip(t->height, miplevel), colors); }
void muse_Texture3D_SetPixels(Il2CppObject* self, Il2CppArray* colors, int32_t miplevel)
{
	TextureData* t = muse_self<TextureData>(self);
	uint32_t w, h;
	const uint32_t slice = t->width * t->height;
	if (colors == NULL || miplevel != 0 || il2cpp_array_length(colors) < slice * t->slices) muse_throw_argument("SetPixels");
	const MuseColor* c = muse_items<MuseColor>(colors);
	for (int s = 0; s < t->slices; s++)
		if (uint8_t* level = texture_pixels(t, s, 0, &w, &h)) for (uint32_t i = 0; i < slice; i++) color_set(t, level, w, i % w, i / w, &c[s * slice + i].r);
}
void muse_Texture2D_SetPixelImpl_Injected(Il2CppObject* self, int32_t image, int32_t x, int32_t y, MuseColor* color)
{
	TextureData* t = muse_self<TextureData>(self);
	// Fuera de la imagen se aplica el modo de repetición, como en Unity.
	if (uint8_t* level = texture_pixels(t, 0, 0, NULL, NULL)) color_set(t, level, t->width, (uint32_t)(x % t->width + t->width) % t->width, (uint32_t)(y % t->height + t->height) % t->height, &color->r);
}
void muse_Cubemap_SetPixelImpl_Injected(Il2CppObject* self, int32_t image, int32_t x, int32_t y, MuseColor* color)
{
	TextureData* t = muse_self<TextureData>(self);
	if (x < 0 || y < 0 || x >= t->width || y >= t->height) return;
	if (uint8_t* level = texture_pixels(t, image, 0, NULL, NULL)) color_set(t, level, t->width, x, y, &color->r);
}
void muse_Texture2D_SetAllPixels32(Il2CppObject* self, Il2CppArray* colors, int32_t miplevel)
{
	TextureData* t = muse_self<TextureData>(self);
	if (colors == NULL) muse_throw_null(NULL);
	uint32_t w, h;
	uint8_t* level = texture_pixels(t, 0, miplevel, &w, &h);
	if (level == NULL || is_block(t->storage)) { muse_warn_once("SetPixels32: textura sin datos de CPU o comprimida", NULL); return; }
	if (il2cpp_array_length(colors) < w * h) muse_throw_argument("SetPixels32");
	const uint8_t* c = muse_items<uint8_t>(colors);
	if (t->format == 4) { memcpy(level, c, w * h * 4); return; }
	for (uint32_t i = 0; i < w * h; i++, c += 4) { const float v[4] = { c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f, c[3] / 255.0f }; color_set(t, level, w, i % w, i / w, v); }
}
Il2CppArray* muse_Texture2D_GetPixels(Il2CppObject* self, int32_t x, int32_t y, int32_t blockWidth, int32_t blockHeight, int32_t miplevel)
{
	static Il2CppClass* color;
	if (color == NULL) color = core_class("UnityEngine", "Color");
	TextureData* t = muse_self<TextureData>(self);
	uint32_t w, h;
	const uint8_t* level = texture_pixels(t, 0, miplevel, &w, &h);
	if (blockWidth < 0 || blockHeight < 0 || x < 0 || y < 0 || x + blockWidth > (int32_t)w || y + blockHeight > (int32_t)h) muse_throw_argument("GetPixels");
	Il2CppArray* a = new_array<MuseColor>(color, blockWidth * blockHeight, NULL);
	MuseColor* c = muse_items<MuseColor>(a);
	if (level == NULL) { muse_warn_once("GetPixels: textura sin datos de CPU", NULL); return a; }
	for (int32_t j = 0; j < blockHeight; j++) for (int32_t i = 0; i < blockWidth; i++) texel_get(level, t->storage, w, x + i, y + j, &c++->r);
	return a;
}
Il2CppArray* muse_Texture2D_GetPixels32(Il2CppObject* self, int32_t miplevel)
{
	static Il2CppClass* color;
	if (color == NULL) color = core_class("UnityEngine", "Color32");
	TextureData* t = muse_self<TextureData>(self);
	uint32_t w, h;
	const uint8_t* level = texture_pixels(t, 0, miplevel, &w, &h);
	Il2CppArray* a = new_array<MuseColor32>(color, w * h, NULL);
	uint8_t* c = muse_items<uint8_t>(a);
	if (level == NULL) { muse_warn_once("GetPixels32: textura sin datos de CPU", NULL); return a; }
	if (t->storage == RFORMAT_RGBA8) { memcpy(c, level, w * h * 4); return a; }
	for (uint32_t i = 0; i < w * h; i++, c += 4) { float v[4]; texel_get(level, t->storage, w, i % w, i / w, v); for (int k = 0; k < 4; k++) c[k] = quantum(v[k], 255); }
	return a;
}
void muse_Texture2D_GetPixelBilinearImpl_Injected(Il2CppObject* self, int32_t image, float u, float v, MuseColor* ret)
{
	TextureData* t = muse_self<TextureData>(self);
	memset(ret, 0, sizeof(*ret));
	const uint8_t* level = texture_pixels(t, 0, 0, NULL, NULL);
	if (level == NULL) return;
	float p[2] = { u * t->width - 0.5f, v * t->height - 0.5f };
	int32_t at[2][2];
	float f[2];
	for (int k = 0; k < 2; k++)
	{
		const int32_t n = k ? t->height : t->width, wrap = k ? t->wrap_v : t->wrap_u;
		const float low = __builtin_floorf(p[k]);
		f[k] = p[k] - low;
		for (int i = 0; i < 2; i++) { const int32_t c = (int32_t)low + i; at[k][i] = wrap == RWRAP_REPEAT ? (c % n + n) % n : c < 0 ? 0 : c >= n ? n - 1 : c; }
	}
	for (int i = 0; i < 4; i++)
	{
		float c[4];
		texel_get(level, t->storage, t->width, at[0][i & 1], at[1][i >> 1], c);
		const float w = (i & 1 ? f[0] : 1 - f[0]) * (i >> 1 ? f[1] : 1 - f[1]);
		ret->r += c[0] * w; ret->g += c[1] * w; ret->b += c[2] * w; ret->a += c[3] * w;
	}
}

// Los bytes crudos vienen en el orden que Unity da a cada formato en un PC.
static bool load_raw(TextureData* t, const uint8_t* from, uint32_t size)
{
	texture_restore(t);
	uint32_t texels = 0, need;
	for (int i = 0; i < t->mips; i++) texels += at_mip(t->width, i) * at_mip(t->height, i);
	const int32_t f = t->format;
	const uint32_t wide = f == 3 ? 3 : f == 62 || f == 9 || f == 15 ? 2 : f == 19 || f == 74 ? 8 : f == 20 ? 16 : f == 73 ? 6 : f == 16 || f == 72 ? 4 : texel_bytes(t->storage);
	need = is_block(t->storage) ? t->bytes : texels * wide;
	if (t->pixels == NULL || from == NULL || size < need) return false;
	uint8_t* to = t->pixels;
	switch (f)
	{
		case 4: case 1: case 63: case 5: case 14: memcpy(to, from, need); return true;
		case 3: for (uint32_t i = 0; i < texels; i++, from += 3, to += 4) { to[0] = from[0]; to[1] = from[1]; to[2] = from[2]; to[3] = 255; } return true;
		case 2: case 7: case 10: case 12: case 17: for (uint32_t i = 0; i < need; i += 2) { to[i] = from[i + 1]; to[i + 1] = from[i]; } return true;
		case 18: for (uint32_t i = 0; i < need; i += 4) for (int k = 0; k < 4; k++) to[i + k] = from[i + 3 - k]; return true;
	}
	muse_warn_once("LoadRawTextureData: formato sin conversión", NULL);
	return false;
}
bool muse_Texture2D_LoadRawTextureDataImpl(Il2CppObject* self, intptr_t data, int32_t size) { return load_raw(muse_self<TextureData>(self), (const uint8_t*)data, size); }
bool muse_Texture2D_LoadRawTextureDataImplArray(Il2CppObject* self, Il2CppArray* data) { TextureData* t = muse_self<TextureData>(self); return data && load_raw(t, muse_items<uint8_t>(data), il2cpp_array_length(data)); }

bool muse_Texture2D_ResizeWithFormatImpl(Il2CppObject* self, int32_t width, int32_t height, int32_t format, bool hasMipMap)
{
	TextureData* t = muse_self<TextureData>(self);
	const FormatRow* f = row_of_graphics(format);
	return t->readable && f && f->storage && texture_setup(t, RTEXTURE_2D, width, height, 1, hasMipMap ? -1 : 1, f->format, f->storage);
}
bool muse_Texture2D_ResizeImpl(Il2CppObject* self, int32_t width, int32_t height)
{
	TextureData* t = muse_self<TextureData>(self);
	const int storage = texture_storage(t->format);
	return t->readable && texture_setup(t, RTEXTURE_2D, width, height, 1, t->mips > 1 ? -1 : 1, t->format, storage ? storage : t->storage);
}
void muse_Texture2D_ReadPixelsImpl_Injected(Il2CppObject* self, MuseRect* source, int32_t destX, int32_t destY, bool recalculateMipMaps)
{
	TextureData* t = muse_self<TextureData>(self);
	int32_t x = (int32_t)source->m_XMin, y = (int32_t)source->m_YMin, w = (int32_t)source->m_Width, h = (int32_t)source->m_Height;
	uint8_t* level = texture_pixels(t, 0, 0, NULL, NULL);
	if (level == NULL || is_block(t->storage) || x < 0 || y < 0 || destX < 0 || destY < 0) return;
	if (w > t->width - destX) w = t->width - destX;
	if (h > t->height - destY) h = t->height - destY;
	if (w <= 0 || h <= 0) return;
	TextureData* from = target_active();
	RColor32* row = (RColor32*)muse_alloc(w * h * 4, MUSE_MEM_TEXTURE);
	if (render_target_read(from ? from->handle : 0, x, y, w, h, row))
		for (int32_t i = 0; i < w * h; i++)
		{
			const float c[4] = { row[i].r / 255.0f, row[i].g / 255.0f, row[i].b / 255.0f, row[i].a / 255.0f };
			texel_set(level, t->storage, t->width, destX + i % w, destY + i / w, c);
		}
	else muse_warn_once("ReadPixels: el dibujo no pudo leer el destino", NULL);
	muse_free(row);
	if (recalculateMipMaps) texture_mipmaps(t);
}
Il2CppArray* muse_Texture2D_PackTextures(Il2CppObject* self, Il2CppArray* textures, int32_t padding, int32_t maximumAtlasSize, bool makeNoLongerReadable)
{
	static Il2CppClass* rect;
	if (rect == NULL) rect = core_class("UnityEngine", "Rect");
	TextureData* t = muse_self<TextureData>(self);
	if (textures == NULL) muse_throw_null(NULL);
	const uint32_t n = il2cpp_array_length(textures);
	Il2CppObject** in = muse_items<Il2CppObject*>(textures);
	Il2CppArray* result = new_array<MuseRect>(rect, n, NULL);
	// Estantes por altura decreciente, probando atlas de potencia de dos hasta que quepan.
	MuseArray<uint32_t> order = { NULL, 0, 0 };
	for (uint32_t i = 0; i < n; i++)
	{
		TextureData* s = muse_argument<TextureData>(in[i]);
		if (s == NULL || !texture_restore(s)) continue;
		uint32_t k = order.count;
		order.push(i, MUSE_MEM_TEXTURE);
		for (; k > 0 && muse_argument<TextureData>(in[order[k - 1]])->height < s->height; k--) order[k] = order[k - 1];
		order[k] = i;
	}
	MuseRect* out = muse_items<MuseRect>(result);
	int32_t w = 32, h = 32;
	for (bool fits = order.count == 0; !fits && w <= maximumAtlasSize && h <= maximumAtlasSize; )
	{
		int32_t x = 0, y = 0, shelf = 0;
		fits = true;
		for (uint32_t k = 0; k < order.count && fits; k++)
		{
			TextureData* s = muse_argument<TextureData>(in[order[k]]);
			if (x + s->width > w) { x = 0; y += shelf + padding; shelf = 0; }
			fits = x + s->width <= w && y + s->height <= h;
			MuseRect r = { (float)x, (float)y, (float)s->width, (float)s->height };
			out[order[k]] = r;
			x += s->width + padding;
			if (s->height > shelf) shelf = s->height;
		}
		if (!fits) { if (w <= h) w *= 2; else h *= 2; }
	}
	if (order.count == 0 || w > maximumAtlasSize || h > maximumAtlasSize || !texture_setup(t, RTEXTURE_2D, w, h, 1, t->mips > 1 ? -1 : 1, 4, RFORMAT_RGBA8)) { order.clear(); return NULL; }
	for (uint32_t k = 0; k < order.count; k++)
	{
		TextureData* s = muse_argument<TextureData>(in[order[k]]);
		MuseRect& r = out[order[k]];
		for (int32_t y = 0; y < s->height; y++) for (int32_t x = 0; x < s->width; x++) { float c[4]; texel_get(s->pixels, s->storage, s->width, x, y, c); texel_set(t->pixels, t->storage, w, (int32_t)r.m_XMin + x, (int32_t)r.m_YMin + y, c); }
		r.m_XMin /= w; r.m_Width /= w; r.m_YMin /= h; r.m_Height /= h;
	}
	order.clear();
	apply(self, true, makeNoLongerReadable);
	return result;
}

// ---- Imágenes comprimidas
bool muse_ImageConversion_LoadImage(Il2CppObject* tex, Il2CppArray* data, bool markNonReadable)
{
	TextureData* t = muse_self<TextureData>(tex);
	if (data == NULL) return false;
	int32_t w, h;
	bool alpha;
	uint8_t* rgba = image_decode(muse_items<uint8_t>(data), il2cpp_array_length(data), &w, &h, &alpha);
	if (rgba == NULL) { muse_warn_once("LoadImage: imagen ilegible o formato sin soporte", NULL); return false; }
	bool ok = texture_setup(t, RTEXTURE_2D, w, h, 1, t->mips > 1 ? -1 : 1, alpha ? 5 : 3, RFORMAT_RGBA8);
	if (ok) memcpy(t->pixels, rgba, w * h * 4);
	muse_free(rgba);
	if (ok) apply(tex, true, markNonReadable);
	return ok;
}
Il2CppArray* muse_ImageConversion_EncodeToPNG(Il2CppObject* tex)
{
	TextureData* t = muse_self<TextureData>(tex);
	if (!texture_restore(t)) { muse_warn_once("EncodeToPNG: textura sin datos de CPU", NULL); return NULL; }
	uint8_t* rgba = (uint8_t*)muse_alloc(t->width * t->height * 4, MUSE_MEM_TEXTURE);
	for (int32_t i = 0; i < t->width * t->height; i++) { float c[4]; texel_get(t->pixels, t->storage, t->width, i % t->width, i / t->width, c); for (int k = 0; k < 4; k++) rgba[i * 4 + k] = quantum(c[k], 255); }
	uint32_t size = 0;
	uint8_t* png = image_encode_png(rgba, t->width, t->height, &size);
	muse_free(rgba);
	Il2CppArray* a = png ? new_array<uint8_t>(il2cpp_class_from_name(il2cpp_get_corlib(), "System", "Byte"), size, png) : NULL;
	muse_free(png);
	return a;
}

// ---- GraphicsFormatUtility
int32_t muse_GraphicsFormatUtility_GetGraphicsFormat_Native_TextureFormat(int32_t format, bool isSRGB) { const FormatRow* r = row_of(format); return r == NULL ? 0 : isSRGB ? r->srgb : r->linear; }
int32_t muse_GraphicsFormatUtility_GetGraphicsFormat_Native_RenderTextureFormat(int32_t format, bool isSRGB) { for (const TargetRow& r : targets) if (r.format == format) return isSRGB ? r.srgb : r.linear; return 0; }
int32_t muse_GraphicsFormatUtility_GetRenderTextureFormat(int32_t format) { for (const TargetRow& r : targets) if (r.linear == format || r.srgb == format) return r.format; return 7; }
bool muse_GraphicsFormatUtility_IsCompressedTextureFormat(int32_t format) { return (format >= 10 && format <= 12) || (format >= 24 && format <= 61) || (format >= 64 && format <= 71); }
bool muse_GraphicsFormatUtility_IsSRGBFormat(int32_t format)
{
	if (format >= 129 && format <= 140) return format & 1;
	if (format >= 110 && format <= 117) return !(format & 1);
	switch (format) { case 1: case 2: case 3: case 4: case 55: case 56: case 57: case 81: case 83: case 85: case 96: case 98: case 100: case 108: case 119: case 121: case 123: return true; }
	return false;
}
int32_t muse_GraphicsFormatUtility_GetFormat(Il2CppObject* texture)
{
	TextureData* t = muse_self<TextureData>(texture);
	return t->is_target ? t->target._graphicsFormat : muse_GraphicsFormatUtility_GetGraphicsFormat_Native_TextureFormat(t->format, t->srgb);
}
}
