// Diagnóstico: qué hay activo en pantalla y qué se podría pulsar. Los nombres salen de los datos del usuario y solo van al registro.
#include "muse_game.h"
#include "muse_player.h"
#include "muse_scene.h"
#include "muse_script.h"
#include "muse_ui.h"
#include "muse_render.h"
#include "../render/render.h"
#include "il2cpp-class-internals.h"

bool muse_ui_dump_detail;
namespace
{
const char* class_name(const MuseComponent* c)
{
	if (c->type->class_id != 114) return c->type->name;
	const MuseMonoBehaviour* b = (const MuseMonoBehaviour*)c;
	return b->script && b->script->klass ? b->script->klass->name : "?";
}

bool derives(const MuseComponent* c, const char* name)
{
	if (c->type->class_id != 114) return false;
	const MuseMonoBehaviour* b = (const MuseMonoBehaviour*)c;
	for (Il2CppClass* k = b->script ? b->script->klass : NULL; k != NULL; k = k->parent) if (!strcmp(k->name, name)) return true;
	return false;
}

void path_of(MuseTransform* t, char* out, size_t size)
{
	MuseTransform* chain[24];
	int n = 0;
	for (; t != NULL && n < 24; t = t->parent) chain[n++] = t;
	size_t used = 0;
	out[0] = 0;
	while (n-- > 0 && used + 1 < size) used += (size_t)snprintf(out + used, size - used, "%s%s", used ? "/" : "", muse_object_name(chain[n]->game_object));
}

void branch(MuseTransform* t, int depth, int most)
{
	if (t->game_object == NULL || !t->game_object->active_in_hierarchy) return;
	char line[300];
	size_t used = (size_t)snprintf(line, sizeof(line), "%*s%s:", depth * 2 + 2, "", muse_object_name(t->game_object));
	for (uint32_t i = 1; i < t->game_object->components.count && used + 1 < sizeof(line); i++)
	{
		const MuseComponent* c = t->game_object->components.data[i];
		if (c != NULL) used += (size_t)snprintf(line + used, sizeof(line) - used, " %s", class_name(c));
	}
	MUSE_LOG("%s", line);
	if (depth < most) for (uint32_t i = 0; i < t->children.count; i++) branch(t->children.data[i], depth + 1, most);
}

bool root(MuseObject* object, void*)
{
	MuseGameObject* g = (MuseGameObject*)object;
	if (g->active_in_hierarchy && g->transform != NULL && g->transform->parent == NULL) branch(g->transform, 0, 3);
	return true;
}

// Campos simples de un guion: números, textos y si las referencias están puestas.
void fields_of(Il2CppObject* o, Il2CppClass* klass, const char* prefix)
{
	for (Il2CppClass* k = klass; k != NULL && strcmp(k->name, "MonoBehaviour") != 0 && strcmp(k->name, "Object") != 0; k = k->parent)
	{
		void* it = NULL;
		while (FieldInfo* f = il2cpp_class_get_fields(k, &it))
		{
			const int flags = il2cpp_field_get_flags(f), kind = f->type->type;
			if (flags & 0x40) continue;                                   // constantes
			const bool fixed = (flags & 0x10) != 0;
			char v[16];
			memset(v, 0, sizeof(v));
			if (kind == IL2CPP_TYPE_VALUETYPE)
			{
				Il2CppClass* value = il2cpp_class_from_type(f->type);
				if (!il2cpp_class_is_enum(value)) continue;
			}
			if (fixed) il2cpp_field_static_get_value(f, v); else if (o != NULL) il2cpp_field_get_value(o, f, v); else continue;
			switch (kind)
			{
			case IL2CPP_TYPE_BOOLEAN: case IL2CPP_TYPE_U1: case IL2CPP_TYPE_I1: MUSE_LOG("%s%s.%s = %d", prefix, k->name, f->name, (int)*(uint8_t*)v); break;
			case IL2CPP_TYPE_I4: case IL2CPP_TYPE_U4: case IL2CPP_TYPE_VALUETYPE: MUSE_LOG("%s%s.%s = %d", prefix, k->name, f->name, (int)*(int32_t*)v); break;
			case IL2CPP_TYPE_R4: MUSE_LOG("%s%s.%s = %.3f", prefix, k->name, f->name, (double)*(float*)v); break;
			case IL2CPP_TYPE_STRING: { char t[100] = "(nulo)"; if (*(void**)v) muse_string_utf8(*(Il2CppString**)v, t, sizeof(t)); MUSE_LOG("%s%s.%s = \"%s\"", prefix, k->name, f->name, t); break; }
			case IL2CPP_TYPE_CLASS: case IL2CPP_TYPE_GENERICINST: case IL2CPP_TYPE_SZARRAY: case IL2CPP_TYPE_OBJECT:
			{
				Il2CppObject* r = *(Il2CppObject**)v;
				int count = -1;
				if (r != NULL) if (FieldInfo* size = il2cpp_class_get_field_from_name(il2cpp_object_get_class(r), "_size")) il2cpp_field_get_value(r, size, &count);
				if (r != NULL && kind == IL2CPP_TYPE_SZARRAY) count = (int)il2cpp_array_length((Il2CppArray*)r);
				MUSE_LOG("%s%s.%s = %s%s cuenta=%d", prefix, k->name, f->name, r ? "puesto: " : "nulo", r ? il2cpp_object_get_class(r)->name : "", count);
				break;
			}
			default: break;
			}
		}
	}
}

// Un objeto de datos entero, hasta cierta profundidad, para ver en qué punto de una lista de acciones se quedó el juego.
void deep(Il2CppObject* o, const char* name, int depth)
{
	char pad[40];
	snprintf(pad, sizeof(pad), "%*s", 8 + depth * 2, "");
	if (o == NULL) return;
	Il2CppClass* k = il2cpp_object_get_class(o);
	bool unity = false;
	for (Il2CppClass* c = k; c != NULL; c = c->parent) if (!strcmp(c->name, "Object") && !strcmp(c->namespaze, "UnityEngine")) unity = true;
	const char* label = "";
	if (unity) if (MuseObject* native = muse_native(o)) label = muse_object_name(native);
	MUSE_LOG("%s%s: %s.%s %s", pad, name, k->namespaze, k->name, label ? label : "");
	if (depth >= 9 || (unity && depth > 0) || k == il2cpp_defaults.string_class) return;
	if (k->rank > 0)
	{
		if (k->element_class->valuetype) return;
		const uint32_t n = (uint32_t)il2cpp_array_length((Il2CppArray*)o);
		for (uint32_t i = 0; i < n && i < 16; i++) { char at[24]; snprintf(at, sizeof(at), "[%u]", (unsigned)i); deep(muse_items<Il2CppObject*>((Il2CppArray*)o)[i], at, depth + 1); }
		return;
	}
	fields_of(o, k, pad);
	for (Il2CppClass* c = k; c != NULL && strcmp(c->name, "MonoBehaviour") != 0; c = c->parent)
	{
		void* it = NULL;
		while (FieldInfo* f = il2cpp_class_get_fields(c, &it))
		{
			const int kind = f->type->type;
			if ((il2cpp_field_get_flags(f) & 0x50) || (kind != IL2CPP_TYPE_CLASS && kind != IL2CPP_TYPE_GENERICINST && kind != IL2CPP_TYPE_SZARRAY && kind != IL2CPP_TYPE_OBJECT)) continue;
			if (kind == IL2CPP_TYPE_GENERICINST && il2cpp_class_from_type(f->type)->valuetype) continue;
			if (strstr(f->name, "arent") || strstr(f->name, "m_Assembly") || strstr(f->name, "erializationData")) continue;
			Il2CppObject* r = NULL;
			il2cpp_field_get_value(o, f, &r);
			if (r != NULL && strstr(il2cpp_object_get_class(r)->namespaze, "System.Reflection")) continue;
			deep(r, f->name, depth + 1);
		}
	}
}

// Quién apunta a un objeto: se baja por los campos de cada guion sin entrar en otros objetos del motor.
struct Search { Il2CppObject* wanted; MuseMonoBehaviour* from; int found; };
bool is_unity(Il2CppClass* k) { for (; k != NULL; k = k->parent) if (!strcmp(k->name, "Object") && !strcmp(k->namespaze, "UnityEngine")) return true; return false; }
void refers(Search* s, Il2CppObject* o, const char* trail, int depth)
{
	if (o == NULL) return;
	char next[200];
	if (o == s->wanted)
	{
		char path[300];
		if (s->from->game_object) path_of(s->from->game_object->transform, path, sizeof(path)); else snprintf(path, sizeof(path), "(recurso)");
		MUSE_LOG("      lo usa %s%s en %s: %s", class_name(s->from), s->from->game_object && !s->from->game_object->active_in_hierarchy ? " (inactivo)" : s->from->enabled ? "" : " (deshabilitado)", path, trail);
		s->found++;
		if (muse_ui_dump_detail) deep(muse_managed(s->from), "accion", 0);
		return;
	}
	Il2CppClass* klass = il2cpp_object_get_class(o);
	if (depth > 7 || (depth > 0 && is_unity(klass)) || klass == il2cpp_defaults.string_class) return;
	if (klass->rank > 0)
	{
		if (klass->element_class->valuetype) return;
		const uint32_t n = (uint32_t)il2cpp_array_length((Il2CppArray*)o);
		for (uint32_t i = 0; i < n && i < 64; i++) { snprintf(next, sizeof(next), "%s[%u]", trail, (unsigned)i); refers(s, muse_items<Il2CppObject*>((Il2CppArray*)o)[i], next, depth + 1); }
		return;
	}
	for (Il2CppClass* k = klass; k != NULL; k = k->parent)
	{
		void* it = NULL;
		while (FieldInfo* f = il2cpp_class_get_fields(k, &it))
		{
			const int kind = f->type->type;
			if ((il2cpp_field_get_flags(f) & 0x50) || (kind != IL2CPP_TYPE_CLASS && kind != IL2CPP_TYPE_GENERICINST && kind != IL2CPP_TYPE_SZARRAY && kind != IL2CPP_TYPE_OBJECT)) continue;
			if (kind == IL2CPP_TYPE_GENERICINST && il2cpp_class_from_type(f->type)->valuetype) continue;
			Il2CppObject* r = NULL;
			il2cpp_field_get_value(o, f, &r);
			snprintf(next, sizeof(next), "%s.%s", trail, f->name);
			refers(s, r, next, depth + 1);
		}
	}
}
bool search_one(MuseObject* object, void* user)
{
	Search* s = (Search*)user;
	s->from = (MuseMonoBehaviour*)object;
	Il2CppObject* m = muse_managed(object);
	if (m != s->wanted) refers(s, m, "", 0);
	return true;
}

bool pressable(MuseObject* object, void*)
{
	MuseMonoBehaviour* b = (MuseMonoBehaviour*)object;
	if (b->game_object == NULL || !b->game_object->active_in_hierarchy || !b->enabled) return true;
	const bool key = strstr(class_name(b), "Key") != NULL || strstr(class_name(b), "Input") != NULL;
	if (!key && !derives(b, "Selectable")) return true;
	char path[400];
	path_of(b->game_object->transform, path, sizeof(path));
	const MuseMatrix4x4* w = muse_transform_world(b->game_object->transform);
	MUSE_LOG("  %s en %s (%.0f %.0f)", class_name(b), path, (double)((const float*)w)[12], (double)((const float*)w)[13]);
	if (!muse_ui_dump_detail) return true;
	if (derives(b, "Button"))
	{
		Search s = { muse_managed(b), NULL, 0 };
		muse_object_each(114, search_one, &s);
		s.wanted = muse_managed(b->game_object);
		muse_object_each(114, search_one, &s);
	}
	if (Il2CppObject* m = muse_managed(b)) fields_of(m, il2cpp_object_get_class(m), "      ");
	return true;
}

// ---- Qué se dibuja y con qué
void look(char* out, size_t size, MuseId texture, MuseId material)
{
	const MuseTexture* t = muse_ref<MuseTexture>(texture);
	const MuseMaterial* m = muse_ref<MuseMaterial>(material);
	const MuseShader* s = m ? muse_ref<MuseShader>(m->shader) : NULL;
	if (t != NULL) snprintf(out, size, "textura=%s %dx%d formato=%d manejador=%u | %s | %s", muse_object_name(t), t->width, t->height, t->format, (unsigned)t->handle, m ? muse_object_name(m) : "SIN MATERIAL", s ? muse_object_name(s) : "SIN SOMBREADOR");
	else snprintf(out, size, "%s | %s | %s", texture ? "TEXTURA PERDIDA" : "sin textura", m ? muse_object_name(m) : "SIN MATERIAL", s ? muse_object_name(s) : "SIN SOMBREADOR");
}
bool drawn_item(MuseObject* object, void*)
{
	const MuseCanvasRenderer* r = (const MuseCanvasRenderer*)object;
	if (r->game_object == NULL || !r->game_object->active_in_hierarchy || r->vertex_count == 0) return true;
	// Enviada la malla, la única copia es la del dibujo.
	uint32_t count = r->vertex_count;
	const RUiVertex* vertices = r->vertices;
	if (vertices == NULL) vertices = render_canvas_item_vertices(r->handle, &count);
	if (vertices == NULL || count == 0) return true;
	char path[300], what[300];
	path_of(r->game_object->transform, path, sizeof(path));
	look(what, sizeof(what), r->texture, r->materials.count ? r->materials.data[0] : 0);
	float low[2] = { 1e9f, 1e9f }, high[2] = { -1e9f, -1e9f };
	const float* w = (const float*)muse_transform_world(r->game_object->transform);
	for (uint32_t i = 0; i < count; i++)
	{
		const float* p = vertices[i].position;
		const float x = w[0] * p[0] + w[4] * p[1] + w[12], y = w[1] * p[0] + w[5] * p[1] + w[13];
		if (x < low[0]) low[0] = x;
		if (x > high[0]) high[0] = x;
		if (y < low[1]) low[1] = y;
		if (y > high[1]) high[1] = y;
	}
	const RUiVertex& v = vertices[0];
	MUSE_LOG("  %d %s | %u vertices (%.2f %.2f a %.2f %.2f) color=%.2f %.2f %.2f %.2f x%.2f v=%02x%02x%02x%02x%s%s | %s", r->depth, path, (unsigned)r->vertex_count, (double)low[0], (double)low[1], (double)high[0], (double)high[1],
		(double)r->color.r, (double)r->color.g, (double)r->color.b, (double)(r->color.a * r->alpha), (double)r->inherited_alpha, v.color.r, v.color.g, v.color.b, v.color.a, r->cull ? " tapado" : "", r->pop_materials.count ? " mascara" : "", what);
	return true;
}
bool drawn_renderer(MuseObject* object, void*)
{
	const MuseRenderer* r = (const MuseRenderer*)object;
	if (r->game_object == NULL || !r->game_object->active_in_hierarchy || !r->enabled) return true;
	char path[300], what[300];
	path_of(r->game_object->transform, path, sizeof(path));
	MuseId texture = 0;
	if (r->type->class_id == 212) { const MuseSprite* s = muse_ref<MuseSprite>(((const SpriteRendererData*)r)->sprite); texture = s ? s->texture : 0; }
	look(what, sizeof(what), texture, r->materials.count ? r->materials.data[0] : 0);
	MUSE_LOG("  %s en %s capa=%d orden=%d | %s", r->type->name, path, (int)r->sorting_layer, (int)r->sorting_order, what);
	static RNameId main_name;
	if (!main_name) main_name = render_name_id("_MainTex");
	for (uint32_t i = 0; i < r->materials.count; i++)
	{
		const MuseMaterial* m = muse_ref<MuseMaterial>(r->materials.data[i]);
		if (m) MUSE_LOG("      material %u: %s manejador=%u _MainTex=%u cola=%d", (unsigned)i, muse_object_name(m), (unsigned)m->handle, (unsigned)render_material_get_texture(m->handle, main_name), (int)m->queue);
	}
	const MuseVector3 c = r->bounds.m_Center, e = r->bounds.m_Extents;
	MUSE_LOG("      caja (%.2f %.2f %.2f) +- (%.2f %.2f %.2f) visible=%d", (double)c.x, (double)c.y, (double)c.z, (double)e.x, (double)e.y, (double)e.z, r->visible);
	if (r->type->class_id == 23)
		for (uint32_t i = 0; i < r->game_object->components.count; i++)
			if (r->game_object->components.data[i]->type->class_id == 33)
				if (const MuseMesh* m = muse_ref<MuseMesh>(((const MeshFilterData*)r->game_object->components.data[i])->mesh))
				{
					MUSE_LOG("      malla: vertices=%u indices=%u partes=%u paso=%u manejador=%u", (unsigned)m->vertex_count, (unsigned)m->index_count, (unsigned)m->submeshes.count, (unsigned)m->stride, (unsigned)m->handle);
					for (int ch = 0; ch < RCHANNEL_COUNT; ch++)
					{
						float v[4] = { 0, 0, 0, 0 };
						MuseArray<float> all = { NULL, 0, 0 };
						all.resize(m->vertex_count * 4, MUSE_MEM_MISC);
						if (m->vertex_count == 0 || !muse_mesh_channel(m, ch, all.data, 4, 4)) { all.clear(); continue; }
						memcpy(v, all.data, sizeof(v));
						MUSE_LOG("        canal %d: %.3f %.3f %.3f %.3f", ch, (double)v[0], (double)v[1], (double)v[2], (double)v[3]);
						all.clear();
					}
				}
	return true;
}
}

void muse_ui_dump()
{
	const int64_t begin = muse_time_us();
	MUSE_LOG("arbol: raices activas");
	muse_object_each(1, root, NULL);
	MUSE_LOG("arbol: botones y lectores de teclas");
	muse_object_each(114, pressable, NULL);
	MUSE_LOG("arbol: lienzos");
	muse_object_each(MUSE_CLASS_Canvas, [](MuseObject* o, void*) {
		const MuseCanvas* c = (const MuseCanvas*)o;
		char path[300];
		if (c->game_object == NULL || c->game_object->scene == 0) return true;
		path_of(c->game_object->transform, path, sizeof(path));
		MUSE_LOG("  %s activo=%d habilitado=%d dibuja=%d ordena=%d orden=%d elementos=%u", path, c->game_object->active_in_hierarchy, c->enabled, c->state.enabled, c->state.override_sorting, (int)c->sorting_order, (unsigned)c->items.count);
		return true;
	}, NULL);
	MUSE_LOG("arbol: elementos dibujados");
	muse_object_each(222, drawn_item, NULL);
	MUSE_LOG("arbol: otros dibujos");
	muse_object_each(25, drawn_renderer, NULL);
	MUSE_GAME_DO(dump);
	MUSE_LOG("arbol: fin, %d ms", (int)((muse_time_us() - begin) / 1000));
}
