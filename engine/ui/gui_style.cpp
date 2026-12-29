// GUIStyle: estado, medidas y dibujo. Lo que se dibuja se junta en una capa propia por encima de los demás lienzos y sale en
// el siguiente envío, porque OnGUI corre después de dibujar. No aplica GUI.color, GUI.matrix ni los recortes de GUIClip: son de
// la interfaz inmediata, que no está escrita.
#include "ui.h"

namespace
{
struct StyleState { MuseId background; MuseColor color; };
struct Style
{
	StyleState states[8];                                // normal, hover, active, focused y las mismas con on
	MuseRectOffset offsets[4];                           // border, margin, padding, overflow
	char* name;
	MuseId font;
	int32_t size, style, alignment, clipping, image_position;
	bool wrap, rich, stretch_width, stretch_height;
	MuseVector2 content, clip;
	float fixed_width, fixed_height;
	uint32_t index;                                      // en la lista
};
enum { BORDER, MARGIN, PADDING, OVERFLOW_SIDES };
enum { IMAGE_LEFT, IMAGE_ABOVE, IMAGE_ONLY, TEXT_ONLY };
MuseArray<Style*> styles;
MuseId default_font;

Style* style_new()
{
	Style* s = (Style*)muse_alloc(sizeof(Style), MUSE_MEM_UI);
	for (int i = 0; i < 8; i++) s->states[i].color.a = 1;
	s->rich = s->stretch_width = true;
	s->index = styles.count;
	styles.push(s, MUSE_MEM_UI);
	return s;
}
void style_free(void* memory)
{
	Style* s = (Style*)memory;
	styles[s->index] = styles[styles.count - 1];
	styles[s->index]->index = s->index;
	styles.count--;
	muse_free(s->name);
	muse_free(s);
}
Style* style_of(Il2CppObject* self)
{
	if (self == NULL) muse_throw_null(NULL);
	Style* s = (Style*)muse_get<muse_fields::GUIStyle_m_Ptr>(self);
	if (s == NULL) muse_throw_null("GUIStyle");
	return s;
}
StyleState* state_of(Il2CppObject* self)
{
	if (self == NULL) muse_throw_null(NULL);
	StyleState* s = (StyleState*)muse_get<muse_fields::GUIStyleState_m_Ptr>(self);
	if (s == NULL) muse_throw_null("GUIStyleState");
	return s;
}
// La limpieza de recursos no ve los estilos: son de C# y guardan identificadores.
void visit_styles(MuseVisitor* v)
{
	muse_visit(v, default_font);
	for (uint32_t i = 0; i < styles.count; i++)
	{
		muse_visit(v, styles[i]->font);
		for (int k = 0; k < 8; k++) muse_visit(v, styles[i]->states[k].background);
	}
}

struct Content { const uint16_t* text; uint32_t length; MuseTexture* image; };
Content content_of(Il2CppObject* content)
{
	if (content == NULL) muse_throw_null("content");
	Il2CppString* t = muse_get<muse_fields::GUIContent_m_Text>(content);
	const Content c = { t ? (const uint16_t*)il2cpp_string_chars(t) : NULL, t ? (uint32_t)il2cpp_string_length(t) : 0, muse_argument<MuseTexture>(muse_get<muse_fields::GUIContent_m_Image>(content)) };
	return c;
}
FontData* font_of(const Style* s)
{
	if (FontData* f = muse_ref<FontData>(s->font)) return f;
	return muse_ref<FontData>(default_font);
}

TextLayout text;                                         // se reutiliza: nada de aquí vuelve a entrar mientras se usa
bool lay_out(const Style* s, const Content& c, float width, float height, bool wrap, const MuseColor& color)
{
	const FontData* f = font_of(s);
	if (f == NULL) return false;
	TextSettings t;
	memset((void*)&t, 0, sizeof(t));
	t.font = f->id; t.color = color;
	t.size = s->size ? s->size : f->size; t.scale = 1; t.line_spacing = 1; t.style = s->style; t.rich = s->rich;
	t.horizontal_overflow = wrap ? 0 : 1; t.vertical_overflow = 1; t.anchor = s->alignment;
	t.extents.x = width; t.extents.y = height;
	t.out_of_bounds = true;
	return text_layout(&text, c.text, c.length, &t);
}
MuseVector2 text_size(const Style* s, const Content& c, float width, bool wrap)
{
	MuseVector2 r = { 0, 0 };
	const MuseColor white = { 1, 1, 1, 1 };
	if (!lay_out(s, c, width, 0, wrap, white)) return r;
	for (uint32_t i = 0; i < text.lines.count; i++) { if (text.lines[i].width > r.x) r.x = text.lines[i].width; r.y += text.lines[i].height; }
	r.y = __builtin_ceilf(r.y - text.lines[text.lines.count - 1].leading - 0.001f);
	return r;
}
MuseVector2 content_size(const Style* s, const Content& c, float width, bool wrap)
{
	const bool image = c.image && s->image_position != TEXT_ONLY, words = s->image_position != IMAGE_ONLY && (c.length || !image);
	MuseVector2 r = { 0, 0 };
	if (words) r = text_size(s, c, image && s->image_position == IMAGE_LEFT ? width - c.image->width : width, wrap);
	if (image && s->image_position == IMAGE_ABOVE) { if (c.image->width > r.x) r.x = c.image->width; r.y += c.image->height; }
	else if (image) { r.x += c.image->width; if (c.image->height > r.y) r.y = c.image->height; }
	const MuseRectOffset& p = s->offsets[PADDING];
	r.x += p.left + p.right; r.y += p.top + p.bottom;
	return r;
}
MuseRect inner(const Style* s, const MuseRect& r)
{
	const MuseRectOffset& p = s->offsets[PADDING];
	const MuseRect i = { r.m_XMin + p.left + s->content.x, r.m_YMin + p.top + s->content.y, r.m_Width - p.left - p.right, r.m_Height - p.top - p.bottom };
	return i;
}

// ---- Capa de dibujo
struct Draw { MuseId texture; uint32_t vertex, vertices, index, indices; };
MuseArray<RUiVertex> vertices;
MuseArray<uint16_t> indices;
MuseArray<Draw> draws;
MuseArray<RCanvasItem> pool;
RCanvas layer;
uint32_t shown;

Draw* draw_begin(MuseId texture)
{
	if (draws.count && draws[draws.count - 1].texture == texture && draws[draws.count - 1].vertices < 60000) return &draws[draws.count - 1];
	const Draw d = { texture, vertices.count, 0, indices.count, 0 };
	return draws.push(d, MUSE_MEM_UI);
}
// Las coordenadas de la interfaz inmediata bajan desde la esquina superior izquierda.
void quad(Draw* d, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, const MuseColor32& color)
{
	const float height = muse_settings.height > 0 ? muse_settings.height : 720;
	const uint16_t at = (uint16_t)d->vertices;
	const uint16_t order[6] = { 0, 1, 2, 2, 3, 0 };
	for (int i = 0; i < 4; i++)
	{
		RUiVertex v;
		memset((void*)&v, 0, sizeof(v));
		const bool right = i == 1 || i == 2, low = i >= 2;
		v.position[0] = right ? x1 : x0; v.position[1] = height - (low ? y1 : y0);
		v.uv0.x = right ? u1 : u0; v.uv0.y = low ? v0 : v1;
		v.normal[2] = -1;
		memcpy((void*)&v.color, (const void*)&color, 4);
		vertices.push(v, MUSE_MEM_UI);
	}
	for (int i = 0; i < 6; i++) indices.push(at + order[i], MUSE_MEM_UI);
	d->vertices += 4; d->indices += 6;
}

void draw_background(const Style* s, const MuseRect& r, MuseTexture* t)
{
	const MuseRectOffset& o = s->offsets[OVERFLOW_SIDES];
	const MuseRectOffset& b = s->offsets[BORDER];
	const float x0 = r.m_XMin - o.left, y0 = r.m_YMin - o.top, x1 = r.m_XMin + r.m_Width + o.right, y1 = r.m_YMin + r.m_Height + o.bottom;
	const float xs[4] = { x0, x0 + b.left, x1 - b.right, x1 }, ys[4] = { y0, y0 + b.top, y1 - b.bottom, y1 };
	const float us[4] = { 0, b.left / (float)t->width, 1 - b.right / (float)t->width, 1 }, vs[4] = { 1, 1 - b.top / (float)t->height, b.bottom / (float)t->height, 0 };
	Draw* d = draw_begin(t->id);
	MuseColor32 white;
	memset((void*)&white, 255, sizeof(white));
	for (int i = 0; i < 3; i++) for (int k = 0; k < 3; k++) if (xs[k + 1] > xs[k] && ys[i + 1] > ys[i]) quad(d, xs[k], ys[i], xs[k + 1], ys[i + 1], us[k], vs[i + 1], us[k + 1], vs[i], white);
}

void draw_style(const Style* s, const MuseRect& r, const Content& c, bool hover, bool active, bool on, bool focused)
{
	// El primer estado que tenga fondo manda; el color es el del estado pedido.
	int wanted = active ? 2 : focused ? 3 : hover ? 1 : 0, chosen = on ? wanted + 4 : wanted;
	const int tries[4] = { chosen, on ? 4 : wanted, wanted, 0 };
	MuseTexture* back = NULL;
	for (int i = 0; i < 4 && back == NULL; i++) { back = muse_ref<MuseTexture>(s->states[tries[i]].background); if (back) chosen = tries[i]; }
	if (back && back->width > 0 && back->height > 0) draw_background(s, r, back);
	MuseRect in = inner(s, r);
	if (c.image && s->image_position != TEXT_ONLY && c.image->width > 0 && c.image->height > 0)
	{
		// La imagen encoge para caber y conserva la proporción.
		float k = 1;
		if (c.image->width * k > in.m_Width) k = in.m_Width / c.image->width;
		if (c.image->height * k > in.m_Height) k = in.m_Height / c.image->height;
		const float w = c.image->width * k, h = c.image->height * k;
		const bool alone = s->image_position == IMAGE_ONLY || c.length == 0;
		const float x = in.m_XMin + (alone ? (in.m_Width - w) * (s->alignment % 3) * 0.5f : 0), y = in.m_YMin + (s->image_position == IMAGE_ABOVE && !alone ? 0 : (in.m_Height - h) * (s->alignment / 3) * 0.5f);
		MuseColor32 white;
		memset((void*)&white, 255, sizeof(white));
		if (w > 0 && h > 0) quad(draw_begin(c.image->id), x, y, x + w, y + h, 0, 0, 1, 1, white);
		if (s->image_position == IMAGE_ABOVE) { in.m_YMin += h; in.m_Height -= h; } else { in.m_XMin += w; in.m_Width -= w; }
	}
	if (c.length == 0 || s->image_position == IMAGE_ONLY || !lay_out(s, c, in.m_Width, in.m_Height, s->wrap, s->states[chosen].color)) return;
	const uint32_t n = text_vertices(&text, NULL, 0);
	static MuseArray<RUiVertex> glyphs;
	glyphs.count = 0;
	glyphs.resize(n, MUSE_MEM_UI);
	text_vertices(&text, glyphs.data, n);
	const FontData* f = font_of(s);
	const bool clip = s->clipping == 1;
	for (uint32_t i = 0; i + 4 <= n; i += 4)
	{
		const RUiVertex& a = glyphs[i], &b = glyphs[i + 2];
		if (a.position[0] == b.position[0]) continue;
		float x0 = in.m_XMin + a.position[0], x1 = in.m_XMin + b.position[0], y0 = in.m_YMin + in.m_Height - a.position[1], y1 = in.m_YMin + in.m_Height - b.position[1];
		float u0 = a.uv0.x, u1 = b.uv0.x, v0 = b.uv0.y, v1 = a.uv0.y;
		if (clip)
		{
			const float w = x1 - x0, h = y1 - y0, du = (u1 - u0) / w, dv = (v1 - v0) / h, right = in.m_XMin + in.m_Width, low = in.m_YMin + in.m_Height;
			if (x0 >= right || x1 <= in.m_XMin || y0 >= low || y1 <= in.m_YMin) continue;
			if (x0 < in.m_XMin) { u0 += (in.m_XMin - x0) * du; x0 = in.m_XMin; }
			if (x1 > right) { u1 -= (x1 - right) * du; x1 = right; }
			if (y0 < in.m_YMin) { v1 -= (in.m_YMin - y0) * dv; y0 = in.m_YMin; }
			if (y1 > low) { v0 += (y1 - low) * dv; y1 = low; }
		}
		MuseColor32 color;
		memcpy((void*)&color, (const void*)&a.color, 4);
		quad(draw_begin(f->texture), x0, y0, x1, y1, u0, v0, u1, v1, color);
	}
}

// Posición del cursor de un carácter dentro del rectángulo, con la y hacia abajo.
MuseVector2 cursor_at(const Style* s, const MuseRect& r, const Content& c, int32_t index)
{
	const MuseRect in = inner(s, r);
	MuseVector2 p = { in.m_XMin, in.m_YMin };
	const MuseColor white = { 1, 1, 1, 1 };
	if (!lay_out(s, c, in.m_Width, in.m_Height, s->wrap, white)) return p;
	if (index < 0) index = 0;
	if (index > (int32_t)c.length) index = c.length;
	uint32_t i = text.lines.count - 1;
	while (i > 0 && text.lines[i].first > index) i--;
	const TextLine& n = text.lines[i];
	float x = n.x;
	if (index < n.end) x += text.chars[index].x; else if (n.end > n.first) x += text.chars[n.end - 1].x + text.chars[n.end - 1].advance;
	p.x += x; p.y += in.m_Height - n.top;
	return p;
}
float line_height(const Style* s)
{
	const FontData* f = font_of(s);
	return f ? round_int(f->line_spacing * font_scale(f, s->size ? s->size : f->size)) : 0;
}
void draw_solid(float x0, float y0, float x1, float y1, const MuseColor& color)
{
	if (MuseTexture* white = muse_texture_builtin(0)) quad(draw_begin(white->id), x0, y0, x1, y1, 0.5f, 0.5f, 0.5f, 0.5f, color_bytes(color));
}
void read_state(StyleState* s, MuseReader* r) { s->background = muse_read_reference(r); muse_read_floats(r, &s->color.r, 4); }
}

void gui_types() { muse_unload_add_roots(visit_styles); }

void gui_submit()
{
	if (draws.count == 0 && shown == 0) return;
	if (layer == 0)
	{
		if ((layer = render_canvas_create()) == 0) return;
		RCanvasState s;
		memset((void*)&s, 0, sizeof(s));
		s.enabled = 1; s.mode = RCANVAS_OVERLAY; s.order = 32767; s.layer_value = 0x3FFF; s.scale_factor = 1;
		for (int i = 0; i < 4; i++) s.local_to_world.m[i * 5] = 1;
		render_canvas_set(layer, &s);
	}
	RMatrix identity;
	memset((void*)&identity, 0, sizeof(identity));
	for (int i = 0; i < 4; i++) identity.m[i * 5] = 1;
	MuseMaterial* material = muse_material_builtin(1);
	const RMaterial handle = material ? muse_material_handle(material->id) : 0;
	const float white[4] = { 1, 1, 1, 1 };
	for (uint32_t i = 0; i < draws.count; i++)
	{
		if (i == pool.count) { const RCanvasItem item = render_canvas_item_create(NULL); if (item == 0) break; pool.push(item, MUSE_MEM_UI); }
		const Draw& d = draws[i];
		render_canvas_item_place(pool[i], layer, i, &identity);
		render_canvas_item_mesh(pool[i], vertices.data + d.vertex, d.vertices, indices.data + d.index, d.indices);
		render_canvas_item_materials(pool[i], &handle, 1);
		render_canvas_item_textures(pool[i], muse_texture_handle(d.texture), 0);
		render_canvas_item_color(pool[i], white, 1);
	}
	for (uint32_t i = draws.count; i < shown && i < pool.count; i++) render_canvas_item_clear(pool[i]);
	shown = draws.count;
	draws.count = vertices.count = indices.count = 0;
}

bool muse_gui_style_read(Il2CppObject* style, MuseReader* r)
{
	Style* s = style_of(style);
	muse_free(s->name);
	s->name = muse_read_string(r, MUSE_MEM_UI);
	for (int i = 0; i < 8; i++) read_state(&s->states[i], r);
	for (int i = 0; i < 4; i++)
	{
		MuseRectOffset& o = s->offsets[i];
		o.left = muse_read_i32(r); o.right = muse_read_i32(r); o.top = muse_read_i32(r); o.bottom = muse_read_i32(r);
	}
	s->font = muse_read_reference(r);
	s->size = muse_read_i32(r); s->style = muse_read_i32(r); s->alignment = muse_read_i32(r);
	s->wrap = muse_read_bool(r); s->rich = muse_read_bool(r); muse_read_align(r);
	s->clipping = muse_read_i32(r); s->image_position = muse_read_i32(r);
	muse_read_floats(r, &s->content.x, 2);
	s->fixed_width = muse_read_f32(r); s->fixed_height = muse_read_f32(r);
	s->stretch_width = muse_read_bool(r); s->stretch_height = muse_read_bool(r); muse_read_align(r);
	if (s->alignment < 0 || s->alignment > 8) s->alignment = 0;
	return !r->failed;
}

// ---- GUIStyleState
intptr_t muse_GUIStyleState_Init() { StyleState* s = (StyleState*)muse_alloc(sizeof(StyleState), MUSE_MEM_UI); s->color.a = 1; return (intptr_t)s; }
void muse_GUIStyleState_Cleanup(Il2CppObject* self)
{
	// Los que salen de un estilo apuntan dentro de él y C# no los limpia. Puede llegar del hilo de los finalizadores.
	const intptr_t p = muse_get<muse_fields::GUIStyleState_m_Ptr>(self);
	muse_set<muse_fields::GUIStyleState_m_Ptr>(self, 0);
	if (p) muse_defer(muse_free, (void*)p);
}
void muse_GUIStyleState_get_textColor_Injected(Il2CppObject* self, MuseColor* ret) { *ret = state_of(self)->color; }
void muse_GUIStyleState_set_textColor_Injected(Il2CppObject* self, MuseColor* value) { state_of(self)->color = *value; }
void muse_GUIStyleState_set_background(Il2CppObject* self, Il2CppObject* value) { state_of(self)->background = muse_id(muse_argument<MuseObject>(value)); }

// ---- GUIStyle: estado
intptr_t muse_GUIStyle_Internal_Create(Il2CppObject*) { return (intptr_t)style_new(); }
intptr_t muse_GUIStyle_Internal_Copy(Il2CppObject*, Il2CppObject* other)
{
	const Style* from = style_of(other);
	Style* s = style_new();
	const uint32_t index = s->index;
	*s = *from;
	s->index = index;
	s->name = from->name ? muse_strdup(from->name, MUSE_MEM_UI) : NULL;
	return (intptr_t)s;
}
void muse_GUIStyle_Internal_Destroy(intptr_t self_) { if (self_) muse_defer(style_free, (void*)self_); }
intptr_t muse_GUIStyle_GetRectOffsetPtr(Il2CppObject* self, int32_t idx) { Style* s = style_of(self); return idx >= 0 && idx < 4 ? (intptr_t)&s->offsets[idx] : 0; }
intptr_t muse_GUIStyle_GetStyleStatePtr(Il2CppObject* self, int32_t idx) { Style* s = style_of(self); return idx >= 0 && idx < 8 ? (intptr_t)&s->states[idx] : 0; }
void muse_GUIStyle_AssignRectOffset(Il2CppObject* self, int32_t idx, intptr_t src) { Style* s = style_of(self); if (idx >= 0 && idx < 4 && src) s->offsets[idx] = *(const MuseRectOffset*)src; }
void muse_GUIStyle_SetDefaultFont(Il2CppObject* font) { default_font = muse_id(muse_argument<MuseObject>(font)); }
int32_t muse_GUIStyle_get_alignment(Il2CppObject* self) { return style_of(self)->alignment; }
void muse_GUIStyle_set_alignment(Il2CppObject* self, int32_t value) { if (value >= 0 && value <= 8) style_of(self)->alignment = value; }
float muse_GUIStyle_get_fixedHeight(Il2CppObject* self) { return style_of(self)->fixed_height; }
void muse_GUIStyle_set_fixedHeight(Il2CppObject* self, float value) { style_of(self)->fixed_height = value; }
float muse_GUIStyle_get_fixedWidth(Il2CppObject* self) { return style_of(self)->fixed_width; }
Il2CppObject* muse_GUIStyle_get_font(Il2CppObject* self) { return muse_managed_id(style_of(self)->font); }
void muse_GUIStyle_set_font(Il2CppObject* self, Il2CppObject* value) { style_of(self)->font = muse_id(muse_argument<MuseObject>(value)); }
int32_t muse_GUIStyle_get_fontSize(Il2CppObject* self) { return style_of(self)->size; }
void muse_GUIStyle_set_fontSize(Il2CppObject* self, int32_t value) { style_of(self)->size = value < 0 ? 0 : value; }
int32_t muse_GUIStyle_get_fontStyle(Il2CppObject* self) { return style_of(self)->style; }
void muse_GUIStyle_set_fontStyle(Il2CppObject* self, int32_t value) { style_of(self)->style = value; }
Il2CppString* muse_GUIStyle_get_rawName(Il2CppObject* self) { const Style* s = style_of(self); return muse_string_new(s->name ? s->name : ""); }
void muse_GUIStyle_set_rawName(Il2CppObject* self, Il2CppString* value) { Style* s = style_of(self); muse_free(s->name); s->name = value ? muse_string_dup(value, MUSE_MEM_UI) : NULL; }
bool muse_GUIStyle_get_stretchHeight(Il2CppObject* self) { return style_of(self)->stretch_height; }
void muse_GUIStyle_set_stretchHeight(Il2CppObject* self, bool value) { style_of(self)->stretch_height = value; }
bool muse_GUIStyle_get_stretchWidth(Il2CppObject* self) { return style_of(self)->stretch_width; }
void muse_GUIStyle_set_stretchWidth(Il2CppObject* self, bool value) { style_of(self)->stretch_width = value; }
int32_t muse_GUIStyle_get_imagePosition(Il2CppObject* self) { return style_of(self)->image_position; }
bool muse_GUIStyle_get_wordWrap(Il2CppObject* self) { return style_of(self)->wrap; }
void muse_GUIStyle_set_wordWrap(Il2CppObject* self, bool value) { style_of(self)->wrap = value; }
void muse_GUIStyle_set_richText(Il2CppObject* self, bool value) { style_of(self)->rich = value; }
void muse_GUIStyle_set_clipping(Il2CppObject* self, int32_t value) { style_of(self)->clipping = value; }
void muse_GUIStyle_get_contentOffset_Injected(Il2CppObject* self, MuseVector2* ret) { *ret = style_of(self)->content; }
void muse_GUIStyle_set_contentOffset_Injected(Il2CppObject* self, MuseVector2* value) { style_of(self)->content = *value; }
void muse_GUIStyle_set_Internal_clipOffset_Injected(Il2CppObject* self, MuseVector2* value) { style_of(self)->clip = *value; }

// ---- GUIStyle: medidas
void muse_GUIStyle_Internal_CalcSize_Injected(Il2CppObject* self, Il2CppObject* content, MuseVector2* ret)
{
	const Style* s = style_of(self);
	*ret = content_size(s, content_of(content), 0, false);
	if (s->fixed_width != 0) ret->x = s->fixed_width;
	if (s->fixed_height != 0) ret->y = s->fixed_height;
}
void muse_GUIStyle_Internal_CalcSizeWithConstraints_Injected(Il2CppObject* self, Il2CppObject* content, MuseVector2* maxSize, MuseVector2* ret)
{
	const Style* s = style_of(self);
	const MuseRectOffset& p = s->offsets[PADDING];
	muse_GUIStyle_Internal_CalcSize_Injected(self, content, ret);
	if (maxSize->x > 0 && ret->x > maxSize->x) { ret->x = maxSize->x; ret->y = content_size(s, content_of(content), maxSize->x - p.left - p.right, s->wrap).y; }
	if (maxSize->y > 0 && ret->y > maxSize->y) ret->y = maxSize->y;
}
float muse_GUIStyle_Internal_CalcHeight(Il2CppObject* self, Il2CppObject* content, float width)
{
	const Style* s = style_of(self);
	if (s->fixed_height != 0) return s->fixed_height;
	const MuseRectOffset& p = s->offsets[PADDING];
	return content_size(s, content_of(content), width - p.left - p.right, s->wrap).y;
}
void muse_GUIStyle_Internal_CalcMinMaxWidth_Injected(Il2CppObject* self, Il2CppObject* content, MuseVector2* ret)
{
	const Style* s = style_of(self);
	const Content c = content_of(content);
	if (s->fixed_width != 0) { ret->x = ret->y = s->fixed_width; return; }
	ret->x = ret->y = content_size(s, c, 0, false).x;
	if (!s->wrap || c.length == 0) return;
	// El mínimo es la palabra más ancha: text conserva los avances de la medida anterior.
	float word = 0, widest = 0;
	for (uint32_t i = 0; i < text.chars.count; i++)
	{
		if (text.chars[i].flags & (TEXT_SPACE | TEXT_NEWLINE)) word = 0; else word += text.chars[i].advance;
		if (word > widest) widest = word;
	}
	ret->x = widest + s->offsets[PADDING].left + s->offsets[PADDING].right;
}
float muse_GUIStyle_Internal_GetLineHeight(intptr_t target) { return target ? line_height((const Style*)target) : 0; }
void muse_GUIStyle_Internal_GetCursorPixelPosition_Injected(Il2CppObject* self, MuseRect* position, Il2CppObject* content, int32_t cursorStringIndex, MuseVector2* ret) { *ret = cursor_at(style_of(self), *position, content_of(content), cursorStringIndex); }
int32_t muse_GUIStyle_Internal_GetCursorStringIndex_Injected(Il2CppObject* self, MuseRect* position, Il2CppObject* content, MuseVector2* cursor)
{
	const Style* s = style_of(self);
	const Content c = content_of(content);
	const MuseRect in = inner(s, *position);
	const MuseColor white = { 1, 1, 1, 1 };
	if (!lay_out(s, c, in.m_Width, in.m_Height, s->wrap, white)) return 0;
	const float x = cursor->x - in.m_XMin, y = in.m_YMin + in.m_Height - cursor->y;
	uint32_t i = 0;
	while (i + 1 < text.lines.count && y <= text.lines[i].top - text.lines[i].height) i++;
	const TextLine& n = text.lines[i];
	int32_t k = n.first;
	while (k < n.end && x > n.x + text.chars[k].x + text.chars[k].advance * 0.5f) k++;
	return k;
}
Il2CppString* muse_GUIStyle_Internal_GetSelectedRenderedText_Injected(Il2CppObject*, MuseRect*, Il2CppObject* mContent, int32_t selectIndex, int32_t cursorIndex)
{
	const Content c = content_of(mContent);
	int32_t a = selectIndex < cursorIndex ? selectIndex : cursorIndex, b = selectIndex < cursorIndex ? cursorIndex : selectIndex;
	if (a < 0) a = 0;
	if (b > (int32_t)c.length) b = c.length;
	return a < b ? il2cpp_string_new_utf16((const Il2CppChar*)c.text + a, b - a) : muse_string_new("");
}
float muse_GUIStyle_Internal_GetCursorFlashOffset() { return 0; }
float muse_GUISettings_Internal_GetCursorFlashSpeed() { return 0.5f; }       // la consola no tiene ajuste de parpadeo

// ---- GUIStyle: dibujo
void muse_GUIStyle_Internal_Draw_Injected(Il2CppObject* self, MuseRect* screenRect, Il2CppObject* content, bool isHover, bool isActive, bool on, bool hasKeyboardFocus)
{
	draw_style(style_of(self), *screenRect, content_of(content), isHover, isActive, on, hasKeyboardFocus);
}
void muse_GUIStyle_Internal_Draw2_Injected(Il2CppObject* self, MuseRect* position, Il2CppObject* content, int32_t, bool on)
{
	// El control sale en su estado normal: sin la interfaz inmediata no se sabe cuál está pulsado o tiene el foco.
	draw_style(style_of(self), *position, content_of(content), false, false, on, false);
}
void muse_GUIStyle_Internal_DrawCursor_Injected(Il2CppObject* self, MuseRect* position, Il2CppObject* content, int32_t pos, MuseColor* cursorColor)
{
	const Style* s = style_of(self);
	const MuseVector2 p = cursor_at(s, *position, content_of(content), pos);
	draw_solid(p.x, p.y, p.x + 1, p.y + line_height(s), *cursorColor);
}
void muse_GUIStyle_Internal_DrawWithTextSelection_Injected(Il2CppObject* self, MuseRect* screenRect, Il2CppObject* content, bool isHover, bool isActive, bool on, bool hasKeyboardFocus, bool, int32_t cursorFirst, int32_t cursorLast, MuseColor* cursorColor, MuseColor* selectionColor)
{
	const Style* s = style_of(self);
	const Content c = content_of(content);
	const int32_t a = cursorFirst < cursorLast ? cursorFirst : cursorLast, b = cursorFirst < cursorLast ? cursorLast : cursorFirst;
	const float h = line_height(s);
	if (a < b)
	{
		const MuseVector2 from = cursor_at(s, *screenRect, c, a), to = cursor_at(s, *screenRect, c, b);
		const MuseRect in = inner(s, *screenRect);
		if (from.y == to.y) draw_solid(from.x, from.y, to.x, from.y + h, *selectionColor);
		else
		{
			draw_solid(from.x, from.y, in.m_XMin + in.m_Width, from.y + h, *selectionColor);
			if (to.y > from.y + h) draw_solid(in.m_XMin, from.y + h, in.m_XMin + in.m_Width, to.y, *selectionColor);
			draw_solid(in.m_XMin, to.y, to.x, to.y + h, *selectionColor);
		}
	}
	draw_style(s, *screenRect, c, isHover, isActive, on, hasKeyboardFocus);
	if (hasKeyboardFocus && a == b) { const MuseVector2 p = cursor_at(s, *screenRect, c, cursorLast); draw_solid(p.x, p.y, p.x + 1, p.y + h, *cursorColor); }
}
void muse_GUIStyle_SetMouseTooltip_Injected(Il2CppString*, MuseRect*)
{
	// Solo tiene efecto con el puntero dentro del rectángulo, y la consola no tiene ratón.
	if (muse_input.mouse_present) muse_warn_once("GUIStyle.SetMouseTooltip sin dibujo", NULL);
}
