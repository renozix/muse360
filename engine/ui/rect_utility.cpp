// RectTransformUtility: ajuste a píxel entero y pertenencia de un punto. UISystemProfilerApi, que sin perfilador no hace nada.
#include "ui.h"
#include <math.h>

namespace
{
// Punto de pantalla al plano del rectángulo, en su espacio local.
bool to_local(MuseRectTransform* rect, const MuseVector2* screen, MuseCamera* camera, MuseVector2* local)
{
	const MuseMatrix4x4* inverse = muse_transform_world_inverse(rect);
	MuseRay ray;
	// Sin cámara, la pantalla y el mundo son lo mismo.
	if (camera) muse_camera_screen_ray(camera, screen, &ray);
	else { const MuseRay r = { { screen->x, screen->y, -100 }, { 0, 0, 1 } }; ray = r; }
	MuseVector3 from, along;
	muse_matrix_point(inverse, &ray.m_Origin, &from);
	muse_matrix_vector(inverse, &ray.m_Direction, &along);
	if (fabsf(along.z) < 1e-9f) return false;
	const float t = -from.z / along.z;
	local->x = from.x + along.x * t; local->y = from.y + along.y * t;
	return true;
}

// Escala de un lienzo que ajusta a píxel, o 0 si no lo hace.
float snapping(Il2CppObject* canvas)
{
	if (canvas == NULL || !muse_Canvas_get_pixelPerfect(canvas) || muse_Canvas_get_renderMode(canvas) == RCANVAS_WORLD) return 0;
	return muse_Canvas_get_scaleFactor(canvas);
}

struct ToCanvas { MuseMatrix4x4 matrix, inverse; };
bool to_canvas(MuseTransform* element, Il2CppObject* canvas, ToCanvas* out)
{
	CanvasData* c = muse_argument<CanvasData>(canvas);
	if (c == NULL || element == NULL) return false;
	MuseRectTransform* root = (MuseRectTransform*)canvas_root(c)->game_object->transform;
	muse_matrix_multiply(&out->matrix, muse_transform_world_inverse(root), muse_transform_world(element));
	return muse_matrix_inverse(&out->inverse, &out->matrix);
}
// Origen de los píxeles: la esquina del lienzo, no su pivote.
MuseVector2 corner_of(Il2CppObject* canvas)
{
	const MuseRect* r = muse_rect_get((MuseRectTransform*)canvas_root(muse_argument<CanvasData>(canvas))->game_object->transform);
	const MuseVector2 v = { r->m_XMin, r->m_YMin };
	return v;
}
MuseVector2 snap(const ToCanvas& m, const MuseVector2& point, const MuseVector2& corner, float scale)
{
	const MuseVector3 p = { point.x, point.y, 0 };
	MuseVector3 q, r;
	muse_matrix_point(&m.matrix, &p, &q);
	q.x = floorf((q.x - corner.x) * scale + 0.5f) / scale + corner.x;
	q.y = floorf((q.y - corner.y) * scale + 0.5f) / scale + corner.y;
	muse_matrix_point(&m.inverse, &q, &r);
	const MuseVector2 v = { r.x, r.y };
	return v;
}
}

bool muse_rect_contains(MuseRectTransform* rect, const MuseVector2* screen, MuseCamera* camera, MuseVector2* local)
{
	MuseVector2 p;
	if (rect == NULL || !to_local(rect, screen, camera, &p)) return false;
	if (local) *local = p;
	const MuseRect* r = muse_rect_get(rect);
	return p.x >= r->m_XMin && p.x < r->m_XMin + r->m_Width && p.y >= r->m_YMin && p.y < r->m_YMin + r->m_Height;
}

bool muse_RectTransformUtility_PointInRectangle_Injected(MuseVector2* screenPoint, Il2CppObject* rect, Il2CppObject* cam, MuseVector4* offset)
{
	MuseRectTransform* t = muse_argument<MuseRectTransform>(rect);
	MuseVector2 p;
	if (t == NULL || !to_local(t, screenPoint, muse_argument<MuseCamera>(cam), &p)) return false;
	// offset encoge el rectángulo: izquierda, abajo, derecha y arriba.
	const MuseRect* r = muse_rect_get(t);
	return p.x >= r->m_XMin + offset->x && p.x < r->m_XMin + r->m_Width - offset->z && p.y >= r->m_YMin + offset->y && p.y < r->m_YMin + r->m_Height - offset->w;
}

void muse_RectTransformUtility_PixelAdjustPoint_Injected(MuseVector2* point, Il2CppObject* elementTransform, Il2CppObject* canvas, MuseVector2* ret)
{
	*ret = *point;
	const float scale = snapping(canvas);
	ToCanvas m;
	if (scale > 0 && to_canvas(muse_argument<MuseTransform>(elementTransform), canvas, &m)) *ret = snap(m, *point, corner_of(canvas), scale);
}

void muse_RectTransformUtility_PixelAdjustRect_Injected(Il2CppObject* rectTransform, Il2CppObject* canvas, MuseRect* ret)
{
	MuseRectTransform* t = muse_self<MuseRectTransform>(rectTransform);
	*ret = *muse_rect_get(t);
	const float scale = snapping(canvas);
	ToCanvas m;
	if (scale <= 0 || !to_canvas(t, canvas, &m)) return;
	const MuseVector2 corner = corner_of(canvas), low = { ret->m_XMin, ret->m_YMin }, high = { low.x + ret->m_Width, low.y + ret->m_Height };
	const MuseVector2 a = snap(m, low, corner, scale), b = snap(m, high, corner, scale);
	const MuseRect r = { a.x, a.y, b.x - a.x, b.y - a.y };
	*ret = r;
}

void muse_UISystemProfilerApi_AddMarker(Il2CppString*, Il2CppObject*) { }
void muse_UISystemProfilerApi_BeginSample(int32_t) { }
void muse_UISystemProfilerApi_EndSample(int32_t) { }
