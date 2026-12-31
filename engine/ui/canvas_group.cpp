// CanvasGroup: opacidad heredada y avisos a los gráficos y controles de su rama.
#include "ui.h"

namespace
{
MuseCanvasGroup* group_at(MuseTransform* t)
{
	const MuseArray<MuseComponent*>& list = t->game_object->components;
	for (uint32_t i = 0; i < list.count; i++) if (list.data[i]->type->class_id == MUSE_CLASS_CanvasGroup) return (MuseCanvasGroup*)list.data[i];
	return NULL;
}
float inherited(MuseTransform* t)
{
	float alpha = 1;
	for (; t; t = t->parent) if (const MuseCanvasGroup* g = group_at(t)) if (g->enabled) { alpha *= g->alpha; if (g->ignore_parent) break; }
	return alpha;
}
void spread(MuseTransform* t, float alpha, bool first)
{
	if (!t->game_object->active_in_hierarchy) return;
	const MuseArray<MuseComponent*>& list = t->game_object->components;
	ItemData* item = NULL;
	for (uint32_t i = 0; i < list.count; i++)
	{
		if (list.data[i]->type->class_id == MUSE_CLASS_CanvasRenderer) item = (ItemData*)list.data[i];
		else if (!first && list.data[i]->type->class_id == MUSE_CLASS_CanvasGroup)
		{
			const MuseCanvasGroup* g = (const MuseCanvasGroup*)list.data[i];
			if (g->enabled) alpha = g->ignore_parent ? g->alpha : alpha * g->alpha;
		}
	}
	if (item && item->inherited_alpha != alpha) { item->inherited_alpha = alpha; item->state_dirty = true; }
	for (uint32_t i = 0; i < t->children.count; i++) spread(t->children.data[i], alpha, false);
}
void refresh(MuseCanvasGroup* g) { if (g->game_object) spread(g->game_object->transform, inherited(g->game_object->transform), true); }
void tell(MuseCanvasGroup* g) { if (g->game_object && g->game_object->active_in_hierarchy) muse_message_object(g->game_object, MUSE_MSG_OnCanvasGroupChanged, true); }

void construct_group(MuseObject* o) { MuseCanvasGroup* g = (MuseCanvasGroup*)o; g->alpha = 1; g->interactable = g->blocks_raycasts = true; }
bool read_group(MuseObject* o, MuseReader* r)
{
	MuseCanvasGroup* g = (MuseCanvasGroup*)o;
	muse_behaviour_read(g, r);
	g->alpha = muse_read_f32(r);
	g->interactable = muse_read_bool(r); g->blocks_raycasts = muse_read_bool(r); g->ignore_parent = muse_read_bool(r);
	muse_read_align(r);
	return !r->failed;
}
void clone_group(MuseObject* to, const MuseObject* from, const MuseRemap*)
{
	MuseCanvasGroup* a = (MuseCanvasGroup*)to; const MuseCanvasGroup* b = (const MuseCanvasGroup*)from;
	a->alpha = b->alpha; a->interactable = b->interactable; a->blocks_raycasts = b->blocks_raycasts; a->ignore_parent = b->ignore_parent;
}
void activate_group(MuseObject* o, bool)
{
	MuseCanvasGroup* g = (MuseCanvasGroup*)o;
	if (g->game_object == NULL) { canvas_order_dirty = true; return; }
	// Encender la rama también avisa: el grupo pudo cambiar mientras estaba apagada y sus botones guardan el estado anterior.
	if (g->game_object->activating) canvas_order_dirty = true; else refresh(g);
	tell(g);
}
void destruct_group(MuseObject*) { canvas_order_dirty = true; }
MuseTypeInfo group_type = { MUSE_CLASS_CanvasGroup, "CanvasGroup", NULL, sizeof(MuseCanvasGroup), MUSE_TYPE_COMPONENT | MUSE_TYPE_SINGLE | MUSE_TYPE_ENABLED, "UnityEngine.UIModule", "UnityEngine", 0x2d73f63a3486940cull,
	construct_group, read_group, NULL, clone_group, activate_group, NULL, destruct_group };
MuseCanvasGroup* self_group(Il2CppObject* self) { return muse_self<MuseCanvasGroup>(self); }
}

void canvas_group_types() { group_type.base = muse_type_by_id(MUSE_CLASS_Behaviour); muse_type_register(&group_type); }

float muse_CanvasGroup_get_alpha(Il2CppObject* self) { return self_group(self)->alpha; }
void muse_CanvasGroup_set_alpha(Il2CppObject* self, float value)
{
	MuseCanvasGroup* g = self_group(self);
	value = value < 0 ? 0 : value > 1 ? 1 : value;
	if (g->alpha == value) return;
	g->alpha = value;
	refresh(g);
}
bool muse_CanvasGroup_get_interactable(Il2CppObject* self) { return self_group(self)->interactable; }
void muse_CanvasGroup_set_interactable(Il2CppObject* self, bool value) { MuseCanvasGroup* g = self_group(self); if (g->interactable != value) { g->interactable = value; tell(g); } }
bool muse_CanvasGroup_get_blocksRaycasts(Il2CppObject* self) { return self_group(self)->blocks_raycasts; }
void muse_CanvasGroup_set_blocksRaycasts(Il2CppObject* self, bool value) { MuseCanvasGroup* g = self_group(self); if (g->blocks_raycasts != value) { g->blocks_raycasts = value; tell(g); } }
bool muse_CanvasGroup_get_ignoreParentGroups(Il2CppObject* self) { return self_group(self)->ignore_parent; }
