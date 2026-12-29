// FontEngine de TextCore, lo que usa TextMeshPro para sus atlas dinámicos. Las fórmulas de las medidas y del campo de
// distancias salen de comparar con los atlas ya hechos que traen los datos.
#include "ui.h"
#include <math.h>

namespace
{
enum { MODE_MONO = 0x2, MODE_BITMAP = 0x10, MODE_SDF = 0x20, MODE_SDFAA = 0x40 };
enum { FIT_SHORT_SIDE, FIT_LONG_SIDE, FIT_AREA, FIT_BOTTOM_LEFT, FIT_CONTACT };
enum { ENGINE_SUCCESS = 0, ENGINE_INVALID_FILE = 4, ENGINE_INVALID_SIZE = 0x17, ENGINE_INVALID_FACE = 0x23 };

MuseId font_id;
uint32_t source;
int32_t point_size;
TtfShape shape;
MuseArray<MuseGlyphPairAdjustmentRecord> pairs;

const TtfFace* face()
{
	const FontData* f = muse_ref<FontData>(font_id);
	const FontFile* file = f && f->source == source ? font_file(source) : NULL;
	return file ? &file->face : NULL;
}

bool glyph_metrics(const TtfFace* f, uint32_t glyph, MuseGlyphMarshallingStruct* out, float box[4])
{
	memset((void*)out, 0, sizeof(*out));
	if (glyph >= f->glyphs || !ttf_shape(f, glyph, point_size, &shape)) return false;
	out->index = glyph;
	out->scale = 1;
	out->metrics.m_HorizontalAdvance = ttf_advance(f, glyph, point_size) / 64.0f;
	if (ttf_box(&shape, box))
	{
		out->metrics.m_Width = box[2] - box[0]; out->metrics.m_Height = box[3] - box[1];
		out->metrics.m_HorizontalBearingX = box[0]; out->metrics.m_HorizontalBearingY = box[3];
	}
	else box[0] = box[1] = box[2] = box[3] = 0;
	return true;
}

// ---- Reparto de rectángulos: se conserva la lista de huecos máximos, que C# guarda entre llamadas.
bool inside(const MuseGlyphRect& a, const MuseGlyphRect& b) { return a.m_X >= b.m_X && a.m_Y >= b.m_Y && a.m_X + a.m_Width <= b.m_X + b.m_Width && a.m_Y + a.m_Height <= b.m_Y + b.m_Height; }
int32_t overlap(int32_t a0, int32_t a1, int32_t b0, int32_t b1) { const int32_t v = (a1 < b1 ? a1 : b1) - (a0 > b0 ? a0 : b0); return v > 0 ? v : 0; }

int32_t fit(const MuseGlyphRect& space, int32_t w, int32_t h, int mode, const MuseGlyphRect* used, int32_t used_count, int32_t* second)
{
	const int32_t dx = space.m_Width - w, dy = space.m_Height - h, low = dx < dy ? dx : dy, high = dx < dy ? dy : dx;
	switch (mode)
	{
		case FIT_LONG_SIDE: *second = low; return high;
		case FIT_AREA: *second = low; return space.m_Width * space.m_Height - w * h;
		case FIT_BOTTOM_LEFT: *second = space.m_X; return space.m_Y + h;
		case FIT_CONTACT:
		{
			int32_t touch = (space.m_X == 0 ? h : 0) + (space.m_Y == 0 ? w : 0);
			for (int32_t i = 0; i < used_count; i++)
			{
				const MuseGlyphRect& u = used[i];
				if (u.m_X == space.m_X + w || u.m_X + u.m_Width == space.m_X) touch += overlap(u.m_Y, u.m_Y + u.m_Height, space.m_Y, space.m_Y + h);
				if (u.m_Y == space.m_Y + h || u.m_Y + u.m_Height == space.m_Y) touch += overlap(u.m_X, u.m_X + u.m_Width, space.m_X, space.m_X + w);
			}
			*second = low;
			return -touch;
		}
		default: *second = high; return low;
	}
}

bool pack(int32_t w, int32_t h, int mode, MuseGlyphRect* spaces, int32_t* space_count, int32_t space_room, MuseGlyphRect* used, int32_t* used_count, int32_t used_room, MuseGlyphRect* out)
{
	int32_t best = -1, score = 0, second = 0;
	for (int32_t i = 0; i < *space_count; i++)
	{
		if (spaces[i].m_Width < w || spaces[i].m_Height < h) continue;
		int32_t b, a = fit(spaces[i], w, h, mode, used, *used_count, &b);
		if (best < 0 || a < score || (a == score && b < second)) { best = i; score = a; second = b; }
	}
	if (best < 0 || *used_count >= used_room) return false;
	const MuseGlyphRect r = { spaces[best].m_X, spaces[best].m_Y, w, h };
	static MuseArray<MuseGlyphRect> list;
	list.count = 0;
	for (int32_t i = 0; i < *space_count; i++)
	{
		const MuseGlyphRect& s = spaces[i];
		const int32_t sx = s.m_X + s.m_Width, sy = s.m_Y + s.m_Height, rx = r.m_X + w, ry = r.m_Y + h;
		if (r.m_X >= sx || rx <= s.m_X || r.m_Y >= sy || ry <= s.m_Y) { list.push(s, MUSE_MEM_FONT); continue; }
		const MuseGlyphRect parts[4] = { { s.m_X, s.m_Y, r.m_X - s.m_X, s.m_Height }, { rx, s.m_Y, sx - rx, s.m_Height },
			{ s.m_X, s.m_Y, s.m_Width, r.m_Y - s.m_Y }, { s.m_X, ry, s.m_Width, sy - ry } };
		for (int k = 0; k < 4; k++) if (parts[k].m_Width > 0 && parts[k].m_Height > 0) list.push(parts[k], MUSE_MEM_FONT);
	}
	for (uint32_t i = 0; i < list.count; i++)
		for (uint32_t k = 0; k < list.count; k++)
			if (k != i && inside(list[i], list[k])) { list.remove(i--); break; }
	// La matriz es de C#: si no caben todos los huecos, se pierden los menores.
	while ((int32_t)list.count > space_room)
	{
		uint32_t least = 0;
		for (uint32_t i = 1; i < list.count; i++) if (list[i].m_Width * list[i].m_Height < list[least].m_Width * list[least].m_Height) least = i;
		list.remove(least);
	}
	memcpy((void*)spaces, list.data, list.count * sizeof(MuseGlyphRect));
	*space_count = list.count;
	used[(*used_count)++] = r;
	*out = r;
	return true;
}

bool add_glyph(uint32_t glyph, int32_t padding, int32_t packing, Il2CppArray* spaces, int32_t* space_count, Il2CppArray* used, int32_t* used_count, int32_t mode, MuseTexture* t, MuseGlyphMarshallingStruct* out)
{
	const TtfFace* f = face();
	float box[4];
	if (f == NULL || t == NULL || spaces == NULL || used == NULL || !glyph_metrics(f, glyph, out, box)) return false;
	if (out->metrics.m_Width <= 0 || out->metrics.m_Height <= 0) return true;       // un espacio no ocupa sitio
	const bool bitmap = (mode & MODE_BITMAP) != 0, coarse = (mode & MODE_SDF) != 0;
	int32_t x = (int32_t)floorf(box[0]), y = (int32_t)floorf(box[1]), w = (int32_t)ceilf(box[2]) - x, h = (int32_t)ceilf(box[3]) - y;
	if (coarse)
	{
		// Los modos de sobremuestreo miden la caja en su rejilla fina, que empieza en el propio glifo.
		w = round_int(box[2] - box[0]); h = round_int(box[3] - box[1]);
		if (w < 1) w = 1;
		if (h < 1) h = 1;
		for (uint32_t i = 0; i < shape.count; i++) { shape.points[i].x -= box[0]; shape.points[i].y -= box[1]; }
		x = y = 0;
	}
	const int32_t extra = bitmap ? 0 : 1;
	MuseGlyphRect place;
	if (!pack(w + 2 * padding + extra, h + 2 * padding + extra, packing, muse_items<MuseGlyphRect>(spaces), space_count, il2cpp_array_length(spaces),
		muse_items<MuseGlyphRect>(used), used_count, il2cpp_array_length(used), &place)) return false;
	const MuseGlyphRect r = { place.m_X + padding + extra, place.m_Y + padding + extra, w, h };
	out->glyphRect = r;
	const int32_t border = bitmap ? 0 : padding;
	const uint32_t pw = w + 2 * border, ph = h + 2 * border;
	uint8_t* pixels = (uint8_t*)muse_alloc(pw * ph, MUSE_MEM_FONT);
	ttf_flatten(&shape);
	if (bitmap) ttf_raster(&shape, x, y, pw, ph, (mode & MODE_MONO) != 0, pixels, pw);
	else ttf_distance(&shape, x - border, y - border, pw, ph, padding + 1, pixels, pw);
	muse_texture_write(t, r.m_X - border, r.m_Y - border, pw, ph, pixels, pw);
	muse_free(pixels);
	return true;
}

// Cadena de la tabla name. Solo caracteres de una unidad.
Il2CppString* face_name(const TtfFace* f, uint32_t wanted)
{
	const uint8_t* d = f->data;
	char text[128] = "";
	const uint32_t tables = f->size > 12 ? d[4] << 8 | d[5] : 0;
	for (uint32_t i = 0; i < tables && 12 + i * 16 + 16 <= f->size; i++)
	{
		const uint8_t* e = d + 12 + i * 16;
		if (memcmp(e, "name", 4)) continue;
		const uint32_t at = mub_u32(e + 8), size = mub_u32(e + 12);
		if (at > f->size || size > f->size - at || size < 6) break;
		const uint8_t* n = d + at;
		const uint32_t count = n[2] << 8 | n[3], strings = n[4] << 8 | n[5];
		for (uint32_t k = 0; k < count && 6 + k * 12 + 12 <= size; k++)
		{
			const uint8_t* r = n + 6 + k * 12;
			const uint32_t platform = r[1], language = r[4] << 8 | r[5], id = r[6] << 8 | r[7], length = r[8] << 8 | r[9], offset = strings + (r[10] << 8 | r[11]);
			if (id != wanted || offset + length > size || !((platform == 3 && language == 0x409) || (platform == 1 && language == 0 && text[0] == 0))) continue;
			uint32_t c = 0;
			for (uint32_t b = platform == 3 ? 1 : 0; b < length && c + 1 < sizeof(text); b += platform == 3 ? 2 : 1) text[c++] = n[offset + b] & 0x7F;
			text[c] = 0;
			if (platform == 3) break;
		}
		break;
	}
	return muse_string_new(text);
}

float bearing_of(const TtfFace* f, uint32_t character)
{
	MuseGlyphMarshallingStruct g;
	float box[4];
	return glyph_metrics(f, ttf_glyph(f, character), &g, box) ? round_int(g.metrics.m_HorizontalBearingY) : 0;
}
}

int32_t muse_FontEngine_InitializeFontEngine_Internal() { return ENGINE_SUCCESS; }

int32_t muse_FontEngine_LoadFontFace_With_Size_FromFont_Internal(Il2CppObject* font, int32_t pointSize)
{
	FontData* f = muse_argument<FontData>(font);
	if (f == NULL) return ENGINE_INVALID_FACE;
	if (font_file(f->source) == NULL) return ENGINE_INVALID_FILE;
	if (pointSize < 0) return ENGINE_INVALID_SIZE;
	font_id = f->id;
	source = f->source;
	point_size = pointSize ? pointSize : f->size;
	return ENGINE_SUCCESS;
}

int32_t muse_FontEngine_GetFaceInfo_Internal(MuseFaceInfo* o)
{
	const TtfFace* f = face();
	if (f == NULL) return ENGINE_INVALID_FACE;
	const float k = point_size / (float)f->units;
	memset((void*)o, 0, sizeof(*o));
	o->m_FamilyName = face_name(f, 1);
	o->m_StyleName = face_name(f, 2);
	o->m_PointSize = point_size;
	o->m_Scale = 1;
	o->m_LineHeight = (f->ascent - f->descent + f->gap) * k;
	o->m_AscentLine = f->ascent * k;
	o->m_DescentLine = f->descent * k;
	o->m_CapLine = bearing_of(f, 'X');
	o->m_MeanLine = bearing_of(f, 'x');
	o->m_SuperscriptOffset = o->m_AscentLine; o->m_SuperscriptSize = 0.5f;
	o->m_SubscriptOffset = o->m_DescentLine; o->m_SubscriptSize = 0.5f;
	o->m_UnderlineThickness = f->underline_size * k;
	o->m_UnderlineOffset = (f->underline - f->underline_size * 0.5f) * k;
	o->m_StrikethroughOffset = o->m_MeanLine / 2.5f;
	o->m_StrikethroughThickness = o->m_UnderlineThickness;
	o->m_TabWidth = round_int(ttf_advance(f, ttf_glyph(f, ' '), point_size) / 64.0f);
	return ENGINE_SUCCESS;
}

uint32_t muse_FontEngine_GetGlyphIndex(uint32_t unicode) { const TtfFace* f = face(); return f ? ttf_glyph(f, unicode) : 0; }

bool muse_FontEngine_TryGetGlyphWithIndexValue_Internal(uint32_t glyphIndex, int32_t, MuseGlyphMarshallingStruct* glyphStruct)
{
	const TtfFace* f = face();
	float box[4];
	return f && glyph_metrics(f, glyphIndex, glyphStruct, box);
}
bool muse_FontEngine_TryGetGlyphWithUnicodeValue_Internal(uint32_t unicode, int32_t loadFlags, MuseGlyphMarshallingStruct* glyphStruct)
{
	const uint32_t glyph = muse_FontEngine_GetGlyphIndex(unicode);
	return glyph && muse_FontEngine_TryGetGlyphWithIndexValue_Internal(glyph, loadFlags, glyphStruct);
}

bool muse_FontEngine_TryAddGlyphToTexture_Internal(uint32_t glyphIndex, int32_t padding, int32_t packingMode, Il2CppArray* freeGlyphRects, int32_t* freeGlyphRectCount, Il2CppArray* usedGlyphRects, int32_t* usedGlyphRectCount, int32_t renderMode, Il2CppObject* texture, MuseGlyphMarshallingStruct* glyph)
{
	return add_glyph(glyphIndex, padding, packingMode, freeGlyphRects, freeGlyphRectCount, usedGlyphRects, usedGlyphRectCount, renderMode, muse_argument<MuseTexture>(texture), glyph);
}

bool muse_FontEngine_TryAddGlyphsToTexture_Internal(Il2CppArray* glyphIndex, int32_t padding, int32_t packingMode, Il2CppArray* freeGlyphRects, int32_t* freeGlyphRectCount, Il2CppArray* usedGlyphRects, int32_t* usedGlyphRectCount, int32_t renderMode, Il2CppObject* texture, Il2CppArray* glyphs, int32_t* glyphCount)
{
	if (glyphIndex == NULL || glyphs == NULL) return false;
	MuseTexture* t = muse_argument<MuseTexture>(texture);
	int32_t wanted = *glyphCount, done = 0;
	const int32_t room = il2cpp_array_length(glyphs);
	if (wanted > (int32_t)il2cpp_array_length(glyphIndex)) wanted = il2cpp_array_length(glyphIndex);
	bool all = true;
	for (int32_t i = 0; i < wanted && done < room; i++)
	{
		if (add_glyph(muse_items<uint32_t>(glyphIndex)[i], padding, packingMode, freeGlyphRects, freeGlyphRectCount, usedGlyphRects, usedGlyphRectCount, renderMode, t, &muse_items<MuseGlyphMarshallingStruct>(glyphs)[done])) done++;
		else all = false;
	}
	*glyphCount = done;
	return all;
}

void muse_FontEngine_ResetAtlasTexture(Il2CppObject* texture)
{
	MuseTexture* t = muse_argument<MuseTexture>(texture);
	if (t == NULL || t->width <= 0 || t->height <= 0) return;
	const uint32_t bytes = t->format == 1 ? 1 : 4;       // Alpha8 o de cuatro canales
	uint8_t* zero = (uint8_t*)muse_alloc(t->width * t->height * bytes, MUSE_MEM_FONT);
	muse_texture_write(t, 0, 0, t->width, t->height, zero, t->width * bytes);
	muse_free(zero);
}

int32_t muse_FontEngine_PopulatePairAdjustmentRecordMarshallingArray_from_GlyphIndexes(Il2CppArray* glyphIndexes, int32_t* recordCount)
{
	pairs.count = 0;
	*recordCount = 0;
	const TtfFace* f = face();
	if (f == NULL) return ENGINE_INVALID_FACE;
	if (glyphIndexes == NULL || f->kern_pairs == 0) return ENGINE_SUCCESS;
	const uint32_t n = il2cpp_array_length(glyphIndexes), *g = muse_items<uint32_t>(glyphIndexes);
	const float k = point_size / (float)f->units;
	for (uint32_t a = 0; a < n; a++) for (uint32_t b = 0; b < n; b++)
	{
		const int32_t v = ttf_kerning(f, g[a], g[b]);
		if (v == 0) continue;
		MuseGlyphPairAdjustmentRecord r;
		memset((void*)&r, 0, sizeof(r));
		r.m_FirstAdjustmentRecord.m_GlyphIndex = g[a];
		r.m_FirstAdjustmentRecord.m_GlyphValueRecord.m_XAdvance = v * k;
		r.m_SecondAdjustmentRecord.m_GlyphIndex = g[b];
		pairs.push(r, MUSE_MEM_FONT);
	}
	*recordCount = pairs.count;
	return ENGINE_SUCCESS;
}
int32_t muse_FontEngine_GetGlyphPairAdjustmentRecordsFromMarshallingArray(Il2CppArray* records)
{
	if (records == NULL) return ENGINE_SUCCESS;
	uint32_t n = il2cpp_array_length(records);
	if (n > pairs.count) n = pairs.count;
	memcpy((void*)muse_items<MuseGlyphPairAdjustmentRecord>(records), pairs.data, n * sizeof(MuseGlyphPairAdjustmentRecord));
	return ENGINE_SUCCESS;
}
