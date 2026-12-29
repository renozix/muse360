// Font: archivos de contornos, página de caracteres y su textura. Una página por fuente, en un solo canal.
#include "ui.h"

void* ttf_memory(void* memory, size_t bytes)
{
	if (bytes) return muse_realloc(memory, bytes, MUSE_MEM_FONT);
	muse_free(memory);
	return NULL;
}

namespace
{
enum { PAGE_FIRST = 512, PAGE_LAST = 2048 };
MuseArray<FontFile> files;
MuseArray<FontData*> fonts;                              // publicadas, en orden de llegada
uint32_t files_epoch = 1;                                // un carácter que nadie tenía se vuelve a buscar si llega otra fuente
TtfShape shape;
}

// ---- Archivos por tramos. Los de chino, japonés y coreano ocupan 13 MB y solo se usan los trazos de lo que sale en pantalla. Van en su
// recurso en tramos sueltos de 64 KiB, comprimidos uno a uno, y aquí se guardan los últimos usados. Solo hilo principal.
struct FontPages : TtfPages { MuseResource source; uint32_t count; uint32_t at[1]; };          // at: dónde empieza cada tramo en el recurso
namespace
{
enum { PAGE_BYTES = 65536, PAGE_SLOTS = 48, PAGED_FROM = 1 << 20 };
struct { FontPages* owner; uint32_t index, used; } slots[PAGE_SLOTS];
uint8_t* slot_bytes;                                     // los tramos y, detrás, sitio para uno comprimido
uint32_t slot_epoch = 1, slot_clock, slot_loads, slot_us, slot_worst;

const uint8_t* font_block(TtfPages* self, uint32_t index)
{
	FontPages* p = (FontPages*)self;
	if (index >= p->count) return NULL;
	uint32_t old = 0;
	for (uint32_t i = 0; i < PAGE_SLOTS; i++)
	{
		if (slots[i].owner == p && slots[i].index == index) { slots[i].used = ++slot_clock; return slot_bytes + i * PAGE_BYTES; }
		if (slots[i].used < slots[old].used) old = i;
	}
	const int64_t begin = muse_time_us();
	if (slot_bytes == NULL && (slot_bytes = (uint8_t*)muse_alloc((PAGE_SLOTS + 1) * PAGE_BYTES + 4, MUSE_MEM_FONT)) == NULL) return NULL;
	slots[old].owner = NULL; slots[old].used = 0;
	slot_epoch++;
	uint8_t *to = slot_bytes + old * PAGE_BYTES, *in = slot_bytes + PAGE_SLOTS * PAGE_BYTES;
	const uint32_t left = p->source.loose - index * PAGE_BYTES, n = left < PAGE_BYTES ? left : (uint32_t)PAGE_BYTES;
	bool ok;
	if (!(p->source.flags & MUB_RES_LZ4)) ok = muse_file_read(p->source.file, p->source.at + index * PAGE_BYTES, to, n);
	else
	{
		const uint32_t end = index + 1 < p->count ? p->at[index + 1] : p->source.packed, size = end - p->at[index];
		ok = size > 4 && size <= PAGE_BYTES + 4 && muse_file_read(p->source.file, p->source.at + p->at[index], in, size);
		const uint32_t head = ok ? mub_u32(in) : 0, packed = head & 0x7FFFFFFF;
		if (!ok || packed > size - 4) ok = false;
		else if (head >> 31) ok = mub_lz4(in + 4, packed, to, n);
		else if ((ok = packed == n)) memcpy(to, in + 4, n);
	}
	if (!ok) { muse_warn_once("Font: tramo ilegible", NULL); return NULL; }
	slots[old].owner = p; slots[old].index = index; slots[old].used = ++slot_clock;
	const uint32_t us = (uint32_t)(muse_time_us() - begin);
	slot_loads++; slot_us += us;
	if (us > slot_worst) slot_worst = us;
	return to;
}

// Hilo de carga: solo apunta dónde empieza cada tramo.
FontPages* pages_open(const MuseResource* r)
{
	const uint32_t count = (r->loose + PAGE_BYTES - 1) / PAGE_BYTES;
	FontPages* p = (FontPages*)muse_alloc(sizeof(FontPages) + count * 4, MUSE_MEM_FONT);
	p->block = font_block; p->epoch = &slot_epoch; p->source = *r; p->count = count;
	uint32_t at = 0;
	for (uint32_t i = 0; i < count; i++)
	{
		p->at[i] = at;
		if (!(r->flags & MUB_RES_LZ4)) { at += PAGE_BYTES; continue; }
		uint8_t head[4];
		if (at + 4 > r->packed || !muse_file_read(r->file, r->at + at, head, 4)) { muse_free(p); return NULL; }
		at += 4 + (((mub_u32(head) & 0x7FFFFFFF) + 3) & ~3u);
	}
	if (!muse_file_keep(r->file)) { muse_free(p); return NULL; }
	return p;
}
void pages_close(FontPages* p)
{
	if (p == NULL) return;
	for (uint32_t i = 0; i < PAGE_SLOTS; i++) if (slots[i].owner == p) { slots[i].owner = NULL; slots[i].used = 0; }
	slot_epoch++;
	muse_file_close(p->source.file);
	muse_free(p);
}

uint32_t file_put(const FontFile& f)
{
	files_epoch++;
	for (uint32_t i = 0; i < files.count; i++) if (files[i].users == 0) { files[i] = f; return i + 1; }
	files.push(f, MUSE_MEM_FONT);
	return files.count;
}
// Dos archivos con el mismo tamaño, los mismos cortes al comprimir y el mismo primer tramo son el mismo.
uint32_t file_add_paged(FontPages* p, uint32_t size)
{
	const uint8_t* first = font_block(p, 0);
	const uint64_t hash = muse_hash64((const char*)p->at, p->count * 4, false) ^ (first ? muse_hash64((const char*)first, PAGE_BYTES, false) : 0);
	for (uint32_t i = 0; i < files.count; i++) if (files[i].users && files[i].pages && files[i].hash == hash && files[i].size == size) { pages_close(p); files[i].users++; return i + 1; }
	FontFile f;
	memset((void*)&f, 0, sizeof(f));
	if (!ttf_open_paged(&f.face, p, size)) { muse_warn_once("Font: archivo de contornos ilegible", NULL); pages_close(p); return 0; }
	f.pages = p; f.size = size; f.users = 1; f.hash = hash;
	return file_put(f);
}

uint32_t file_add(uint8_t* data, uint32_t size)
{
	const uint64_t hash = muse_hash64((const char*)data, size, false);
	for (uint32_t i = 0; i < files.count; i++)
	{
		FontFile& f = files[i];
		if (f.users == 0 || f.data == NULL) continue;
		if (f.hash == hash && f.size == size && memcmp(f.data, data, size) == 0) { muse_free(data); f.users++; return i + 1; }
	}
	FontFile f;
	memset((void*)&f, 0, sizeof(f));
	if (!ttf_open(&f.face, data, size)) { muse_warn_once("Font: archivo de contornos ilegible", NULL); muse_free(data); return 0; }
	f.data = data; f.size = size; f.users = 1; f.hash = hash;
	return file_put(f);
}

// ---- Tabla de caracteres
uint32_t entry_hash(uint32_t c, int32_t size, int32_t style) { uint32_t h = (c ^ (uint32_t)size << 21 ^ (uint32_t)style << 18) * 2654435769u; return h ^ h >> 15; }
GlyphEntry* entry_get(FontAtlas* a, uint32_t c, int32_t size, int32_t style, bool* fresh)
{
	if ((a->count + 1) * 4 > a->room * 3)
	{
		GlyphEntry* old = a->table;
		const uint32_t n = a->room;
		a->room = n ? n * 2 : 128;
		a->table = (GlyphEntry*)muse_alloc(a->room * sizeof(GlyphEntry), MUSE_MEM_FONT);
		for (uint32_t i = 0; i < n; i++)
			if (old[i].character)
			{
				uint32_t k = entry_hash(old[i].character, old[i].size, old[i].style) & (a->room - 1);
				while (a->table[k].character) k = (k + 1) & (a->room - 1);
				a->table[k] = old[i];
			}
		muse_free(old);
	}
	uint32_t k = entry_hash(c, size, style) & (a->room - 1);
	for (; a->table[k].character; k = (k + 1) & (a->room - 1))
		if (a->table[k].character == c && a->table[k].size == size && a->table[k].style == style) { *fresh = false; return &a->table[k]; }
	GlyphEntry* e = &a->table[k];
	e->character = c; e->size = (uint16_t)size; e->style = (uint8_t)style;
	a->count++;
	*fresh = true;
	return e;
}

uint32_t file_with(FontData* font, uint32_t c, uint32_t* glyph)
{
	if (font->source && (*glyph = ttf_glyph(&files[font->source - 1].face, c))) return font->source;
	for (uint32_t i = 0; i < font->fallbacks.count; i++)
	{
		FontData* f = muse_ref<FontData>(font->fallbacks[i]);
		if (f && f->source && (*glyph = ttf_glyph(&files[f->source - 1].face, c))) return f->source;
	}
	// En un sistema con fuentes propias el último recurso son ellas. La consola no las tiene: valen las demás del juego.
	for (uint32_t i = 0; i < files.count; i++) if (files[i].users && (*glyph = ttf_glyph(&files[i].face, c))) return i + 1;
	return 0;
}

// Contorno con el estilo ya aplicado, en la variable común.
bool entry_shape(const GlyphEntry* e)
{
	if (!ttf_shape(&files[e->file - 1].face, e->glyph, e->size, &shape)) return false;
	if (e->style & 1) ttf_embolden(&shape, e->size / 24.0f);
	if (e->style & 2) ttf_slant(&shape, 0.2125f);
	return true;
}

// ---- Página
void page_clear(FontAtlas* a) { a->shelves.count = 0; a->top = 0; a->page++; a->version++; }

bool page_resize(FontData* font, FontAtlas* a, int32_t size)
{
	MuseTexture* t = muse_ref<MuseTexture>(font->texture);
	uint8_t* old = NULL;
	const int32_t before = a->size;
	if (t && before && t->pixels && t->width == before && t->height == before && (old = (uint8_t*)muse_try_alloc(before * before, MUSE_MEM_FONT)))
		memcpy(old, t->pixels, before * before);
	if (t == NULL)
	{
		if ((t = muse_texture_new(size, size, RFORMAT_A8, false, "Font Texture")) == NULL) return false;
		font->texture = t->id;
		if (MuseMaterial* m = muse_ref<MuseMaterial>(font->material))
			muse_Material_SetTextureImpl(muse_managed(m), render_name_id("_MainTex"), muse_managed(t));
	}
	else
	{
		// La textura de los datos llega vacía. Se cambia por dentro: el material y C# siguen con el mismo objeto.
		t->format = 1;                                       // TextureFormat.Alpha8
		t->readable = true;
		if (!muse_Texture2D_ResizeImpl(muse_managed(t), size, size)) { muse_free(old); return false; }
	}
	a->size = size;
	a->version++;
	if (old) muse_texture_write(t, 0, 0, before, before, old, before);
	else if (before) page_clear(a);
	muse_free(old);
	return true;
}

bool page_fit(FontAtlas* a, int32_t w, int32_t h, int32_t* x, int32_t* y)
{
	FontAtlas::Shelf* best = NULL;
	for (uint32_t i = 0; i < a->shelves.count; i++)
	{
		FontAtlas::Shelf& s = a->shelves[i];
		if (s.height >= h && s.x + w <= a->size && (best == NULL || s.height < best->height)) best = &s;
	}
	// Un estante mucho más alto que el carácter se deja para otro mientras quede sitio arriba.
	const int32_t room = (h + 3) & ~3;
	if ((best == NULL || best->height > h + h / 3 + 4) && a->top + room <= a->size && w <= a->size)
	{
		const FontAtlas::Shelf s = { a->top, room, 0 };
		a->top += room;
		best = a->shelves.push(s, MUSE_MEM_FONT);
	}
	if (best == NULL) return false;
	*x = best->x; *y = best->y;
	best->x += w;
	return true;
}

// Dibuja el carácter en la página. false si no cabe ni recién vaciada o si no hay textura.
bool entry_draw(FontData* font, FontAtlas* a, GlyphEntry* e)
{
	if (a->size == 0 && !page_resize(font, a, PAGE_FIRST)) return false;
	const int32_t w = e->width + 2, h = e->height + 2;       // con un borde vacío alrededor
	int32_t x, y;
	bool cleared = false;
	while (!page_fit(a, w, h, &x, &y))
	{
		if (a->size < PAGE_LAST && page_resize(font, a, a->size * 2)) continue;
		if (cleared) return false;
		page_clear(a);
		cleared = true;
	}
	if (!entry_shape(e)) return false;
	static MuseArray<uint8_t> pixels;
	pixels.count = 0;
	pixels.resize(w * h, MUSE_MEM_FONT);
	ttf_flatten(&shape);
	ttf_raster(&shape, e->left, e->bottom, e->width, e->height, font->rendering_mode == 3, pixels.data + w + 1, w);
	MuseTexture* t = muse_ref<MuseTexture>(font->texture);
	if (t == NULL) return false;
	muse_texture_write(t, x, y, w, h, pixels.data, w);
	e->x = (int16_t)(x + 1); e->y = (int16_t)(y + 1); e->page = a->page;
	return true;
}

// ---- Tipo
bool read_font(MuseObject* o, MuseReader* r)
{
	FontData* f = (FontData*)o;
	f->name = muse_read_string(r, MUSE_MEM_FONT);
	f->line_spacing = muse_read_f32(r);
	f->material = muse_read_reference(r);
	f->point_size = muse_read_f32(r);
	f->texture = muse_read_reference(r);
	muse_read_i32(r); muse_read_f32(r); muse_read_i32(r); muse_read_i32(r);    // inicio, separaciones y borde
	f->dynamic = muse_read_i32(r) == -2;
	uint32_t n = muse_read_count(r, 44);
	f->glyphs.resize(n, MUSE_MEM_FONT);
	for (uint32_t i = 0; i < n; i++)
	{
		StaticGlyph& g = f->glyphs[i];
		g.character = muse_read_u32(r);
		muse_read_floats(r, &g.uv.m_XMin, 4);
		muse_read_floats(r, &g.vert.m_XMin, 4);
		g.advance = muse_read_f32(r);
		g.flipped = muse_read_bool(r);
		muse_read_align(r);
	}
	n = muse_read_count(r, 8);
	for (uint32_t i = 0; i < n; i++) muse_read_bytes(r, 8);   // pares de separación: Text no los usa
	muse_read_f32(r); muse_read_align(r);
	n = muse_read_count(r, 1);
	if (n) { f->file = (uint8_t*)muse_alloc(n, MUSE_MEM_FONT); f->file_size = n; const uint8_t* p = muse_read_bytes(r, n); if (p && !r->failed) memcpy(f->file, p, n); }
	muse_read_align(r);
	f->ascent = muse_read_f32(r);
	f->descent = muse_read_f32(r);
	f->default_style = muse_read_i32(r);
	n = muse_read_count(r, 4);
	f->names.resize(n, MUSE_MEM_FONT);
	for (uint32_t i = 0; i < n; i++) f->names[i] = muse_read_string(r, MUSE_MEM_FONT);
	n = muse_read_count(r, 12);
	f->fallbacks.resize(n, MUSE_MEM_FONT);
	for (uint32_t i = 0; i < n; i++) f->fallbacks[i] = muse_read_reference(r);
	f->rendering_mode = muse_read_i32(r);
	muse_read_bool(r);
	f->round_advance = muse_read_bool(r);
	if (f->file == NULL && r->resource >= 0 && r->series)
	{
		MuseResource data;
		if (!muse_resource_get(r->series, r->resource, &data) || data.loose == 0) return false;
		if (data.loose >= PAGED_FROM && (f->pages = pages_open(&data)) != NULL) { f->file_size = data.loose; return !r->failed; }
		f->file = (uint8_t*)muse_alloc(data.loose, MUSE_MEM_FONT);
		f->file_size = data.loose;
		if (!muse_resource_read(&data, 0, f->file, data.loose)) return false;
	}
	return !r->failed;
}

void awake_font(MuseObject* o, int reason)
{
	FontData* f = (FontData*)o;
	if (f->pages && f->source == 0)
	{
		f->source = file_add_paged((FontPages*)f->pages, f->file_size);
		f->pages = NULL;
	}
	if (f->file && f->source == 0)
	{
		f->source = file_add(f->file, f->file_size);
		f->file = f->source ? files[f->source - 1].data : NULL;
		if (f->source == 0) f->file_size = 0;
	}
	if (f->point_size <= 0) f->point_size = 16;
	if (f->ascent == 0 && f->descent == 0)
	{
		// Creada por C# con el nombre de una fuente del sistema: toma las medidas de su archivo o, sin él, del primero que haya.
		for (uint32_t i = f->source ? f->source - 1 : 0; i < files.count; i++)
			if (files[i].users)
			{
				const TtfFace& t = files[i].face;
				const float k = f->point_size / t.units;
				f->ascent = t.ascent * k; f->descent = t.descent * k; f->line_spacing = (t.ascent - t.descent + t.gap) * k;
				break;
			}
	}
	if (f->material == 0 && reason == MUSE_AWAKE_CREATE)
		if (MuseMaterial* source = muse_material_builtin(2))
		{
			Il2CppObject* m = il2cpp_object_new(muse_type_class(source->type));
			muse_Material_CreateWithMaterial(m, muse_managed(source));
			f->material = muse_id(muse_native(m));
		}
	f->size = round_int(f->point_size);
	f->line_spacing_64 = round_int(f->line_spacing * 64);
	f->ascent_64 = round_int(f->ascent * 64);
	for (uint32_t i = 0; i < fonts.count; i++) if (fonts[i] == f) return;
	fonts.push(f, MUSE_MEM_FONT);
}

void visit_font(MuseObject* o, MuseVisitor* v)
{
	FontData* f = (FontData*)o;
	muse_visit(v, f->texture);
	muse_visit(v, f->material);
	for (uint32_t i = 0; i < f->fallbacks.count; i++) muse_visit(v, f->fallbacks[i]);
}

void destruct_font(MuseObject* o)
{
	FontData* f = (FontData*)o;
	for (uint32_t i = 0; i < fonts.count; i++) if (fonts[i] == f) { fonts.remove(i); break; }
	if (f->source)
	{
		FontFile& s = files[f->source - 1];
		if (--s.users == 0)
		{
			muse_free(s.data);
			s.data = NULL;
			pages_close(s.pages);
			s.pages = NULL;
			// Quien tomaba caracteres de este archivo los busca otra vez.
			files_epoch++;
			for (uint32_t i = 0; i < fonts.count; i++) if (FontAtlas* a = (FontAtlas*)fonts[i]->atlas)
			{
				memset((void*)a->table, 0, a->room * sizeof(GlyphEntry));
				a->count = 0;
				page_clear(a);
			}
		}
	}
	else { muse_free(f->file); pages_close((FontPages*)f->pages); }
	for (uint32_t i = 0; i < f->names.count; i++) muse_free(f->names[i]);
	f->names.clear(); f->glyphs.clear(); f->fallbacks.clear();
	if (FontAtlas* a = (FontAtlas*)f->atlas) { a->shelves.clear(); muse_free(a->table); muse_free(a); }
	f->atlas = NULL;
}

void construct_font(MuseObject* o) { FontData* f = (FontData*)o; f->dynamic = true; f->round_advance = true; f->point_size = 16; }

MuseTypeInfo font_type = { MUSE_CLASS_Font, "Font", NULL, sizeof(FontData), MUSE_TYPE_ASSET, "UnityEngine.TextRenderingModule", "UnityEngine", 0x94ad0bf4847362bdull,
	construct_font, read_font, awake_font, NULL, NULL, visit_font, destruct_font };

bool font_init()
{
	font_type.base = muse_type_by_id(MUSE_CLASS_Object);
	muse_type_register(&font_type);
	return true;
}
void font_report()
{
	uint32_t bytes = 0, users = 0;
	for (uint32_t i = 0; i < files.count; i++) if (files[i].users) { bytes += files[i].size; users++; }
	if (slot_loads) MUSE_LOG("fuentes por tramos: %u lecturas, %u ms en total, la peor %u us", (unsigned)slot_loads, (unsigned)(slot_us / 1000), (unsigned)slot_worst);
	MUSE_LOG("fuentes: %u con %u archivos, %u KiB; memoria %u KiB", fonts.count, users, bytes / 1024, (unsigned)(muse_memory_used(MUSE_MEM_FONT) / 1024));
	for (uint32_t i = 0; i < fonts.count; i++) if (FontAtlas* a = (FontAtlas*)fonts[i]->atlas)
		MUSE_LOG("fuente %u: página %d, %u caracteres, %u cambios, %u vaciados", i, a->size, a->count, a->version, a->page - 1);
}
void font_shutdown() { ttf_shape_free(&shape); }

FontData* font_self(Il2CppObject* self) { return muse_self<FontData>(self); }
int32_t size_of(FontData* f, int32_t size) { return size > 0 ? size : f->size; }
}

FontFile* font_file(uint32_t index) { return index && index <= files.count && files[index - 1].users ? &files[index - 1] : NULL; }

FontAtlas* font_atlas(FontData* font)
{
	if (font->atlas == NULL) { FontAtlas* a = (FontAtlas*)muse_alloc(sizeof(FontAtlas), MUSE_MEM_FONT); a->page = 1; font->atlas = a; }
	return (FontAtlas*)font->atlas;
}

GlyphEntry* font_measure(FontData* font, uint32_t character, int32_t size, int32_t style)
{
	if (character == 0 || !font->dynamic || size <= 0) return NULL;
	if (size > 1000) size = 1000;
	FontAtlas* a = font_atlas(font);
	bool fresh;
	GlyphEntry* e = entry_get(a, character, size, style & 3, &fresh);
	if (fresh || (e->file == 0 && a->epoch != files_epoch))
	{
		e->file = file_with(font, character, &e->glyph);
		if (e->file)
		{
			e->advance = ttf_advance(&files[e->file - 1].face, e->glyph, size) / 64.0f;
			if ((style & 1) && e->advance > 0) e->advance += size / 24.0f;
			if (font->round_advance) e->advance = round_int(e->advance);
		}
	}
	a->epoch = files_epoch;
	return e->file ? e : NULL;
}

bool font_box(GlyphEntry* e)
{
	if (e->boxed) return e->width > 0;
	e->boxed = true;
	float box[4];
	if (!entry_shape(e) || !ttf_box(&shape, box)) return false;
	e->left = (int16_t)__builtin_floorf(box[0]); e->bottom = (int16_t)__builtin_floorf(box[1]);
	e->width = (int16_t)(__builtin_ceilf(box[2]) - e->left); e->height = (int16_t)(__builtin_ceilf(box[3]) - e->bottom);
	return e->width > 0 && e->height > 0;
}

bool font_place(FontData* font, uint32_t character, int32_t size, int32_t style, GlyphEntry* out)
{
	GlyphEntry* e = font_measure(font, character, size, style);
	if (e == NULL) return false;
	FontAtlas* a = font_atlas(font);
	bool drawn = true;
	if (font_box(e) && e->page != a->page) drawn = entry_draw(font, a, e);
	if (out) *out = *e;
	return drawn;
}

const StaticGlyph* font_static(FontData* font, uint32_t character)
{
	for (uint32_t i = 0; i < font->glyphs.count; i++) if (font->glyphs[i].character == character) return &font->glyphs[i];
	return NULL;
}

bool muse_font_glyph(MuseFont* base, uint32_t character, int32_t size, int32_t style, MuseGlyph* out)
{
	FontData* font = (FontData*)base;
	GlyphEntry e;
	if (font == NULL || !font_place(font, character, size_of(font, size), style, &e)) return false;
	const MuseGlyph g = { e.x, e.y, e.width, e.height, e.left, e.bottom + e.height, e.advance, font_atlas(font)->version };
	*out = g;
	return true;
}

void muse_font_frame()
{
	for (uint32_t i = 0; i < fonts.count; i++)
	{
		FontData* f = fonts[i];
		FontAtlas* a = (FontAtlas*)f->atlas;
		if (a == NULL || a->told == a->version) continue;
		a->told = a->version;
		Il2CppObject* m = muse_managed(f);
		muse_guard("Font.InvokeTextureRebuilt_Internal", [&] { muse_call_Font_InvokeTextureRebuilt_Internal(m); });
	}
}

extern const MuseModule muse_module_font;
const MuseModule muse_module_font = { "font", font_init, NULL, NULL, font_report, font_shutdown };

// ---- Llamadas de C#
bool muse_Font_get_dynamic(Il2CppObject* self) { return font_self(self)->dynamic; }
int32_t muse_Font_get_fontSize(Il2CppObject* self) { return font_self(self)->size; }
Il2CppObject* muse_Font_get_material(Il2CppObject* self) { return muse_managed_id(font_self(self)->material); }
bool muse_Font_HasCharacter(Il2CppObject* self, int32_t c)
{
	FontData* f = font_self(self);
	uint32_t glyph;
	return c > 0 && (f->dynamic ? file_with(f, c, &glyph) != 0 : font_static(f, c) != NULL);
}
void muse_Font_RequestCharactersInTexture(Il2CppObject* self, Il2CppString* characters, int32_t size, int32_t style)
{
	FontData* f = font_self(self);
	if (characters == NULL || !f->dynamic) return;
	const Il2CppChar* s = il2cpp_string_chars(characters);
	const int32_t n = il2cpp_string_length(characters);
	FontAtlas* a = font_atlas(f);
	// Si la página se vacía a medias, los primeros ya no están: se repite una vez.
	for (int pass = 0; pass < 2; pass++)
	{
		const uint32_t page = a->page;
		for (int32_t i = 0; i < n; i++)
		{
			uint32_t c = s[i];
			if (c >= 0xD800 && c < 0xDC00 && i + 1 < n && s[i + 1] >= 0xDC00 && s[i + 1] < 0xE000) c = 0x10000 + ((c - 0xD800) << 10) + (s[++i] - 0xDC00);
			font_place(f, c, size_of(f, size), style, NULL);
		}
		if (a->page == page) break;
	}
}
bool muse_Font_GetCharacterInfo(Il2CppObject* self, Il2CppChar ch, MuseCharacterInfo* info, int32_t size, int32_t style)
{
	FontData* f = font_self(self);
	memset((void*)info, 0, sizeof(*info));
	if (!f->dynamic)
	{
		const StaticGlyph* g = font_static(f, ch);
		if (g == NULL) return false;
		info->index = ch; info->uv = g->uv; info->vert = g->vert; info->width = g->advance; info->flipped = g->flipped;
		return true;
	}
	// Como en Unity, solo responde por lo que ya se pidió con RequestCharactersInTexture o con un texto.
	const GlyphEntry* e = font_measure(f, ch, size_of(f, size), style);
	const FontAtlas* a = font_atlas(f);
	if (e == NULL || !e->boxed || (e->width > 0 && e->page != a->page)) return false;
	info->index = ch; info->size = size; info->style = style; info->width = e->advance;
	if (e->width > 0)
	{
		const float k = 1.0f / a->size;
		const MuseRect uv = { e->x * k, e->y * k, e->width * k, e->height * k };
		const MuseRect vert = { (float)e->left, (float)(e->bottom + e->height), (float)e->width, -(float)e->height };
		info->uv = uv; info->vert = vert;
	}
	return true;
}
void muse_Font_Internal_CreateFont(Il2CppObject* self_, Il2CppString* name)
{
	FontData* f = (FontData*)muse_object_new(&font_type, 0);
	construct_font(f);
	muse_object_publish(f);
	if (name) { char text[128]; muse_string_utf8(name, text, sizeof(text)); muse_object_set_name(f, text); }
	muse_managed_bind(f, self_);
	awake_font(f, MUSE_AWAKE_CREATE);
}

bool font_pages_changed()
{
	for (uint32_t i = 0; i < fonts.count; i++) if (const FontAtlas* a = (const FontAtlas*)fonts[i]->atlas) if (a->told != a->version) return true;
	return false;
}
