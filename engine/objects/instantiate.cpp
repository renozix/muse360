// Object.Instantiate.
#include "private.h"
#include "muse_ui.h"
#include "muse_serial.h"

using namespace own;

namespace
{
struct Pair { MuseId from, to; };

struct Copy
{
	List<Pair> pairs;
	List<MuseId> from, to;             // lo mismo, ordenado por el original
	List<MuseId> objects;              // GameObject copiados, padres antes que hijos
	List<Pair> scripts;

	void add(const MuseObject* a, const MuseObject* b) { const Pair p = { a->id, b->id }; pairs.add(p); }
	MuseRemap table()
	{
		std::sort(pairs.data, pairs.data + pairs.count, [](const Pair& a, const Pair& b) { return a.from < b.from; });
		from.count = to.count = 0;
		for (uint32_t i = 0; i < pairs.count; i++) { from.add(pairs[i].from); to.add(pairs[i].to); }
		const MuseRemap r = { from.data, to.data, pairs.count };
		return r;
	}
};

void named_clone(MuseObject* to, const MuseObject* from)
{
	const char* name = muse_object_name(from);
	List<char> text;
	text.resize((uint32_t)strlen(name) + 8, MUSE_MEM_MISC);
	strcpy(text.data, name); strcat(text.data, "(Clone)");
	muse_object_set_name(to, text.data);
}

void copy_native(const Copy& c, const MuseRemap* remap)
{
	for (uint32_t i = 0; i < c.pairs.count; i++)
	{
		MuseObject *a = muse_object_find(c.pairs[i].from), *b = muse_object_find(c.pairs[i].to);
		if (is_script(b)) continue;
		if (muse_type_is(b->type, MUSE_CLASS_Behaviour)) ((MuseBehaviour*)b)->enabled = ((MuseBehaviour*)a)->enabled;
		if (void (*f)(MuseObject*, const MuseObject*, const MuseRemap*) = functions(b)->clone) f(b, a, remap);
	}
}

void copy_scripts(const Copy& c, const MuseRemap* remap, bool sent)
{
	// Primero se construyen todos y luego se llenan: así una referencia entre ellos ya encuentra a su objeto.
	for (uint32_t i = 0; i < c.scripts.count; i++) { muse_managed_id(c.scripts[i].from); muse_managed_id(c.scripts[i].to); }
	for (uint32_t i = 0; i < c.scripts.count; i++)
	{
		MuseMonoBehaviour *a = find_script(c.scripts[i].from), *b = find_script(c.scripts[i].to);
		Il2CppObject *from = muse_managed(a), *to = muse_managed(b);
		if (from == NULL || to == NULL) continue;
		b->state |= MUSE_BEHAVIOUR_FILLED;
		muse_clone_managed(to, from, b->script->plan, remap, sent);
	}
}

MuseMonoBehaviour* script_like(const MuseMonoBehaviour* a, Copy* c)
{
	MuseMonoBehaviour* b = muse_behaviour_new(a->script, 0);
	b->enabled = a->enabled;
	const Pair p = { a->id, b->id };
	c->scripts.add(p);
	return b;
}

MuseObject* clone_asset(const MuseObject* source)
{
	Copy c;
	MuseObject* o;
	if (is_script(source))
	{
		if (((const MuseMonoBehaviour*)source)->script == NULL) return NULL;
		o = script_like((const MuseMonoBehaviour*)source, &c);
	}
	else
	{
		if (functions(source)->clone == NULL) { muse_warn_once("Instantiate de una clase que no se sabe copiar", source->type->name); return NULL; }
		o = muse_object_new(source->type, 0);
	}
	c.add(source, o);
	named_clone(o, source);
	muse_object_publish(o);
	const MuseId id = o->id;
	const MuseRemap remap = c.table();
	copy_native(c, &remap);
	copy_scripts(c, &remap, false);
	o = muse_object_find(id);
	void (*f)(MuseObject*, int) = o ? functions(o)->awake : NULL;
	if (f != NULL) f(o, MUSE_AWAKE_CLONE);
	return muse_object_find(id);
}

void copy_branch(const MuseGameObject* a, MuseTransform* parent, int32_t scene, Copy* c)
{
	MuseGameObject* b = game_object_bare(a->name);
	b->scene = scene;
	c->add(a, b);
	c->objects.add(b->id);
	b->components.reserve(a->components.count, MUSE_MEM_OBJECT);
	for (uint32_t i = 0; i < a->components.count; i++)
	{
		const MuseComponent* from = a->components[i];
		if (is_script(from) && ((const MuseMonoBehaviour*)from)->script == NULL) continue;
		MuseComponent* to = is_script(from) ? script_like((const MuseMonoBehaviour*)from, c) : (MuseComponent*)muse_object_new(from->type, 0);
		component_attach(b, to);
		if (from == a->transform) b->transform = (MuseTransform*)to;
		c->add(from, to);
	}
	muse_object_publish(b);
	for (uint32_t i = 0; i < b->components.count; i++) muse_object_publish(b->components[i]);
	if (parent != NULL) adopt(parent, b->transform);
	b->transform->children.reserve(a->transform->children.count, MUSE_MEM_OBJECT);
	for (uint32_t i = 0; i < a->transform->children.count; i++) copy_branch(a->transform->children[i]->game_object, b->transform, scene, c);
}
}

MuseObject* muse_instantiate(MuseObject* source, MuseTransform* parent, bool world_stays, const MuseVector3* position, const MuseQuaternion* rotation)
{
	if (source == NULL || !(source->flags & MUSE_OBJECT_PUBLISHED)) return NULL;
	MuseGameObject* root = source->type->class_id == MUSE_CLASS_GameObject ? (MuseGameObject*)source : is_component(source) ? ((MuseComponent*)source)->game_object : NULL;
	if (root == NULL) return clone_asset(source);
	if (root->transform == NULL || (parent != NULL && !alive(parent))) { muse_warn_once(root->transform == NULL ? "Instantiate de un objeto sin Transform" : "Instantiate dentro de un objeto que se destruye", muse_object_name(root)); return NULL; }

	Copy c;
	const int32_t scene = parent ? parent->game_object->scene : muse_scene_active()->handle;
	const MuseId source_id = source->id, from_id = root->id, parent_id = muse_id(parent);
	copy_branch(root, NULL, scene, &c);
	const MuseRemap remap = c.table();
	copy_native(c, &remap);
	const MuseId made = muse_remap(&remap, source_id), root_id = c.objects[0];
	MuseTransform* t = find_game_object(root_id)->transform;
	named_clone(t->game_object, root);
	place(t, parent, world_stays && position == NULL);
	rect_init(t);
	if (position != NULL || rotation != NULL) muse_transform_set_world(t, position, rotation);
	copy_scripts(c, &remap, muse_sent(from_id));
	muse_sent_add(from_id);

	// Un constructor o un OnAfterDeserialize pudo destruir algo: desde aquí todo se vuelve a buscar.
	for (uint32_t i = 0; i < c.pairs.count; i++)
	{
		MuseObject* o = muse_object_find(c.pairs[i].to);
		void (*f)(MuseObject*, int) = alive(o) && !is_script(o) ? functions(o)->awake : NULL;
		if (f != NULL) f(o, MUSE_AWAKE_CLONE);
	}
	MuseGameObject* go = find_game_object(root_id);
	if (!alive(go)) return NULL;
	if (parent_id != 0) muse_canvas_hierarchy_changed(go->transform);
	parent = go->transform->parent;
	if (go->active_self && scene != 0 && (parent == NULL || parent->game_object->active_in_hierarchy)) activate_branch(go);
	children_changed((MuseTransform*)find_as(parent_id, MUSE_CLASS_Transform));
	return muse_object_find(made);
}

// ---- Llamadas
static MuseTransform* parent_argument(Il2CppObject* parent)
{
	MuseTransform* p = muse_argument<MuseTransform>(parent);
	if (p != NULL && !is_transform(p)) muse_throw_argument("parent");
	return p;
}
Il2CppObject* muse_Object_Internal_CloneSingle(Il2CppObject* data) { return muse_managed(muse_instantiate(muse_self<MuseObject>(data), NULL, false, NULL, NULL)); }
Il2CppObject* muse_Object_Internal_CloneSingleWithParent(Il2CppObject* data, Il2CppObject* parent, bool worldPositionStays)
{
	return muse_managed(muse_instantiate(muse_self<MuseObject>(data), parent_argument(parent), worldPositionStays, NULL, NULL));
}
Il2CppObject* muse_Object_Internal_InstantiateSingle_Injected(Il2CppObject* data, MuseVector3* pos, MuseQuaternion* rot)
{
	return muse_managed(muse_instantiate(muse_self<MuseObject>(data), NULL, false, pos, rot));
}
Il2CppObject* muse_Object_Internal_InstantiateSingleWithParent_Injected(Il2CppObject* data, Il2CppObject* parent, MuseVector3* pos, MuseQuaternion* rot)
{
	return muse_managed(muse_instantiate(muse_self<MuseObject>(data), parent_argument(parent), false, pos, rot));
}
