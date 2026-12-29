// Hojas de propiedades, materiales, bloques, globales y la elección de variante de cada pase.
#include "xenos.h"
#include <strings.h>

const RVec4* Sheet::find(RNameId name, u32* count) const
{
	for (u32 i = 0; i < entries.count; i++) if (entries[i].name == name) { *count = entries[i].count; return &data[entries[i].at]; }
	return NULL;
}
RVec4* Sheet::put(RNameId name, u32 count)
{
	for (u32 i = 0; i < entries.count; i++) if (entries[i].name == name) {
		if (entries[i].count >= count) { entries[i].count = entries[i].count > count ? entries[i].count : count; return &data[entries[i].at]; }
		entries.remove(i); break;       // creció: va al final y el hueco viejo se pierde hasta vaciar la hoja
	}
	Entry e; e.name = name; e.at = data.count; e.count = count;
	if (!data.resize(data.count + count) || !entries.push(e)) return NULL;
	return &data[e.at];
}
const TextureValue* Sheet::find_texture(RNameId name) const { for (u32 i = 0; i < textures.count; i++) if (textures[i].name == name) return &textures[i]; return NULL; }
void Sheet::put_texture(RNameId name, RTexture texture)
{
	for (u32 i = 0; i < textures.count; i++) if (textures[i].name == name) { textures[i].texture = texture; return; }
	TextureValue v = { name, texture }; textures.push(v);
}
void Sheet::copy(const Sheet& f) { entries.assign(f.entries.data, f.entries.count); data.assign(f.data.data, f.data.count); textures.assign(f.textures.data, f.textures.count); }

// ---- Globales
Sheet global_sheet;
static Vec<RNameId> global_keywords; static u32 global_version = 1, global_keyword_version = 1;

void globals_set(RNameId name, const float* values, u32 vectors)
{
	u32 n = 0; const RVec4* old = global_sheet.find(name, &n);
	if (old && n >= vectors && !memcmp(old, values, vectors * 16)) return;
	RVec4* v = global_sheet.put(name, vectors); if (v) memcpy(v, values, vectors * 16);
	global_version++;
}
void render_global_set_vectors(RNameId name, const RVec4* values, uint32_t count) { if (name && count) globals_set(name, &values->x, count); }
void render_global_set_matrix(RNameId name, const RMatrix* value) { if (name) globals_set(name, value->m, 4); }
void render_global_set_texture(RNameId name, RTexture texture)
{
	const TextureValue* v = global_sheet.find_texture(name); if (!name || (v && v->texture == texture)) return;
	global_sheet.put_texture(name, texture); global_version++;
}
static bool keyword_set(Vec<RNameId>& list, RNameId keyword, int enabled)
{
	for (u32 i = 0; i < list.count; i++) if (list[i] == keyword) { if (enabled) return false; list.remove(i); return true; }
	if (!enabled || !keyword) return false;
	list.push(keyword); return true;
}
void render_global_keyword(RNameId keyword, int enabled) { if (keyword_set(global_keywords, keyword, enabled)) global_keyword_version++; }

// ---- Materiales
static Pool<Material> materials; static Pool<Sheet> blocks; static RMaterial defaults[2];
Material* material_get(RMaterial m) { return materials.get(m); }

static void uses_drop(Material* m) { for (PassUse* u = m->uses; u;) { PassUse* n = u->next; free(u->image[0]); free(u->image[1]); free(u); u = n; } m->uses = NULL; }

RMaterial render_material_create(RShader shader)
{
	const RMaterial h = materials.create(); Material* m = materials.get(h);
	if (!m) { XLOG("xenos: no caben más materiales"); return 0; }
	m->shader = shader; m->queue = -1; m->version = m->keyword_version = 1; return h;
}
RMaterial material_default(bool ui)
{
	if (!materials.get(defaults[ui])) defaults[ui] = render_material_create(render_shader_find(ui ? "UI/Default" : "Sprites/Default"));
	return defaults[ui];
}
RMaterial render_material_clone(RMaterial source)
{
	const RMaterial h = render_material_create(0); Material* m = materials.get(h); Material* s = materials.get(source); if (!m || !s) return h;
	m->shader = s->shader; m->queue = s->queue; m->values.copy(s->values); m->keywords.assign(s->keywords.data, s->keywords.count); m->disabled.assign(s->disabled.data, s->disabled.count); return h;
}
void render_material_destroy(RMaterial h) { Material* m = materials.get(h); if (!m) return; uses_drop(m); m->values.drop(); m->keywords.drop(); m->disabled.drop(); materials.destroy(h); }
void render_material_set_shader(RMaterial h, RShader shader) { Material* m = materials.get(h); if (m && m->shader != shader) { m->shader = shader; m->version++; m->keyword_version++; uses_drop(m); } }
RShader render_material_shader(RMaterial h) { Material* m = materials.get(h); return m ? m->shader : 0; }
// Material.CopyPropertiesFromMaterial: valores, palabras clave y cola; el sombreador se queda.
void render_material_copy_properties(RMaterial target, RMaterial source)
{
	Material* t = materials.get(target); Material* s = materials.get(source); if (!t || !s || t == s) return;
	t->values.copy(s->values); t->keywords.assign(s->keywords.data, s->keywords.count); t->queue = s->queue; t->version++; t->keyword_version++;
}

int render_material_has(RMaterial h, RNameId name)
{
	Material* m = materials.get(h); if (!m) return 0;
	Shader* s = shader_get(m->shader); if (s) for (u32 i = 0; i < s->property_count; i++) if (s->properties[i].name == name) return 1;
	return 0;
}
static void value_set(Sheet& sheet, u32* version, RNameId name, const float* v, u32 vectors)
{
	u32 n = 0; const RVec4* old = sheet.find(name, &n); if (!name || (old && n >= vectors && !memcmp(old, v, vectors * 16))) return;
	RVec4* to = sheet.put(name, vectors); if (to) memcpy(to, v, vectors * 16);
	if (version) ++*version;
}
void render_material_set_float(RMaterial h, RNameId name, float value) { Material* m = materials.get(h); const float v[4] = { value, 0, 0, 0 }; if (m) value_set(m->values, &m->version, name, v, 1); }
void render_material_set_vectors(RMaterial h, RNameId name, const RVec4* v, uint32_t count) { Material* m = materials.get(h); if (m && count) value_set(m->values, &m->version, name, &v->x, count); }
void render_material_set_matrix(RMaterial h, RNameId name, const RMatrix* v) { Material* m = materials.get(h); if (m) value_set(m->values, &m->version, name, v->m, 4); }
void render_material_set_texture(RMaterial h, RNameId name, RTexture texture)
{
	Material* m = materials.get(h); if (!m || !name) return;
	const TextureValue* v = m->values.find_texture(name); if (v && v->texture == texture) return;
	m->values.put_texture(name, texture); m->version++;
}
void render_material_set_texture_st(RMaterial h, RNameId name, RVec2 scale, RVec2 offset)
{
	char text[128]; const char* base = name_text(name); if (!*base || strlen(base) >= sizeof text - 4) return;
	strcpy(text, base); strcat(text, "_ST"); const RVec4 v = { scale.x, scale.y, offset.x, offset.y }; render_material_set_vectors(h, render_name_id(text), &v, 1);
}
int render_material_get(RMaterial h, RNameId name, RVec4* value)
{
	Material* m = materials.get(h); if (!m) return 0;
	u32 n = 0; const RVec4* v = m->values.find(name, &n); Shader* s = shader_get(m->shader); if (!v && s) v = s->defaults.find(name, &n);
	if (v) *value = *v;
	return v != NULL;
}
RTexture render_material_get_texture(RMaterial h, RNameId name)
{
	Material* m = materials.get(h); const TextureValue* v = m ? m->values.find_texture(name) : NULL; return v ? v->texture : 0;      // la de por omisión no es un objeto de C#
}
void render_material_keyword(RMaterial h, RNameId keyword, int enabled) { Material* m = materials.get(h); if (m && keyword_set(m->keywords, keyword, enabled)) m->keyword_version++; }
int render_material_has_keyword(RMaterial h, RNameId keyword) { Material* m = materials.get(h); if (m) for (u32 i = 0; i < m->keywords.count; i++) if (m->keywords[i] == keyword) return 1; return 0; }
void render_material_set_queue(RMaterial h, int queue) { Material* m = materials.get(h); if (m) m->queue = queue; }
int render_material_queue(RMaterial h) { Material* m = materials.get(h); return !m ? 3000 : m->queue >= 0 ? m->queue : render_shader_queue(m->shader); }
int render_material_pass_count(RMaterial h) { Material* m = materials.get(h); Shader* s = m ? shader_get(m->shader) : NULL; return s ? (int)s->pass_count : 0; }
int render_material_find_pass(RMaterial h, const char* name)
{
	Material* m = materials.get(h); Shader* s = m ? shader_get(m->shader) : NULL;
	for (u32 i = 0; s && i < s->pass_count; i++) if (!strcasecmp(name_text(s->passes[i].name), name)) return (int)i;
	return -1;
}
void render_material_pass_enabled(RMaterial h, RNameId mode, int enabled) { Material* m = materials.get(h); if (m) keyword_set(m->disabled, mode, !enabled); }
bool pass_enabled(const Material* m, const Pass* p) { for (u32 i = 0; i < m->disabled.count; i++) if (!strcasecmp(name_text(m->disabled[i]), name_text(p->light_mode))) return false; return true; }

// ---- MaterialPropertyBlock
const Sheet* block_get(RBlock b) { const Sheet* s = blocks.get(b); return s && !s->empty() ? s : NULL; }
RBlock render_block_create(void) { return blocks.create(); }
void render_block_destroy(RBlock b) { Sheet* s = blocks.get(b); if (s) { s->drop(); blocks.destroy(b); } }
void render_block_clear(RBlock b) { Sheet* s = blocks.get(b); if (s) s->clear(); }
void render_block_set_vectors(RBlock b, RNameId name, const RVec4* v, uint32_t count) { Sheet* s = blocks.get(b); if (s && count) value_set(*s, NULL, name, &v->x, count); }
void render_block_set_float(RBlock b, RNameId name, float value) { const RVec4 v = { value, 0, 0, 0 }; render_block_set_vectors(b, name, &v, 1); }
void render_block_set_matrix(RBlock b, RNameId name, const RMatrix* v) { Sheet* s = blocks.get(b); if (s) value_set(*s, NULL, name, v->m, 4); }
void render_block_set_texture(RBlock b, RNameId name, RTexture texture) { Sheet* s = blocks.get(b); if (s && name) s->put_texture(name, texture); }

// ---- Elección de variante. Gana la que más palabras activas aprovecha; una que pida palabras que no están activas solo
// sirve si no hay otra (el juego puede no traer la variante base).
static bool keyword_active(const Material* m, RNameId k, u32 drawn)
{
	static RNameId own[4]; if (!own[0]) { own[3] = render_name_id("LIGHTPROBE_SH"); own[1] = render_name_id("ETC1_EXTERNAL_ALPHA"); own[2] = render_name_id("DIRECTIONAL"); own[0] = render_name_id("UNITY_UI_CLIP_RECT"); }
	for (u32 i = 0; i < 4; i++) if (k == own[i]) { if (drawn >> (i < 3 ? i : 2) & 1) return true; if (i == 0) return false; }      // el recorte lo decide el dibujo, no el material
	for (u32 i = 0; i < m->keywords.count; i++) if (m->keywords[i] == k) return true;
	for (u32 i = 0; i < global_keywords.count; i++) if (global_keywords[i] == k) return true;
	return false;
}
static const Variant* variant_find(const Material* m, const Variant* list, u32 count, u32 drawn)
{
	const Variant* best = NULL; int top = -1000000;
	for (u32 i = 0; i < count; i++) {
		int score = 0; for (u32 k = 0; k < list[i].keyword_count; k++) score += keyword_active(m, list[i].keywords[k], drawn) ? 1 : -16;
		if (score > top) { top = score; best = &list[i]; }
	}
	return best;
}

RTexture texture_value(RNameId name, const Material* m, const Shader* s, const Sheet* block, bool* globals)
{
	const TextureValue* v = block ? block->find_texture(name) : NULL;
	if (!v && m) { v = m->values.find_texture(name); if (v && !texture_get(v->texture)) v = NULL; }
	if (!v && s) v = s->defaults.find_texture(name);
	if (!v) { v = global_sheet.find_texture(name); if (globals) *globals = true; }
	return v && texture_get(v->texture) ? v->texture : 0;
}

// ---- Estados de un pase
static float state_value(const StateValue& v, const Material* m, const Shader* s, u32 state)
{
	static RNameId gui; if (!gui) gui = render_name_id("unity_GUIZTestMode");
	if (!v.name) return v.value;
	if (v.name == gui) return state & STATE_UI_OVERLAY ? 8.0f : 4.0f;
	u32 n; const RVec4* x = m->values.find(v.name, &n); if (!x) x = s->defaults.find(v.name, &n); if (!x) x = global_sheet.find(v.name, &n);
	return x ? x->x : v.value;
}
static u32 compare_op(int unity) { return unity <= 0 || unity > 8 ? (u32)XSDK_COMPARE_ALWAYS : (u32)unity - 1; }
static u32 blend_factor(int unity)
{
	static const u8 map[] = { XSDK_BLEND_ZERO, XSDK_BLEND_ONE, XSDK_BLEND_DST_COLOR, XSDK_BLEND_SRC_COLOR, XSDK_BLEND_ONE_MINUS_DST_COLOR, XSDK_BLEND_SRC_ALPHA, XSDK_BLEND_ONE_MINUS_SRC_COLOR, XSDK_BLEND_DST_ALPHA, XSDK_BLEND_ONE_MINUS_DST_ALPHA, XSDK_BLEND_SRC_ALPHA_SATURATE, XSDK_BLEND_ONE_MINUS_SRC_ALPHA };
	return unity >= 0 && unity < (int)sizeof map ? map[unity] : (u32)XSDK_BLEND_ONE;
}
// En el canal alfa, un factor de color vale su alfa; la consola pide decirlo así.
static u32 blend_alpha(u32 f)
{
	switch (f) {
	case XSDK_BLEND_SRC_COLOR: return XSDK_BLEND_SRC_ALPHA;
	case XSDK_BLEND_ONE_MINUS_SRC_COLOR: return XSDK_BLEND_ONE_MINUS_SRC_ALPHA;
	case XSDK_BLEND_DST_COLOR: return XSDK_BLEND_DST_ALPHA;
	case XSDK_BLEND_ONE_MINUS_DST_COLOR: return XSDK_BLEND_ONE_MINUS_DST_ALPHA;
	case XSDK_BLEND_SRC_ALPHA_SATURATE: return XSDK_BLEND_ONE;
	}
	return f;
}
static u32 blend_op(int unity) { static const u8 map[] = { XSDK_BLEND_OP_ADD, XSDK_BLEND_OP_SUBTRACT, XSDK_BLEND_OP_REVERSE_SUBTRACT, XSDK_BLEND_OP_MIN, XSDK_BLEND_OP_MAX }; return unity >= 0 && unity < 5 ? map[unity] : (u32)XSDK_BLEND_OP_ADD; }

// Opaco de verdad en todos sus pases: tapa lo que haya, escribe profundidad y la compara, así que el orden no cambia la imagen.
int render_material_opaque(RMaterial h)
{
	const Material* m = material_get(h); const Shader* s = m ? shader_get(m->shader) : NULL; if (!s || !s->pass_count || render_material_queue(h) > 2500) return 0;
	for (u32 i = 0; i < s->pass_count; i++) {
		const Pass& p = s->passes[i]; if (p.mode != PASS_ALWAYS && p.mode != PASS_FORWARD_BASE) continue;
		const float test = state_value(p.state[STATE_ZTEST], m, s, 0);
		if (state_value(p.state[STATE_SRC], m, s, 0) != 1.0f || state_value(p.state[STATE_DST], m, s, 0) != 0.0f || state_value(p.state[STATE_OP], m, s, 0) != 0.0f || state_value(p.state[STATE_ZWRITE], m, s, 0) == 0.0f || (test != 2.0f && test != 4.0f)) return 0;
	}
	return 1;
}

struct StencilSide { int compare, pass, fail, depth_fail; bool plain() const { return (compare == 8 || compare == 0) && !pass && !fail && !depth_fail; } };

static void states_build(PassUse* u, const Pass* p, const Material* m, const Shader* s, u32 state)
{
	float v[STATE_VALUES]; for (u32 i = 0; i < STATE_VALUES; i++) v[i] = state_value(p->state[i], m, s, state);
	XsdkBlend b; memset(&b, 0, sizeof b); const u32 mask = state & (STATE_MASK_OPEN | STATE_MASK_CLOSE) ? 0 : (u32)v[STATE_MASK];
	b.color_source = blend_factor((int)v[STATE_SRC]); b.color_dest = blend_factor((int)v[STATE_DST]); b.color_op = blend_op((int)v[STATE_OP]);
	b.alpha_source = blend_alpha(blend_factor((int)v[STATE_SRC_A])); b.alpha_dest = blend_alpha(blend_factor((int)v[STATE_DST_A])); b.alpha_op = blend_op((int)v[STATE_OP_A]);
	b.write_mask = (mask & 8 ? XSDK_WRITE_RED : 0) | (mask & 4 ? XSDK_WRITE_GREEN : 0) | (mask & 2 ? XSDK_WRITE_BLUE : 0) | (mask & 1 ? XSDK_WRITE_ALPHA : 0);
	b.alpha_to_coverage = v[STATE_A2C] != 0.0f; xsdk_gpu_blend_state(&u->blend, &b);

	// Profundidad invertida (cerca 1, lejos 0), como Unity en D3D11: menor pasa a ser mayor.
	static const u8 reversed[] = { XSDK_COMPARE_NEVER, XSDK_COMPARE_GREATER, XSDK_COMPARE_EQUAL, XSDK_COMPARE_GREATER_EQUAL, XSDK_COMPARE_LESS, XSDK_COMPARE_NOT_EQUAL, XSDK_COMPARE_LESS_EQUAL, XSDK_COMPARE_ALWAYS };
	XsdkDepthStencil d; memset(&d, 0, sizeof d); d.depth_write = v[STATE_ZWRITE] != 0.0f; d.depth_compare = reversed[compare_op((int)v[STATE_ZTEST])];
	d.depth_test = d.depth_write || d.depth_compare != XSDK_COMPARE_ALWAYS;
	StencilSide side[3]; for (u32 i = 0; i < 3; i++) { const float* x = v + STATE_STENCIL + i * 4; side[i].compare = (int)x[0]; side[i].pass = (int)x[1]; side[i].fail = (int)x[2]; side[i].depth_fail = (int)x[3]; }
	u32 read = (u32)v[STATE_READ] & 255, write = (u32)v[STATE_WRITE] & 255, ref = (u32)v[STATE_REF] & 255;
	StencilSide front = side[1].plain() ? side[0] : side[1], back = side[2].plain() ? side[0] : side[2];
	if (state & (STATE_MASK_INSIDE | STATE_MASK_OUTSIDE)) {      // SpriteRenderer.maskInteraction: 1 donde haya alguna máscara
		front.compare = state & STATE_MASK_INSIDE ? 4 : 5; front.pass = front.fail = front.depth_fail = 0; back = front; ref = 1; read = 255;
	}
	if (state & (STATE_MASK_OPEN | STATE_MASK_CLOSE)) { front.compare = 8; front.fail = front.depth_fail = 0; front.pass = state & STATE_MASK_OPEN ? 3 : 4; back = front; write = 255; }      // SpriteMask: cuenta cuántas cubren cada píxel
	d.stencil_test = !front.plain() || !back.plain();
	if (d.stencil_test) {
		d.stencil_compare = compare_op(front.compare); d.stencil_pass = (u32)front.pass & 7; d.stencil_fail = (u32)front.fail & 7; d.stencil_depth_fail = (u32)front.depth_fail & 7;
		d.stencil_reference = (u8)ref; d.stencil_read_mask = (u8)read; d.stencil_write_mask = (u8)write;
		d.two_sided = memcmp(&front, &back, sizeof front) != 0;
		d.back.compare = compare_op(back.compare); d.back.pass = (u32)back.pass & 7; d.back.fail = (u32)back.fail & 7; d.back.depth_fail = (u32)back.depth_fail & 7; d.back.reference = (u8)ref; d.back.read_mask = (u8)read; d.back.write_mask = (u8)write;
	}
	xsdk_gpu_depth_stencil_state(&u->depth, &d);
	for (u32 i = 0; i < 2; i++) {
		XsdkRaster r; memset(&r, 0, sizeof r); r.cull = (u32)v[STATE_CULL] <= 2 ? (u32)v[STATE_CULL] : 0; r.front_clockwise = i == 0;
		r.depth_bias = -v[STATE_UNITS] / 16777216.0f; r.depth_bias_slope = -v[STATE_FACTOR]; r.depth_clamp = v[STATE_ZCLIP] == 0.0f; xsdk_gpu_raster_state(&u->raster[i], &r);
	}
}

// El uso de un pase guarda lo ya montado. Reservar solo ocurre la primera vez que se ve cada combinación.
PassUse* material_pass(Material* m, u32 pass, u32 keywords, u32 state)
{
	const u32 key = pass | keywords << 8 | state << 16; PassUse* u = m->uses; while (u && u->key != key) u = u->next;
	Shader* s = shader_get(m->shader); if (!s || pass >= s->pass_count) return NULL;
	const Pass* p = &s->passes[pass];
	if (!u) { u = (PassUse*)xen_alloc(sizeof *u); if (!u) return NULL; u->key = key; u->next = m->uses; m->uses = u; }
	if (!u->vertex || u->material_keywords != m->keyword_version || u->global_keywords != global_keyword_version) {
		const Variant* v = variant_find(m, p->vertex, p->vertex_count, keywords); const Variant* f = variant_find(m, p->pixel, p->pixel_count, keywords);
		if (v != u->vertex || f != u->pixel) {
			free(u->image[0]); free(u->image[1]); u->image[0] = u->image[1] = NULL; u->vertex = v; u->pixel = f; u->ready = false;
			if (v) u->image[0] = (float*)xen_alloc((program_registers(v->program) + 1) * 16);
			if (f) u->image[1] = (float*)xen_alloc((program_registers(f->program) + 1) * 16);
		}
		u->material_keywords = m->keyword_version; u->global_keywords = global_keyword_version;
	}
	if (!u->vertex || !u->pixel || !u->image[0] || !u->image[1]) return NULL;
	if (!u->ready || u->material_version != m->version || (u->uses_globals && u->global_version != global_version)) {
		if (!u->ready || u->material_version != m->version || p->state[STATE_ZTEST].name) states_build(u, p, m, s, state);
		u->uses_globals = false; const Variant* v[2] = { u->vertex, u->pixel };
		for (u32 i = 0; i < 2; i++) {
			constants_build(v[i]->program, m, s, NULL, u->image[i], &u->uses_globals); u->patched[i] = draw_state.version; u->stamp[i] = ++image_stamp;
			for (u32 k = 0; k < v[i]->texture_count && k < 8; k++) u->textures[i][k] = texture_value(v[i]->textures[k].name, m, s, NULL, &u->uses_globals);
		}
		u->material_version = m->version; u->global_version = global_version; u->ready = true;
	}
	return u;
}
void materials_close() { for (u32 i = 0; i < materials.top; i++) { Material* m = materials.at(i); if (m) for (PassUse* u = m->uses; u; u = u->next) u->ready = false; } }
