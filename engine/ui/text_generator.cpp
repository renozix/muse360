// TextGenerator: reparte un texto en líneas y da sus vértices. Trabaja en píxeles ya escalados, con el origen en el pivote.
//
// Lo que la documentación de Unity no dice y aquí se supone, comparado con los rectángulos de los datos cuando se pudo:
// - Una línea cabe si le falta menos de un píxel: en los datos hay 94 textos a los que les falta hasta 0,8 y ninguno al que le falte más.
// - Solo se parte por espacios; una palabra más ancha que la línea se parte por caracteres. El espacio del corte no cuenta.
// - Avances, línea base y principio de línea van a píxel entero.
// - Best Fit busca el tamaño mayor que cabe a lo ancho y a lo alto, también si el desborde está permitido.
#include "ui.h"
#include <stdlib.h>

namespace
{
struct Style { uint8_t style; uint16_t size; MuseColor32 color; };
enum { TAG_BOLD, TAG_ITALIC, TAG_SIZE, TAG_COLOR, TAG_MATERIAL, TAG_QUAD };
struct Tag { uint32_t start, end; uint8_t kind; bool closing, valid; Style value; };

bool same(const uint16_t* text, uint32_t length, const char* word)
{
	uint32_t i = 0;
	for (; i < length && word[i]; i++) if ((text[i] | (text[i] >= 'A' && text[i] <= 'Z' ? 32 : 0)) != (uint8_t)word[i]) return false;
	return i == length && word[i] == 0;
}

bool read_color(const uint16_t* t, uint32_t n, MuseColor32* out)
{
	static const struct { const char* name; uint32_t rgba; } named[] = {
		{ "aqua", 0x00FFFFFF }, { "black", 0x000000FF }, { "blue", 0x0000FFFF }, { "brown", 0xA52A2AFF }, { "cyan", 0x00FFFFFF }, { "darkblue", 0x0000A0FF },
		{ "fuchsia", 0xFF00FFFF }, { "green", 0x008000FF }, { "grey", 0x808080FF }, { "lightblue", 0xADD8E6FF }, { "lime", 0x00FF00FF }, { "magenta", 0xFF00FFFF },
		{ "maroon", 0x800000FF }, { "navy", 0x000080FF }, { "olive", 0x808000FF }, { "orange", 0xFFA500FF }, { "purple", 0x800080FF }, { "red", 0xFF0000FF },
		{ "silver", 0xC0C0C0FF }, { "teal", 0x008080FF }, { "white", 0xFFFFFFFF }, { "yellow", 0xFFFF00FF } };
	uint8_t* to = (uint8_t*)out;
	if (n && t[0] == '#')
	{
		uint8_t d[8];
		if (--n > 8) return false;
		for (uint32_t i = 0; i < n; i++)
		{
			const uint32_t c = t[i + 1] | 32;
			if (t[i + 1] >= '0' && t[i + 1] <= '9') d[i] = t[i + 1] - '0'; else if (c >= 'a' && c <= 'f') d[i] = c - 'a' + 10; else return false;
		}
		to[3] = 255;
		if (n == 6 || n == 8) for (uint32_t i = 0; i < n / 2; i++) to[i] = d[i * 2] << 4 | d[i * 2 + 1];
		else if (n == 3 || n == 4) for (uint32_t i = 0; i < n; i++) to[i] = d[i] * 17;
		else return false;
		return true;
	}
	for (uint32_t i = 0; i < sizeof(named) / sizeof(named[0]); i++)
		if (same(t, n, named[i].name)) { for (int k = 0; k < 4; k++) to[k] = named[i].rgba >> (24 - 8 * k); return true; }
	return false;
}

// Etiqueta que empieza en i. false si no lo es: se ve como texto.
bool read_tag(const uint16_t* t, uint32_t n, uint32_t i, Tag* tag)
{
	uint32_t e = i + 1;
	while (e < n && t[e] != '>' && t[e] != '<' && t[e] != '\n') e++;
	if (e >= n || t[e] != '>') return false;
	tag->start = i; tag->end = e + 1; tag->valid = false;
	uint32_t a = i + 1;
	tag->closing = t[a] == '/';
	if (tag->closing) a++;
	uint32_t b = a;
	while (b < e && t[b] != '=' && t[b] != ' ') b++;
	static const char* const names[] = { "b", "i", "size", "color", "material", "quad" };
	int kind = 0;
	while (kind < 6 && !same(t + a, b - a, names[kind])) kind++;
	if (kind == 6) return false;
	tag->kind = (uint8_t)kind;
	if (tag->closing) return b == e;
	if (kind <= TAG_ITALIC) return b == e;
	if (kind == TAG_QUAD) { tag->valid = true; return true; }
	if (b == e || t[b] != '=') return false;
	uint32_t v = b + 1, w = e;
	if (w - v >= 2 && (t[v] == '"' || t[v] == '\'') && t[w - 1] == t[v]) { v++; w--; }
	if (kind == TAG_COLOR) return read_color(t + v, w - v, &tag->value.color);
	uint32_t number = 0;
	if (v == w) return false;
	for (; v < w; v++) { if (t[v] < '0' || t[v] > '9' || number > 1000) return false; number = number * 10 + t[v] - '0'; }
	tag->value.size = (uint16_t)number;
	return true;
}

MuseColor32 tinted(MuseColor32 color, uint32_t alpha) { ((uint8_t*)&color)[3] = (((uint8_t*)&color)[3] * alpha + 127) / 255; return color; }

// Llena caracteres, estilo y color. Un cierre casa con la última abierta; lo que quede sin pareja es texto.
void read_characters(TextLayout* l, const uint16_t* t, uint32_t n)
{
	const TextSettings& s = l->settings;
	static MuseArray<Tag> tags;
	static MuseArray<uint32_t> open;
	tags.count = open.count = 0;
	if (s.rich) for (uint32_t i = 0; i < n; i++)
	{
		Tag tag;
		if (t[i] != '<' || !read_tag(t, n, i, &tag)) continue;
		if (tag.closing)
		{
			if (open.count == 0 || tags[open[open.count - 1]].kind != tag.kind) continue;
			tags[open[--open.count]].valid = true;
			tag.valid = true;
		}
		else if (tag.kind != TAG_QUAD) open.push(tags.count, MUSE_MEM_UI);
		tags.push(tag, MUSE_MEM_UI);
		i = tag.end - 1;
	}
	static MuseArray<Style> stack;
	stack.count = 0;
	const Style first = { (uint8_t)(s.style & 3), 0, color_bytes(s.color) };
	Style now = first;
	const uint32_t alpha = ((const uint8_t*)&now.color)[3];
	l->chars.count = 0;
	l->chars.resize(n, MUSE_MEM_UI);
	uint32_t next = 0;
	for (uint32_t i = 0; i < n; i++)
	{
		while (next < tags.count && (tags[next].start < i || !tags[next].valid)) next++;
		if (next < tags.count && tags[next].start == i)
		{
			const Tag& tag = tags[next++];
			if (tag.closing) { now = stack[--stack.count]; }
			else if (tag.kind == TAG_QUAD) muse_warn_once("TextGenerator: etiqueta quad sin dibujo", NULL);
			else
			{
				stack.push(now, MUSE_MEM_UI);
				if (tag.kind == TAG_BOLD) now.style |= 1;
				else if (tag.kind == TAG_ITALIC) now.style |= 2;
				else if (tag.kind == TAG_SIZE) now.size = tag.value.size;
				else if (tag.kind == TAG_COLOR) now.color = tinted(tag.value.color, alpha);
			}
			for (; i < tag.end; i++) { l->chars[i].flags = TEXT_SKIP; l->chars[i].character = t[i]; l->chars[i].size = now.size; l->chars[i].style = now.style; }
			i--;
			continue;
		}
		TextChar& c = l->chars[i];
		c.character = t[i];
		c.style = now.style; c.size = now.size; c.color = now.color;
		if (t[i] >= 0xD800 && t[i] < 0xDC00 && i + 1 < n && t[i + 1] >= 0xDC00 && t[i + 1] < 0xE000)
		{
			c.character = 0x10000 + ((t[i] - 0xD800) << 10) + (t[i + 1] - 0xDC00);
			TextChar& low = l->chars[++i];
			low = c; low.flags = TEXT_SKIP;
		}
		else if (t[i] == '\n') c.flags = TEXT_NEWLINE;
		else if (t[i] == ' ' || t[i] == '\t' || t[i] == 0x3000) c.flags = TEXT_SPACE;
		else if (t[i] < 32 || t[i] == 0x200B || t[i] == 0xFEFF) c.flags = TEXT_SKIP;
	}
}

struct Metrics { float ascent, descent, spacing; };
Metrics metrics_of(const FontData* f, int32_t size)
{
	const float k = font_scale(f, size);
	const Metrics m = { f->ascent * k, -f->descent * k, f->line_spacing * k };
	return m;
}

int32_t char_size(const TextLayout* l, const TextChar& c, int32_t size)
{
	if (c.size == 0) return size;
	// Con Best Fit, los tamaños de las etiquetas encogen en la misma proporción.
	const float k = l->settings.best_fit && l->settings.size > 0 ? size / (float)l->settings.size : l->settings.scale;
	const int32_t v = round_int(c.size * k);
	return v > 0 ? v : 1;
}

float advance_of(FontData* f, const TextChar& c, int32_t size)
{
	const uint32_t what = c.character == '\t' ? ' ' : c.character;
	float a = 0;
	if (f->dynamic) { if (const GlyphEntry* e = font_measure(f, what, size, c.style)) a = e->advance; }
	else if (const StaticGlyph* g = font_static(f, what)) a = g->advance;
	return c.character == '\t' ? a * 4 : a;
}

// Reparte en líneas con un tamaño dado. Devuelve la anchura y la altura que ocupa.
void break_lines(TextLayout* l, FontData* f, int32_t size, float* width, float* height)
{
	const TextSettings& s = l->settings;
	const float limit = s.horizontal_overflow == 0 && !(s.update_bounds && s.extents.x <= 0) ? s.extents.x + 0.01f : 1e30f;
	const uint32_t n = l->chars.count;
	l->size = size;
	l->lines.count = 0;
	float pen = 0, ink = 0, ink_at_break = 0;
	int32_t first = 0, after_break = -1;
	bool any = false;
	const Metrics base = metrics_of(f, size);
	*width = *height = 0;
	uint32_t i = 0;
	for (;;)
	{
		int32_t end = -1, next = 0;
		float w = 0;
		if (i >= n) { end = next = n; w = pen; }
		else
		{
			TextChar& c = l->chars[i];
			if (c.flags & TEXT_NEWLINE) { c.x = pen; c.advance = 0; end = i; next = i + 1; w = pen; }
			else if (c.flags & TEXT_SKIP) { c.x = pen; c.advance = 0; }
			else
			{
				c.advance = advance_of(f, c, char_size(l, c, size));
				if (!(c.flags & TEXT_SPACE) && any && pen + c.advance > limit)
				{
					if (after_break > first) { end = next = after_break; w = ink_at_break; }
					else { end = next = i; w = pen; }
				}
				else
				{
					c.x = pen;
					pen += c.advance;
					if (c.flags & TEXT_SPACE) { ink_at_break = ink; after_break = i + 1; } else { ink = pen; any = true; }
				}
			}
		}
		if (end < 0) { i++; continue; }
		TextLine line;
		memset((void*)&line, 0, sizeof(line));
		line.first = first; line.end = end; line.width = w;
		Metrics m = base;
		bool sized = false;
		for (int32_t k = first; k < end; k++)
		{
			const TextChar& c = l->chars[k];
			if (c.flags & TEXT_SKIP) continue;
			const Metrics g = c.size ? metrics_of(f, char_size(l, c, size)) : base;
			if (!sized || g.spacing > m.spacing) m = g;
			sized = true;
		}
		line.ascent = m.ascent;
		line.height = m.spacing * s.line_spacing;
		line.leading = line.height - (m.ascent + m.descent);
		l->lines.push(line, MUSE_MEM_UI);
		if (w > *width) *width = w;
		*height += line.height;
		if (i >= n && end == (int32_t)n) break;
		first = next;
		i = next;
		pen = ink = ink_at_break = 0;
		after_break = -1;
		any = false;
	}
	*height -= l->lines[l->lines.count - 1].leading;
}
}

void text_free(TextLayout* l) { l->chars.clear(); l->lines.clear(); }

bool text_layout(TextLayout* l, const uint16_t* text, uint32_t length, const TextSettings* settings)
{
	l->settings = *settings;
	l->lines.count = 0;
	l->shown = l->drawn = 0;
	const TextSettings& s = l->settings;
	FontData* f = muse_ref<FontData>(s.font);
	read_characters(l, text, f ? length : 0);
	const MuseRect given = { -s.pivot.x * s.extents.x, -s.pivot.y * s.extents.y, s.extents.x, s.extents.y };
	l->bounds = given;
	if (f == NULL) return false;
	int32_t size = round_int(s.size * s.scale);
	if (size < 1) size = 1;
	if (!f->dynamic) size = f->size;
	float w, h;
	if (s.best_fit && f->dynamic)
	{
		int32_t low = round_int(s.min_size * s.scale), high = round_int(s.max_size * s.scale);
		if (low < 1) low = 1;
		if (high < low) high = low;
		size = low;
		// Al pedir la anchura o la altura preferida, C# pasa 0 en el lado que quiere saber: ese no limita. Si no, saldría el cuerpo
		// menor y la disposición reservaría una caja donde luego no cabe el texto.
		const bool any_width = s.update_bounds && s.extents.x <= 0, any_height = s.update_bounds && s.extents.y <= 0;
		// low siempre se da por bueno: si ni el menor cabe, se usa igual.
		for (int32_t a = low + 1, b = high; a <= b;)
		{
			const int32_t mid = (a + b) / 2;
			break_lines(l, f, mid, &w, &h);
			if ((any_width || w <= s.extents.x + 0.01f) && (any_height || h - s.extents.y < 1)) { size = mid; a = mid + 1; } else b = mid - 1;
		}
	}
	break_lines(l, f, size, &w, &h);

	// Desborde vertical: fuera las líneas que no caben enteras.
	uint32_t keep = l->lines.count;
	if (s.vertical_overflow == 0 && !s.out_of_bounds && !s.update_bounds)
	{
		float used = 0;
		for (keep = 0; keep < l->lines.count; keep++)
		{
			used += l->lines[keep].height;
			if (used - l->lines[keep].leading - s.extents.y >= 1) break;
		}
		if (keep < l->lines.count) { h = 0; for (uint32_t i = 0; i < keep; i++) h += l->lines[i].height; if (keep) h -= l->lines[keep - 1].leading; }
	}
	l->lines.count = keep;
	l->shown = keep ? l->lines[keep - 1].end : 0;

	const int column = s.anchor % 3, row = s.anchor / 3;
	const float left = given.m_XMin, top = given.m_YMin + given.m_Height;
	float y = row == 0 ? top : row == 1 ? top - (given.m_Height - h) * 0.5f : given.m_YMin + h;
	const float block = y;
	for (uint32_t i = 0; i < keep; i++)
	{
		TextLine& n = l->lines[i];
		float x0 = 0, width = n.width;
		if (s.by_geometry)
		{
			// Alinea por lo dibujado y no por los avances.
			float a = 1e30f, b = -1e30f;
			for (int32_t k = n.first; k < n.end; k++)
			{
				const TextChar& c = l->chars[k];
				if (c.flags) continue;
				GlyphEntry* e = font_measure(f, c.character, char_size(l, c, size), c.style);
				if (e == NULL || !font_box(e)) continue;
				if (c.x + e->left < a) a = c.x + e->left;
				if (c.x + e->left + e->width > b) b = c.x + e->left + e->width;
			}
			if (a < b) { x0 = a; width = b - a; }
		}
		n.x = round_int(left + (given.m_Width - width) * (column * 0.5f)) - round_int(x0);
		n.top = y;
		n.baseline = round_int(y - n.ascent);
		y -= n.height;
		for (int32_t k = n.first; k < n.end; k++) if (l->chars[k].flags == 0) l->drawn++;
	}
	if (s.by_geometry && keep)
	{
		float high = -1e30f, low = 1e30f;
		for (uint32_t i = 0; i < keep; i++) for (int32_t k = l->lines[i].first; k < l->lines[i].end; k++)
		{
			const TextChar& c = l->chars[k];
			GlyphEntry* e = c.flags ? NULL : font_measure(f, c.character, char_size(l, c, size), c.style);
			if (e == NULL || !font_box(e)) continue;
			const float b = l->lines[i].baseline + e->bottom;
			if (b < low) low = b;
			if (b + e->height > high) high = b + e->height;
		}
		if (high > low)
		{
			const float want = row == 0 ? top : row == 1 ? top - (given.m_Height - (high - low)) * 0.5f : given.m_YMin + (high - low);
			const int32_t move = round_int(want - high);
			for (uint32_t i = 0; i < keep; i++) { l->lines[i].baseline += move; l->lines[i].top += move; }
		}
	}
	if (s.update_bounds)
	{
		const float high = __builtin_ceilf(h - 0.001f);
		const MuseRect r = { left + (given.m_Width - w) * (column * 0.5f), block - high, w, high };
		l->bounds = r;
	}
	return true;
}

uint32_t text_vertices(TextLayout* l, RUiVertex* to, uint32_t room)
{
	if (to == NULL) return l->drawn * 4;
	FontData* f = muse_ref<FontData>(l->settings.font);
	if (f == NULL) return 0;
	FontAtlas* a = f->dynamic ? font_atlas(f) : NULL;
	uint32_t n = 0;
	// Dibujar un carácter puede agrandar o vaciar la página y mover los anteriores: entonces se repite.
	for (int pass = 0; pass < 3; pass++)
	{
		const uint32_t version = a ? a->version : 0;
		n = 0;
		for (uint32_t i = 0; i < l->lines.count; i++)
		{
			const TextLine& line = l->lines[i];
			for (int32_t k = line.first; k < line.end; k++)
			{
				const TextChar& c = l->chars[k];
				if (c.flags || n + 4 > room) continue;
				float x0, y0, x1, y1;
				RVec2 uv[4];                                     // arriba izquierda, arriba derecha, abajo derecha, abajo izquierda
				memset(uv, 0, sizeof(uv));
				x0 = x1 = line.x + c.x; y0 = y1 = line.baseline;
				if (a)
				{
					GlyphEntry e;
					if (font_place(f, c.character, char_size(l, c, l->size), c.style, &e) && e.width > 0)
					{
						const float q = 1.0f / a->size;
						x0 += e.left; x1 = x0 + e.width;
						y0 += e.bottom; y1 = y0 + e.height;
						uv[0].x = uv[3].x = e.x * q; uv[1].x = uv[2].x = (e.x + e.width) * q;
						uv[2].y = uv[3].y = e.y * q; uv[0].y = uv[1].y = (e.y + e.height) * q;
					}
				}
				else if (const StaticGlyph* g = font_static(f, c.character))
				{
					x0 += g->vert.m_XMin; x1 = x0 + g->vert.m_Width;
					y1 += g->vert.m_YMin; y0 = y1 + g->vert.m_Height;
					const float u0 = g->uv.m_XMin, u1 = u0 + g->uv.m_Width, v0 = g->uv.m_YMin, v1 = v0 + g->uv.m_Height;
					uv[0].x = u0; uv[0].y = v1; uv[1].x = u1; uv[1].y = v1; uv[2].x = u1; uv[2].y = v0; uv[3].x = u0; uv[3].y = v0;
					if (g->flipped) { const RVec2 t = uv[0]; uv[0] = uv[2]; uv[2] = t; }
				}
				const float px[4] = { x0, x1, x1, x0 }, py[4] = { y1, y1, y0, y0 };
				for (int v = 0; v < 4; v++)
				{
					RUiVertex& p = to[n++];
					memset((void*)&p, 0, sizeof(p));
					p.position[0] = px[v]; p.position[1] = py[v];
					p.normal[2] = -1;
					p.tangent[0] = 1; p.tangent[3] = -1;
					memcpy((void*)&p.color, (const void*)&c.color, 4);
					p.uv0 = uv[v];
				}
			}
		}
		if (a == NULL || a->version == version) break;
	}
	l->version = a ? a->version : 0;
	return n;
}

void* list_resize(Il2CppObject* list, uint32_t count, uint32_t element)
{
	if (list == NULL) muse_throw_null("list");
	Il2CppArray* items = muse_get<muse_fields::List_1__items>(list);
	if (items == NULL || il2cpp_array_length(items) < count)
	{
		Il2CppClass* klass = il2cpp_object_get_class((Il2CppObject*)items);
		uint32_t room = il2cpp_array_length(items) * 2;
		if (room < count) room = count;
		items = (Il2CppArray*)il2cpp_array_new_specific(klass, room);
		muse_set_ref<muse_fields::List_1__items>(list, items);
	}
	if ((uint32_t)il2cpp_array_element_size(il2cpp_object_get_class((Il2CppObject*)items)) != element) muse_throw_argument("list");
	muse_set<muse_fields::List_1__size>(list, count);
	muse_ref<muse_fields::List_1__version>(list)++;
	return muse_items<uint8_t>(items);
}

// ---- Llamadas de C#
namespace
{
TextLayout* layout_of(Il2CppObject* self)
{
	if (self == NULL) muse_throw_null(NULL);
	TextLayout* l = (TextLayout*)muse_get<muse_fields::TextGenerator_m_Ptr>(self);
	if (l == NULL) muse_throw_null("TextGenerator");
	return l;
}
void free_layout(void* memory) { text_free((TextLayout*)memory); muse_free(memory); }
struct CharacterCursor { MuseVector2 position; float width; };               // UICharInfo
struct LineRecord { int32_t first, height; float top, leading; };            // UILineInfo
}

intptr_t muse_TextGenerator_Internal_Create() { return (intptr_t)muse_alloc(sizeof(TextLayout), MUSE_MEM_UI); }
void muse_TextGenerator_Internal_Destroy(intptr_t ptr) { if (ptr) muse_defer(free_layout, (void*)ptr); }
int32_t muse_TextGenerator_get_characterCount(Il2CppObject* self) { return layout_of(self)->shown + 1; }
int32_t muse_TextGenerator_get_lineCount(Il2CppObject* self) { return layout_of(self)->lines.count; }
void muse_TextGenerator_get_rectExtents_Injected(Il2CppObject* self, MuseRect* ret) { *ret = layout_of(self)->bounds; }

bool muse_TextGenerator_Populate_Internal_Injected(Il2CppObject* self, Il2CppString* str, Il2CppObject* font, MuseColor* color, int32_t fontSize, float scaleFactor, float lineSpacing, int32_t style, bool richText, bool resizeTextForBestFit, int32_t resizeTextMinSize, int32_t resizeTextMaxSize, int32_t verticalOverFlow, int32_t horizontalOverflow, bool updateBounds, int32_t anchor, float extentsX, float extentsY, float pivotX, float pivotY, bool generateOutOfBounds, bool alignByGeometry, uint32_t* error)
{
	TextLayout* l = layout_of(self);
	FontData* f = muse_argument<FontData>(font);
	TextSettings s;
	memset((void*)&s, 0, sizeof(s));
	s.font = muse_id(f);
	s.color = *color;
	s.size = fontSize; s.scale = scaleFactor; s.line_spacing = lineSpacing; s.style = style; s.rich = richText;
	s.best_fit = resizeTextForBestFit; s.min_size = resizeTextMinSize; s.max_size = resizeTextMaxSize;
	s.vertical_overflow = verticalOverFlow; s.horizontal_overflow = horizontalOverflow; s.update_bounds = updateBounds;
	s.anchor = anchor < 0 || anchor > 8 ? 0 : anchor;
	s.extents.x = extentsX * scaleFactor; s.extents.y = extentsY * scaleFactor; s.pivot.x = pivotX; s.pivot.y = pivotY;
	s.out_of_bounds = generateOutOfBounds; s.by_geometry = alignByGeometry;
	// TextGenerationError: 1 tamaño y 2 estilo en una fuente fija, 4 sin fuente.
	*error = f == NULL ? 4 : f->dynamic ? 0 : (fontSize != 0 ? 1 : 0) | (style != 0 ? 2 : 0);
	return text_layout(l, str ? (const uint16_t*)il2cpp_string_chars(str) : NULL, str ? il2cpp_string_length(str) : 0, &s) && *error == 0;
}

void muse_TextGenerator_GetVerticesInternal(Il2CppObject* self, Il2CppObject* vertices)
{
	TextLayout* l = layout_of(self);
	const uint32_t n = text_vertices(l, NULL, 0);
	RUiVertex* to = (RUiVertex*)list_resize(vertices, n, sizeof(RUiVertex));
	text_vertices(l, to, n);
}

void muse_TextGenerator_GetCharactersInternal(Il2CppObject* self, Il2CppObject* characters)
{
	TextLayout* l = layout_of(self);
	CharacterCursor* to = (CharacterCursor*)list_resize(characters, l->shown + 1, sizeof(CharacterCursor));
	memset((void*)to, 0, (l->shown + 1) * sizeof(CharacterCursor));
	uint32_t at = 0;
	for (uint32_t i = 0; i < l->lines.count; i++)
	{
		const TextLine& n = l->lines[i];
		const uint32_t stop = i + 1 < l->lines.count ? l->lines[i + 1].first : l->shown;
		for (; at < stop; at++) { to[at].position.x = n.x + l->chars[at].x; to[at].position.y = n.top; to[at].width = l->chars[at].advance; }
		if (i + 1 == l->lines.count)
		{
			// El último es el cursor detrás del texto.
			to[at].position.x = n.x + (n.end > n.first ? l->chars[n.end - 1].x + l->chars[n.end - 1].advance : 0);
			to[at].position.y = n.top;
		}
	}
}

void muse_TextGenerator_GetLinesInternal(Il2CppObject* self, Il2CppObject* lines)
{
	TextLayout* l = layout_of(self);
	LineRecord* to = (LineRecord*)list_resize(lines, l->lines.count, sizeof(LineRecord));
	for (uint32_t i = 0; i < l->lines.count; i++)
	{
		const TextLine& n = l->lines[i];
		const LineRecord r = { n.first, round_int(n.height), n.top, n.leading };
		to[i] = r;
	}
}
