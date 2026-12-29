// Privado de interfaz: datos que las clases guardan además de lo que declara muse_ui.h.
#pragma once
#include "muse_ui.h"
#include "muse_value.h"
#include "muse_icalls.gen.h"
#include "ttf.h"

inline int32_t round_int(float v) { return (int32_t)__builtin_floorf(v + 0.5f); }
inline MuseColor32 color_bytes(const MuseColor& c)
{
	MuseColor32 b;
	const float v[4] = { c.r, c.g, c.b, c.a };
	uint8_t* to = (uint8_t*)&b;
	for (int i = 0; i < 4; i++) to[i] = v[i] <= 0 ? 0 : v[i] >= 1 ? 255 : (uint8_t)(v[i] * 255.0f + 0.5f);
	return b;
}

// Archivo de contornos en memoria. Varias fuentes traen los mismos bytes: se guarda una copia.
struct FontPages;
struct FontFile { uint8_t* data; FontPages* pages; uint32_t size, users; uint64_t hash; TtfFace face; };       // data o pages
struct StaticGlyph { uint32_t character; MuseRect uv, vert; float advance; bool flipped; };
struct GlyphEntry
{
	uint32_t character;                              // 0: libre
	uint16_t size; uint8_t style;
	bool boxed;                                      // caja ya calculada
	uint32_t file, glyph;                            // file: índice + 1 en la tabla de archivos; 0 si nadie lo tiene
	uint32_t page;                                   // vale si es el de la página
	float advance;
	int16_t x, y, width, height, left, bottom;
};
struct FontAtlas
{
	struct Shelf { int32_t y, height, x; };
	int32_t size;                                    // lado de la textura; 0 si no se ha hecho
	uint32_t page, version, told;                    // page cambia al vaciarla, version también al agrandarla
	int32_t top;
	MuseArray<Shelf> shelves;
	GlyphEntry* table; uint32_t room, count, epoch;
};
struct FontData : MuseFont
{
	float point_size, line_spacing, ascent, descent; // descent negativo, como en los datos
	uint32_t source;                                 // índice + 1 en la tabla de archivos
	MuseArray<StaticGlyph> glyphs;
	MuseArray<char*> names;
	int32_t rendering_mode, default_style;
	bool round_advance;
};

FontFile* font_file(uint32_t index);                 // índice + 1
FontAtlas* font_atlas(FontData* font);
// Métrica sin dibujar. NULL si ninguna fuente tiene el carácter. El puntero vale hasta la siguiente petición.
GlyphEntry* font_measure(FontData* font, uint32_t character, int32_t size, int32_t style);
bool font_box(GlyphEntry* entry);                    // calcula width, height, left y bottom
bool font_place(FontData* font, uint32_t character, int32_t size, int32_t style, GlyphEntry* out);   // y además lo dibuja en la página
const StaticGlyph* font_static(FontData* font, uint32_t character);
inline float font_scale(const FontData* font, int32_t size) { return font->dynamic && font->point_size > 0 ? size / font->point_size : 1.0f; }

// List<T> de C# con count elementos copiados. La clase de la matriz sale de la que ya tiene.
void* list_resize(Il2CppObject* list, uint32_t count, uint32_t element);

// Texto ya colocado, sin objetos gestionados: lo usan TextGenerator y GUIStyle.
struct TextSettings
{
	MuseId font;
	MuseColor color;
	int32_t size, style, min_size, max_size, vertical_overflow, horizontal_overflow, anchor;
	float scale, line_spacing;
	MuseVector2 extents, pivot;
	bool rich, best_fit, update_bounds, out_of_bounds, by_geometry;
};
struct TextChar
{
	uint32_t character;
	float x, advance;
	uint16_t size; uint8_t style, flags;
	MuseColor32 color;
};
enum { TEXT_SKIP = 1, TEXT_SPACE = 2, TEXT_NEWLINE = 4 };
struct TextLine { int32_t first, end; float x, top, baseline, width, height, leading, ascent; };
struct TextLayout
{
	TextSettings settings;
	MuseArray<TextChar> chars;                       // uno por unidad de UTF-16
	MuseArray<TextLine> lines;
	uint32_t shown, drawn;                           // caracteres dentro de las líneas visibles; los que tienen dibujo
	int32_t size;                                    // tamaño usado, ya escalado
	MuseRect bounds;
	uint32_t version;                                // de la página con la que salieron las coordenadas
};
bool text_layout(TextLayout* layout, const uint16_t* text, uint32_t length, const TextSettings* settings);
uint32_t text_vertices(TextLayout* layout, RUiVertex* to, uint32_t room);        // cuatro por carácter visible; con to NULL, cuántos
void text_free(TextLayout* layout);

// ---- Lienzos
struct CanvasData : MuseCanvas
{
	bool override_pixel_perfect, pixel_perfect, receives_events;
	int32_t mode, sorting_layer_id;                  // el modo propio; state.mode lleva el de la raíz
	MuseVector2 screen;                              // tamaño de la superficie en la que se dibuja
	float own_scale, placed_scale;                   // la pedida y la última aplicada
	int32_t order;                                   // Canvas.renderOrder
	bool sent;
	RCanvasState sent_state;
};
struct ItemData : MuseCanvasRenderer
{
	uint32_t version;                                // de la transformación enviada
	bool has_pop, mesh_dirty, state_dirty, material_dirty, placed;
	RCanvas sent_canvas; int32_t sent_depth;
	MuseArray<RMaterial> sent_materials;
	RMaterial sent_pop; RTexture sent_texture, sent_alpha;
	uint32_t sent_epoch;                             // resource_epoch con el que se miraron los manejadores; 0: hay que mirarlos
	MuseId sent_texture_id, sent_alpha_id;
};
void canvas_types();
void canvas_renderer_types();
void canvas_group_types();
void gui_types();
void gui_submit();                                    // lo que dibujaron los GUIStyle desde el envío anterior
extern bool canvas_order_dirty;                      // hay que rehacer raíces, listas y profundidades
CanvasData* canvas_of(MuseTransform* transform, bool only_active);       // el más cercano hacia arriba, él incluido
CanvasData* canvas_root(CanvasData* canvas);
void item_submit(ItemData* item, RCanvas canvas);
void item_hide(ItemData* item);                      // lo quita del dibujo si ya no está en ningún lienzo
bool font_pages_changed();
