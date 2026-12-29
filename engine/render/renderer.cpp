// Renderer, SpriteRenderer, SpriteMask, MeshFilter, MeshRenderer y las clases de línea y estela.
// Cada fotograma se recorren los activos y se manda al dibujo solo lo que cambió.
#include "render.h"

namespace
{
MuseArray<MuseId> active_list;
struct Foreign { MuseId id; RendererExtra* extra; };
MuseArray<Foreign> foreign;                          // ordenada por id
struct Visibility { MuseId id; bool visible; };
MuseArray<Visibility> queue;

bool own_class(const MuseRenderer* r)
{
	switch (r->type->class_id) { case MUSE_CLASS_MeshRenderer: case MUSE_CLASS_SpriteRenderer: case MUSE_CLASS_SpriteMask: case CLASS_LineRenderer: case CLASS_TrailRenderer: return true; }
	return false;
}
uint32_t foreign_at(MuseId id)
{
	uint32_t a = 0, b = foreign.count;
	while (a < b) { const uint32_t m = (a + b) / 2; if (foreign[m].id < id) a = m + 1; else b = m; }
	return a;
}
void extra_defaults(RendererExtra* e) { e->cast_shadows = e->receive_shadows = e->light_probes = e->reflection_probes = 1; }
void extra_free(RendererExtra* e)
{
	block_free(e->block);
	for (uint32_t i = 0; i < e->sub_blocks.count; i++) block_free(e->sub_blocks[i]);
	e->sub_blocks.clear();
	e->block = NULL;
}

// Caja de mundo de una caja propia: cada eje reparte su media extensión.
void bounds_world(const MuseMatrix4x4* m, const MuseBounds& b, MuseBounds* o)
{
	const float* k = (const float*)m;
	const float *c = &b.m_Center.x, *e = &b.m_Extents.x;
	for (int i = 0; i < 3; i++)
	{
		(&o->m_Center.x)[i] = k[i] * c[0] + k[4 + i] * c[1] + k[8 + i] * c[2] + k[12 + i];
		(&o->m_Extents.x)[i] = __builtin_fabsf(k[i]) * e[0] + __builtin_fabsf(k[4 + i]) * e[1] + __builtin_fabsf(k[8 + i]) * e[2];
	}
}
MeshFilterData* filter_of(const MuseRenderer* r) { return r->game_object ? (MeshFilterData*)muse_component_get_native(r->game_object, MUSE_CLASS_MeshFilter) : NULL; }

void bounds_local(const MuseRenderer* r, MuseBounds* o)
{
	memset(o, 0, sizeof(*o));
	switch (r->type->class_id)
	{
		case MUSE_CLASS_SpriteRenderer:
		{
			const SpriteRendererData* d = (const SpriteRendererData*)r;
			const SpriteData* s = muse_ref<SpriteData>(d->sprite);
			if (s == NULL) return;
			*o = s->bounds;
			if (d->draw_mode != RSPRITE_SIMPLE && s->rect.m_Width > 0 && s->rect.m_Height > 0)
			{
				o->m_Center.x = (0.5f - s->pivot.x / s->rect.m_Width) * d->size.x;
				o->m_Center.y = (0.5f - s->pivot.y / s->rect.m_Height) * d->size.y;
				o->m_Extents.x = __builtin_fabsf(d->size.x) * 0.5f;
				o->m_Extents.y = __builtin_fabsf(d->size.y) * 0.5f;
			}
			if (d->flip_x) o->m_Center.x = -o->m_Center.x;
			if (d->flip_y) o->m_Center.y = -o->m_Center.y;
			return;
		}
		case MUSE_CLASS_SpriteMask: if (const SpriteData* s = muse_ref<SpriteData>(((const SpriteMaskData*)r)->sprite)) *o = s->bounds; return;
		case MUSE_CLASS_MeshRenderer:
		{
			const MeshFilterData* f = filter_of(r);
			if (const MuseMesh* m = f ? muse_ref<MuseMesh>(f->mesh) : NULL) *o = m->bounds;
			return;
		}
	}
}
bool renderer_bounds(MuseRenderer* r)                // devuelve si cambió
{
	RendererExtra* e = renderer_extra(r);
	MuseTransform* t = r->game_object ? r->game_object->transform : NULL;
	if (!own_class(r) || t == NULL) return false;
	MuseBounds local;
	bounds_local(r, &local);
	const MuseMatrix4x4* world = muse_transform_world(t);
	MuseBounds now;
	bounds_world(world, local, &now);
	e->local = local;
	if (memcmp(&now, &r->bounds, sizeof(now)) == 0) return false;
	r->bounds = now;
	return true;
}

void send_materials(MuseRenderer* r)
{
	RMaterial small[16];
	const uint32_t n = r->materials.count;
	RMaterial* list = n <= 16 ? small : (RMaterial*)muse_alloc(n * sizeof(RMaterial), MUSE_MEM_MISC);
	for (uint32_t i = 0; i < n; i++) list[i] = muse_material_handle(r->materials[i]);
	render_renderer_materials(r->handle, list, n);
	if (list != small) muse_free(list);
}
void send_sprite(SpriteRendererData* d)
{
	RSpriteState s;
	memset(&s, 0, sizeof(s));
	SpriteData* p = muse_ref<SpriteData>(d->sprite);
	if (p)
	{
		s.mesh = sprite_mesh(p);
		s.texture = muse_texture_handle(p->texture);
		s.alpha_texture = muse_texture_handle(p->alpha_texture);
		const float k = p->pixels_per_unit > 0 ? 1 / p->pixels_per_unit : 0;
		const RVec4 border = { p->border.x * k, p->border.y * k, p->border.z * k, p->border.w * k };        // en unidades, como size
		s.border = border;
		memcpy(&s.outer_uv, &p->outer_uv, 16);
		memcpy(&s.inner_uv, &p->inner_uv, 16);
		if (p->rect.m_Width > 0 && p->rect.m_Height > 0) { s.pivot.x = p->pivot.x / p->rect.m_Width; s.pivot.y = p->pivot.y / p->rect.m_Height; }
	}
	memcpy(s.color, &d->color, 16);
	s.flip_x = d->flip_x;
	s.flip_y = d->flip_y;
	s.draw_mode = d->draw_mode;
	s.size.x = d->size.x;
	s.size.y = d->size.y;
	s.tile_mode = d->tile_mode;
	s.mask_interaction = d->mask_interaction;
	s.sort_by_pivot = d->sort_point;
	render_sprite_set(d->handle, &s);
}
void send_mask(SpriteMaskData* d)
{
	RSpriteMaskState s;
	memset(&s, 0, sizeof(s));
	if (SpriteData* p = muse_ref<SpriteData>(d->sprite)) { s.mesh = sprite_mesh(p); s.texture = muse_texture_handle(p->texture); }
	s.alpha_cutoff = d->cutoff;
	s.custom_range = d->custom_range;
	s.front_layer = muse_sorting_layer_value(d->front_layer);
	s.front_order = d->front_order;
	s.back_layer = muse_sorting_layer_value(d->back_layer);
	s.back_order = d->back_order;
	render_sprite_mask_set(d->handle, &s);
}
void send_blocks(MuseRenderer* r, RendererExtra* e)
{
	render_renderer_block(r->handle, e->block ? e->block->handle : 0, -1);
	for (uint32_t i = 0; i < e->sub_blocks.count; i++) render_renderer_block(r->handle, e->sub_blocks[i] ? e->sub_blocks[i]->handle : 0, i);
	e->block_dirty = false;
}
void renderer_sync(MuseRenderer* r)
{
	RendererExtra* e = renderer_extra(r);
	const bool fresh = r->handle == 0;
	if (muse_renderer_handle(r) == 0 || r->game_object == NULL || r->game_object->transform == NULL) return;
	const uint32_t epoch = resource_epoch;
	const bool changed = fresh || r->dirty || e->epoch != epoch;
	if (fresh || e->layer != r->game_object->layer) render_renderer_layer(r->handle, e->layer = r->game_object->layer);
	if (changed)
	{
		e->epoch = epoch;
		send_materials(r);
		render_renderer_sorting(r->handle, muse_sorting_layer_value(r->sorting_layer), r->sorting_order);
		if (r->type->class_id == MUSE_CLASS_SpriteRenderer) send_sprite((SpriteRendererData*)r);
		else if (r->type->class_id == MUSE_CLASS_SpriteMask) send_mask((SpriteMaskData*)r);
	}
	bool moved = false;
	if (r->type->class_id == MUSE_CLASS_MeshRenderer)
	{
		MeshRendererData* d = (MeshRendererData*)r;
		const MeshFilterData* f = filter_of(r);
		const RMesh mesh = f ? muse_mesh_handle(f->mesh) : 0;     // sube los datos si cambiaron
		if (fresh || mesh != d->sent_mesh) render_mesh_renderer_set(r->handle, d->sent_mesh = mesh);
		const MuseMesh* m = f ? muse_ref<MuseMesh>(f->mesh) : NULL;
		moved = m && memcmp(&m->bounds, &e->local, sizeof(m->bounds)) != 0;
	}
	MuseTransform* t = r->game_object->transform;
	const bool transformed = fresh || r->version != t->version;
	if (transformed)
	{
		render_renderer_transform(r->handle, render_matrix(muse_transform_world(t)));
		r->version = t->version;
	}
	if (transformed || changed || moved)
		if (renderer_bounds(r) || fresh || !own_class(r)) render_renderer_bounds(r->handle, (const RBounds*)&r->bounds);
	if (e->block_dirty)
	{
		send_blocks(r, e);
		if (r->type->class_id == MUSE_CLASS_SpriteMask) send_mask((SpriteMaskData*)r);     // el corte viaja en el mismo bloque
	}
	r->dirty = false;
}
}

static void active_remove(uint32_t at)                // el último pasa a su sitio
{
	active_list.remove_swap(at);
	MuseRenderer* moved = at < active_list.count ? muse_ref<MuseRenderer>(active_list[at]) : NULL;
	if (moved) renderer_extra(moved)->slot = at + 1;
}

RendererExtra* renderer_extra(MuseRenderer* r)
{
	if (own_class(r)) return &((RendererData*)r)->extra;
	uint32_t at = foreign_at(r->id);
	if (at < foreign.count && foreign[at].id == r->id) return foreign[at].extra;
	const Foreign f = { r->id, (RendererExtra*)muse_alloc(sizeof(RendererExtra), MUSE_MEM_OBJECT) };
	extra_defaults(f.extra);
	foreign.push(f, MUSE_MEM_OBJECT);
	memmove(&foreign[at + 1], &foreign[at], (foreign.count - 1 - at) * sizeof(Foreign));
	foreign[at] = f;
	return f.extra;
}

void renderers_sync()
{
	for (uint32_t i = active_list.count; i-- > 0; )
	{
		MuseRenderer* r = muse_ref<MuseRenderer>(active_list[i]);
		if (r) renderer_sync(r); else active_remove(i);
	}
}
void renderer_visible(MuseId id, bool visible) { const Visibility v = { id, visible }; queue.push(v, MUSE_MEM_MISC); }
void renderers_visibility()
{
	for (uint32_t i = 0; i < queue.count; i++)       // los mensajes pueden crear y destruir: se busca cada uno otra vez
	{
		const Visibility v = queue[i];
		MuseRenderer* r = muse_ref<MuseRenderer>(v.id);
		if (r == NULL || r->visible == v.visible) continue;
		r->visible = v.visible;
		if (r->game_object) muse_message_object(r->game_object, v.visible ? MUSE_MSG_OnBecameVisible : MUSE_MSG_OnBecameInvisible, false);
	}
	queue.count = 0;
}

// ---- Parte común
void muse_renderer_construct(MuseRenderer* r)
{
	r->enabled = true;
	r->dirty = true;
	if (own_class(r)) extra_defaults(&((RendererData*)r)->extra);
}
bool muse_renderer_read(MuseRenderer* r, MuseReader* reader)
{
	MuseReader* s = reader;
	read_component(s);
	r->enabled = muse_read_bool(s);
	uint8_t v[7];
	for (int i = 0; i < 7; i++) v[i] = muse_read_u8(s);
	muse_read_align(s);
	read_skip(s, 12 + 32);                           // capas de dibujo, prioridad, mapas de luz
	for (uint32_t n = muse_read_count(s, 12); n--; ) r->materials.push(muse_read_reference(s), MUSE_MEM_OBJECT);
	muse_read_align(s);
	read_skip(s, 4);
	muse_read_reference(s);                          // mallas unidas de antemano: no las hay
	const MuseId anchor = muse_read_reference(s);
	muse_read_reference(s); muse_read_align(s);
	r->sorting_layer = muse_read_i32(s);
	muse_read_u16(s);
	r->sorting_order = (int16_t)muse_read_u16(s);
	muse_read_align(s);
	r->dirty = true;
	if (own_class(r))
	{
		RendererExtra& e = ((RendererData*)r)->extra;
		e.cast_shadows = v[0]; e.receive_shadows = v[1]; e.motion_vectors = v[3]; e.light_probes = v[4]; e.reflection_probes = v[5];
		e.probe_anchor = anchor;
	}
	return !s->failed;
}
void muse_renderer_clone(MuseRenderer* to, const MuseRenderer* from, const MuseRemap* remap)
{
	to->enabled = from->enabled;
	to->sorting_layer = from->sorting_layer;
	to->sorting_order = from->sorting_order;
	to->materials.count = 0;
	for (uint32_t i = 0; i < from->materials.count; i++) to->materials.push(from->materials[i], MUSE_MEM_OBJECT);
	to->dirty = true;
	const RendererExtra* a = renderer_extra((MuseRenderer*)from);
	RendererExtra* b = renderer_extra(to);
	b->cast_shadows = a->cast_shadows; b->receive_shadows = a->receive_shadows; b->motion_vectors = a->motion_vectors;
	b->light_probes = a->light_probes; b->reflection_probes = a->reflection_probes;
	b->probe_anchor = remap ? muse_remap(remap, a->probe_anchor) : a->probe_anchor;
}
void muse_renderer_activate(MuseRenderer* r, bool active)
{
	active = active && r->enabled;
	RendererExtra* e = renderer_extra(r);
	r->running = active;                             // la jerarquía ya lo ha escrito: quien dice si está en la lista es slot
	if (active == (e->slot != 0)) return;
	if (active) { active_list.push(r->id, MUSE_MEM_OBJECT); e->slot = active_list.count; if (r->handle) render_renderer_enable(r->handle, 1); r->dirty = true; return; }
	const uint32_t at = e->slot - 1;
	e->slot = 0;
	active_remove(at);
	if (r->handle) render_renderer_enable(r->handle, 0);
	if (r->visible) renderer_visible(r->id, false);
}
void muse_renderer_visit(MuseRenderer* r, MuseVisitor* v) { for (uint32_t i = 0; i < r->materials.count; i++) muse_visit(v, r->materials[i]); }
void muse_renderer_destruct(MuseRenderer* r)
{
	muse_renderer_activate(r, false);
	if (r->handle) render_renderer_destroy(r->handle);
	r->handle = 0;
	r->materials.clear();
	if (own_class(r)) { extra_free(&((RendererData*)r)->extra); return; }
	const uint32_t at = foreign_at(r->id);
	if (at >= foreign.count || foreign[at].id != r->id) return;
	extra_free(foreign[at].extra);
	muse_free(foreign[at].extra);
	foreign.remove(at);
}
RRenderer muse_renderer_handle(MuseRenderer* r)
{
	if (r->handle) return r->handle;
	drawing_open();
	const int kind = r->type->class_id == MUSE_CLASS_SpriteRenderer ? RRENDERER_SPRITE : r->type->class_id == MUSE_CLASS_MeshRenderer ? RRENDERER_MESH : r->type->class_id == MUSE_CLASS_SpriteMask ? RRENDERER_SPRITE_MASK : RRENDERER_DYNAMIC;
	r->handle = render_renderer_create(kind, (const void*)(intptr_t)r->id);
	if (r->handle) render_renderer_enable(r->handle, r->running); else muse_warn_once("renderer: el dibujo no lo pudo crear", r->type->name);
	return r->handle;
}
static void construct_renderer(MuseObject* o) { muse_renderer_construct((MuseRenderer*)o); }
static bool read_renderer(MuseObject* o, MuseReader* r) { return muse_renderer_read((MuseRenderer*)o, r); }
static void clone_renderer(MuseObject* to, const MuseObject* from, const MuseRemap* remap) { muse_renderer_clone((MuseRenderer*)to, (const MuseRenderer*)from, remap); }
static void activate_renderer(MuseObject* o, bool active) { muse_renderer_activate((MuseRenderer*)o, active); }
static void visit_renderer(MuseObject* o, MuseVisitor* v) { muse_renderer_visit((MuseRenderer*)o, v); }
static void destruct_renderer(MuseObject* o) { muse_renderer_destruct((MuseRenderer*)o); }

// ---- SpriteRenderer
static void construct_sprite(MuseObject* o)
{
	SpriteRendererData* d = (SpriteRendererData*)o;
	muse_renderer_construct(d);
	d->color.r = d->color.g = d->color.b = d->color.a = d->size.x = d->size.y = 1;
	d->adaptive = 0.5f;
	d->extra.cast_shadows = d->extra.receive_shadows = 0;
}
static bool read_sprite(MuseObject* o, MuseReader* r)
{
	SpriteRendererData* d = (SpriteRendererData*)o;
	muse_renderer_read(d, r);
	d->sprite = muse_read_reference(r);
	d->color = read_color(r);
	d->flip_x = muse_read_bool(r);
	d->flip_y = muse_read_bool(r); muse_read_align(r);
	d->draw_mode = muse_read_i32(r);
	d->size = read_vector2(r);
	d->adaptive = muse_read_f32(r);
	d->tile_mode = muse_read_i32(r);
	muse_read_bool(r); muse_read_align(r);
	d->mask_interaction = muse_read_i32(r);
	d->sort_point = muse_read_i32(r);
	return !r->failed;
}
static void awake_sprite(MuseObject* o, int reason)
{
	SpriteRendererData* d = (SpriteRendererData*)o;
	if (reason == MUSE_AWAKE_CREATE && d->materials.count == 0) d->materials.push(muse_id(muse_material_builtin(0)), MUSE_MEM_OBJECT);
}
static void clone_sprite(MuseObject* to, const MuseObject* from, const MuseRemap* remap)
{
	SpriteRendererData* d = (SpriteRendererData*)to;
	const SpriteRendererData* s = (const SpriteRendererData*)from;
	muse_renderer_clone(d, s, remap);
	memcpy((char*)d + sizeof(RendererData), (const char*)s + sizeof(RendererData), sizeof(*d) - sizeof(RendererData));
}
static void visit_sprite(MuseObject* o, MuseVisitor* v) { visit_renderer(o, v); muse_visit(v, ((SpriteRendererData*)o)->sprite); }

// ---- SpriteMask
static void construct_mask(MuseObject* o) { muse_renderer_construct((MuseRenderer*)o); ((SpriteMaskData*)o)->cutoff = 0.2f; }
static bool read_mask(MuseObject* o, MuseReader* r)
{
	SpriteMaskData* d = (SpriteMaskData*)o;
	muse_renderer_read(d, r);
	d->sprite = muse_read_reference(r);
	d->cutoff = muse_read_f32(r);
	d->front_layer = muse_read_i32(r);
	d->back_layer = muse_read_i32(r);
	read_skip(r, 4);                                 // las mismas capas ya ordenadas
	d->front_order = (int16_t)muse_read_u16(r);
	d->back_order = (int16_t)muse_read_u16(r);
	d->custom_range = muse_read_bool(r); muse_read_align(r);
	d->sort_point = muse_read_i32(r);
	return !r->failed;
}
static void clone_mask(MuseObject* to, const MuseObject* from, const MuseRemap* remap)
{
	SpriteMaskData* d = (SpriteMaskData*)to;
	muse_renderer_clone(d, (const MuseRenderer*)from, remap);
	memcpy((char*)d + sizeof(RendererData), (const char*)from + sizeof(RendererData), sizeof(*d) - sizeof(RendererData));
}
static void visit_mask(MuseObject* o, MuseVisitor* v) { visit_renderer(o, v); muse_visit(v, ((SpriteMaskData*)o)->sprite); }

// ---- MeshRenderer y MeshFilter
static bool read_mesh_renderer(MuseObject* o, MuseReader* r)
{
	muse_renderer_read((MuseRenderer*)o, r);
	if (muse_read_reference(r)) muse_warn_once("MeshRenderer: flujos de vértices adicionales sin soporte", NULL);
	return !r->failed;
}
static bool read_filter(MuseObject* o, MuseReader* r) { read_component(r); ((MeshFilterData*)o)->mesh = muse_read_reference(r); return !r->failed; }
static void clone_filter(MuseObject* to, const MuseObject* from, const MuseRemap* remap) { const MuseId m = ((const MeshFilterData*)from)->mesh; ((MeshFilterData*)to)->mesh = remap ? muse_remap(remap, m) : m; }
static void visit_filter(MuseObject* o, MuseVisitor* v) { muse_visit(v, ((MeshFilterData*)o)->mesh); }

// ---- Líneas y estelas. No hay ninguna en los datos y C# no llama a nada que les dé puntos: guardan sus valores y no dibujan.
static void construct_line(MuseObject* o)
{
	LineData* d = (LineData*)o;
	muse_renderer_construct(d);
	d->start_width = d->end_width = 1;
	d->time = 5;
	d->start_color.r = d->start_color.g = d->start_color.b = d->start_color.a = 1;
	d->end_color = d->start_color;
}
static void awake_line(MuseObject* o, int) { muse_warn_once("sin trazado propio", o->type->name); }
static void clone_line(MuseObject* to, const MuseObject* from, const MuseRemap* remap)
{
	muse_renderer_clone((MuseRenderer*)to, (const MuseRenderer*)from, remap);
	memcpy((char*)to + sizeof(RendererData), (const char*)from + sizeof(RendererData), sizeof(LineData) - sizeof(RendererData));
}

enum { COMPONENT = MUSE_TYPE_COMPONENT, RENDERER = MUSE_TYPE_COMPONENT | MUSE_TYPE_ENABLED };
#define CORE "UnityEngine.CoreModule", "UnityEngine"
static MuseTypeInfo type_renderer = { MUSE_CLASS_Renderer, "Renderer", NULL, sizeof(MuseRenderer), RENDERER | MUSE_TYPE_ABSTRACT, CORE, 0, construct_renderer, read_renderer, NULL, clone_renderer, activate_renderer, visit_renderer, destruct_renderer };
static MuseTypeInfo type_sprite = { MUSE_CLASS_SpriteRenderer, "SpriteRenderer", NULL, sizeof(SpriteRendererData), RENDERER, CORE, 0xd11e0909e007f1ffull, construct_sprite, read_sprite, awake_sprite, clone_sprite, NULL, visit_sprite, NULL };
static MuseTypeInfo type_mask = { MUSE_CLASS_SpriteMask, "SpriteMask", NULL, sizeof(SpriteMaskData), RENDERER, CORE, 0xd27b8941418b8b45ull, construct_mask, read_mask, NULL, clone_mask, NULL, visit_mask, NULL };
static MuseTypeInfo type_mesh = { MUSE_CLASS_MeshRenderer, "MeshRenderer", NULL, sizeof(MeshRendererData), RENDERER, CORE, 0x0fa6d909bf3c9e3bull, NULL, read_mesh_renderer, NULL, NULL, NULL, NULL, NULL };
static MuseTypeInfo type_line = { CLASS_LineRenderer, "LineRenderer", NULL, sizeof(LineData), RENDERER, CORE, 0, construct_line, NULL, awake_line, clone_line, NULL, NULL, NULL };
static MuseTypeInfo type_trail = { CLASS_TrailRenderer, "TrailRenderer", NULL, sizeof(LineData), RENDERER, CORE, 0, construct_line, NULL, awake_line, clone_line, NULL, NULL, NULL };
static MuseTypeInfo type_filter = { MUSE_CLASS_MeshFilter, "MeshFilter", NULL, sizeof(MeshFilterData), COMPONENT | MUSE_TYPE_SINGLE, CORE, 0xf5c91b489fe52a78ull, NULL, read_filter, NULL, clone_filter, NULL, visit_filter, NULL };
void renderer_types()
{
	type_add(&type_renderer, MUSE_CLASS_Component);
	MuseTypeInfo* all[] = { &type_sprite, &type_mask, &type_mesh, &type_line, &type_trail };
	for (MuseTypeInfo* t : all) type_add(t, MUSE_CLASS_Renderer);
	type_add(&type_filter, MUSE_CLASS_Component);
}

// ---- Llamadas de Renderer
static Il2CppArray* material_array(const MuseRenderer* r) { return muse_managed_array(core_class("UnityEngine", "Material"), r->materials.data, r->materials.count); }
static MuseId instance_at(MuseRenderer* r, uint32_t i)
{
	const MaterialData* m = material_instance(r->materials[i], r->id);
	if (m == NULL) return 0;
	if (r->materials[i] != m->id) { r->materials[i] = m->id; r->dirty = true; }
	return m->id;
}
static void block_set(BlockData** slot, Il2CppObject* properties)
{
	if (properties == NULL) { block_free(*slot); *slot = NULL; return; }
	if (*slot == NULL) *slot = block_new();
	block_copy(*slot, block_of(properties));
}

extern "C" {
Il2CppObject* muse_Renderer_GetMaterial(Il2CppObject* self) { MuseRenderer* r = muse_self<MuseRenderer>(self); return r->materials.count ? muse_managed_id(instance_at(r, 0)) : NULL; }
Il2CppArray* muse_Renderer_GetMaterialArray(Il2CppObject* self) { MuseRenderer* r = muse_self<MuseRenderer>(self); for (uint32_t i = 0; i < r->materials.count; i++) instance_at(r, i); return material_array(r); }
Il2CppObject* muse_Renderer_GetSharedMaterial(Il2CppObject* self) { MuseRenderer* r = muse_self<MuseRenderer>(self); return r->materials.count ? muse_managed_id(r->materials[0]) : NULL; }
Il2CppArray* muse_Renderer_GetSharedMaterialArray(Il2CppObject* self) { return material_array(muse_self<MuseRenderer>(self)); }
void muse_Renderer_SetMaterial(Il2CppObject* self, Il2CppObject* m)
{
	MuseRenderer* r = muse_self<MuseRenderer>(self);
	if (r->materials.count == 0) r->materials.resize(1, MUSE_MEM_OBJECT);
	r->materials[0] = muse_id(muse_argument<MuseMaterial>(m));
	r->dirty = true;
}
void muse_Renderer_SetMaterialArray(Il2CppObject* self, Il2CppArray* m)
{
	MuseRenderer* r = muse_self<MuseRenderer>(self);
	if (m == NULL) muse_throw_null("materials");
	const uint32_t n = il2cpp_array_length(m);
	r->materials.resize(n, MUSE_MEM_OBJECT);
	for (uint32_t i = 0; i < n; i++) r->materials[i] = muse_id(muse_argument<MuseMaterial>(muse_items<Il2CppObject*>(m)[i]));
	r->dirty = true;
}
bool muse_Renderer_HasPropertyBlock(Il2CppObject* self)
{
	const RendererExtra* e = renderer_extra(muse_self<MuseRenderer>(self));
	for (uint32_t i = 0; i < e->sub_blocks.count; i++) if (e->sub_blocks[i]) return true;
	return e->block != NULL;
}
void muse_Renderer_Internal_GetPropertyBlock(Il2CppObject* self, Il2CppObject* dest) { block_copy(block_of(dest), renderer_extra(muse_self<MuseRenderer>(self))->block); }
void muse_Renderer_Internal_GetPropertyBlockMaterialIndex(Il2CppObject* self, Il2CppObject* dest, int32_t materialIndex)
{
	const RendererExtra* e = renderer_extra(muse_self<MuseRenderer>(self));
	block_copy(block_of(dest), materialIndex >= 0 && materialIndex < (int32_t)e->sub_blocks.count ? e->sub_blocks[materialIndex] : NULL);
}
void muse_Renderer_Internal_SetPropertyBlock(Il2CppObject* self, Il2CppObject* properties) { RendererExtra* e = renderer_extra(muse_self<MuseRenderer>(self)); block_set(&e->block, properties); e->block_dirty = true; }
void muse_Renderer_Internal_SetPropertyBlockMaterialIndex(Il2CppObject* self, Il2CppObject* properties, int32_t materialIndex)
{
	MuseRenderer* r = muse_self<MuseRenderer>(self);
	RendererExtra* e = renderer_extra(r);
	if (materialIndex < 0 || materialIndex >= (int32_t)r->materials.count) muse_throw_argument("materialIndex");
	if (e->sub_blocks.count <= (uint32_t)materialIndex) e->sub_blocks.resize(materialIndex + 1, MUSE_MEM_OBJECT);
	block_set(&e->sub_blocks[materialIndex], properties);
	e->block_dirty = true;
}
void muse_Renderer_get_bounds_Injected(Il2CppObject* self, MuseBounds* ret) { MuseRenderer* r = muse_self<MuseRenderer>(self); if (renderer_bounds(r)) r->dirty = true; *ret = r->bounds; }
bool muse_Renderer_get_enabled(Il2CppObject* self) { return muse_self<MuseRenderer>(self)->enabled; }
void muse_Renderer_set_enabled(Il2CppObject* self, bool value)
{
	MuseRenderer* r = muse_self<MuseRenderer>(self);
	if (r->enabled == value) return;
	r->enabled = value;
	const MuseTypeInfo* t = r->type;
	while (t && t->activate == NULL) t = t->base;    // las de otros paquetes pueden tener la suya
	const bool on = value && r->game_object && r->game_object->active_in_hierarchy;
	if (t == NULL || on == r->running) return;
	r->running = on;
	t->activate(r, on);
}
int32_t muse_Renderer_get_lightProbeUsage(Il2CppObject* self) { return renderer_extra(muse_self<MuseRenderer>(self))->light_probes; }
int32_t muse_Renderer_get_motionVectorGenerationMode(Il2CppObject* self) { return renderer_extra(muse_self<MuseRenderer>(self))->motion_vectors; }
Il2CppObject* muse_Renderer_get_probeAnchor(Il2CppObject* self) { return muse_managed_id(renderer_extra(muse_self<MuseRenderer>(self))->probe_anchor); }
bool muse_Renderer_get_receiveShadows(Il2CppObject* self) { return renderer_extra(muse_self<MuseRenderer>(self))->receive_shadows; }
int32_t muse_Renderer_get_reflectionProbeUsage(Il2CppObject* self) { return renderer_extra(muse_self<MuseRenderer>(self))->reflection_probes; }
int32_t muse_Renderer_get_shadowCastingMode(Il2CppObject* self) { return renderer_extra(muse_self<MuseRenderer>(self))->cast_shadows; }
void muse_Renderer_set_lightProbeUsage(Il2CppObject* self, int32_t value) { renderer_extra(muse_self<MuseRenderer>(self))->light_probes = value; }
void muse_Renderer_set_motionVectorGenerationMode(Il2CppObject* self, int32_t value) { renderer_extra(muse_self<MuseRenderer>(self))->motion_vectors = value; }
void muse_Renderer_set_probeAnchor(Il2CppObject* self, Il2CppObject* value) { renderer_extra(muse_self<MuseRenderer>(self))->probe_anchor = muse_id(muse_argument<MuseObject>(value)); }
void muse_Renderer_set_receiveShadows(Il2CppObject* self, bool value) { renderer_extra(muse_self<MuseRenderer>(self))->receive_shadows = value; }
void muse_Renderer_set_reflectionProbeUsage(Il2CppObject* self, int32_t value) { renderer_extra(muse_self<MuseRenderer>(self))->reflection_probes = value; }
void muse_Renderer_set_shadowCastingMode(Il2CppObject* self, int32_t value) { renderer_extra(muse_self<MuseRenderer>(self))->cast_shadows = value; }
int32_t muse_Renderer_get_sortingLayerID(Il2CppObject* self) { return muse_self<MuseRenderer>(self)->sorting_layer; }
int32_t muse_Renderer_get_sortingOrder(Il2CppObject* self) { return muse_self<MuseRenderer>(self)->sorting_order; }
void muse_Renderer_set_sortingOrder(Il2CppObject* self, int32_t value)
{
	MuseRenderer* r = muse_self<MuseRenderer>(self);
	value = value < -32768 ? -32768 : value > 32767 ? 32767 : value;
	if (r->sorting_order != value) { r->sorting_order = value; r->dirty = true; }
}
void muse_Renderer_set_sortingLayerID(Il2CppObject* self, int32_t value)
{
	MuseRenderer* r = muse_self<MuseRenderer>(self);
	bool known = value == 0;
	for (int32_t i = 0; i < muse_settings.sorting_layer_count; i++) known = known || muse_settings.sorting_layers[i].id == value;
	if (!known) { muse_warn_once("Renderer.sortingLayerID: la capa no existe", NULL); return; }
	if (r->sorting_layer != value) { r->sorting_layer = value; r->dirty = true; }
}
void muse_Renderer_set_sortingLayerName(Il2CppObject* self, Il2CppString* value)
{
	char name[128];
	muse_string_utf8(value, name, sizeof(name));
	int32_t id = 0;
	bool known = name[0] == 0;
	for (int32_t i = 0; i < muse_settings.sorting_layer_count && !known; i++) if (muse_settings.sorting_layers[i].name && strcmp(muse_settings.sorting_layers[i].name, name) == 0) { id = muse_settings.sorting_layers[i].id; known = true; }
	if (known) muse_Renderer_set_sortingLayerID(self, id); else muse_warn_once("Renderer.sortingLayerName: la capa no existe", NULL);
}

void muse_SpriteRenderer_get_color_Injected(Il2CppObject* self, MuseColor* ret) { *ret = muse_self<SpriteRendererData>(self)->color; }
void muse_SpriteRenderer_set_color_Injected(Il2CppObject* self, MuseColor* value) { SpriteRendererData* d = muse_self<SpriteRendererData>(self); if (memcmp(&d->color, value, 16) != 0) { d->color = *value; d->dirty = true; } }
Il2CppObject* muse_SpriteRenderer_get_sprite(Il2CppObject* self) { return muse_managed_id(muse_self<SpriteRendererData>(self)->sprite); }
void muse_SpriteRenderer_set_sprite(Il2CppObject* self, Il2CppObject* value) { SpriteRendererData* d = muse_self<SpriteRendererData>(self); const MuseId id = muse_id(muse_argument<MuseSprite>(value)); if (d->sprite != id) { d->sprite = id; d->dirty = true; } }

Il2CppObject* muse_MeshFilter_get_sharedMesh(Il2CppObject* self) { return muse_managed_id(muse_self<MeshFilterData>(self)->mesh); }
void muse_MeshFilter_set_sharedMesh(Il2CppObject* self, Il2CppObject* value) { muse_self<MeshFilterData>(self)->mesh = muse_id(muse_argument<MuseMesh>(value)); }
void muse_MeshFilter_set_mesh(Il2CppObject* self, Il2CppObject* value) { muse_MeshFilter_set_sharedMesh(self, value); }

void muse_LineRenderer_set_startColor_Injected(Il2CppObject* self, MuseColor* value) { muse_self<LineData>(self)->start_color = *value; }
void muse_LineRenderer_set_endColor_Injected(Il2CppObject* self, MuseColor* value) { muse_self<LineData>(self)->end_color = *value; }
float muse_TrailRenderer_get_startWidth(Il2CppObject* self) { return muse_self<LineData>(self)->start_width; }
float muse_TrailRenderer_get_endWidth(Il2CppObject* self) { return muse_self<LineData>(self)->end_width; }
float muse_TrailRenderer_get_time(Il2CppObject* self) { return muse_self<LineData>(self)->time; }
void muse_TrailRenderer_set_startWidth(Il2CppObject* self, float value) { muse_self<LineData>(self)->start_width = value; }
void muse_TrailRenderer_set_endWidth(Il2CppObject* self, float value) { muse_self<LineData>(self)->end_width = value; }
void muse_TrailRenderer_set_time(Il2CppObject* self, float value) { muse_self<LineData>(self)->time = value; }
}
