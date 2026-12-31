// SortingGroup: lo que cuelga de su objeto se ordena entre sí y ocupa un solo sitio en el orden de los demás.
// El orden lo hace el dibujo (render_group_set); aquí se le dice qué grupos hay, quién cuelga de quién y dónde están.
#include "render.h"

uint32_t sorting_epoch = 1;

namespace
{
MuseArray<MuseId> active_groups;
MuseArray<uint32_t> spare;                           // manejadores de grupos destruidos: el dibujo no borra los suyos
uint32_t last_handle;

void group_defaults(MuseObject* o) { ((SortingGroupData*)o)->enabled = true; }
bool group_read(MuseObject* o, MuseReader* r)
{
	SortingGroupData* g = (SortingGroupData*)o;
	muse_behaviour_read(g, r);
	g->layer = muse_read_i32(r);
	muse_read_u16(r);                                // la misma capa ya ordenada
	g->order = (int16_t)muse_read_u16(r);
	muse_read_align(r);
	return !r->failed;
}
void group_clone(MuseObject* to, const MuseObject* from, const MuseRemap*)
{
	SortingGroupData* a = (SortingGroupData*)to;
	const SortingGroupData* b = (const SortingGroupData*)from;
	a->enabled = b->enabled; a->layer = b->layer; a->order = b->order;
}
void group_activate(MuseObject* o, bool active)
{
	SortingGroupData* g = (SortingGroupData*)o;
	if (active == (g->slot != 0)) return;
	sorting_epoch++;
	if (active)
	{
		if (g->handle == 0) { if (spare.count) g->handle = spare[--spare.count]; else g->handle = ++last_handle; }
		active_groups.push(g->id, MUSE_MEM_OBJECT);
		g->slot = active_groups.count;
		g->sent = false;
		return;
	}
	const uint32_t at = g->slot - 1;
	g->slot = 0;
	active_groups.remove_swap(at);
	SortingGroupData* moved = at < active_groups.count ? muse_ref<SortingGroupData>(active_groups[at]) : NULL;
	if (moved) moved->slot = at + 1;
}
void group_destruct(MuseObject* o)
{
	SortingGroupData* g = (SortingGroupData*)o;
	group_activate(o, false);
	if (g->handle) spare.push(g->handle, MUSE_MEM_OBJECT);
	g->handle = 0;
}
MuseTypeInfo type_group = { CLASS_SortingGroup, "SortingGroup", NULL, sizeof(SortingGroupData), MUSE_TYPE_COMPONENT | MUSE_TYPE_ENABLED | MUSE_TYPE_SINGLE, "UnityEngine.CoreModule", "UnityEngine.Rendering", 0xa992faa02888215cull, group_defaults, group_read, NULL, group_clone, group_activate, NULL, group_destruct };

uint32_t group_above(const MuseTransform* t)
{
	for (; t != NULL; t = t->parent)
	{
		const MuseGameObject* go = t->game_object;
		if (go == NULL) return 0;
		for (uint32_t i = 1; i < go->components.count; i++)
		{
			const MuseComponent* c = go->components[i];
			if (c != NULL && c->type->class_id == CLASS_SortingGroup && ((const SortingGroupData*)c)->slot) return ((const SortingGroupData*)c)->handle;
		}
	}
	return 0;
}
}

void sorting_types() { type_add(&type_group, MUSE_CLASS_Behaviour); }
uint32_t sorting_group_of(const MuseGameObject* object) { return active_groups.count && object ? group_above(object->transform) : 0; }

void sorting_groups_sync()
{
	for (uint32_t i = 0; i < active_groups.count; i++)
	{
		SortingGroupData* g = muse_ref<SortingGroupData>(active_groups[i]);
		MuseTransform* t = g && g->game_object ? g->game_object->transform : NULL;
		if (t == NULL) continue;
		MuseVector3 at;
		muse_transform_world_pose(t, &at, NULL);
		const uint32_t parent = group_above(t->parent);
		if (g->sent && parent == g->parent && g->layer == g->sent_layer && g->order == g->sent_order && memcmp(&at, &g->sent_at, sizeof(at)) == 0) continue;
		render_group_set(g->handle, parent, muse_sorting_layer_value(g->layer), g->order, &at.x);
		g->sent = true; g->parent = parent; g->sent_layer = g->layer; g->sent_order = g->order; g->sent_at = at;
	}
}

// ---- Capas de ordenación
bool sorting_layer_known(int32_t id)
{
	for (int32_t i = 0; i < muse_settings.sorting_layer_count; i++) if (muse_settings.sorting_layers[i].id == id) return true;
	return id == 0;
}
bool sorting_layer_named(Il2CppString* text, int32_t* id)
{
	char name[128];
	muse_string_utf8(text, name, sizeof(name));
	*id = 0;
	if (name[0] == 0) return true;
	for (int32_t i = 0; i < muse_settings.sorting_layer_count; i++)
		if (muse_settings.sorting_layers[i].name && strcmp(muse_settings.sorting_layers[i].name, name) == 0) { *id = muse_settings.sorting_layers[i].id; return true; }
	return false;
}

// ---- Llamadas
extern "C" {
void muse_SortingGroup_UpdateAllSortingGroups() { sorting_groups_sync(); }
int32_t muse_SortingGroup_get_invalidSortingGroupID() { return 0; }
int32_t muse_SortingGroup_get_sortingGroupID(Il2CppObject* self) { return (int32_t)muse_self<SortingGroupData>(self)->handle; }
int32_t muse_SortingGroup_get_sortingGroupOrder(Il2CppObject* self) { return muse_self<SortingGroupData>(self)->order; }
int32_t muse_SortingGroup_get_index(Il2CppObject* self) { return (int32_t)muse_self<SortingGroupData>(self)->slot; }
int32_t muse_SortingGroup_get_sortingLayerID(Il2CppObject* self) { return muse_self<SortingGroupData>(self)->layer; }
int32_t muse_SortingGroup_get_sortingOrder(Il2CppObject* self) { return muse_self<SortingGroupData>(self)->order; }
void muse_SortingGroup_set_sortingOrder(Il2CppObject* self, int32_t value) { muse_self<SortingGroupData>(self)->order = value < -32768 ? -32768 : value > 32767 ? 32767 : value; }
void muse_SortingGroup_set_sortingLayerID(Il2CppObject* self, int32_t value)
{
	SortingGroupData* g = muse_self<SortingGroupData>(self);
	if (sorting_layer_known(value)) g->layer = value; else muse_warn_once("SortingGroup.sortingLayerID: la capa no existe", NULL);
}
Il2CppString* muse_SortingGroup_get_sortingLayerName(Il2CppObject* self)
{
	const int32_t id = muse_self<SortingGroupData>(self)->layer;
	for (int32_t i = 0; i < muse_settings.sorting_layer_count; i++) if (muse_settings.sorting_layers[i].id == id) return muse_string_new(muse_settings.sorting_layers[i].name);
	return muse_string_new("");
}
void muse_SortingGroup_set_sortingLayerName(Il2CppObject* self, Il2CppString* value)
{
	SortingGroupData* g = muse_self<SortingGroupData>(self);
	int32_t id;
	if (sorting_layer_named(value, &id)) g->layer = id; else muse_warn_once("SortingGroup.sortingLayerName: la capa no existe", NULL);
}
}
