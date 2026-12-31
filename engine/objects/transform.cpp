// Transform: jerarquía, matrices de mundo y sus llamadas.
#include "private.h"
#include "muse_value.h"
#include "muse_ui.h"
#include <math.h>

using namespace own;

namespace
{
inline MuseVector3 v3(float x, float y, float z) { MuseVector3 v = { x, y, z }; return v; }
inline MuseQuaternion conjugate(const MuseQuaternion& q) { MuseQuaternion c = { -q.x, -q.y, -q.z, q.w }; return c; }
inline MuseVector3 rotated(const MuseQuaternion& q, const MuseVector3& v) { MuseVector3 r; muse_quaternion_rotate(&q, &v, &r); return r; }
inline MuseQuaternion times(const MuseQuaternion& a, const MuseQuaternion& b) { MuseQuaternion r; muse_quaternion_multiply(&r, &a, &b); return r; }
inline MuseVector3 difference(const MuseVector3& a, const MuseVector3& b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
inline float over(float a, float b) { return b != 0 ? a / b : 0; }         // escala nula: el eje se pierde, no da infinito
inline MuseVector3 unscaled(const MuseVector3& v, const MuseVector3& s) { return v3(over(v.x, s.x), over(v.y, s.y), over(v.z, s.z)); }
inline MuseVector3 column(const MuseMatrix4x4& m, int i) { const float* f = &m.m00 + i * 4; return v3(f[0], f[1], f[2]); }

MuseQuaternion unit(const MuseQuaternion& q)
{
	const float n = sqrtf(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
	const MuseQuaternion none = { 0, 0, 0, 1 }, u = { q.x / n, q.y / n, q.z / n, q.w / n };
	return n > 0 ? u : none;
}

// Giro visto a través de una escala con signos: un espejo invierte los ejes del giro que no cambia y el sentido de todos.
MuseQuaternion mirrored(const MuseVector3& scale, const MuseQuaternion& q)
{
	const float x = scale.x < 0 ? -1.f : 1.f, y = scale.y < 0 ? -1.f : 1.f, z = scale.z < 0 ? -1.f : 1.f;
	const MuseQuaternion r = { q.x * y * z, q.y * x * z, q.z * x * y, q.w };
	return r;
}

MuseQuaternion world_rotation(const MuseTransform* t)
{
	MuseQuaternion q = t->rotation;
	for (const MuseTransform* p = t->parent; p != NULL; p = p->parent) q = times(p->rotation, mirrored(p->scale, q));
	return q;
}

// Del mundo al espacio propio de t; t NULL es el mundo.
MuseQuaternion rotation_into(const MuseTransform* t, const MuseQuaternion& q) { return t ? mirrored(t->scale, times(conjugate(t->rotation), rotation_into(t->parent, q))) : q; }
MuseVector3 point_into(const MuseTransform* t, const MuseVector3& v) { return t ? unscaled(rotated(conjugate(t->rotation), difference(point_into(t->parent, v), t->position)), t->scale) : v; }
MuseVector3 vector_into(const MuseTransform* t, const MuseVector3& v) { return t ? unscaled(rotated(conjugate(t->rotation), vector_into(t->parent, v)), t->scale) : v; }

MuseVector3 world_position(MuseTransform* t) { const MuseMatrix4x4* m = muse_transform_world(t); return v3(m->m03, m->m13, m->m23); }

bool descends(const MuseTransform* t, const MuseTransform* from)
{
	for (; t != NULL; t = t->parent) if (t == from) return true;
	return false;
}

void order_changed(MuseTransform* t)
{
	const MuseId parent = muse_id(t->parent);
	muse_canvas_hierarchy_changed(t);
	children_changed((MuseTransform*)find_as(parent, MUSE_CLASS_Transform));
}
}

// ---- Lista de hermanos
MuseArray<MuseTransform*>* own::siblings(MuseTransform* t)
{
	if (t->parent != NULL) return &t->parent->children;
	MuseSceneInfo* s = t->game_object && t->game_object->scene ? muse_scene_get(t->game_object->scene) : NULL;
	return s ? &s->roots : NULL;
}

uint32_t muse_transform_sibling(MuseTransform* t)
{
	const MuseArray<MuseTransform*>* list = siblings(t);
	if (list == NULL || list->count == 0) return 0;
	uint32_t down = t->sibling < list->count ? t->sibling : list->count - 1, up = 0;
	if ((*list)[down] == t) return t->sibling = down;
	// La pista solo se queda alta cuando se fueron hermanos de delante: se busca hacia atrás, y a la vez desde el principio,
	// que es donde está al vaciar una lista en orden.
	for (; up < list->count; up++)
	{
		if ((*list)[up] == t) return t->sibling = up;
		if (down > 0 && (*list)[--down] == t) return t->sibling = down;
	}
	return 0;
}

void own::orphan(MuseTransform* t)
{
	MuseArray<MuseTransform*>* list = siblings(t);
	if (list != NULL) { const uint32_t i = muse_transform_sibling(t); if (i < list->count && (*list)[i] == t) list->remove(i); }
	t->parent = NULL;
}

void own::adopt(MuseTransform* parent, MuseTransform* child)
{
	child->parent = parent;
	MuseArray<MuseTransform*>* list = siblings(child);
	if (list == NULL) return;
	child->sibling = list->count;
	list->push(child, MUSE_MEM_OBJECT);
}

void own::children_changed(MuseTransform* parent) { if (alive(parent)) muse_message_object(parent->game_object, MUSE_MSG_OnTransformChildrenChanged, false); }

void own::set_scene(MuseTransform* branch, int32_t scene)
{
	branch->game_object->scene = scene;
	for (uint32_t i = 0; i < branch->children.count; i++) set_scene(branch->children[i], scene);
}

// ---- Matrices
void muse_transform_invalidate(MuseTransform* t)
{
	t->has_changed = true;
	if (t->world_dirty) return;        // entonces sus descendientes ya lo están
	t->world_dirty = t->inverse_dirty = true;
	t->version++;
	for (uint32_t i = 0; i < t->children.count; i++) muse_transform_invalidate(t->children[i]);
}

const MuseMatrix4x4* muse_transform_world(MuseTransform* t)
{
	if (!t->world_dirty) return &t->world;
	muse_matrix_trs(&t->world, &t->position, &t->rotation, &t->scale);
	if (t->parent != NULL) muse_matrix_multiply(&t->world, muse_transform_world(t->parent), &t->world);
	t->world_dirty = false;
	return &t->world;
}

const MuseMatrix4x4* muse_transform_world_inverse(MuseTransform* t)
{
	muse_transform_world(t);           // al ensuciarse la de mundo se ensucia esta: no puede quedar una limpia sin la otra
	if (!t->inverse_dirty) return &t->inverse;
	// Inversa de cada paso: con una escala nula anula ese eje, donde la inversa general no existe.
	const MuseQuaternion back = conjugate(t->rotation);
	const MuseVector3 x = unscaled(rotated(back, v3(1, 0, 0)), t->scale), y = unscaled(rotated(back, v3(0, 1, 0)), t->scale), z = unscaled(rotated(back, v3(0, 0, 1)), t->scale);
	const MuseVector3 p = unscaled(rotated(back, v3(-t->position.x, -t->position.y, -t->position.z)), t->scale);
	const MuseMatrix4x4 m = { x.x, x.y, x.z, 0, y.x, y.y, y.z, 0, z.x, z.y, z.z, 0, p.x, p.y, p.z, 1 };
	if (t->parent != NULL) muse_matrix_multiply(&t->inverse, &m, muse_transform_world_inverse(t->parent)); else t->inverse = m;
	t->inverse_dirty = false;
	return &t->inverse;
}

void muse_transform_world_pose(MuseTransform* t, MuseVector3* position, MuseQuaternion* rotation)
{
	if (position) *position = world_position(t);
	if (rotation) *rotation = world_rotation(t);
}

void muse_transform_set_local(MuseTransform* t, const MuseVector3* position, const MuseQuaternion* rotation, const MuseVector3* scale)
{
	bool changed = false;
	if (position && memcmp(position, &t->position, sizeof(*position)) != 0)
	{
		t->position = *position;
		if (MuseRectTransform* r = as_rect(t)) rect_from_position(r);
		changed = true;
	}
	if (rotation) { const MuseQuaternion q = unit(*rotation); if (memcmp(&q, &t->rotation, sizeof(q)) != 0) { t->rotation = q; changed = true; } }
	if (scale && memcmp(scale, &t->scale, sizeof(*scale)) != 0) { t->scale = *scale; changed = true; }
	if (changed) muse_transform_invalidate(t);
}

void muse_transform_set_world(MuseTransform* t, const MuseVector3* position, const MuseQuaternion* rotation)
{
	MuseVector3 p; MuseQuaternion q;
	if (position) p = point_into(t->parent, *position);
	if (rotation) q = rotation_into(t->parent, *rotation);
	muse_transform_set_local(t, position ? &p : NULL, rotation ? &q : NULL, NULL);
}

// ---- Padre y orden
void own::place(MuseTransform* t, MuseTransform* parent, bool world_stays)
{
	const MuseMatrix4x4 world = *muse_transform_world(t);
	const MuseQuaternion rotation = world_rotation(t);
	orphan(t);
	if (parent != NULL && parent->game_object->scene != t->game_object->scene) set_scene(t, parent->game_object->scene);
	adopt(parent, t);
	if (world_stays)
	{
		t->position = point_into(parent, v3(world.m03, world.m13, world.m23));
		t->rotation = unit(rotation_into(parent, rotation));
		// La escala local que mejor reproduce los ejes de antes: la parte de cada eje que cae sobre el suyo.
		const MuseQuaternion back = conjugate(t->rotation);
		t->scale.x = rotated(back, vector_into(parent, column(world, 0))).x;
		t->scale.y = rotated(back, vector_into(parent, column(world, 1))).y;
		t->scale.z = rotated(back, vector_into(parent, column(world, 2))).z;
		if (MuseRectTransform* r = as_rect(t)) rect_from_position(r);
	}
	muse_transform_invalidate(t);
}

bool muse_transform_set_parent(MuseTransform* t, MuseTransform* parent, bool world_stays)
{
	if (!alive(t) || (parent != NULL && !alive(parent))) return false;
	if (t->parent == parent) return true;
	if (parent != NULL && descends(parent, t)) { muse_warn_once("SetParent a un descendiente", NULL); return false; }
	if (t->game_object->scene != 0 && parent != NULL && parent->game_object->scene == 0) { muse_warn_once("SetParent a un prefab", NULL); return false; }
	if ((parent != NULL && parent->game_object->activating) || (t->parent != NULL && t->parent->game_object->activating))
	{
		muse_warn_once("SetParent mientras se activa o desactiva el padre", NULL);
		return false;
	}
	const MuseId id = t->id, parent_id = muse_id(parent);
	muse_message_object(t->game_object, MUSE_MSG_OnBeforeTransformParentChanged, true);
	t = (MuseTransform*)find_as(id, MUSE_CLASS_Transform);
	parent = (MuseTransform*)find_as(parent_id, MUSE_CLASS_Transform);
	if (!alive(t) || (parent_id != 0 && !alive(parent)) || (parent != NULL && descends(parent, t))) return false;

	const MuseId old_id = muse_id(t->parent);
	place(t, parent, world_stays);
	muse_canvas_hierarchy_changed(t);
	rects_changed(t);

	t = (MuseTransform*)find_as(id, MUSE_CLASS_Transform);
	if (alive(t))
	{
		MuseGameObject* go = t->game_object;
		const bool active = go->active_self && go->scene != 0 && (t->parent == NULL || t->parent->game_object->active_in_hierarchy);
		if (active && !go->active_in_hierarchy) activate_branch(go);
		else if (!active && go->active_in_hierarchy)
		{
			List<MuseId> branch;
			collect(go, true, &branch);
			deactivate(branch.data, branch.count);
		}
	}
	t = (MuseTransform*)find_as(id, MUSE_CLASS_Transform);
	if (alive(t)) muse_message_object(t->game_object, MUSE_MSG_OnTransformParentChanged, true);
	children_changed((MuseTransform*)find_as(old_id, MUSE_CLASS_Transform));
	children_changed((MuseTransform*)find_as(parent_id, MUSE_CLASS_Transform));
	return true;
}

void muse_transform_set_sibling(MuseTransform* t, int32_t index)
{
	MuseArray<MuseTransform*>* list = siblings(t);
	if (list == NULL || list->count == 0) return;
	const uint32_t from = muse_transform_sibling(t), to = index < 0 || (uint32_t)index >= list->count ? list->count - 1 : (uint32_t)index;
	if (from == to) return;
	for (uint32_t i = from; i < to; i++) (*list)[i] = (*list)[i + 1];
	for (uint32_t i = from; i > to; i--) (*list)[i] = (*list)[i - 1];
	(*list)[to] = t;
	t->sibling = to;
	order_changed(t);
}

// ---- Unión de una jerarquía leída
void muse_hierarchy_link(const MuseId* objects, uint32_t count)
{
	List<MuseTransform*> fresh;
	for (uint32_t i = 0; i < count; i++)
	{
		MuseObject* o = muse_object_find(objects[i]);
		if (o == NULL || !(o->flags & MUSE_OBJECT_UNLINKED)) continue;
		if (o->type->class_id == MUSE_CLASS_GameObject)
		{
			o->flags &= ~(uint32_t)MUSE_OBJECT_UNLINKED;
			MuseGameObject* go = (MuseGameObject*)o;
			uint32_t n = 0;
			for (uint32_t c = 0; c < go->components.count; c++)
			{
				// Los que faltan (guion sin clase, tipo sin escribir) se quitan de la lista.
				MuseComponent* component = (MuseComponent*)find_as((MuseId)(intptr_t)go->components[c], MUSE_CLASS_Component);
				if (component == NULL) continue;
				component->game_object = go;
				if (is_transform(component)) go->transform = (MuseTransform*)component;
				go->components[n++] = component;
			}
			go->components.count = n;
		}
		else if (is_transform(o)) fresh.add((MuseTransform*)o);
	}
	// Manda la lista de hijos; el padre que trae cada uno es redundante.
	for (uint32_t i = 0; i < fresh.count; i++) fresh[i]->parent = NULL;
	for (uint32_t i = 0; i < fresh.count; i++)
	{
		MuseTransform* t = fresh[i];
		uint32_t n = 0;
		for (uint32_t c = 0; c < t->children.count; c++)
		{
			MuseTransform* child = (MuseTransform*)find_as((MuseId)(intptr_t)t->children[c], MUSE_CLASS_Transform);
			if (child == NULL || child->game_object == NULL || child->parent != NULL) continue;
			child->parent = t;
			child->sibling = n;
			t->children[n++] = child;
		}
		t->children.count = n;
	}
	for (uint32_t i = 0; i < fresh.count; i++) fresh[i]->flags &= ~(uint32_t)MUSE_OBJECT_UNLINKED;
	for (uint32_t i = 0; i < fresh.count; i++) if (fresh[i]->parent == NULL) rect_init(fresh[i]);
}

// ---- Tipo
namespace
{
void transform_construct(MuseObject* o)
{
	MuseTransform* t = (MuseTransform*)o;
	t->rotation.w = 1;
	t->scale.x = t->scale.y = t->scale.z = 1;
	t->version = 1;
	t->world_dirty = t->inverse_dirty = true;
}
bool transform_read(MuseObject* o, MuseReader* r)
{
	MuseTransform* t = (MuseTransform*)o;
	muse_component_read(t, r);
	muse_read_floats(r, &t->rotation.x, 4);
	muse_read_floats(r, &t->position.x, 3);
	muse_read_floats(r, &t->scale.x, 3);
	const uint32_t n = muse_read_count(r, 12);
	t->children.reserve(n, MUSE_MEM_OBJECT);
	for (uint32_t i = 0; i < n; i++) t->children.push((MuseTransform*)(intptr_t)muse_read_reference(r), MUSE_MEM_OBJECT);
	muse_read_reference(r);            // m_Father
	t->flags |= MUSE_OBJECT_UNLINKED;
	return !r->failed;
}
void transform_clone(MuseObject* to, const MuseObject* from, const MuseRemap*)
{
	MuseTransform* a = (MuseTransform*)to;
	const MuseTransform* b = (const MuseTransform*)from;
	a->rotation = b->rotation; a->position = b->position; a->scale = b->scale;
}
void transform_visit(MuseObject* o, MuseVisitor* v)
{
	const MuseTransform* t = (MuseTransform*)o;
	if (t->flags & MUSE_OBJECT_UNLINKED) return;
	muse_visit(v, muse_id(t->game_object));
	muse_visit(v, muse_id(t->parent));
	for (uint32_t i = 0; i < t->children.count; i++) muse_visit(v, t->children[i]->id);
}
void transform_destruct(MuseObject* o) { ((MuseTransform*)o)->children.clear(); }

const MuseTransform* find_path(const MuseTransform* t, const char* path, bool only_active)
{
	while (*path == '/') path++;
	if (*path == 0) return t;
	const char* slash = strchr(path, '/');
	const size_t n = slash ? (size_t)(slash - path) : strlen(path);
	const char* rest = path + n;
	if (n == 2 && path[0] == '.' && path[1] == '.') return t->parent ? find_path(t->parent, rest, only_active) : NULL;
	for (uint32_t i = 0; i < t->children.count; i++)
	{
		const MuseTransform* child = t->children[i];
		const char* name = muse_object_name(child);
		if (strncmp(name, path, n) != 0 || name[n] != 0 || (only_active && !child->game_object->active_in_hierarchy)) continue;
		if (const MuseTransform* found = find_path(child, rest, only_active)) return found;
	}
	return NULL;
}
}

const MuseTypeInfo own::transform_type = { MUSE_CLASS_Transform, "Transform", &component_type, sizeof(MuseTransform), MUSE_TYPE_COMPONENT | MUSE_TYPE_SINGLE, "UnityEngine.CoreModule", "UnityEngine",
	0x93622bd49830b594ull, transform_construct, transform_read, NULL, transform_clone, NULL, transform_visit, transform_destruct };

// ---- UnityEngine.Transform
void muse_Transform_get_localPosition_Injected(Il2CppObject* self, MuseVector3* ret) { *ret = self_transform(self)->position; }
void muse_Transform_set_localPosition_Injected(Il2CppObject* self, MuseVector3* value) { muse_transform_set_local(self_transform(self), value, NULL, NULL); }
void muse_Transform_get_localRotation_Injected(Il2CppObject* self, MuseQuaternion* ret) { *ret = self_transform(self)->rotation; }
void muse_Transform_set_localRotation_Injected(Il2CppObject* self, MuseQuaternion* value) { muse_transform_set_local(self_transform(self), NULL, value, NULL); }
void muse_Transform_get_localScale_Injected(Il2CppObject* self, MuseVector3* ret) { *ret = self_transform(self)->scale; }
void muse_Transform_set_localScale_Injected(Il2CppObject* self, MuseVector3* value) { muse_transform_set_local(self_transform(self), NULL, NULL, value); }
void muse_Transform_get_position_Injected(Il2CppObject* self, MuseVector3* ret) { *ret = world_position(self_transform(self)); }
void muse_Transform_set_position_Injected(Il2CppObject* self, MuseVector3* value) { muse_transform_set_world(self_transform(self), value, NULL); }
void muse_Transform_get_rotation_Injected(Il2CppObject* self, MuseQuaternion* ret) { *ret = world_rotation(self_transform(self)); }
void muse_Transform_set_rotation_Injected(Il2CppObject* self, MuseQuaternion* value) { muse_transform_set_world(self_transform(self), NULL, value); }
void muse_Transform_SetPositionAndRotation_Injected(Il2CppObject* self, MuseVector3* position, MuseQuaternion* rotation) { muse_transform_set_world(self_transform(self), position, rotation); }
void muse_Transform_get_localToWorldMatrix_Injected(Il2CppObject* self, MuseMatrix4x4* ret) { *ret = *muse_transform_world(self_transform(self)); }
void muse_Transform_get_worldToLocalMatrix_Injected(Il2CppObject* self, MuseMatrix4x4* ret) { *ret = *muse_transform_world_inverse(self_transform(self)); }

void muse_Transform_get_lossyScale_Injected(Il2CppObject* self, MuseVector3* ret)
{
	MuseTransform* t = self_transform(self);
	const MuseMatrix4x4* m = muse_transform_world(t);
	const MuseQuaternion back = conjugate(world_rotation(t));
	ret->x = rotated(back, column(*m, 0)).x;
	ret->y = rotated(back, column(*m, 1)).y;
	ret->z = rotated(back, column(*m, 2)).z;
}

void muse_Transform_TransformPoint_Injected(Il2CppObject* self, MuseVector3* position, MuseVector3* ret) { const MuseVector3 v = *position; muse_matrix_point(muse_transform_world(self_transform(self)), &v, ret); }
void muse_Transform_TransformVector_Injected(Il2CppObject* self, MuseVector3* vector, MuseVector3* ret) { const MuseVector3 v = *vector; muse_matrix_vector(muse_transform_world(self_transform(self)), &v, ret); }
void muse_Transform_TransformDirection_Injected(Il2CppObject* self, MuseVector3* direction, MuseVector3* ret) { *ret = rotated(world_rotation(self_transform(self)), *direction); }
void muse_Transform_InverseTransformVector_Injected(Il2CppObject* self, MuseVector3* vector, MuseVector3* ret) { const MuseVector3 v = *vector; muse_matrix_vector(muse_transform_world_inverse(self_transform(self)), &v, ret); }
void muse_Transform_InverseTransformPoint_Injected(Il2CppObject* self, MuseVector3* position, MuseVector3* ret) { *ret = point_into(self_transform(self), *position); }
void muse_Transform_InverseTransformDirection_Injected(Il2CppObject* self, MuseVector3* direction, MuseVector3* ret) { *ret = rotated(conjugate(world_rotation(self_transform(self))), *direction); }

void muse_Transform_Internal_LookAt_Injected(Il2CppObject* self, MuseVector3* worldPosition, MuseVector3* worldUp)
{
	MuseTransform* t = self_transform(self);
	MuseVector3 forward = difference(*worldPosition, world_position(t));
	if (forward.x * forward.x + forward.y * forward.y + forward.z * forward.z < 1e-10f) return;
	MuseQuaternion q;
	muse_Quaternion_LookRotation_Injected(&forward, worldUp, &q);
	muse_transform_set_world(t, NULL, &q);
}

void muse_Transform_RotateAroundInternal_Injected(Il2CppObject* self, MuseVector3* axis, float angle)
{
	MuseTransform* t = self_transform(self);
	const float n = sqrtf(axis->x * axis->x + axis->y * axis->y + axis->z * axis->z);
	if (n < 1e-6f) return;
	const float s = sinf(angle / 2) / n;
	const MuseQuaternion turn = { axis->x * s, axis->y * s, axis->z * s, cosf(angle / 2) }, q = times(turn, world_rotation(t));
	muse_transform_set_world(t, NULL, &q);
}

Il2CppObject* muse_Transform_GetParent(Il2CppObject* self) { return muse_managed(self_transform(self)->parent); }
Il2CppObject* muse_Transform_GetRoot(Il2CppObject* self)
{
	MuseTransform* t = self_transform(self);
	while (t->parent != NULL) t = t->parent;
	return muse_managed(t);
}
void muse_Transform_SetParent(Il2CppObject* self, Il2CppObject* parent, bool worldPositionStays)
{
	MuseTransform *t = self_transform(self), *p = muse_argument<MuseTransform>(parent);
	if (p != NULL && !is_transform(p)) muse_throw_argument("parent");
	muse_transform_set_parent(t, p, worldPositionStays);
}
int32_t muse_Transform_get_childCount(Il2CppObject* self) { return (int32_t)self_transform(self)->children.count; }
Il2CppObject* muse_Transform_GetChild(Il2CppObject* self, int32_t index)
{
	const MuseTransform* t = self_transform(self);
	if ((uint32_t)index >= t->children.count) muse_throw("UnityEngine", "UnityException", "child index out of range");
	return muse_managed(t->children[index]);
}
int32_t muse_Transform_GetSiblingIndex(Il2CppObject* self) { return (int32_t)muse_transform_sibling(self_transform(self)); }
void muse_Transform_SetSiblingIndex(Il2CppObject* self, int32_t index) { muse_transform_set_sibling(self_transform(self), index); }
void muse_Transform_SetAsFirstSibling(Il2CppObject* self) { muse_transform_set_sibling(self_transform(self), 0); }
void muse_Transform_SetAsLastSibling(Il2CppObject* self) { muse_transform_set_sibling(self_transform(self), -1); }
bool muse_Transform_IsChildOf(Il2CppObject* self, Il2CppObject* parent) { return descends(self_transform(self), self_transform(parent)); }

// hasChanged solo se apaga desde C#. Hay que dejar limpia la matriz: un cambio sobre una ya sucia no llega a los hijos.
void muse_Transform_set_hasChanged(Il2CppObject* self, bool value)
{
	MuseTransform* t = self_transform(self);
	muse_transform_world(t);
	t->has_changed = value;
}

Il2CppObject* muse_Transform_FindRelativeTransformWithPath(Il2CppObject* transform, Il2CppString* path, bool isActiveOnly)
{
	MuseTransform* t = self_transform(transform);
	char* text = muse_string_dup(path, MUSE_MEM_MISC);
	const MuseTransform* found = find_path(t, text, isActiveOnly);
	muse_free(text);
	return muse_managed((MuseTransform*)found);
}
