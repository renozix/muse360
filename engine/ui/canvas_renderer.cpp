// CanvasRenderer: geometría, materiales y recorte de un elemento, y su envío al dibujo.
#include "ui.h"

namespace
{
void construct_item(MuseObject* o)
{
	ItemData* i = (ItemData*)o;
	i->color.r = i->color.g = i->color.b = i->color.a = 1;
	i->alpha = i->inherited_alpha = 1;
	i->depth = i->relative_depth = -1;
	i->mesh_dirty = i->state_dirty = i->material_dirty = true;
	i->moved = true;
}
bool read_item(MuseObject* o, MuseReader* r) { ItemData* i = (ItemData*)o; muse_component_read(i, r); i->cull_transparent = muse_read_bool(r); return !r->failed; }
void awake_item(MuseObject*, int) { canvas_order_dirty = true; }
void clone_item(MuseObject* to, const MuseObject* from, const MuseRemap*) { ((ItemData*)to)->cull_transparent = ((const ItemData*)from)->cull_transparent; }
void activate_item(MuseObject*, bool) { canvas_order_dirty = true; }
void visit_item(MuseObject* o, MuseVisitor* v)
{
	const ItemData* i = (const ItemData*)o;
	for (uint32_t k = 0; k < i->materials.count; k++) muse_visit(v, i->materials[k]);
	for (uint32_t k = 0; k < i->pop_materials.count; k++) muse_visit(v, i->pop_materials[k]);
	muse_visit(v, i->texture);
	muse_visit(v, i->alpha_texture);
}
void destruct_item(MuseObject* o)
{
	ItemData* i = (ItemData*)o;
	if (i->handle) render_canvas_item_destroy(i->handle);
	muse_free(i->vertices); muse_free(i->indices);
	i->materials.clear(); i->pop_materials.clear(); i->sent_materials.clear();
	canvas_order_dirty = true;
}
MuseTypeInfo item_type = { MUSE_CLASS_CanvasRenderer, "CanvasRenderer", NULL, sizeof(ItemData), MUSE_TYPE_COMPONENT | MUSE_TYPE_SINGLE, "UnityEngine.UIModule", "UnityEngine", 0x1bdcc1ffb6d00c95ull,
	construct_item, read_item, awake_item, clone_item, activate_item, visit_item, destruct_item };

ItemData* self_item(Il2CppObject* self) { return muse_self<ItemData>(self); }

void set_count(MuseArray<MuseId>* list, int32_t count, ItemData* i)
{
	if (count < 0) count = 0;
	if ((uint32_t)count == list->count) return;
	list->resize(count, MUSE_MEM_UI);
	i->material_dirty = true;
}
void set_material(MuseArray<MuseId>* list, Il2CppObject* material, int32_t index, ItemData* i)
{
	if (index < 0 || (uint32_t)index >= list->count) { muse_warn_once("CanvasRenderer: índice de material fuera de la cuenta", NULL); return; }
	const MuseId id = muse_id(muse_argument<MuseObject>(material));
	if ((*list)[index] != id) { (*list)[index] = id; i->material_dirty = true; }
}

void grow(ItemData* i, uint32_t vertices, uint32_t indices)
{
	if (vertices > i->vertex_room) { muse_free(i->vertices); i->vertices = (RUiVertex*)muse_alloc(vertices * sizeof(RUiVertex), MUSE_MEM_UI); i->vertex_room = vertices; }
	if (indices > i->index_room) { muse_free(i->indices); i->indices = (uint16_t*)muse_alloc(indices * 2, MUSE_MEM_UI); i->index_room = indices; }
}

const uint32_t LIST_SIZES[] = { 12, 4, 8, 8, 8, 8, 12, 16 };
const uint32_t LIST_AT[] = { offsetof(RUiVertex, position), offsetof(RUiVertex, color), offsetof(RUiVertex, uv0), offsetof(RUiVertex, uv1), offsetof(RUiVertex, uv2), offsetof(RUiVertex, uv3), offsetof(RUiVertex, normal), offsetof(RUiVertex, tangent) };

const uint8_t* list_read(Il2CppObject* list, uint32_t* count)
{
	if (list == NULL) muse_throw_null("list");
	*count = muse_get<muse_fields::List_1__size>(list);
	return muse_items<uint8_t>(muse_get<muse_fields::List_1__items>(list));
}
}

void canvas_renderer_types() { item_type.base = muse_type_by_id(MUSE_CLASS_Component); muse_type_register(&item_type); }

void item_hide(ItemData* i)
{
	if (i->placed || i->sent_canvas == 0) return;
	render_canvas_item_place(i->handle, 0, -1, (const RMatrix*)muse_transform_world(i->game_object->transform));
	i->sent_canvas = 0;
}

void item_submit(ItemData* i, RCanvas canvas)
{
	if (i->handle == 0)
	{
		if (i->index_count == 0) return;                     // un nodo sin dibujo no gasta sitio
		if ((i->handle = render_canvas_item_create(i)) == 0) { muse_warn_once("CanvasRenderer: el dibujo no admite más elementos", NULL); return; }
		i->mesh_dirty = i->state_dirty = i->material_dirty = true;
	}
	MuseTransform* t = i->game_object->transform;
	const MuseMatrix4x4* world = muse_transform_world(t);
	const bool moved = t->version != i->version;
	if (moved || i->sent_canvas != canvas || i->sent_depth != i->depth)
	{
		render_canvas_item_place(i->handle, canvas, i->depth, (const RMatrix*)world);
		i->version = t->version; i->sent_canvas = canvas; i->sent_depth = i->depth;
	}
	i->moved = false;
	if (i->mesh_dirty)
	{
		if (i->index_count)
		{
			render_canvas_item_mesh(i->handle, i->vertices, i->vertex_count, i->indices, i->index_count);
			// El dibujo ya tiene su copia, y el elemento no cambia de manejador: no se vuelve a mandar.
			muse_free(i->vertices); muse_free(i->indices);
			i->vertices = NULL; i->indices = NULL; i->vertex_room = i->index_room = 0;
		}
		else render_canvas_item_clear(i->handle);
		i->mesh_dirty = false;
		if (i->index_count == 0) i->material_dirty = i->state_dirty = true;     // clear también suelta lo demás
	}
	if (i->state_dirty)
	{
		const float color[4] = { i->color.r, i->color.g, i->color.b, i->color.a };
		render_canvas_item_color(i->handle, color, i->inherited_alpha);
		const RRect clip = { i->clip.m_XMin, i->clip.m_YMin, i->clip.m_Width, i->clip.m_Height };
		const RVec2 soft = { i->clip_softness.x, i->clip_softness.y };
		render_canvas_item_clip(i->handle, i->has_clip, &clip, soft);
		render_canvas_item_flags(i->handle, i->cull, i->cull_transparent);
		i->state_dirty = false;
	}
	if (i->cull || i->index_count == 0) return;
	// Los manejadores pueden cambiar sin que cambie el objeto (una textura que crece): se miran otra vez si nació o murió alguno.
	if (!i->material_dirty && i->sent_epoch != 0 && i->sent_epoch == resource_epoch && i->sent_texture_id == i->texture && i->sent_alpha_id == i->alpha_texture) return;
	const uint32_t epoch = resource_epoch;           // si al mirar nace uno, la marca cambia y se repite en el siguiente
	bool found = true;
	bool changed = i->material_dirty || i->sent_materials.count != i->materials.count;
	if (changed) i->sent_materials.resize(i->materials.count, MUSE_MEM_UI);
	for (uint32_t k = 0; k < i->materials.count; k++)
	{
		const RMaterial m = muse_material_handle(i->materials[k]);
		if (m == 0) found = false;
		if (i->sent_materials[k] != m) { i->sent_materials[k] = m; changed = true; }
	}
	if (changed) render_canvas_item_materials(i->handle, i->sent_materials.data, i->sent_materials.count);
	const RMaterial pop = i->has_pop && i->pop_materials.count ? muse_material_handle(i->pop_materials[0]) : 0;
	if (pop == 0 && i->has_pop && i->pop_materials.count) found = false;
	if (i->material_dirty || pop != i->sent_pop) { render_canvas_item_pop_material(i->handle, pop); i->sent_pop = pop; }
	const RTexture texture = muse_texture_handle(i->texture), alpha = muse_texture_handle(i->alpha_texture);
	if ((texture == 0 && i->texture != 0) || (alpha == 0 && i->alpha_texture != 0)) found = false;
	if (i->material_dirty || texture != i->sent_texture || alpha != i->sent_alpha) { render_canvas_item_textures(i->handle, texture, alpha); i->sent_texture = texture; i->sent_alpha = alpha; }
	i->sent_texture_id = i->texture; i->sent_alpha_id = i->alpha_texture;
	i->sent_epoch = found ? epoch : 0;
	i->material_dirty = false;
}

// ---- Llamadas de C#
void muse_CanvasRenderer_SetMesh(Il2CppObject* self, Il2CppObject* mesh)
{
	ItemData* i = self_item(self);
	const MuseMesh* m = muse_argument<MuseMesh>(mesh);
	i->mesh_dirty = true;
	i->vertex_count = i->index_count = 0;
	if (m == NULL || m->vertex_count == 0) return;
	uint32_t indices = 0;
	for (uint32_t k = 0; k < m->submeshes.count; k++) indices += m->submeshes[k].index_count;
	const uint32_t n = m->vertex_count;
	grow(i, n, indices);
	const uint32_t stride = sizeof(RUiVertex) / 4;
	RUiVertex* v = i->vertices;
	muse_mesh_channel(m, RCHANNEL_POSITION, v->position, 3, stride);
	muse_mesh_channel(m, RCHANNEL_NORMAL, v->normal, 3, stride);
	muse_mesh_channel(m, RCHANNEL_TANGENT, v->tangent, 4, stride);
	muse_mesh_channel(m, RCHANNEL_UV0, &v->uv0.x, 2, stride);
	muse_mesh_channel(m, RCHANNEL_UV1, &v->uv1.x, 2, stride);
	muse_mesh_channel(m, RCHANNEL_UV2, &v->uv2.x, 2, stride);
	muse_mesh_channel(m, RCHANNEL_UV3, &v->uv3.x, 2, stride);
	static MuseArray<float> colors;
	colors.count = 0;
	colors.resize(n * 4, MUSE_MEM_UI);
	if (muse_mesh_channel(m, RCHANNEL_COLOR, colors.data, 4, 4))
		for (uint32_t k = 0; k < n; k++)
		{
			const MuseColor c = { colors[k * 4], colors[k * 4 + 1], colors[k * 4 + 2], colors[k * 4 + 3] };
			const MuseColor32 b = color_bytes(c);
			memcpy((void*)&v[k].color, (const void*)&b, 4);
		}
	else for (uint32_t k = 0; k < n; k++) memset((void*)&v[k].color, 255, 4);
	for (uint32_t k = 0; k < m->submeshes.count; k++)
	{
		const RSubMesh& s = m->submeshes[k];
		for (uint32_t j = 0; j < s.index_count && s.first_index + j < m->index_count; j++)
		{
			const uint32_t index = m->indices[s.first_index + j] + s.base_vertex;
			i->indices[i->index_count++] = index < n ? index : 0;
		}
	}
	i->vertex_count = n;
}
// Lo mismo que FillMesh sobre una malla de paso y SetMesh con ella, sin la malla. Devuelve false sin tocar nada si las listas no son las de
// un elemento corriente; entonces quien llama sigue por el camino largo, que es el que avisa de los errores.
bool muse_canvas_renderer_set_lists(Il2CppObject* self, Il2CppObject* const lists[8], Il2CppObject* index_list)
{
	uint32_t n, indices;
	if (self == NULL || index_list == NULL) return false;
	for (int k = 0; k < 8; k++) if (lists[k] == NULL) return false;
	list_read(lists[0], &n);
	const int32_t* index = (const int32_t*)list_read(index_list, &indices);
	if (n >= 65000 || indices % 3 != 0 || (n == 0 && indices != 0)) return false;
	const uint8_t* from[8];
	for (int k = 0; k < 8; k++)
	{
		uint32_t count;
		from[k] = list_read(lists[k], &count);
		if (count != n) return false;
	}
	for (uint32_t k = 0; k < indices; k++) if ((uint32_t)index[k] >= n) return false;
	ItemData* i = self_item(self);
	i->mesh_dirty = true;
	i->vertex_count = i->index_count = 0;
	if (n == 0) return true;
	grow(i, n, indices);
	RUiVertex* v = i->vertices;
	for (uint32_t k = 0; k < n; k++)
	{
		memcpy((void*)v[k].position, from[0] + k * 12, 12);
		memcpy((void*)&v[k].color, from[1] + k * 4, 4);
		memcpy((void*)&v[k].uv0, from[2] + k * 8, 8);
		memcpy((void*)&v[k].uv1, from[3] + k * 8, 8);
		memcpy((void*)&v[k].uv2, from[4] + k * 8, 8);
		memcpy((void*)&v[k].uv3, from[5] + k * 8, 8);
		memcpy((void*)v[k].normal, from[6] + k * 12, 12);
		memcpy((void*)v[k].tangent, from[7] + k * 16, 16);
	}
	for (uint32_t k = 0; k < indices; k++) i->indices[k] = (uint16_t)index[k];
	i->index_count = indices;
	i->vertex_count = n;
	return true;
}
void muse_CanvasRenderer_Clear(Il2CppObject* self)
{
	ItemData* i = self_item(self);
	if (i->index_count || i->vertex_count) i->mesh_dirty = true;
	i->vertex_count = i->index_count = 0;
	set_count(&i->materials, 0, i);
	set_count(&i->pop_materials, 0, i);
	i->has_pop = false;
	i->texture = i->alpha_texture = 0;
}
void muse_CanvasRenderer_SetColor_Injected(Il2CppObject* self, MuseColor* color)
{
	ItemData* i = self_item(self);
	if (memcmp(&i->color, color, sizeof(MuseColor)) == 0) return;
	i->color = *color; i->alpha = color->a;
	i->state_dirty = true;
}
void muse_CanvasRenderer_GetColor_Injected(Il2CppObject* self, MuseColor* ret) { *ret = self_item(self)->color; }
void muse_CanvasRenderer_EnableRectClipping_Injected(Il2CppObject* self, MuseRect* rect)
{
	ItemData* i = self_item(self);
	if (i->has_clip && memcmp(&i->clip, rect, sizeof(MuseRect)) == 0) return;
	i->clip = *rect; i->has_clip = true; i->state_dirty = true;
}
void muse_CanvasRenderer_DisableRectClipping(Il2CppObject* self) { ItemData* i = self_item(self); if (i->has_clip) { i->has_clip = false; i->state_dirty = true; } }
void muse_CanvasRenderer_set_clippingSoftness_Injected(Il2CppObject* self, MuseVector2* value)
{
	ItemData* i = self_item(self);
	if (i->clip_softness.x != value->x || i->clip_softness.y != value->y) { i->clip_softness = *value; i->state_dirty = true; }
}
bool muse_CanvasRenderer_get_cull(Il2CppObject* self) { return self_item(self)->cull; }
void muse_CanvasRenderer_set_cull(Il2CppObject* self, bool value) { ItemData* i = self_item(self); if (i->cull != value) { i->cull = value; i->state_dirty = true; } }
bool muse_CanvasRenderer_get_cullTransparentMesh(Il2CppObject* self) { return self_item(self)->cull_transparent; }
void muse_CanvasRenderer_set_cullTransparentMesh(Il2CppObject* self, bool value) { ItemData* i = self_item(self); if (i->cull_transparent != value) { i->cull_transparent = value; i->state_dirty = true; } }
int32_t muse_CanvasRenderer_get_materialCount(Il2CppObject* self) { return self_item(self)->materials.count; }
void muse_CanvasRenderer_set_materialCount(Il2CppObject* self, int32_t value) { ItemData* i = self_item(self); set_count(&i->materials, value, i); }
void muse_CanvasRenderer_set_popMaterialCount(Il2CppObject* self, int32_t value) { ItemData* i = self_item(self); set_count(&i->pop_materials, value, i); }
void muse_CanvasRenderer_SetMaterial(Il2CppObject* self, Il2CppObject* material, int32_t index) { ItemData* i = self_item(self); set_material(&i->materials, material, index, i); }
void muse_CanvasRenderer_SetPopMaterial(Il2CppObject* self, Il2CppObject* material, int32_t index) { ItemData* i = self_item(self); set_material(&i->pop_materials, material, index, i); }
Il2CppObject* muse_CanvasRenderer_GetMaterial(Il2CppObject* self, int32_t index) { ItemData* i = self_item(self); return index >= 0 && (uint32_t)index < i->materials.count ? muse_managed_id(i->materials[index]) : NULL; }
void muse_CanvasRenderer_set_hasPopInstruction(Il2CppObject* self, bool value) { ItemData* i = self_item(self); if (i->has_pop != value) { i->has_pop = value; i->material_dirty = true; } }
void muse_CanvasRenderer_SetTexture(Il2CppObject* self, Il2CppObject* texture) { self_item(self)->texture = muse_id(muse_argument<MuseObject>(texture)); }
void muse_CanvasRenderer_SetAlphaTexture(Il2CppObject* self, Il2CppObject* texture) { self_item(self)->alpha_texture = muse_id(muse_argument<MuseObject>(texture)); }
int32_t muse_CanvasRenderer_get_absoluteDepth(Il2CppObject* self) { return self_item(self)->depth; }
bool muse_CanvasRenderer_get_hasMoved(Il2CppObject* self) { ItemData* i = self_item(self); return i->moved || i->game_object->transform->version != i->version; }

// ---- Listas de VertexHelper. UIVertex y RUiVertex tienen la misma disposición.
void muse_CanvasRenderer_SplitUIVertexStreamsInternal(Il2CppObject* verts, Il2CppObject* positions, Il2CppObject* colors, Il2CppObject* uv0S, Il2CppObject* uv1S, Il2CppObject* uv2S, Il2CppObject* uv3S, Il2CppObject* normals, Il2CppObject* tangents)
{
	Il2CppObject* const lists[8] = { positions, colors, uv0S, uv1S, uv2S, uv3S, normals, tangents };
	uint32_t n;
	list_read(verts, &n);
	for (int k = 0; k < 8; k++)
	{
		uint8_t* to = (uint8_t*)list_resize(lists[k], n, LIST_SIZES[k]);
		const uint8_t* from = list_read(verts, &n) + LIST_AT[k];
		for (uint32_t i = 0; i < n; i++) memcpy(to + i * LIST_SIZES[k], from + i * sizeof(RUiVertex), LIST_SIZES[k]);
	}
}
void muse_CanvasRenderer_SplitIndicesStreamsInternal(Il2CppObject* verts, Il2CppObject* indices)
{
	uint32_t n;
	list_read(verts, &n);
	int32_t* to = (int32_t*)list_resize(indices, n, 4);
	for (uint32_t i = 0; i < n; i++) to[i] = i;
}
void muse_CanvasRenderer_CreateUIVertexStreamInternal(Il2CppObject* verts, Il2CppObject* positions, Il2CppObject* colors, Il2CppObject* uv0S, Il2CppObject* uv1S, Il2CppObject* uv2S, Il2CppObject* uv3S, Il2CppObject* normals, Il2CppObject* tangents, Il2CppObject* indices)
{
	Il2CppObject* const lists[8] = { positions, colors, uv0S, uv1S, uv2S, uv3S, normals, tangents };
	uint32_t n;
	list_read(indices, &n);
	RUiVertex* to = (RUiVertex*)list_resize(verts, n, sizeof(RUiVertex));
	const int32_t* index = (const int32_t*)list_read(indices, &n);
	memset((void*)to, 0, n * sizeof(RUiVertex));
	for (int k = 0; k < 8; k++)
	{
		uint32_t count;
		const uint8_t* from = list_read(lists[k], &count);
		for (uint32_t i = 0; i < n; i++) if ((uint32_t)index[i] < count) memcpy((uint8_t*)&to[i] + LIST_AT[k], from + index[i] * LIST_SIZES[k], LIST_SIZES[k]);
	}
}
