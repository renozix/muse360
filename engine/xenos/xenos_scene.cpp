// Cámaras, renderers, sprites, máscaras y el orden en que se dibujan.
#include "xenos.h"
#include <algorithm>

RenderCallbacks callbacks;
int tracing;
void render_trace(void) { tracing = 1; }
void render_set_callbacks(const RenderCallbacks* c) { if (c) callbacks = *c; else memset(&callbacks, 0, sizeof callbacks); }

struct Event { int when; RCommands commands; };
struct Camera { RCameraState state; Vec<Event> events; bool image_effect; };
struct Group { u32 id, parent; int layer_value, order, depth; float position[3]; };
struct Renderer
{
	u8 kind; bool visible, shown, has_bounds, stale; int layer; const void* owner; RMatrix matrix; RBounds bounds; Vec<RMaterial> materials; Sheet block; Vec<Sheet> part_blocks;
	int layer_value, order; u32 group, seen; RSpriteState sprite; RSpriteMaskState mask; RMesh mesh;
	Vec<SpriteVertex> baked; Vec<u16> indices;                                    // sprite ya en el mundo
	u8* staging; u32 room_vertices, room_indices, address, index_address, vertex_count, index_count, dynamic_frame;
};
struct Queued { RMesh mesh; RMatrix matrix; RMaterial material; int layer, submesh; RCamera camera; Sheet block; };
static Pool<Camera> cameras; static Pool<Renderer> renderers; static Vec<Group> groups; static Vec<Queued> queued;

// ---- Cámaras
RCamera render_camera_create(void) { return cameras.create(); }
void render_camera_destroy(RCamera h) { Camera* c = cameras.get(h); if (c) { c->events.drop(); cameras.destroy(h); } }
void render_camera_set(RCamera h, const RCameraState* s) { Camera* c = cameras.get(h); if (c) c->state = *s; }
void render_camera_image_effect(RCamera h, int active) { Camera* c = cameras.get(h); if (c) c->image_effect = active != 0; }
void render_camera_add_commands(RCamera h, int event, RCommands commands) { Camera* c = cameras.get(h); const Event e = { event, commands }; if (c) c->events.push(e); }
void render_camera_remove_commands(RCamera h, int event, RCommands commands) { Camera* c = cameras.get(h); if (c) for (u32 i = c->events.count; i-- > 0;) if (c->events[i].when == event && (!commands || c->events[i].commands == commands)) c->events.remove(i); }

// La de Camera.projectionMatrix: convenio de OpenGL, z de -1 a 1.
void render_camera_projection(const RCameraState* s, uint32_t width, uint32_t height, RMatrix* o)
{
	if (s->custom_projection) { *o = s->projection; return; }
	const float aspect = height ? (float)width / (float)height : 1.0f, n = s->near_clip, f = s->far_clip; memset(o, 0, sizeof *o);
	if (s->orthographic) { const float size = s->orthographic_size != 0.0f ? s->orthographic_size : 1.0f; o->m[0] = 1.0f / (size * aspect); o->m[5] = 1.0f / size; o->m[10] = -2.0f / (f - n); o->m[14] = -(f + n) / (f - n); o->m[15] = 1.0f; }
	else { const float k = 1.0f / tanf(s->field_of_view * 0.00872664626f); o->m[0] = k / aspect; o->m[5] = k; o->m[10] = -(f + n) / (f - n); o->m[11] = -1.0f; o->m[14] = -2.0f * f * n / (f - n); }
}
void camera_view(const RCameraState* s, u32 w, u32 h, View* v)
{
	memset(v, 0, sizeof *v); v->view = s->world_to_camera; render_camera_projection(s, w, h, &v->projection); memcpy(v->position, s->position, 12);
	v->near_clip = s->near_clip; v->far_clip = s->far_clip; v->orthographic = s->orthographic != 0; v->size = s->orthographic_size;
}

// ---- Renderers
RRenderer render_renderer_create(int kind, const void* owner)
{
	const RRenderer h = renderers.create(); Renderer* r = renderers.get(h); if (!r) { XLOG("xenos: no caben más renderers"); return 0; }
	r->kind = (u8)kind; r->owner = owner; matrix_identity(&r->matrix); for (int i = 0; i < 4; i++) r->sprite.color[i] = 1.0f;
	r->stale = true; return h;
}
void render_renderer_destroy(RRenderer h)
{
	Renderer* r = renderers.get(h); if (!r) return;
	r->materials.drop(); r->block.drop(); for (u32 i = 0; i < r->part_blocks.count; i++) r->part_blocks[i].drop();
	r->part_blocks.drop(); r->baked.drop(); r->indices.drop(); free(r->staging); renderers.destroy(h);
}
void render_renderer_enable(RRenderer h, int visible) { Renderer* r = renderers.get(h); if (r) r->visible = visible != 0; }
void render_renderer_layer(RRenderer h, int layer) { Renderer* r = renderers.get(h); if (r) r->layer = layer & 31; }
void render_renderer_transform(RRenderer h, const RMatrix* m) { Renderer* r = renderers.get(h); if (r && memcmp(&r->matrix, m, sizeof *m)) { r->matrix = *m; r->stale = true; } }
void render_renderer_bounds(RRenderer h, const RBounds* b) { Renderer* r = renderers.get(h); if (r) { r->has_bounds = b != NULL; if (b) r->bounds = *b; } }
void render_renderer_materials(RRenderer h, const RMaterial* m, uint32_t n) { Renderer* r = renderers.get(h); if (r) r->materials.assign(m, n); }
void render_renderer_block(RRenderer h, RBlock block, int submesh)
{
	Renderer* r = renderers.get(h); if (!r) return;
	static const Sheet none = Sheet(); const Sheet* b = block_get(block); if (submesh >= 0 && !r->part_blocks.resize((u32)submesh + 1 > r->part_blocks.count ? (u32)submesh + 1 : r->part_blocks.count)) return;
	(submesh < 0 ? r->block : r->part_blocks[(u32)submesh]).copy(b ? *b : none);
}
void render_renderer_sorting(RRenderer h, int layer_value, int order) { Renderer* r = renderers.get(h); if (r) { r->layer_value = layer_value; r->order = order; } }
void render_renderer_group(RRenderer h, uint32_t group) { Renderer* r = renderers.get(h); if (r) r->group = group; }
static Group* group_find(u32 id) { for (u32 i = 0; id && i < groups.count; i++) if (groups[i].id == id) return &groups[i]; return NULL; }
void render_group_set(uint32_t id, uint32_t parent, int layer_value, int order, const float position[3])
{
	Group* g = group_find(id); if (!g && id) { Group n; memset(&n, 0, sizeof n); n.id = id; g = groups.push(n); } if (!g) return;
	g->parent = parent == id ? 0 : parent; g->layer_value = layer_value; g->order = order; memcpy(g->position, position, 12);
}
void render_sprite_set(RRenderer h, const RSpriteState* s) { Renderer* r = renderers.get(h); if (r) { r->sprite = *s; r->stale = true; } }
void render_sprite_mask_set(RRenderer h, const RSpriteMaskState* s) { Renderer* r = renderers.get(h); if (!r) return; r->mask = *s; RVec4* v = r->block.put(render_name_id("_Cutoff"), 1); if (v) { memset(v, 0, sizeof *v); v->x = s->alpha_cutoff; } }
void render_mesh_renderer_set(RRenderer h, RMesh mesh) { Renderer* r = renderers.get(h); if (r) r->mesh = mesh; }

// Los vértices se escriben en memoria normal y se pasan al anillo de una vez: la de la GPU no admite escrituras de un byte.
RDynamicVertex* render_dynamic_begin(RRenderer h, uint32_t vertices, uint32_t indices, uint16_t** out)
{
	Renderer* r = renderers.get(h); if (!r || vertices > 65535) return NULL;
	if (vertices > r->room_vertices || indices > r->room_indices) {
		free(r->staging); r->room_vertices = vertices > r->room_vertices ? vertices : r->room_vertices; r->room_indices = (indices > r->room_indices ? indices : r->room_indices) + 1;
		if (!(r->staging = (u8*)malloc(r->room_vertices * sizeof(RDynamicVertex) + r->room_indices * 2 + 4))) { r->room_vertices = r->room_indices = 0; return NULL; }
	}
	*out = (uint16_t*)(r->staging + r->room_vertices * sizeof(RDynamicVertex)); r->vertex_count = r->index_count = 0; return (RDynamicVertex*)r->staging;
}
void render_dynamic_end(RRenderer h, uint32_t vertices, uint32_t indices)
{
	Renderer* r = renderers.get(h); if (!r || !r->staging || !vertices || !indices || !frame.open) return;
	const u32 vb = vertices * sizeof(RDynamicVertex), ib = (indices * 2 + 3) & ~3u; volatile u32* v = ring_alloc(vb, &r->address); volatile u32* i = ring_alloc(ib, &r->index_address); if (!v || !i) return;
	gpu_copy(v, r->staging, vb); gpu_copy(i, r->staging + r->room_vertices * sizeof(RDynamicVertex), ib); r->vertex_count = vertices; r->index_count = indices; r->dynamic_frame = frame.number;
}
// Una geometría dinámica no usa nada más de su RSpriteState: comparte el campo para compartir también el estado de plantilla.
void render_dynamic_mask(RRenderer h, int interaction) { Renderer* r = renderers.get(h); if (r) r->sprite.mask_interaction = interaction; }

// ---- Sprites: vértices en el mundo con el color y el volteo ya puestos, para juntar los que comparten material y textura.
u32 pack_color(float r, float g, float b, float a)
{
	const float c[4] = { r, g, b, a }; u32 o = 0; for (int i = 0; i < 4; i++) { const float v = c[i] > 0.0f ? c[i] < 1.0f ? c[i] : 1.0f : 0.0f; o = o << 8 | (u32)(v * 255.0f + 0.5f); } return o;
}
static float half_float(u16 h) { const int e = h >> 10 & 31; const float m = (float)(h & 1023) / 1024.0f, v = e ? ldexpf(1.0f + m, e - 15) : ldexpf(m, -14); return h & 0x8000 ? -v : v; }
static bool mesh_read(const Mesh* m, u32 channel, u32 vertex, float* to, u32 n)
{
	const RVertexChannel& c = layout_get(m->layout)->channels[channel]; const u8* p = m->vertices + vertex * m->stride + c.offset; if (!c.format) return false;
	for (u32 i = 0; i < n && i < c.dimension; i++) {
		if (c.format == RVERTEX_FLOAT) memcpy(&to[i], p + i * 4, 4);
		else if (c.format == RVERTEX_HALF) to[i] = half_float(((const u16*)p)[i]);
		else if (c.format == RVERTEX_UNORM16) to[i] = ((const u16*)p)[i] / 65535.0f;
		else if (c.format == RVERTEX_SNORM16) to[i] = ((const int16_t*)p)[i] / 32767.0f;
		else if (c.format == RVERTEX_UNORM8) to[i] = p[i] / 255.0f;
		else to[i] = (signed char)p[i] / 127.0f;
	}
	return true;
}
struct Slice { float at0, at1, uv0, uv1; };
// Un eje de los modos partido y repetido: borde, centro estirado o en baldosas, y borde.
static void slices(Vec<Slice>& o, float low, float size, float border0, float border1, float outer0, float inner0, float inner1, float outer1, float tile, bool adaptive)
{
	o.count = 0; const float sum = border0 + border1; if (sum > size && sum > 0.0f) { border0 *= size / sum; border1 *= size / sum; }
	const float a = low + border0, b = low + size - border1; if (border0 > 0.0f) { const Slice s = { low, a, outer0, inner0 }; o.push(s); }
	if (b > a) {
		u32 n = 1; float step = b - a; if (tile > 0.0f) { const float count = (b - a) / tile; if (adaptive) { n = (u32)(count + 0.5f); if (!n) n = 1; step = (b - a) / (float)n; } else { step = tile; n = (u32)ceilf(count - 0.0001f); if (!n) n = 1; } if (n > 120) { n = 120; step = (b - a) / 120.0f; } }
		for (u32 i = 0; i < n; i++) { const float x0 = a + step * (float)i, x1 = x0 + step < b && i + 1 < n ? x0 + step : b, k = (x1 - x0) / step; const Slice s = { x0, x1, inner0, inner0 + (inner1 - inner0) * (k < 1.0f ? k : 1.0f) }; o.push(s); }
	}
	if (border1 > 0.0f) { const Slice s = { b, low + size, inner1, outer1 }; o.push(s); }
}
static bool sprite_bake(Renderer* r)
{
	const RSpriteState& s = r->sprite; Mesh* m = mesh_get(s.mesh); r->stale = false; r->baked.count = r->indices.count = 0; if (!m) return false;
	const float fx = s.flip_x ? -1.0f : 1.0f, fy = s.flip_y ? -1.0f : 1.0f; const u32 color = pack_color(s.color[0], s.color[1], s.color[2], s.color[3]); const bool reversed = matrix_determinant3(&r->matrix) * fx * fy < 0.0f;
	if (s.draw_mode == RSPRITE_SIMPLE) {
		if (!mesh_cpu(m) || !r->baked.resize(m->vertex_count)) return false;
		for (u32 i = 0; i < m->vertex_count; i++) { SpriteVertex& v = r->baked[i]; float p[3] = { 0, 0, 0 }; mesh_read(m, RCHANNEL_POSITION, i, p, 3); p[0] *= fx; p[1] *= fy; matrix_point(r->matrix.m, p, v.position); v.color = color; mesh_read(m, RCHANNEL_UV0, i, v.uv, 2); }
		r->indices.assign(m->indices, m->index_count);
	} else {
		static Vec<Slice> x, y; const bool tiled = s.draw_mode == RSPRITE_TILED, adaptive = s.tile_mode == 1; const RVec4 &b = s.border, &o = s.outer_uv, &n = s.inner_uv;
		slices(x, -s.pivot.x * s.size.x, s.size.x, b.x, b.z, o.x, n.x, n.z, o.z, tiled ? m->bounds.extents[0] * 2.0f - b.x - b.z : 0.0f, adaptive);
		slices(y, -s.pivot.y * s.size.y, s.size.y, b.y, b.w, o.y, n.y, n.w, o.w, tiled ? m->bounds.extents[1] * 2.0f - b.y - b.w : 0.0f, adaptive);
		for (u32 j = 0; j < y.count; j++) for (u32 i = 0; i < x.count; i++) {
			const u16 at = (u16)r->baked.count; const float px[2] = { x[i].at0, x[i].at1 }, py[2] = { y[j].at0, y[j].at1 }, u[2] = { x[i].uv0, x[i].uv1 }, w[2] = { y[j].uv0, y[j].uv1 };
			for (u32 k = 0; k < 4; k++) { SpriteVertex v; const float p[3] = { px[k >> 1] * fx, py[(k ^ k >> 1) & 1] * fy, 0 }; matrix_point(r->matrix.m, p, v.position); v.color = color; v.uv[0] = u[k >> 1]; v.uv[1] = w[(k ^ k >> 1) & 1]; r->baked.push(v); }
			static const u8 quad[6] = { 0, 1, 2, 0, 2, 3 }; for (u32 k = 0; k < 6; k++) r->indices.push((u16)(at + quad[k]));
		}
	}
	if (reversed) for (u32 i = 0; i + 2 < r->indices.count; i += 3) { const u16 t = r->indices[i + 1]; r->indices[i + 1] = r->indices[i + 2]; r->indices[i + 2] = t; }      // con el signo cambiado, la cara de delante sigue siendo la misma
	return true;
}

// ---- Orden
enum EntryKind { ENTRY_SPRITE, ENTRY_MESH, ENTRY_DYNAMIC, ENTRY_CANVAS, ENTRY_QUEUED, ENTRY_MASK_OPEN, ENTRY_MASK_CLOSE };
struct Entry { RSortKey key; u32 inner, group; Renderer* renderer; RMaterial material; u16 part; u8 kind; u32 index; };
struct EntryOrder { bool operator()(const Entry& a, const Entry& b) const { if (render_sort_less(a.key, b.key)) return true; if (render_sort_less(b.key, a.key)) return false; return a.inner < b.inner; } };
struct EntryGroupOrder { bool operator()(const Entry& a, const Entry& b) const { if (a.group != b.group) return a.group < b.group; return EntryOrder()(a, b); } };

struct Lens { float position[3], forward[3], axis[3]; int mode; };
static float lens_distance(const Lens& l, const float* p)
{
	const float d[3] = { p[0] - l.position[0], p[1] - l.position[1], p[2] - l.position[2] };
	if (l.mode == 1) return sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
	const float* a = l.mode == 3 ? l.axis : l.forward; return d[0] * a[0] + d[1] * a[1] + d[2] * a[2];
}
static Vec<Entry> lists[2]; static u32 nesting;

// Un SortingGroup se ordena por dentro y entra en el de fuera como una sola cosa: del grupo más hondo al más externo.
static void entries_sort(Vec<Entry>& e, const Lens& lens)
{
	int deepest = 0; for (u32 i = 0; i < groups.count; i++) { int d = 1; for (Group* g = group_find(groups[i].parent); g && d < 32; g = group_find(g->parent)) d++; groups[i].depth = d; if (d > deepest) deepest = d; }
	for (int d = deepest; d > 0; d--) {
		bool any = false; for (u32 i = 0; i < e.count && !any; i++) { const Group* g = group_find(e[i].group); any = g && g->depth == d; }
		if (!any) continue;
		std::sort(e.data, e.data + e.count, EntryGroupOrder()); u32 last = 0, rank = 0;
		for (u32 i = 0; i < e.count; i++) {
			const Group* g = group_find(e[i].group); if (!g || g->depth != d) continue;
			if (g->id != last) { last = g->id; rank = 0; }
			e[i].inner = rank++; e[i].key = render_sort_key(3000, g->layer_value, g->order, 0, lens_distance(lens, g->position), 0, 0); e[i].key.plain = 1; e[i].key.tie = 0xFFF00000u | (g->id & 0xFFFFF); e[i].group = g->parent;
		}
	}
	for (u32 i = 0; i < e.count; i++) e[i].group = 0;
	std::sort(e.data, e.data + e.count, EntryOrder());
}

static bool box_outside(const float (*planes)[4], const RBounds& b)
{
	for (int i = 0; i < 6; i++) { const float* p = planes[i]; const float r = fabsf(p[0]) * b.extents[0] + fabsf(p[1]) * b.extents[1] + fabsf(p[2]) * b.extents[2]; if (p[0] * b.center[0] + p[1] * b.center[1] + p[2] * b.center[2] + p[3] + r < 0.0f) return true; }
	return false;
}

// El sombreador de serie de los sprites es el que llevan los fondos y las piezas de decorado. Los datos ponen un fondo así en el mismo
// plano, capa y orden que el esqueleto que va encima, y detrás de él en la jerarquía: solo se ve lo que se espera si el sprite va antes.
static bool sprite_plain(RMaterial h)
{
	static RNameId name; if (!name) name = render_name_id("Sprites/Default");
	const Material* m = material_get(h); const Shader* s = m ? shader_get(m->shader) : NULL; return s && s->name == name;
}

static void entries_gather(Vec<Entry>& out, RCamera camera, const RCameraState& s, const Lens& lens, const RMatrix& clip)
{
	float planes[6][4]; for (int i = 0; i < 6; i++) for (int c = 0; c < 4; c++) planes[i][c] = clip.m[c * 4 + 3] + (i & 1 ? -1.0f : 1.0f) * clip.m[c * 4 + (i >> 1)];
	out.count = 0; bool masked = false; u32 arrival = 0; Entry e; memset(&e, 0, sizeof e);
	for (u32 i = 0; i < renderers.top; i++) {
		Renderer* r = renderers.at(i); if (!r || !r->visible || !(s.culling_mask >> r->layer & 1) || (r->has_bounds && box_outside(planes, r->bounds))) continue;
		e.renderer = r; e.group = r->group; e.inner = 0; e.index = i; e.part = 0; arrival++;
		const float* pivot = &r->matrix.m[12]; const float* at = r->has_bounds && !(r->kind == RRENDERER_SPRITE && r->sprite.sort_by_pivot) ? r->bounds.center : pivot; const float distance = lens_distance(lens, at);
		if (r->kind == RRENDERER_SPRITE) {
			if (r->stale) sprite_bake(r);
			if (!r->baked.count || !r->indices.count || (r->baked[0].color & 255) == 0) { r->seen = frame.number; continue; }
			if (r->sprite.mask_interaction) masked = true;
			e.kind = ENTRY_SPRITE; e.material = r->materials.count && r->materials[0] ? r->materials[0] : material_default(false); e.key = render_sort_key(render_material_queue(e.material), r->layer_value, r->order, 0, distance, e.material, arrival); if (sprite_plain(e.material)) e.key.plain = 0; out.push(e);
		} else if (r->kind == RRENDERER_SPRITE_MASK) {
			// Abre antes que nada, o justo detrás del orden de atrás; cierra justo detrás del de delante.
			e.material = 0; e.kind = ENTRY_MASK_OPEN; memset(&e.key, 0, sizeof e.key); e.key.major = 0x80000000u; const RSpriteMaskState& m = r->mask;
			if (m.custom_range) { e.key = render_sort_key(3000, m.back_layer, m.back_order, 0, 0, 0, arrival); e.key.minor = 0xFFFFFFFFu; e.key.distance = 1; }
			out.push(e); e.kind = ENTRY_MASK_CLOSE; memset(&e.key, 0xFF, sizeof e.key); if (m.custom_range) { e.key = render_sort_key(3000, m.front_layer, m.front_order, 0, 0, 0, arrival); e.key.minor = 0xFFFFFFFFu; e.key.distance = 0; }
			out.push(e);
		} else if (r->kind == RRENDERER_DYNAMIC) {
			if (r->dynamic_frame != frame.number || !r->index_count) continue;
			if (r->sprite.mask_interaction) masked = true;
			e.kind = ENTRY_DYNAMIC; e.material = r->materials.count && r->materials[0] ? r->materials[0] : material_default(false); e.key = render_sort_key(render_material_queue(e.material), r->layer_value, r->order, 0, distance, e.material, arrival); out.push(e);
		} else {
			const Mesh* m = mesh_get(r->mesh); e.kind = ENTRY_MESH; if (!m) continue;
			// Las submallas de un objeto van en su orden, también con materiales alternados (un esqueleto con dos páginas de textura): todas llevan
			// en la clave el primer material, y desempata el número de submalla.
			RMaterial lead = 0;
			for (u32 k = 0; k < r->materials.count; k++) if (r->materials[k] && m->parts.count) {
				if (!lead) lead = r->materials[k];
				e.part = (u16)k; e.inner = k; e.material = r->materials[k]; e.key = render_sort_key(render_material_queue(e.material), r->layer_value, r->order, 0, distance, lead, arrival); out.push(e);
			}
		}
	}
	e.renderer = NULL; e.group = e.inner = 0; e.part = 0;
	if (!masked) { u32 n = 0; for (u32 i = 0; i < out.count; i++) if (out[i].kind != ENTRY_MASK_OPEN && out[i].kind != ENTRY_MASK_CLOSE) out[n++] = out[i]; out.count = n; }
	for (u32 i = 0; i < canvas_count(); i++) {
		int layer_value, order; float position[3]; if (!canvas_visible(i, camera, s.culling_mask, &layer_value, &order, position)) continue;
		// Un poco más cerca de lo que está: unas partículas en el mismo plano, capa y orden van detrás, aunque su distancia traiga error de redondeo.
		const float away = lens_distance(lens, position);
		e.kind = ENTRY_CANVAS; e.index = i; e.material = 0; e.key = render_sort_key(3000, layer_value, order, 0, away - (fabsf(away) * 1e-5f + 0.001f), 0, ++arrival); out.push(e);
	}
	for (u32 i = 0; i < queued.count; i++) {
		const Queued& q = queued[i]; if (!(s.culling_mask >> (q.layer & 31) & 1) || (q.camera && q.camera != camera)) continue;
		e.kind = ENTRY_QUEUED; e.index = i; e.material = q.material; e.key = render_sort_key(render_material_queue(q.material), 0, 0, 0, lens_distance(lens, &q.matrix.m[12]), q.material, ++arrival); out.push(e);
	}
	if (out.count > frame.config.max_draws && frame.config.max_draws) { XLOG_ONCE("xenos: una cámara pasa de %u dibujos; siguen todos", (unsigned)frame.config.max_draws); }
}

// ---- Envío
bool mesh_geometry(Mesh* m, int submesh, Geometry* g)
{
	if (!m || submesh < 0 || (u32)submesh >= m->parts.count || !mesh_upload(m)) return false;
	const RSubMesh& p = m->parts[(u32)submesh]; static const u8 kinds[] = { XSDK_PRIMITIVE_TRIANGLE_LIST, XSDK_PRIMITIVE_TRIANGLE_STRIP, 13, XSDK_PRIMITIVE_LINE_LIST, XSDK_PRIMITIVE_LINE_STRIP, XSDK_PRIMITIVE_POINT_LIST };      // 13: cuadriláteros, que xsdk no nombra
	if (!p.index_count || p.first_index + p.index_count > m->index_count || p.base_vertex >= m->vertex_count) return false;
	g->layout = m->layout; g->address = m->vertex_address + p.base_vertex * m->stride; g->bytes = (m->vertex_count - p.base_vertex) * m->stride; g->indices = m->index_address + p.first_index * 2; g->count = p.index_count; g->primitive = kinds[p.topology >= 0 && p.topology < 6 ? p.topology : 0]; return true;
}
static u32 sprite_state(const Renderer* r) { return r->sprite.mask_interaction == RMASK_INSIDE ? STATE_MASK_INSIDE : r->sprite.mask_interaction == RMASK_OUTSIDE ? STATE_MASK_OUTSIDE : 0; }

static struct { const Entry* items[512]; u32 count, vertices, indices; } batch;
static bool batch_fits(const Entry& e)
{
	if (!batch.count) return true;
	const Renderer *a = batch.items[0]->renderer, *b = e.renderer;
	return batch.count < 512 && batch.items[0]->material == e.material && a->sprite.texture == b->sprite.texture && a->sprite.alpha_texture == b->sprite.alpha_texture && a->sprite.mask_interaction == b->sprite.mask_interaction && a->block.empty() && b->block.empty() &&
		batch.vertices + b->baked.count <= 65535 && batch.indices + b->indices.count <= 65532;
}
enum { PASS_CAMERA = -1, PASS_EVERY = -2 };             // los pases que tocan a una cámara, o todos los que se pueden dibujar
static bool part_draw(Renderer* r, RMaterial material, u32 part, int pass, u32 state);
// Un sombreador propio del juego puede leer la posición del vértice sin transformar: el de la estela de las notas largas borra
// con ella lo ya recorrido. En Unity esos sprites llevan material propio y no se juntan, así que conservan su espacio. Aquí se
// reconocen porque no piden el color del vértice, que es lo único que se perdería al no hornearlos.
static u32 local_sprites;
uint32_t render_local_sprites() { return local_sprites; }
static bool batch_local()
{
	const Material* m = material_get(batch.items[0]->material); const Shader* s = m ? shader_get(m->shader) : NULL; if (!s || !s->supported || s->inputs >> RCHANNEL_COLOR & 1) return false;
	for (u32 k = 0; k < batch.count; k++) { const RSpriteState& p = batch.items[k]->renderer->sprite; if (p.draw_mode != RSPRITE_SIMPLE || p.flip_x || p.flip_y || p.alpha_texture) return false; }
	return true;
}
static void batch_flush()
{
	if (!batch.count) return;
	if (batch_local()) {
		const u32 count = batch.count; local_sprites += count; batch.count = batch.vertices = batch.indices = 0;
		for (u32 k = 0; k < count; k++) { const Entry& e = *batch.items[k]; part_draw(e.renderer, e.material, 0, -1, sprite_state(e.renderer)); }
		return;
	}
	const Entry& first = *batch.items[0]; const Renderer* r = first.renderer; Geometry g; g.layout = LAYOUT_SPRITE; g.bytes = batch.vertices * sizeof(SpriteVertex); g.count = batch.indices; g.primitive = XSDK_PRIMITIVE_TRIANGLE_LIST;
	volatile u32* v = ring_alloc(g.bytes, &g.address); volatile u32* o = v ? ring_alloc((batch.indices * 2 + 3) & ~3u, &g.indices) : NULL;
	if (v && o) {
		u32 base = 0, pair = 0, n = 0;
		for (u32 k = 0; k < batch.count; k++) {
			Renderer* s = batch.items[k]->renderer; const u32* from = (const u32*)s->baked.data; const u32 words = s->baked.count * 6;
			if (words >= 64) memcpy((void*)v, (const void*)from, words * 4); else for (u32 i = 0; i < words; i++) v[i] = from[i];
			v += words;
			for (u32 i = 0; i < s->indices.count; i++) { pair = pair << 16 | (s->indices[i] + base); if (n++ & 1) *o++ = pair; }
			base += s->baked.count;
		}
		if (n & 1) *o = pair << 16;
		draw_values_reset(); draw_textures(r->sprite.texture, r->sprite.alpha_texture); const float external = r->sprite.alpha_texture ? 1.0f : 0.0f; draw_value(DRAW_EXTERNAL_ALPHA, &external, 1);
		draw_state.block = r->block.empty() ? NULL : &r->block; draw_material(first.material, r->sprite.alpha_texture ? KEYWORD_EXTERNAL_ALPHA : 0, sprite_state(r), &g, 1); draw_state.block = NULL;
	}
	batch.count = batch.vertices = batch.indices = 0;
}
static RMaterial mask_material() { static RMaterial m; if (!material_get(m)) m = render_material_create(render_shader_find("Sprites/Mask")); return m; }

static bool part_draw(Renderer* r, RMaterial material, u32 part, int pass, u32 state)
{
	Geometry g; const bool world = r->kind == RRENDERER_DYNAMIC; Mesh* m = world ? NULL : mesh_get(r->kind == RRENDERER_SPRITE ? r->sprite.mesh : r->kind == RRENDERER_SPRITE_MASK ? r->mask.mesh : r->mesh);
	if (world) { g.layout = LAYOUT_DYNAMIC; g.address = r->address; g.bytes = r->vertex_count * sizeof(RDynamicVertex); g.indices = r->index_address; g.count = r->index_count; g.primitive = XSDK_PRIMITIVE_TRIANGLE_LIST; if (r->dynamic_frame != frame.number || !g.count) return false; }
	else if (!m || !mesh_geometry(m, (int)(part < m->parts.count ? part : m->parts.count - 1), &g)) return false;
	draw_values_reset(); if (!world) draw_object(&r->matrix);
	if (r->kind == RRENDERER_SPRITE) { draw_value(DRAW_RENDERER_COLOR, r->sprite.color, 4); const float flip[4] = { r->sprite.flip_x ? -1.0f : 1.0f, r->sprite.flip_y ? -1.0f : 1.0f, 1, 1 }; draw_value(DRAW_FLIP, flip, 4); draw_textures(r->sprite.texture, r->sprite.alpha_texture); }
	if (r->kind == RRENDERER_SPRITE_MASK) draw_textures(r->mask.texture, 0);
	const Sheet* own = part < r->part_blocks.count && !r->part_blocks[part].empty() ? &r->part_blocks[part] : r->block.empty() ? NULL : &r->block; draw_state.block = own;
	if (pass >= 0) draw_geometry(material, (u32)pass, 0, state, g); else draw_material(material, 0, state, &g, 1, pass == PASS_EVERY);
	draw_state.block = NULL; draw_textures(0, 0); return true;
}
bool renderer_draw(RRenderer h, RMaterial material, int submesh, int pass) { Renderer* r = renderers.get(h); return r && part_draw(r, material ? material : r->materials.count ? r->materials[0] : material_default(false), submesh > 0 ? (u32)submesh : 0, pass < 0 ? (int)PASS_EVERY : pass, r->kind == RRENDERER_SPRITE ? sprite_state(r) : 0); }

static void entry_draw(const Entry& e)
{
	if (e.kind == ENTRY_SPRITE) { if (!batch_fits(e)) batch_flush(); batch.items[batch.count++] = &e; batch.vertices += e.renderer->baked.count; batch.indices += e.renderer->indices.count; e.renderer->seen = frame.number; return; }
	if (tracing == 2) XLOG("  rastro: clase=%d indice=%u grupo=%u orden=%08x %08x material=%u", (int)e.kind, (unsigned)e.index, (unsigned)e.group, (unsigned)e.key.major, (unsigned)e.key.minor, (unsigned)e.material);
	batch_flush(); if (e.renderer) e.renderer->seen = frame.number;
	if (e.kind == ENTRY_CANVAS) canvas_draw(e.index, 0);
	else if (e.kind == ENTRY_QUEUED) {
		const Queued& q = queued[e.index]; Geometry g; if (!mesh_geometry(mesh_get(q.mesh), q.submesh < 0 ? 0 : q.submesh, &g)) return;
		draw_values_reset(); draw_object(&q.matrix); draw_state.block = q.block.empty() ? NULL : &q.block; draw_material(q.material, 0, 0, &g, 1); draw_state.block = NULL;
	} else if (e.kind == ENTRY_MASK_OPEN || e.kind == ENTRY_MASK_CLOSE) part_draw(e.renderer, mask_material(), 0, 0, e.kind == ENTRY_MASK_OPEN ? STATE_MASK_OPEN : STATE_MASK_CLOSE);
	else part_draw(e.renderer, e.material, e.part, -1, e.kind == ENTRY_DYNAMIC ? sprite_state(e.renderer) : 0);
}

// ---- Una cámara. Los índices son los de CameraEvent; los de rutas que no hay (aplazada, sombras) no llegan nunca.
struct Stage { RTexture target; RRect rect; bool whole; View view; };
static void stage_set(const Stage& s) { target_set(s.target); if (!s.whole) target_viewport(&s.rect); view_set(s.view); }
static void events_run(RCamera h, int from, int to, const Stage& stage)
{
	Camera* c = cameras.get(h); bool ran = false;
	for (int e = from; c && e <= to; e++) for (u32 i = 0; i < c->events.count; i++) if (c->events[i].when == e) { commands_run(c->events[i].commands, stage.target); ran = true; c = cameras.get(h); if (!c) break; }
	if (ran) stage_set(stage);
}

void render_camera_render(RCamera h)
{
	Camera* c = cameras.get(h); if (!c || !frame.open) return;
	if (nesting == 2) { XLOG_ONCE("xenos: Camera.Render dentro de otra que ya está dentro de otra; se omite"); return; }
	if (callbacks.pre_cull) { callbacks.pre_cull(c->state.owner); if (!(c = cameras.get(h))) return; }
	RCameraState s = c->state; const bool effect = c->image_effect && callbacks.render_image; RTexture final_target = 0; Stage stage; u32 w = 0, h_px = 0; RRect rect = { 0, 0, 0, 0 };
	const auto place = [&]() -> bool {
		final_target = texture_get(s.target) ? s.target : 0; target_set(final_target); target_size(&w, &h_px);
		float x0 = s.rect.x, y0 = s.rect.y, x1 = s.rect.x + s.rect.w, y1 = s.rect.y + s.rect.h; x0 = x0 < 0 ? 0 : x0; y0 = y0 < 0 ? 0 : y0; x1 = x1 > 1 ? 1 : x1; y1 = y1 > 1 ? 1 : y1; if (x1 <= x0 || y1 <= y0) return false;
		rect.x = floorf(x0 * (float)w + 0.5f); rect.y = floorf(y0 * (float)h_px + 0.5f); rect.w = floorf(x1 * (float)w + 0.5f) - rect.x; rect.h = floorf(y1 * (float)h_px + 0.5f) - rect.y; if (rect.w < 1.0f || rect.h < 1.0f) return false;
		stage.target = final_target; stage.rect = rect; stage.whole = rect.w == (float)w && rect.h == (float)h_px; camera_view(&s, (u32)rect.w, (u32)rect.h, &stage.view); return true;
	};
	if (!place()) return;
	RTexture source = 0;
	if (effect) {
		const RTargetDesc d = { (u32)rect.w, (u32)rect.h, (int)RFORMAT_RGBA8, 24, 1, RFILTER_BILINEAR, RWRAP_CLAMP };      // ni con HDR: la GPU no filtra bien las medias precisiones
		 source = render_target_temporary(&d);
		if (source) { stage.target = source; stage.whole = true; if (s.clear_flags == RCLEAR_NOTHING || s.clear_flags == RCLEAR_DEPTH) render_blit(final_target ? final_target : 0, source, 0, 0); }
	}
	stage_set(stage);
	if (callbacks.pre_render) {
		callbacks.pre_render(s.owner); if (!(c = cameras.get(h))) return;
		// Un guion puede desviar aquí la cámara a otra textura; devolverla a su sitio en OnPostRender no debe deshacer este dibujo.
		if (c->state.target != s.target) { s.target = c->state.target; if (source) final_target = texture_get(s.target) ? s.target : 0; else if (!place()) return; }
		stage_set(stage);
	}
	events_run(h, 0, 9, stage);
	if (s.clear_flags != RCLEAR_NOTHING) target_clear(NULL, s.clear_flags == RCLEAR_DEPTH ? NULL : s.background, true, 1.0f);      // el cielo no llega a este módulo: se borra con el color
	Lens lens; memcpy(lens.position, s.position, 12); memcpy(lens.forward, s.forward, 12); memcpy(lens.axis, s.sort_axis, 12); lens.mode = s.sort_mode ? s.sort_mode : s.orthographic ? 2 : 1;
	RMatrix clip; matrix_mul(&clip, &stage.view.projection, &stage.view.view); Vec<Entry>& list = lists[nesting++]; entries_gather(list, h, s, lens, clip); entries_sort(list, lens);
	if (tracing == 2) XLOG("rastro: camara %u profundidad=%.1f mascara=%08x borra=%d lista=%u destino=%u rect=%.0f %.0f %.0f %.0f", (unsigned)h, (double)s.depth, (unsigned)s.culling_mask, s.clear_flags, (unsigned)list.count, (unsigned)stage.target, (double)rect.x, (double)rect.y, (double)rect.w, (double)rect.h);
	u32 i = 0; events_run(h, 10, 10, stage); for (; i < list.count && !(list[i].key.major >> 31); i++) entry_draw(list[i]);
	batch_flush(); if (s.depth_texture) target_depth_grab();
	events_run(h, 11, 16, stage); for (; i < list.count; i++) entry_draw(list[i]);
	batch_flush(); nesting--; events_run(h, 17, 18, stage);
	if (callbacks.post_render) { callbacks.post_render(s.owner); c = cameras.get(h); if (c && !source && c->state.target != s.target) { s.target = c->state.target; if (!place()) return; } stage_set(stage); }
	if (source) {
		target_flush(); target_set(final_target); if (!stage.whole || rect.w != (float)w || rect.h != (float)h_px) target_viewport(&rect);
		if (!callbacks.render_image(s.owner, source, final_target)) render_blit(source, final_target, 0, 0);
		render_target_release_temporary(source); stage.target = final_target;
	}
	events_run(h, 19, 20, stage); target_set(0);
}

struct CameraRank { float depth; u32 arrival; RCamera camera; bool operator<(const CameraRank& o) const { return depth != o.depth ? depth < o.depth : arrival < o.arrival; } };
void cameras_draw()
{
	static Vec<CameraRank> order; order.count = 0;
	for (u32 i = 0; i < cameras.top; i++) { const Camera* c = cameras.at(i); if (c && c->state.enabled) { const CameraRank r = { c->state.depth, i, cameras.handle(i) }; order.push(r); } }
	if (tracing) { tracing = 2; canvases_trace(); }
	std::sort(order.data, order.data + order.count); for (u32 i = 0; i < order.count; i++) render_camera_render(order[i].camera);
}

void scene_visibility()
{
	if (tracing == 2) tracing = 0;
	for (u32 i = 0; i < renderers.top; i++) {
		Renderer* r = renderers.at(i); if (!r) continue;
		const bool now = r->seen == frame.number; if (now == r->shown) continue;
		r->shown = now; if (callbacks.became_visible) callbacks.became_visible(r->owner, now);
	}
}

void render_draw_mesh(RMesh mesh, const RMatrix* matrix, RMaterial material, int layer, RCamera camera, int submesh, RBlock block)
{
	Queued q; memset(&q, 0, sizeof q); q.mesh = mesh; q.matrix = *matrix; q.material = material; q.layer = layer; q.camera = camera; q.submesh = submesh; const Sheet* b = block_get(block); if (b) q.block.copy(*b);
	queued.push(q);
}
void scene_queued_clear() { for (u32 i = 0; i < queued.count; i++) queued[i].block.drop(); queued.count = 0; }

// ---- Luces: la direccional más importante y el ambiente. Las demás pedirían los pases ForwardAdd.
static RLightState main_light; static bool has_light; static RVec4 probe[7];
void render_lights_set(const RLightState* lights, uint32_t count, const RVec4 ambient[7])
{
	has_light = false; float best = -1.0f;
	for (u32 i = 0; i < count; i++) { const float power = lights[i].color[0] + lights[i].color[1] + lights[i].color[2]; if (lights[i].type != 1) { XLOG_ONCE("xenos: luz de tipo %d sin dibujar: solo se usa la direccional principal", lights[i].type); continue; } if (power > best) { best = power; main_light = lights[i]; has_light = true; } }
	if (ambient) memcpy(probe, ambient, sizeof probe);
}
void lights_apply()
{
	static RNameId n[11]; if (!n[0]) { static const char* const t[] = { "unity_SHAr", "unity_SHAg", "unity_SHAb", "unity_SHBr", "unity_SHBg", "unity_SHBb", "unity_SHC", "_WorldSpaceLightPos0", "_LightColor0", "glstate_lightmodel_ambient", "unity_OcclusionMaskSelector" }; for (u32 i = 11; i-- > 0;) n[i] = render_name_id(t[i]); }
	for (u32 i = 0; i < 7; i++) globals_set(n[i], &probe[i].x, 1);
	const float direction[4] = { has_light ? -main_light.forward[0] : 0, has_light ? -main_light.forward[1] : 0, has_light ? -main_light.forward[2] : 1, 0 }, none[4] = { 0, 0, 0, 0 }, ambient[4] = { probe[0].w, probe[1].w, probe[2].w, 1 }, mask[4] = { 1, 0, 0, 0 };
	globals_set(n[7], direction, 1); globals_set(n[8], has_light ? main_light.color : none, 1); globals_set(n[9], ambient, 1); globals_set(n[10], mask, 1);
}
void render_time_set(float t, float dt, float smooth)
{
	const float time[4] = { t / 20.0f, t, t * 2.0f, t * 3.0f }, s[4] = { sinf(t / 8), sinf(t / 4), sinf(t / 2), sinf(t) }, c[4] = { cosf(t / 8), cosf(t / 4), cosf(t / 2), cosf(t) }, d[4] = { dt, dt > 0 ? 1 / dt : 0, smooth, smooth > 0 ? 1 / smooth : 0 };
	globals_set(render_name_id("_Time"), time, 1); globals_set(render_name_id("_SinTime"), s, 1); globals_set(render_name_id("_CosTime"), c, 1); globals_set(render_name_id("unity_DeltaTime"), d, 1);
}
void scene_open() { nesting = 0; memset(&batch, 0, sizeof batch); }
void scene_close() { scene_queued_clear(); }
