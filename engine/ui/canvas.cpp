// Canvas: rectángulo de los lienzos raíz, orden de dibujo, avisos de reconstrucción y envío al dibujo.
#include "ui.h"
#include <math.h>

bool canvas_order_dirty;

namespace
{
enum { OVERLAY = RCANVAS_OVERLAY, CAMERA = RCANVAS_CAMERA, WORLD = RCANVAS_WORLD };
MuseArray<MuseId> canvases;                              // todos los publicados
MuseArray<MuseId> roots;                                 // los raíces activos, en orden de dibujo
MuseArray<MuseId> placed_items;                          // los elementos con sitio desde la última vuelta
uint32_t rebuilds;
ItemData* item_at(MuseId id)
{
	MuseObject* o = muse_object_find(id);
	return o != NULL && o->type->class_id == MUSE_CLASS_CanvasRenderer ? (ItemData*)o : NULL;
}

MuseRectTransform* rect_of(MuseComponent* c)
{
	MuseTransform* t = c->game_object ? c->game_object->transform : NULL;
	return t && t->type->class_id == MUSE_CLASS_RectTransform ? (MuseRectTransform*)t : NULL;
}

template<class T> T* component(MuseTransform* t, int32_t class_id)
{
	const MuseArray<MuseComponent*>& list = t->game_object->components;
	for (uint32_t i = 0; i < list.count; i++) if (list.data[i]->type->class_id == class_id) return (T*)list.data[i];
	return NULL;
}

void tell_hierarchy(CanvasData* c)
{
	canvas_order_dirty = true;
	// Al activar el objeto entero, cada componente ya se entera por su OnEnable.
	if (c->game_object && !c->game_object->activating && c->game_object->active_in_hierarchy) muse_message_object(c->game_object, MUSE_MSG_OnCanvasHierarchyChanged, true);
}

void screen_size(MuseCamera* camera, MuseVector2* size)
{
	size->x = muse_settings.width > 0 ? muse_settings.width : 1280;
	size->y = muse_settings.height > 0 ? muse_settings.height : 720;
	if (camera == NULL) return;
	if (const MuseTexture* t = muse_ref<MuseTexture>(camera->target)) { size->x = t->width; size->y = t->height; }
	if (camera->state.rect.w > 0 && camera->state.rect.h > 0) { size->x *= camera->state.rect.w; size->y *= camera->state.rect.h; }
}

bool differs(float a, float b) { return fabsf(a - b) > 1e-5f * (1 + fabsf(a)); }

// Un lienzo raíz de pantalla no usa la pose de los datos: la fija la superficie en la que se dibuja.
void root_place(CanvasData* c)
{
	MuseCamera* camera = c->mode == CAMERA ? muse_ref<MuseCamera>(c->camera) : NULL;
	screen_size(camera, &c->screen);
	if (c->mode == WORLD) return;
	MuseRectTransform* rect = rect_of(c);
	if (rect == NULL) return;
	const float factor = c->own_scale > 0 ? c->own_scale : 1;
	const MuseVector2 size = { c->screen.x / factor, c->screen.y / factor };
	MuseVector3 position = { c->screen.x * 0.5f, c->screen.y * 0.5f, 0 };
	MuseQuaternion rotation = { 0, 0, 0, 1 };
	float unit = 1;
	if (camera)
	{
		MuseVector3 at;
		muse_transform_world_pose(camera->game_object->transform, &at, &rotation);
		const MuseVector3 ahead = { 0, 0, c->state.plane_distance };
		MuseVector3 turned;
		muse_quaternion_rotate(&rotation, &ahead, &turned);
		position.x = at.x + turned.x; position.y = at.y + turned.y; position.z = at.z + turned.z;
		const RCameraState& s = camera->state;
		const float half = s.orthographic ? s.orthographic_size : c->state.plane_distance * tanf(s.field_of_view * (float)(M_PI / 360));
		unit = 2 * half / c->screen.y;
	}
	const MuseVector3 scale = { unit * factor, unit * factor, unit * factor };
	const bool layout = rect->pivot.x != 0.5f || rect->pivot.y != 0.5f || rect->anchor_min.x != 0 || rect->anchor_min.y != 0 || rect->anchor_max.x != 0 || rect->anchor_max.y != 0;
	MuseVector3 p; MuseQuaternion q;
	muse_transform_world_pose(rect, &p, &q);
	const float turn = fabsf(q.x * rotation.x + q.y * rotation.y + q.z * rotation.z + q.w * rotation.w);
	const bool moved = differs(p.x, position.x) || differs(p.y, position.y) || differs(p.z, position.z) || turn < 0.9999999f;
	if (!layout && !moved && rect->driver == c->id && !differs(rect->rect.m_Width, size.x) && !differs(rect->rect.m_Height, size.y) && !differs(rect->scale.x, scale.x) && !differs(rect->scale.y, scale.y)) return;
	const bool rescaled = c->placed_scale != 0 && differs(c->placed_scale, factor);
	c->placed_scale = factor;
	muse_rect_drive(rect, c->id, &size, &scale, &position);
	muse_transform_world_pose(rect, &p, &q);
	if (differs(p.x, position.x) || differs(p.y, position.y) || differs(p.z, position.z) || fabsf(q.x * rotation.x + q.y * rotation.y + q.z * rotation.z + q.w * rotation.w) < 0.9999999f)
		muse_transform_set_world(rect, &position, &rotation);
	// Los textos se rasterizan a la escala del lienzo: al cambiarla se avisa también a los que conservan su tamaño.
	if (rescaled) muse_message_object(c->game_object, MUSE_MSG_OnRectTransformDimensionsChange, true);
}

struct Walk { int32_t depth; };

// Recorrido en profundidad: da a cada CanvasRenderer su lienzo, su posición y la opacidad de sus grupos.
void walk(MuseTransform* t, CanvasData* canvas, float alpha, Walk* w)
{
	if (!t->game_object->active_in_hierarchy) return;
	const MuseArray<MuseComponent*>& list = t->game_object->components;
	ItemData* item = NULL;
	for (uint32_t i = 0; i < list.count; i++)
	{
		MuseComponent* c = list.data[i];
		if (c->type->class_id == MUSE_CLASS_Canvas)
		{
			CanvasData* own = (CanvasData*)c;
			// Lo que cuelga de un lienzo apagado no se dibuja.
			if (!own->enabled || (canvas == NULL && own->id != own->root)) canvas = NULL;
			else { canvas = own; own->items.count = 0; own->state.enabled = 1; }
		}
		else if (c->type->class_id == MUSE_CLASS_CanvasGroup)
		{
			const MuseCanvasGroup* g = (const MuseCanvasGroup*)c;
			if (g->enabled) alpha = g->ignore_parent ? g->alpha : alpha * g->alpha;
		}
		else if (c->type->class_id == MUSE_CLASS_CanvasRenderer) item = (ItemData*)c;
	}
	if (item && canvas)
	{
		item->canvas = canvas->id;
		item->relative_depth = canvas->items.count;
		item->depth = w->depth++;
		item->placed = true;
		if (item->inherited_alpha != alpha) { item->inherited_alpha = alpha; item->state_dirty = true; }
		canvas->items.push(item, MUSE_MEM_UI);
		placed_items.push(item->id, MUSE_MEM_UI);
	}
	for (uint32_t i = 0; i < t->children.count; i++) walk(t->children.data[i], canvas, alpha, w);
}

int32_t layer_value(const CanvasData* c) { return muse_sorting_layer_value(c->sorting_layer_id); }

void rebuild()
{
	canvas_order_dirty = false;
	rebuilds++;
	// Quien no está en la lista ya está sin sitio: solo hay que mirar los que lo tenían.
	const uint32_t before = placed_items.count;
	for (uint32_t i = 0; i < before; i++) if (ItemData* d = item_at(placed_items[i])) { d->placed = false; d->canvas = 0; d->depth = d->relative_depth = -1; }
	roots.count = 0;
	for (uint32_t i = 0; i < canvases.count; i++)
	{
		CanvasData* c = muse_ref<CanvasData>(canvases[i]);
		if (c == NULL) { canvases.remove(i--); continue; }
		c->state.enabled = 0;
		c->items.count = 0;
		CanvasData* top = c;
		for (MuseTransform* t = c->game_object ? c->game_object->transform->parent : NULL; t; t = t->parent) if (CanvasData* up = component<CanvasData>(t, MUSE_CLASS_Canvas)) top = up;
		c->root = top->id;
		if (top == c && muse_behaviour_active(c)) roots.push(c->id, MUSE_MEM_UI);
	}
	// Orden de Canvas.renderOrder: capa, orden y, a igualdad, el de llegada. Los de pantalla van después.
	for (uint32_t i = 1; i < roots.count; i++)
	{
		const MuseId id = roots[i];
		const CanvasData* a = muse_ref<CanvasData>(id);
		uint32_t k = i;
		for (; k > 0; k--)
		{
			const CanvasData* b = muse_ref<CanvasData>(roots[k - 1]);
			const int over_a = a->mode == OVERLAY, over_b = b->mode == OVERLAY;
			if (over_a != over_b ? over_a > over_b : layer_value(a) != layer_value(b) ? layer_value(a) > layer_value(b) : a->sorting_order >= b->sorting_order) break;
			roots[k] = roots[k - 1];
		}
		roots[k] = id;
	}
	for (uint32_t i = 0; i < roots.count; i++)
	{
		CanvasData* c = muse_ref<CanvasData>(roots[i]);
		c->order = i;
		Walk w = { 0 };
		walk(c->game_object->transform, NULL, 1, &w);
	}
	for (uint32_t i = 0; i < before; i++) if (ItemData* d = item_at(placed_items[i])) item_hide(d);
	placed_items.count -= before;
	if (before != 0 && placed_items.count != 0) memmove(placed_items.data, placed_items.data + before, placed_items.count * sizeof(MuseId));
	for (uint32_t i = 0; i < canvases.count; i++)
	{
		CanvasData* c = muse_ref<CanvasData>(canvases[i]);
		if (c->id != c->root) if (const CanvasData* r = muse_ref<CanvasData>(c->root)) c->order = r->order;
	}
}

// ---- Tipo
void construct_canvas(MuseObject* o)
{
	CanvasData* c = (CanvasData*)o;
	c->own_scale = 1; c->reference_pixels = 100; c->state.plane_distance = 100; c->receives_events = true; c->mode = WORLD;
}
bool read_canvas(MuseObject* o, MuseReader* r)
{
	CanvasData* c = (CanvasData*)o;
	muse_behaviour_read(c, r);
	c->mode = muse_read_i32(r);
	c->camera = muse_read_reference(r);
	c->state.plane_distance = muse_read_f32(r);
	c->pixel_perfect = muse_read_bool(r);
	c->receives_events = muse_read_bool(r);
	c->state.override_sorting = muse_read_bool(r);
	c->override_pixel_perfect = muse_read_bool(r);
	c->sorting_normalized = muse_read_f32(r);
	c->state.additional_channels = muse_read_u32(r);
	muse_read_align(r);
	c->sorting_layer_id = muse_read_i32(r);
	c->sorting_order = (int16_t)muse_read_u16(r);
	c->target_display = (int8_t)muse_read_u8(r);
	return !r->failed;
}
void awake_canvas(MuseObject* o, int)
{
	canvases.push(o->id, MUSE_MEM_UI);
	((CanvasData*)o)->root = o->id;
	canvas_order_dirty = true;
}
void clone_canvas(MuseObject* to, const MuseObject* from, const MuseRemap* remap)
{
	CanvasData* a = (CanvasData*)to; const CanvasData* b = (const CanvasData*)from;
	a->mode = b->mode; a->camera = muse_remap(remap, b->camera);
	a->state.plane_distance = b->state.plane_distance; a->state.override_sorting = b->state.override_sorting; a->state.additional_channels = b->state.additional_channels;
	a->pixel_perfect = b->pixel_perfect; a->override_pixel_perfect = b->override_pixel_perfect; a->receives_events = b->receives_events;
	a->sorting_normalized = b->sorting_normalized; a->sorting_layer_id = b->sorting_layer_id; a->sorting_order = b->sorting_order; a->target_display = b->target_display;
	a->reference_pixels = b->reference_pixels; a->own_scale = b->own_scale;
}
void activate_canvas(MuseObject* o, bool active)
{
	CanvasData* c = (CanvasData*)o;
	c->state.enabled = 0;
	// Un guion puede preguntar por el tamaño antes de la fase de lienzos del primer fotograma.
	if (active && canvas_root(c) == c) root_place(c);
	tell_hierarchy(c);
}
void visit_canvas(MuseObject* o, MuseVisitor* v) { muse_visit(v, ((CanvasData*)o)->camera); }
void destruct_canvas(MuseObject* o)
{
	CanvasData* c = (CanvasData*)o;
	if (c->handle) render_canvas_destroy(c->handle);
	c->items.clear();
	for (uint32_t i = 0; i < canvases.count; i++) if (canvases[i] == c->id) { canvases.remove(i); break; }      // sin mover a los demás: a igual orden manda la llegada
	canvas_order_dirty = true;
}
MuseTypeInfo canvas_type = { MUSE_CLASS_Canvas, "Canvas", NULL, sizeof(CanvasData), MUSE_TYPE_COMPONENT | MUSE_TYPE_SINGLE | MUSE_TYPE_ENABLED, "UnityEngine.UIModule", "UnityEngine", 0x7aaa4eb2bc9b7bd4ull,
	construct_canvas, read_canvas, awake_canvas, clone_canvas, activate_canvas, visit_canvas, destruct_canvas };

bool ui_init() { canvas_types(); canvas_renderer_types(); canvas_group_types(); gui_types(); return true; }
void ui_report()
{
	uint32_t items = 0, vertices = 0;
	for (uint32_t i = 0; i < canvases.count; i++) if (const CanvasData* c = canvas_order_dirty ? NULL : muse_ref<CanvasData>(canvases[i])) { items += c->items.count; for (uint32_t k = 0; k < c->items.count; k++) vertices += c->items[k]->vertex_count; }
	MUSE_LOG("interfaz: %u lienzos, %u raíces activos, %u elementos dibujados, %u vértices, memoria %u KiB, orden rehecho %u veces", canvases.count, roots.count, items, vertices, (unsigned)(muse_memory_used(MUSE_MEM_UI) / 1024), (unsigned)rebuilds);
}

CanvasData* self_canvas(Il2CppObject* self) { return muse_self<CanvasData>(self); }
CanvasData* self_root(Il2CppObject* self) { return canvas_root(self_canvas(self)); }
}

void canvas_types() { canvas_type.base = muse_type_by_id(MUSE_CLASS_Behaviour); muse_type_register(&canvas_type); }

CanvasData* canvas_of(MuseTransform* t, bool only_active)
{
	for (; t; t = t->parent)
	{
		CanvasData* c = component<CanvasData>(t, MUSE_CLASS_Canvas);
		if (c && (!only_active || muse_behaviour_active(c))) return c;
	}
	return NULL;
}
CanvasData* canvas_root(CanvasData* c)
{
	CanvasData* top = c;
	for (MuseTransform* t = c->game_object ? c->game_object->transform->parent : NULL; t; t = t->parent) if (CanvasData* up = component<CanvasData>(t, MUSE_CLASS_Canvas)) top = up;
	return top;
}

void muse_canvas_hierarchy_changed(MuseTransform*) { canvas_order_dirty = true; }

void muse_canvas_update()
{
	if (canvas_order_dirty) rebuild();
	for (uint32_t i = 0; i < roots.count; i++) if (CanvasData* c = muse_ref<CanvasData>(roots[i])) root_place(c);
	muse_rect_flush();
	muse_guard("Canvas.SendPreWillRenderCanvases", [] { muse_call_Canvas_SendPreWillRenderCanvases(); });
	// Los tamaños que cambian durante la vuelta los recoge uGUI en ella; se repite si una página de fuente se rehízo.
	for (int pass = 0; pass < 3; pass++)
	{
		muse_guard("Canvas.SendWillRenderCanvases", [] { muse_call_Canvas_SendWillRenderCanvases(); });
		if (canvas_order_dirty) rebuild();
		muse_rect_flush();
		if (!font_pages_changed()) break;
		muse_font_frame();
	}
}

void muse_canvas_submit()
{
	if (canvas_order_dirty) rebuild();
	for (uint32_t i = 0; i < canvases.count; i++)
	{
		CanvasData* c = muse_ref<CanvasData>(canvases[i]);
		if (c == NULL || c->game_object == NULL) continue;
		if (c->handle == 0 && (c->handle = render_canvas_create()) == 0) return;      // también los apagados: el dibujo desempata por llegada
	}
	for (uint32_t i = 0; i < canvases.count; i++)
	{
		CanvasData* c = muse_ref<CanvasData>(canvases[i]);
		if (c == NULL || c->handle == 0) continue;
		const CanvasData* root = muse_ref<CanvasData>(c->root);
		if (root == NULL) root = c;
		RCanvasState s = c->state;
		MuseTransform* t = c->game_object->transform;
		s.camera = root->mode == OVERLAY ? 0 : muse_camera_handle(root->camera);
		s.mode = root->mode == CAMERA && s.camera == 0 ? OVERLAY : root->mode;
		s.plane_distance = root->state.plane_distance;
		s.layer = c->game_object->layer;
		s.layer_value = layer_value(c);
		s.order = c->sorting_order;
		s.parent = 0;
		if (c != root) if (const CanvasData* up = canvas_of(t->parent, false)) s.parent = up->handle;
		s.override_sorting = c != root && c->state.override_sorting;
		s.pixel_perfect = c->pixel_perfect;
		s.scale_factor = root->own_scale;
		memcpy((void*)&s.local_to_world, muse_transform_world(t), sizeof(RMatrix));
		if (!c->sent || memcmp(&s, &c->sent_state, sizeof(s))) { render_canvas_set(c->handle, &s); c->sent_state = s; c->sent = true; }
		for (uint32_t k = 0; k < c->items.count; k++) item_submit((ItemData*)c->items[k], c->handle);
	}
	gui_submit();
}

extern const MuseModule muse_module_ui;
const MuseModule muse_module_ui = { "ui", ui_init, NULL, NULL, ui_report, NULL };

// ---- Llamadas de C#. Lo que es de la superficie lo contesta el lienzo raíz.
Il2CppObject* muse_Canvas_GetDefaultCanvasMaterial() { return muse_managed(muse_material_builtin(1)); }
Il2CppObject* muse_Canvas_GetETC1SupportedCanvasMaterial() { return muse_managed(muse_material_builtin(1)); }
int32_t muse_Canvas_get_additionalShaderChannels(Il2CppObject* self) { return self_canvas(self)->state.additional_channels; }
void muse_Canvas_set_additionalShaderChannels(Il2CppObject* self, int32_t value) { self_canvas(self)->state.additional_channels = value; }
bool muse_Canvas_get_isRootCanvas(Il2CppObject* self) { CanvasData* c = self_canvas(self); return canvas_root(c) == c; }
Il2CppObject* muse_Canvas_get_rootCanvas(Il2CppObject* self) { return muse_managed(self_root(self)); }
int32_t muse_Canvas_get_renderMode(Il2CppObject* self) { return self_root(self)->mode; }
void muse_Canvas_set_renderMode(Il2CppObject* self, int32_t value)
{
	CanvasData* c = self_canvas(self);
	if (c->mode == value || value < OVERLAY || value > WORLD) return;
	c->mode = value;
	if (canvas_root(c) == c && muse_behaviour_active(c)) root_place(c);
	tell_hierarchy(c);
}
bool muse_Canvas_get_overrideSorting(Il2CppObject* self) { return self_canvas(self)->state.override_sorting != 0; }
void muse_Canvas_set_overrideSorting(Il2CppObject* self, bool value)
{
	CanvasData* c = self_canvas(self);
	if ((c->state.override_sorting != 0) == value) return;
	c->state.override_sorting = value;
	tell_hierarchy(c);
}
bool muse_Canvas_get_pixelPerfect(Il2CppObject* self)
{
	CanvasData* c = self_canvas(self);
	while (!c->override_pixel_perfect) { CanvasData* up = canvas_of(c->game_object->transform->parent, false); if (up == NULL) break; c = up; }
	return c->pixel_perfect;
}
float muse_Canvas_get_referencePixelsPerUnit(Il2CppObject* self) { return self_root(self)->reference_pixels; }
void muse_Canvas_set_referencePixelsPerUnit(Il2CppObject* self, float value) { self_canvas(self)->reference_pixels = value; }
float muse_Canvas_get_scaleFactor(Il2CppObject* self) { return self_root(self)->own_scale; }
void muse_Canvas_set_scaleFactor(Il2CppObject* self, float value)
{
	CanvasData* c = self_canvas(self);
	if (c->own_scale == value || !(value > 0)) return;
	c->own_scale = value;
	if (canvas_root(c) == c && muse_behaviour_active(c)) root_place(c);
}
int32_t muse_Canvas_get_renderOrder(Il2CppObject* self) { if (canvas_order_dirty) rebuild(); return self_canvas(self)->order; }
void muse_Canvas_get_renderingDisplaySize_Injected(Il2CppObject* self, MuseVector2* ret)
{
	CanvasData* c = self_root(self);
	screen_size(c->mode == OVERLAY ? NULL : muse_ref<MuseCamera>(c->camera), ret);
}
// Un lienzo anidado que no pide su propio orden tiene el de su padre.
static CanvasData* sorted_by(CanvasData* c)
{
	while (!c->state.override_sorting) { CanvasData* up = canvas_of(c->game_object->transform->parent, false); if (up == NULL) break; c = up; }
	return c;
}
int32_t muse_Canvas_get_sortingLayerID(Il2CppObject* self) { return sorted_by(self_canvas(self))->sorting_layer_id; }
void muse_Canvas_set_sortingLayerID(Il2CppObject* self, int32_t value) { CanvasData* c = self_canvas(self); if (c->sorting_layer_id != value) { c->sorting_layer_id = value; canvas_order_dirty = true; } }
void muse_Canvas_set_sortingLayerName(Il2CppObject* self, Il2CppString* value)
{
	char name[64];
	muse_string_utf8(value, name, sizeof(name));
	int32_t id = 0;
	for (int32_t i = 0; i < muse_settings.sorting_layer_count; i++) if (muse_settings.sorting_layers[i].name && strcmp(muse_settings.sorting_layers[i].name, name) == 0) id = muse_settings.sorting_layers[i].id;
	muse_Canvas_set_sortingLayerID(self, id);
}
int32_t muse_Canvas_get_sortingOrder(Il2CppObject* self) { return sorted_by(self_canvas(self))->sorting_order; }
void muse_Canvas_set_sortingOrder(Il2CppObject* self, int32_t value) { CanvasData* c = self_canvas(self); value = (int16_t)value; if (c->sorting_order != value) { c->sorting_order = value; canvas_order_dirty = true; } }
int32_t muse_Canvas_get_targetDisplay(Il2CppObject* self) { return self_root(self)->target_display; }
void muse_Canvas_set_worldCamera(Il2CppObject* self, Il2CppObject* value)
{
	CanvasData* c = self_canvas(self);
	const MuseId camera = muse_id(muse_argument<MuseCamera>(value));
	if (c->camera == camera) return;
	c->camera = camera;
	if (canvas_root(c) == c && muse_behaviour_active(c)) root_place(c);
	canvas_order_dirty = true;
}
void muse_Canvas_set_pixelPerfect(Il2CppObject* self, bool value) { CanvasData* c = self_canvas(self); c->pixel_perfect = c->override_pixel_perfect = value; }
void muse_Canvas_get_pixelRect_Injected(Il2CppObject* self, MuseRect* ret)
{
	CanvasData* c = self_root(self);
	const MuseCamera* camera = c->mode == OVERLAY ? NULL : muse_ref<MuseCamera>(c->camera);
	MuseVector2 size;
	screen_size((MuseCamera*)camera, &size);
	ret->m_XMin = ret->m_YMin = 0;
	if (camera) { ret->m_XMin = camera->state.rect.x * size.x / (camera->state.rect.w > 0 ? camera->state.rect.w : 1); ret->m_YMin = camera->state.rect.y * size.y / (camera->state.rect.h > 0 ? camera->state.rect.h : 1); }
	ret->m_Width = size.x;
	ret->m_Height = size.y;
}
Il2CppObject* muse_Canvas_get_worldCamera(Il2CppObject* self) { return muse_managed_id(self_root(self)->camera); }
