// LineRenderer y TrailRenderer: una cinta que mira a la cámara o al eje z de su objeto, con el ancho y el color repartidos por su
// longitud. Las esquinas y las puntas redondeadas no se añaden: la cinta dobla con un corte recto.
#include "render.h"

namespace
{
MuseArray<MuseId> active_lines;
enum { ALIGN_VIEW = 0, TEXTURE_STRETCH = 0, TEXTURE_TILE = 1, TEXTURE_PER_SEGMENT = 2, TEXTURE_REPEAT = 3, MOST_POINTS = 4096 };

inline MuseVector3 minus(const MuseVector3& a, const MuseVector3& b) { const MuseVector3 v = { a.x - b.x, a.y - b.y, a.z - b.z }; return v; }
inline MuseVector3 cross(const MuseVector3& a, const MuseVector3& b) { const MuseVector3 v = { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; return v; }
inline float length(const MuseVector3& v) { return __builtin_sqrtf(v.x * v.x + v.y * v.y + v.z * v.z); }
inline bool is_trail(const LineData* d) { return d->type->class_id == CLASS_TrailRenderer; }

void curve_two(MuseCurve* c, float from, float to)
{
	const float slope = to - from;
	const MuseCurveKey a = { 0, from, slope, slope, 0, 0, 0 }, b = { 1, to, slope, slope, 0, 0, 0 };
	c->keys.count = 0;
	c->keys.push(a, MUSE_MEM_ANIMATION);
	c->keys.push(b, MUSE_MEM_ANIMATION);
}
void gradient_two(MuseGradient* g, const MuseColor& from, const MuseColor& to)
{
	memset(g, 0, sizeof(*g));
	g->keys[0] = from; g->keys[1] = to;
	g->color_times[1] = g->alpha_times[1] = 65535;
	g->color_count = g->alpha_count = 2;
}
MuseColor gradient_at(const MuseGradient* g, float t) { MuseColor c; muse_gradient_evaluate(g, t, &c); return c; }

void line_defaults(MuseObject* o)
{
	LineData* d = (LineData*)o;
	muse_renderer_construct(d);
	d->width = 1;
	d->time = 5;
	d->spacing = 0.1f;
	d->emitting = d->world = true;
	curve_two(&d->curve, 1, 1);
	const MuseColor white = { 1, 1, 1, 1 };
	gradient_two(&d->gradient, white, white);
	if (is_trail(d)) return;
	d->points.resize(2, MUSE_MEM_OBJECT);            // LineRenderer nace con dos puntos: el origen y uno delante
	d->points[1].at.z = 1;
}
bool trail_read(MuseObject* o, MuseReader* r)
{
	LineData* d = (LineData*)o;
	muse_renderer_read(d, r);
	d->time = muse_read_f32(r);
	d->width = muse_read_f32(r);
	d->curve.keys.count = 0;
	for (uint32_t n = muse_read_count(r, 28); n-- && !r->failed; )
	{
		MuseCurveKey k;
		muse_read_floats(r, &k.time, 4);
		k.weighted = muse_read_i32(r);
		muse_read_floats(r, &k.in_weight, 2);
		d->curve.keys.push(k, MUSE_MEM_ANIMATION);
	}
	muse_read_align(r);
	d->curve.pre_wrap = muse_read_i32(r);
	d->curve.post_wrap = muse_read_i32(r);
	d->curve.rotation_order = muse_read_i32(r);
	MuseGradient& g = d->gradient;
	muse_read_floats(r, &g.keys[0].r, 32);
	for (int i = 0; i < 8; i++) g.color_times[i] = muse_read_u16(r);
	for (int i = 0; i < 8; i++) g.alpha_times[i] = muse_read_u16(r);
	g.mode = muse_read_i32(r);
	g.color_count = muse_read_u8(r);
	g.alpha_count = muse_read_u8(r);
	muse_read_align(r);
	if (g.color_count > 8 || g.alpha_count > 8) r->failed = true;
	d->corners = muse_read_i32(r);
	d->caps = muse_read_i32(r);
	d->alignment = muse_read_i32(r);
	d->texture_mode = muse_read_i32(r);
	d->shadow_bias = muse_read_f32(r);
	d->lighting = muse_read_bool(r); muse_read_align(r);
	d->spacing = muse_read_f32(r);
	d->autodestruct = muse_read_bool(r);
	d->emitting = muse_read_bool(r);
	return !r->failed;
}
void line_clone(MuseObject* to, const MuseObject* from, const MuseRemap* remap)
{
	LineData* d = (LineData*)to;
	const LineData* s = (const LineData*)from;
	muse_renderer_clone(d, s, remap);
	d->width = s->width; d->gradient = s->gradient;
	d->corners = s->corners; d->caps = s->caps; d->alignment = s->alignment; d->texture_mode = s->texture_mode;
	d->shadow_bias = s->shadow_bias; d->time = s->time; d->spacing = s->spacing;
	d->lighting = s->lighting; d->autodestruct = s->autodestruct; d->emitting = s->emitting; d->world = s->world; d->loop = s->loop;
	d->curve.pre_wrap = s->curve.pre_wrap; d->curve.post_wrap = s->curve.post_wrap; d->curve.rotation_order = s->curve.rotation_order;
	d->curve.keys.count = d->points.count = 0;
	for (uint32_t i = 0; i < s->curve.keys.count; i++) d->curve.keys.push(s->curve.keys[i], MUSE_MEM_ANIMATION);
	for (uint32_t i = 0; !is_trail(s) && i < s->points.count; i++) d->points.push(s->points[i], MUSE_MEM_OBJECT);
}
void line_activate(MuseObject* o, bool active)
{
	LineData* d = (LineData*)o;
	muse_renderer_activate(d, active);
	const bool on = d->extra.slot != 0;
	uint32_t at = 0;
	while (at < active_lines.count && active_lines[at] != d->id) at++;
	if (on == (at < active_lines.count)) return;
	if (on) active_lines.push(d->id, MUSE_MEM_OBJECT); else active_lines.remove_swap(at);
	if (is_trail(d)) d->points.count = 0;            // una estela apagada no une el sitio donde se fue con el sitio donde vuelve
}
void line_destruct(MuseObject* o)
{
	LineData* d = (LineData*)o;
	line_activate(o, false);
	muse_renderer_destruct(d);
	d->points.clear();
	d->curve.keys.clear();
}
#define LINE_TYPE(var, id, name, key, read) MuseTypeInfo var = { id, name, NULL, sizeof(LineData), MUSE_TYPE_COMPONENT | MUSE_TYPE_ENABLED, "UnityEngine.CoreModule", "UnityEngine", key, line_defaults, read, NULL, line_clone, line_activate, NULL, line_destruct };
LINE_TYPE(type_line, CLASS_LineRenderer, "LineRenderer", 0, NULL)
LINE_TYPE(type_trail, CLASS_TrailRenderer, "TrailRenderer", 0x861ab4a2b1c48f83ull, trail_read)

// ---- Estela: gasta por la cola y añade por la cabeza
void trail_step(LineData* d, const MuseVector3& head, float now)
{
	MuseArray<LinePoint>& p = d->points;
	uint32_t gone = 0;
	while (gone + 1 < p.count && now - p[gone + 1].born >= d->time) gone++;
	if (gone) { memmove(p.data, p.data + gone, (p.count - gone) * sizeof(LinePoint)); p.count -= gone; }
	if (p.count > 1 && now - p[0].born > d->time)
	{
		// La cola se acorta sin saltos: el punto más viejo avanza hacia el siguiente.
		const float cut = now - d->time, span = p[1].born - p[0].born, t = span > 0 ? (cut - p[0].born) / span : 1;
		for (int i = 0; i < 3; i++) (&p[0].at.x)[i] += ((&p[1].at.x)[i] - (&p[0].at.x)[i]) * t;
		p[0].born = cut;
	}
	else if (p.count == 1 && now - p[0].born >= d->time) p.count = 0;
	if (!d->emitting) return;
	const LinePoint point = { head, now };
	if (p.count == 0 || length(minus(head, p[p.count - 1].at)) >= (d->spacing > 0 ? d->spacing : 1e-4f)) { if (p.count < MOST_POINTS) p.push(point, MUSE_MEM_OBJECT); }
}

// Las cámaras encendidas, al día. Cada línea se orienta a la primera que ve su capa.
struct View { MuseVector3 at, forward; uint32_t mask; bool flat; };
struct Views { View list[8]; uint32_t count; };
bool view_add(MuseObject* o, void* user)
{
	Views* all = (Views*)user;
	MuseCamera* c = (MuseCamera*)o;
	if (!c->enabled || c->game_object == NULL || !c->game_object->active_in_hierarchy) return true;
	MuseMatrix4x4 to_camera, projection;
	muse_camera_matrices(c, &to_camera, &projection);
	View& v = all->list[all->count++];
	memcpy(&v.at, c->state.position, 12);
	memcpy(&v.forward, c->state.forward, 12);
	v.mask = c->state.culling_mask;
	v.flat = c->state.orthographic != 0;
	return all->count < 8;
}

// list va de la cabeza (t = 0) a la cola (t = 1).
bool ribbon(LineData* d, const MuseVector3* list, uint32_t count, const View* view, const MuseVector3& own_axis)
{
	float total = 0;
	for (uint32_t i = 1; i < count; i++) total += length(minus(list[i], list[i - 1]));
	const RRenderer handle = count < 2 || total <= 0 || d->materials.count == 0 ? 0 : muse_renderer_handle(d);
	uint16_t* index = NULL;
	RDynamicVertex* to = handle ? render_dynamic_begin(handle, count * 2, (count - 1) * 6, &index) : NULL;
	if (to == NULL) return false;
	float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f }, run = 0;
	MuseVector3 across = { 0, 1, 0 };
	for (uint32_t i = 0; i < count; i++)
	{
		if (i) run += length(minus(list[i], list[i - 1]));
		const float t = run / total, half = muse_curve_evaluate(&d->curve, t) * d->width * 0.5f;
		const MuseVector3 along = minus(list[i + 1 < count ? i + 1 : i], list[i ? i - 1 : 0]);
		const MuseVector3 side = cross(along, d->alignment != ALIGN_VIEW ? own_axis : view->flat ? view->forward : minus(list[i], view->at));
		const float l = length(side);
		if (l > 1e-6f) { across.x = side.x / l; across.y = side.y / l; across.z = side.z / l; }
		const MuseColor c = gradient_at(&d->gradient, t);
		RColor32 color;
		for (int k = 0; k < 4; k++) { const float f = (&c.r)[k]; (&color.r)[k] = (uint8_t)((f < 0 ? 0 : f > 1 ? 1 : f) * 255 + 0.5f); }
		const float u = d->texture_mode == TEXTURE_TILE ? run : d->texture_mode == TEXTURE_PER_SEGMENT ? (float)i / (float)(count - 1) : d->texture_mode == TEXTURE_REPEAT ? (float)i : t;
		for (int s = 0; s < 2; s++, to++)
		{
			const float w = s ? -half : half;
			for (int k = 0; k < 3; k++)
			{
				const float x = (&list[i].x)[k] + (&across.x)[k] * w;
				to->position[k] = x;
				if (x < lo[k]) lo[k] = x;
				if (x > hi[k]) hi[k] = x;
			}
			to->color = color;
			const RVec4 uv = { u, s ? 0.0f : 1.0f, 0, 0 };
			to->uv = uv;
		}
		if (i + 1 == count) break;
		const uint16_t a = (uint16_t)(i * 2);
		const uint16_t quad[6] = { a, (uint16_t)(a + 1), (uint16_t)(a + 2), (uint16_t)(a + 2), (uint16_t)(a + 1), (uint16_t)(a + 3) };
		memcpy(index + i * 6, quad, sizeof(quad));
	}
	render_dynamic_end(handle, count * 2, (count - 1) * 6);
	for (int k = 0; k < 3; k++) { (&d->bounds.m_Center.x)[k] = (lo[k] + hi[k]) * 0.5f; (&d->bounds.m_Extents.x)[k] = (hi[k] - lo[k]) * 0.5f; }
	render_renderer_bounds(handle, (const RBounds*)&d->bounds);
	return true;
}
}

void line_types()
{
	type_add(&type_line, MUSE_CLASS_Renderer);
	type_add(&type_trail, MUSE_CLASS_Renderer);
}

void lines_draw()
{
	if (active_lines.count == 0) return;
	Views views;
	views.count = 0;
	muse_object_each(MUSE_CLASS_Camera, view_add, &views);
	static MuseArray<MuseVector3> list;
	for (uint32_t i = active_lines.count; i-- > 0; )
	{
		LineData* d = muse_ref<LineData>(active_lines[i]);
		MuseTransform* t = d && d->game_object ? d->game_object->transform : NULL;
		if (t == NULL) { active_lines.remove_swap(i); continue; }
		const MuseMatrix4x4* m = muse_transform_world(t);
		const MuseVector3 here = { m->m03, m->m13, m->m23 }, axis = { m->m02, m->m12, m->m22 };
		list.count = 0;
		if (is_trail(d))
		{
			const bool had = d->points.count > 1;
			trail_step(d, here, (float)muse_clock.time);
			if (d->autodestruct && had && d->points.count < 2) { muse_object_destroy(d->game_object, 0); continue; }
			if (d->emitting && d->points.count) list.push(here, MUSE_MEM_MESH);
			for (uint32_t k = d->points.count; k-- > 0; ) if (list.count == 0 || memcmp(&d->points[k].at, &list[list.count - 1], 12) != 0) list.push(d->points[k].at, MUSE_MEM_MESH);
		}
		else
		{
			for (uint32_t k = 0; k < d->points.count; k++)
			{
				MuseVector3 p = d->points[k].at;
				if (!d->world) muse_matrix_point(m, &p, &p);
				list.push(p, MUSE_MEM_MESH);
			}
			if (d->loop && list.count > 2) list.push(list[0], MUSE_MEM_MESH);
		}
		const View* view = NULL;
		for (uint32_t k = 0; k < views.count && view == NULL; k++) if (views.list[k].mask >> d->game_object->layer & 1) view = &views.list[k];
		const bool drawn = (view != NULL || d->alignment != ALIGN_VIEW) && ribbon(d, list.data, list.count, view, axis);
		if (!drawn && d->drawn && d->handle) { uint16_t* none; if (render_dynamic_begin(d->handle, 1, 1, &none)) render_dynamic_end(d->handle, 0, 0); }
		d->drawn = drawn;
	}
}

// ---- Llamadas
static LineData* self_line(Il2CppObject* self) { return muse_self<LineData>(self); }
static void set_width(LineData* d, bool end, float value)
{
	const float a = end ? muse_curve_evaluate(&d->curve, 0) * d->width : value, b = end ? value : muse_curve_evaluate(&d->curve, 1) * d->width;
	d->width = 1;
	curve_two(&d->curve, a, b);
}
static void set_color(LineData* d, bool end, const MuseColor* value)
{
	const MuseColor a = end ? gradient_at(&d->gradient, 0) : *value, b = end ? *value : gradient_at(&d->gradient, 1);
	gradient_two(&d->gradient, a, b);
}
extern "C" {
void muse_LineRenderer_set_startColor_Injected(Il2CppObject* self, MuseColor* value) { set_color(self_line(self), false, value); }
void muse_LineRenderer_set_endColor_Injected(Il2CppObject* self, MuseColor* value) { set_color(self_line(self), true, value); }
void muse_LineRenderer_set_positionCount(Il2CppObject* self, int32_t value)
{
	LineData* d = self_line(self);
	d->points.resize(value < 0 ? 0 : value > MOST_POINTS ? (uint32_t)MOST_POINTS : (uint32_t)value, MUSE_MEM_OBJECT);
}
void muse_LineRenderer_SetPosition_Injected(Il2CppObject* self, int32_t index, MuseVector3* position)
{
	LineData* d = self_line(self);
	if (index < 0 || (uint32_t)index >= d->points.count) { muse_warn_once("LineRenderer.SetPosition", "fuera de los puntos"); return; }
	d->points[index].at = *position;
}
void muse_TrailRenderer_Clear(Il2CppObject* self) { self_line(self)->points.count = 0; }
float muse_TrailRenderer_get_startWidth(Il2CppObject* self) { const LineData* d = self_line(self); return muse_curve_evaluate(&d->curve, 0) * d->width; }
float muse_TrailRenderer_get_endWidth(Il2CppObject* self) { const LineData* d = self_line(self); return muse_curve_evaluate(&d->curve, 1) * d->width; }
void muse_TrailRenderer_set_startWidth(Il2CppObject* self, float value) { set_width(self_line(self), false, value); }
void muse_TrailRenderer_set_endWidth(Il2CppObject* self, float value) { set_width(self_line(self), true, value); }
float muse_TrailRenderer_get_widthMultiplier(Il2CppObject* self) { return self_line(self)->width; }
void muse_TrailRenderer_set_widthMultiplier(Il2CppObject* self, float value) { self_line(self)->width = value; }
void muse_TrailRenderer_get_startColor_Injected(Il2CppObject* self, MuseColor* ret) { *ret = gradient_at(&self_line(self)->gradient, 0); }
void muse_TrailRenderer_get_endColor_Injected(Il2CppObject* self, MuseColor* ret) { *ret = gradient_at(&self_line(self)->gradient, 1); }
void muse_TrailRenderer_set_startColor_Injected(Il2CppObject* self, MuseColor* value) { set_color(self_line(self), false, value); }
void muse_TrailRenderer_set_endColor_Injected(Il2CppObject* self, MuseColor* value) { set_color(self_line(self), true, value); }
float muse_TrailRenderer_get_time(Il2CppObject* self) { return self_line(self)->time; }
void muse_TrailRenderer_set_time(Il2CppObject* self, float value) { self_line(self)->time = value; }
bool muse_TrailRenderer_get_emitting(Il2CppObject* self) { return self_line(self)->emitting; }
void muse_TrailRenderer_set_emitting(Il2CppObject* self, bool value) { self_line(self)->emitting = value; }
bool muse_TrailRenderer_get_autodestruct(Il2CppObject* self) { return self_line(self)->autodestruct; }
void muse_TrailRenderer_set_autodestruct(Il2CppObject* self, bool value) { self_line(self)->autodestruct = value; }
float muse_TrailRenderer_get_minVertexDistance(Il2CppObject* self) { return self_line(self)->spacing; }
void muse_TrailRenderer_set_minVertexDistance(Il2CppObject* self, float value) { self_line(self)->spacing = value; }
int32_t muse_TrailRenderer_get_positionCount(Il2CppObject* self) { return (int32_t)self_line(self)->points.count; }
void muse_TrailRenderer_GetPosition_Injected(Il2CppObject* self, int32_t index, MuseVector3* ret)
{
	const LineData* d = self_line(self);
	if (index < 0 || (uint32_t)index >= d->points.count) muse_throw_argument("index");
	*ret = d->points[index].at;
}
}
