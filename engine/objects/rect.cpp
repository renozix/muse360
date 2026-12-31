// RectTransform: tamaño y posición a partir de anclas, y aviso a los guiones cuando cambian.
#include "private.h"

using namespace own;

namespace
{
MuseArray<MuseId> changed;             // por avisar
uint32_t next_changed;

inline bool same(float a, float b) { return a == b; }
inline bool same(const MuseVector2& a, const MuseVector2& b) { return a.x == b.x && a.y == b.y; }

// Rectángulo del padre. Sin padre, o si es una transformación simple, es un punto en su origen.
MuseRect parent_rect(const MuseRectTransform* t)
{
	const MuseRect none = { 0, 0, 0, 0 };
	const MuseRectTransform* p = as_rect(t->parent);
	return p ? p->rect : none;
}

// Punto del padre del que cuelga anchored: el pivote dentro de las anclas.
MuseVector2 anchor_point(const MuseRectTransform* t, const MuseRect& p)
{
	const MuseVector2 v = { p.m_XMin + p.m_Width * (t->anchor_min.x + (t->anchor_max.x - t->anchor_min.x) * t->pivot.x),
		p.m_YMin + p.m_Height * (t->anchor_min.y + (t->anchor_max.y - t->anchor_min.y) * t->pivot.y) };
	return v;
}

void solve(MuseRectTransform* t, bool* moved, bool* resized)
{
	const MuseRect p = parent_rect(t);
	const MuseVector2 at = anchor_point(t, p);
	const float x = at.x + t->anchored.x, y = at.y + t->anchored.y;
	const float w = p.m_Width * (t->anchor_max.x - t->anchor_min.x) + t->size_delta.x, h = p.m_Height * (t->anchor_max.y - t->anchor_min.y) + t->size_delta.y;
	const MuseRect r = { -t->pivot.x * w, -t->pivot.y * h, w, h };
	*moved = !same(x, t->position.x) || !same(y, t->position.y);
	*resized = !same(r.m_XMin, t->rect.m_XMin) || !same(r.m_YMin, t->rect.m_YMin) || !same(w, t->rect.m_Width) || !same(h, t->rect.m_Height);
	t->position.x = x; t->position.y = y;
	t->rect = r;
	t->rect_dirty = false;
}
}

void own::rect_init(MuseTransform* branch)
{
	bool moved, resized;
	if (MuseRectTransform* r = as_rect(branch)) { solve(r, &moved, &resized); if (moved) muse_transform_invalidate(r); }
	for (uint32_t i = 0; i < branch->children.count; i++) rect_init(branch->children[i]);
}

void own::rect_update(MuseRectTransform* t)
{
	bool moved, resized;
	solve(t, &moved, &resized);
	if (moved) muse_transform_invalidate(t);
	if (!resized) return;
	if (!t->size_changed) { t->size_changed = true; changed.push(t->id, MUSE_MEM_MISC); }
	for (uint32_t i = 0; i < t->children.count; i++) if (MuseRectTransform* child = as_rect(t->children[i])) rect_update(child);
}

void own::rect_from_position(MuseRectTransform* t)
{
	const MuseVector2 at = anchor_point(t, parent_rect(t));
	t->anchored.x = t->position.x - at.x;
	t->anchored.y = t->position.y - at.y;
}

void own::rects_changed(MuseTransform* branch)
{
	if (MuseRectTransform* r = as_rect(branch)) rect_update(r);
	muse_rect_flush();
}

const MuseRect* muse_rect_get(MuseRectTransform* t) { return &t->rect; }
void muse_rect_changed(MuseRectTransform* t) { rect_update(t); }

void muse_rect_drive(MuseRectTransform* t, MuseId driver, const MuseVector2* size, const MuseVector3* scale, const MuseVector3* position)
{
	const MuseVector2 zero = { 0, 0 }, half = { 0.5f, 0.5f };
	t->driver = driver;
	t->driven = 0xFFFFFFFF;            // DrivenTransformProperties.All
	t->anchor_min = t->anchor_max = zero;
	t->pivot = half;
	if (size) t->size_delta = *size;
	muse_transform_set_local(t, position, NULL, scale);
	rect_from_position(t);
	rect_update(t);
}

// Cada aviso puede cambiar otros rectángulos y volver a entrar aquí: la llamada interior vacía la lista de las dos.
// Los rectángulos se calculan al pedirlos: solo falta repartir los avisos.
void muse_RectTransform_ForceUpdateRectTransforms(Il2CppObject* self) { muse_self<MuseObject>(self); muse_rect_flush(); }
void muse_rect_flush()
{
	while (next_changed < changed.count)
	{
		MuseRectTransform* t = (MuseRectTransform*)find_as(changed[next_changed++], MUSE_CLASS_RectTransform);
		if (t == NULL) continue;
		t->size_changed = false;
		if (alive(t)) muse_message_object(t->game_object, MUSE_MSG_OnRectTransformDimensionsChange, false);
	}
	next_changed = changed.count = 0;
}

// ---- Tipo
namespace
{
void rect_construct(MuseObject* o)
{
	transform_type.construct(o);
	MuseRectTransform* t = (MuseRectTransform*)o;
	t->anchor_min.x = t->anchor_min.y = t->anchor_max.x = t->anchor_max.y = t->pivot.x = t->pivot.y = 0.5f;
	t->size_delta.x = t->size_delta.y = 100;
}
bool rect_read(MuseObject* o, MuseReader* r)
{
	MuseRectTransform* t = (MuseRectTransform*)o;
	if (!transform_type.read(o, r)) return false;
	muse_read_floats(r, &t->anchor_min.x, 2);
	muse_read_floats(r, &t->anchor_max.x, 2);
	muse_read_floats(r, &t->anchored.x, 2);
	muse_read_floats(r, &t->size_delta.x, 2);
	muse_read_floats(r, &t->pivot.x, 2);
	return !r->failed;
}
void rect_clone(MuseObject* to, const MuseObject* from, const MuseRemap* remap)
{
	transform_type.clone(to, from, remap);
	MuseRectTransform* a = (MuseRectTransform*)to;
	const MuseRectTransform* b = (const MuseRectTransform*)from;
	a->anchor_min = b->anchor_min; a->anchor_max = b->anchor_max; a->anchored = b->anchored; a->size_delta = b->size_delta; a->pivot = b->pivot;
}

inline MuseRectTransform* self_rect(Il2CppObject* m) { return (MuseRectTransform*)self(m, MUSE_CLASS_RectTransform); }

// El aviso sale en el acto y no en la fase de rectángulos: la disposición de uGUI cambia tamaños dentro de willRenderCanvases
// y espera que cada elemento marque lo suyo antes de seguir.
void set(Il2CppObject* managed, MuseVector2 MuseRectTransform::*field, const MuseVector2* value)
{
	MuseRectTransform* t = self_rect(managed);
	if (same(t->*field, *value)) return;
	t->*field = *value;
	rect_update(t);
	muse_rect_flush();
}
}

const MuseTypeInfo own::rect_type = { MUSE_CLASS_RectTransform, "RectTransform", &transform_type, sizeof(MuseRectTransform), MUSE_TYPE_COMPONENT | MUSE_TYPE_SINGLE, "UnityEngine.CoreModule", "UnityEngine",
	0xf07edc5d19fa9e2dull, rect_construct, rect_read, NULL, rect_clone, NULL, NULL, NULL };

// ---- UnityEngine.RectTransform
void muse_RectTransform_get_anchorMax_Injected(Il2CppObject* self, MuseVector2* ret) { *ret = self_rect(self)->anchor_max; }
void muse_RectTransform_get_anchorMin_Injected(Il2CppObject* self, MuseVector2* ret) { *ret = self_rect(self)->anchor_min; }
void muse_RectTransform_get_anchoredPosition_Injected(Il2CppObject* self, MuseVector2* ret) { *ret = self_rect(self)->anchored; }
void muse_RectTransform_get_pivot_Injected(Il2CppObject* self, MuseVector2* ret) { *ret = self_rect(self)->pivot; }
void muse_RectTransform_get_sizeDelta_Injected(Il2CppObject* self, MuseVector2* ret) { *ret = self_rect(self)->size_delta; }
void muse_RectTransform_get_rect_Injected(Il2CppObject* self, MuseRect* ret) { *ret = self_rect(self)->rect; }
void muse_RectTransform_set_anchorMax_Injected(Il2CppObject* self, MuseVector2* value) { set(self, &MuseRectTransform::anchor_max, value); }
void muse_RectTransform_set_anchorMin_Injected(Il2CppObject* self, MuseVector2* value) { set(self, &MuseRectTransform::anchor_min, value); }
void muse_RectTransform_set_anchoredPosition_Injected(Il2CppObject* self, MuseVector2* value) { set(self, &MuseRectTransform::anchored, value); }
void muse_RectTransform_set_pivot_Injected(Il2CppObject* self, MuseVector2* value) { set(self, &MuseRectTransform::pivot, value); }
void muse_RectTransform_set_sizeDelta_Injected(Il2CppObject* self, MuseVector2* value) { set(self, &MuseRectTransform::size_delta, value); }
