// Canvas, CanvasRenderer, CanvasGroup, fuentes y TextGenerator. Dueño: interfaz. El C# de uGUI y TextMeshPro corre tal cual.
#pragma once
#include "muse_render.h"

struct MuseCanvasRenderer;
struct MuseCanvas : MuseBehaviour
{
	RCanvas handle;
	RCanvasState state;
	MuseId camera, root;                             // root: el lienzo raíz, puede ser él mismo
	int32_t sorting_layer, sorting_order, target_display;
	float reference_pixels, sorting_normalized;
	bool pixel_perfect_inherited, order_dirty;
	MuseArray<MuseCanvasRenderer*> items;            // en orden de dibujo; se rehace si cambia la jerarquía
};

struct MuseCanvasRenderer : MuseComponent
{
	RCanvasItem handle;
	MuseId canvas;
	RUiVertex* vertices; uint16_t* indices;          // copia propia, ya en el formato de la consola
	uint32_t vertex_count, index_count, vertex_room, index_room;
	MuseArray<MuseId> materials, pop_materials;
	MuseId texture, alpha_texture;
	MuseColor color;
	float alpha, inherited_alpha;
	MuseRect clip; MuseVector2 clip_softness;
	MuseBounds bounds;
	int32_t depth, relative_depth;
	bool has_clip, cull, cull_transparent, dirty, moved;
};

struct MuseCanvasGroup : MuseBehaviour { float alpha; bool interactable, blocks_raycasts, ignore_parent; };

// MUSE_PHASE_CANVAS: ajusta los lienzos raíz a la pantalla, avisa con Canvas.SendWillRenderCanvases (dos veces si la primera
// cambió rectángulos) y recalcula profundidades.
void muse_canvas_update();
void muse_canvas_submit();                           // MUSE_PHASE_RENDER, antes de render_frame: manda lo que cambió
void muse_canvas_hierarchy_changed(MuseTransform* transform);            // la llama el dueño de la jerarquía al cambiar el padre
// La geometría de un VertexHelper directa al elemento. Listas: posición, color, uv0 a uv3, normal y tangente. false: no se tocó nada y hay que
// usar la malla de siempre.
bool muse_canvas_renderer_set_lists(Il2CppObject* renderer, Il2CppObject* const lists[8], Il2CppObject* indices);
bool muse_rect_contains(MuseRectTransform* rect, const MuseVector2* screen, MuseCamera* camera, MuseVector2* local);

// ---- Fuentes
struct MuseGlyph { int32_t x, y, width, height, bearing_x, bearing_y; float advance; uint32_t page_version; };
struct MuseFont : MuseObject
{
	int32_t size, line_spacing_64, ascent_64;
	bool dynamic;
	MuseId texture, material;
	uint8_t* file; uint32_t file_size;               // tablas de contornos
	void* pages;                                     // privado: el archivo leído por tramos, hasta que despierta
	MuseArray<MuseId> fallbacks;
	void* atlas;                                     // privado
};
// Pide un carácter al tamaño y estilo dados; lo dibuja en la página si no está. false si no lo tiene ninguna fuente de la cadena.
bool muse_font_glyph(MuseFont* font, uint32_t character, int32_t size, int32_t style, MuseGlyph* out);
void muse_font_frame();                              // si una página se rehízo, avisa con Font.InvokeTextureRebuilt_Internal
