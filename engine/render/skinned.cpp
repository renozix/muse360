// SkinnedMeshRenderer: la malla se deforma en la CPU, en el espacio del propio renderer, solo cuando se mueve algún hueso.
// Las mezclas de forma (blend shapes) no se leen de las mallas: sus pesos se guardan y no hacen nada.
#include "render.h"

namespace
{
MuseTransform* transform_at(MuseId id) { MuseObject* o = muse_ref<MuseObject>(id); return o && muse_type_is(o->type, MUSE_CLASS_Transform) ? (MuseTransform*)o : NULL; }

void skinned_defaults(MuseObject* o)
{
	SkinnedData* d = (SkinnedData*)o;
	muse_renderer_construct(d);
	d->motion = true;
}
bool skinned_read(MuseObject* o, MuseReader* r)
{
	SkinnedData* d = (SkinnedData*)o;
	muse_renderer_read(d, r);
	d->quality = muse_read_i32(r);
	d->offscreen = muse_read_bool(r);
	d->motion = muse_read_bool(r); muse_read_align(r);
	d->source = muse_read_reference(r);
	for (uint32_t n = muse_read_count(r, 12); n-- && !r->failed; ) d->bones.push(muse_read_reference(r), MUSE_MEM_OBJECT);
	muse_read_align(r);
	for (uint32_t n = muse_read_count(r, 4); n-- && !r->failed; ) d->shapes.push(muse_read_f32(r), MUSE_MEM_OBJECT);
	muse_read_align(r);
	d->root = muse_read_reference(r);
	muse_read_floats(r, &d->box.m_Center.x, 6);
	muse_read_bool(r); muse_read_align(r);
	return !r->failed;
}
void skinned_awake(MuseObject* o, int)
{
	const SkinnedData* d = (const SkinnedData*)o;
	for (uint32_t i = 0; i < d->shapes.count; i++) if (d->shapes[i] != 0) { muse_warn_once("SkinnedMeshRenderer: mezclas de forma sin soporte", NULL); return; }
}
void skinned_clone(MuseObject* to, const MuseObject* from, const MuseRemap* remap)
{
	SkinnedData* d = (SkinnedData*)to;
	const SkinnedData* s = (const SkinnedData*)from;
	muse_renderer_clone(d, s, remap);
	d->quality = s->quality; d->offscreen = s->offscreen; d->motion = s->motion; d->box = s->box;
	d->source = remap ? muse_remap(remap, s->source) : s->source;
	d->root = remap ? muse_remap(remap, s->root) : s->root;
	for (uint32_t i = 0; i < s->bones.count; i++) d->bones.push(remap ? muse_remap(remap, s->bones[i]) : s->bones[i], MUSE_MEM_OBJECT);
	for (uint32_t i = 0; i < s->shapes.count; i++) d->shapes.push(s->shapes[i], MUSE_MEM_OBJECT);
}
void skinned_visit(MuseObject* o, MuseVisitor* v)
{
	const SkinnedData* d = (const SkinnedData*)o;
	muse_renderer_visit((MuseRenderer*)o, v);
	muse_visit(v, d->source);
}
void skinned_destruct(MuseObject* o)
{
	SkinnedData* d = (SkinnedData*)o;
	muse_renderer_destruct(d);
	mesh_private_free(d->posed);
	d->posed = NULL;
	d->bones.clear();
	d->shapes.clear();
}
MuseTypeInfo type_skinned = { CLASS_SkinnedMeshRenderer, "SkinnedMeshRenderer", NULL, sizeof(SkinnedData), MUSE_TYPE_COMPONENT | MUSE_TYPE_ENABLED, "UnityEngine.CoreModule", "UnityEngine", 0x00360ac96ad1a041ull, skinned_defaults, skinned_read, skinned_awake, skinned_clone, NULL, skinned_visit, skinned_destruct };

void pose(SkinnedData* d, const MuseMesh* source, const MeshSkin* skin, MuseTransform* own)
{
	const uint32_t bones = skin->bones;
	MuseMatrix4x4* m = (MuseMatrix4x4*)muse_alloc(bones * sizeof(MuseMatrix4x4), MUSE_MEM_MESH);
	const MuseMatrix4x4* back = muse_transform_world_inverse(own);
	for (uint32_t b = 0; b < bones; b++)
	{
		MuseTransform* t = b < d->bones.count ? transform_at(d->bones[b]) : NULL;
		muse_matrix_multiply(&m[b], muse_transform_world(t ? t : own), &skin->bind[b]);
		muse_matrix_multiply(&m[b], back, &m[b]);
	}
	const RVertexChannel &p = source->channels[RCHANNEL_POSITION], &n = source->channels[RCHANNEL_NORMAL];
	const bool normals = n.format == RVERTEX_FLOAT && n.dimension >= 3;
	for (uint32_t v = 0; v < source->vertex_count; v++)
	{
		float k[12] = { 0 };
		for (int i = 0; i < 4; i++)
		{
			const float w = skin->weights[v * 4 + i];
			const uint32_t b = skin->joints[v * 4 + i];
			if (w == 0 || b >= bones) continue;
			const float* from = &m[b].m00;
			for (int c = 0; c < 4; c++) for (int r = 0; r < 3; r++) k[c * 3 + r] += from[c * 4 + r] * w;
		}
		const uint8_t* a = source->vertices + v * source->stride;
		uint8_t* to = d->posed->vertices + v * source->stride;
		const float* x = (const float*)(a + p.offset);
		float* y = (float*)(to + p.offset);
		for (int r = 0; r < 3; r++) y[r] = k[r] * x[0] + k[3 + r] * x[1] + k[6 + r] * x[2] + k[9 + r];
		if (!normals) continue;
		x = (const float*)(a + n.offset);
		y = (float*)(to + n.offset);
		for (int r = 0; r < 3; r++) y[r] = k[r] * x[0] + k[3 + r] * x[1] + k[6 + r] * x[2];
	}
	muse_free(m);
	mesh_bounds(d->posed);
	d->posed->dirty = true;
}
}

void skinned_types() { type_add(&type_skinned, MUSE_CLASS_Renderer); }

RMesh skinned_mesh(SkinnedData* d)
{
	const MuseMesh* source = muse_ref<MuseMesh>(d->source);
	MuseTransform* own = d->game_object ? d->game_object->transform : NULL;
	if (source == NULL || own == NULL) { memset(&d->now, 0, sizeof(d->now)); return 0; }
	const MeshSkin* skin = mesh_skin(source);
	const RVertexChannel& p = source->channels[RCHANNEL_POSITION];
	if (skin == NULL || d->bones.count == 0 || p.format != RVERTEX_FLOAT || p.dimension < 3) { d->now = source->bounds; return muse_mesh_handle(d->source); }
	uint32_t at = own->version;
	for (uint32_t i = 0; i < d->bones.count; i++) if (const MuseTransform* t = transform_at(d->bones[i])) at = at * 31 + t->version;
	if (d->posed == NULL || d->posed_of != d->source || d->posed->vertex_count != source->vertex_count || d->posed->stride != source->stride)
	{
		mesh_private_free(d->posed);
		d->posed = mesh_private(source);
		d->posed_of = d->source;
		d->posed_at = at + 1;
	}
	if (d->posed_at != at) { pose(d, source, skin, own); d->posed_at = at; }
	d->now = d->posed->bounds;
	mesh_flush(d->posed);
	return d->posed->handle;
}

// ---- Llamadas
extern "C" {
Il2CppObject* muse_SkinnedMeshRenderer_get_sharedMesh(Il2CppObject* self) { return muse_managed_id(muse_self<SkinnedData>(self)->source); }
void muse_SkinnedMeshRenderer_set_sharedMesh(Il2CppObject* self, Il2CppObject* value) { muse_self<SkinnedData>(self)->source = muse_id(muse_argument<MuseMesh>(value)); }
Il2CppObject* muse_SkinnedMeshRenderer_get_rootBone(Il2CppObject* self) { return muse_managed_id(muse_self<SkinnedData>(self)->root); }
void muse_SkinnedMeshRenderer_set_rootBone(Il2CppObject* self, Il2CppObject* value) { muse_self<SkinnedData>(self)->root = muse_id(muse_argument<MuseObject>(value)); }
Il2CppArray* muse_SkinnedMeshRenderer_get_bones(Il2CppObject* self) { const SkinnedData* d = muse_self<SkinnedData>(self); return muse_managed_array(core_class("UnityEngine", "Transform"), d->bones.data, d->bones.count); }
void muse_SkinnedMeshRenderer_set_bones(Il2CppObject* self, Il2CppArray* value)
{
	SkinnedData* d = muse_self<SkinnedData>(self);
	d->bones.count = 0;
	for (uint32_t i = 0; value && i < il2cpp_array_length(value); i++) d->bones.push(muse_id(muse_argument<MuseObject>(muse_items<Il2CppObject*>(value)[i])), MUSE_MEM_OBJECT);
	d->posed_of = 0;
}
int32_t muse_SkinnedMeshRenderer_get_quality(Il2CppObject* self) { return muse_self<SkinnedData>(self)->quality; }
void muse_SkinnedMeshRenderer_set_quality(Il2CppObject* self, int32_t value) { muse_self<SkinnedData>(self)->quality = value; }
bool muse_SkinnedMeshRenderer_get_updateWhenOffscreen(Il2CppObject* self) { return muse_self<SkinnedData>(self)->offscreen; }
void muse_SkinnedMeshRenderer_set_updateWhenOffscreen(Il2CppObject* self, bool value) { muse_self<SkinnedData>(self)->offscreen = value; }
void muse_SkinnedMeshRenderer_GetLocalAABB_Injected(Il2CppObject* self, MuseBounds* ret) { *ret = muse_self<SkinnedData>(self)->box; }
void muse_SkinnedMeshRenderer_SetLocalAABB_Injected(Il2CppObject* self, MuseBounds* b) { muse_self<SkinnedData>(self)->box = *b; }
float muse_SkinnedMeshRenderer_GetBlendShapeWeight(Il2CppObject* self, int32_t index) { const SkinnedData* d = muse_self<SkinnedData>(self); return index >= 0 && (uint32_t)index < d->shapes.count ? d->shapes[index] : 0; }
void muse_SkinnedMeshRenderer_SetBlendShapeWeight(Il2CppObject* self, int32_t index, float value)
{
	SkinnedData* d = muse_self<SkinnedData>(self);
	if (index < 0 || index > 1023) muse_throw_argument("index");
	if ((uint32_t)index >= d->shapes.count) d->shapes.resize((uint32_t)index + 1, MUSE_MEM_OBJECT);
	d->shapes[index] = value;
	if (value != 0) muse_warn_once("SkinnedMeshRenderer: mezclas de forma sin soporte", NULL);
}
}
