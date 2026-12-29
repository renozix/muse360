// Tipos, identidad, recorrido y destrucción de los objetos del motor.
#include "muse_game.h"
#include "private.h"

using namespace own;

// ---- Tipos
namespace
{
struct TypeState
{
	const MuseTypeInfo* info;
	MuseTypeInfo all;                  // info con las funciones que faltan tomadas de la base
	Il2CppClass* klass;
	bool searched;
	MuseArray<MuseObject*> objects;    // por orden de publicación; los destruidos dejan un NULL hasta la limpieza
	uint32_t live;
};
enum { MAX_TYPES = 160 };
TypeState types[MAX_TYPES];
uint32_t type_count;
uint8_t low[1024];                     // índice + 1 por número de clase; los números grandes se buscan
Table<Il2CppClass*, const MuseTypeInfo*> by_class;
int walking;                           // recorridos en marcha: no se compactan las listas

struct Walk { Walk() { walking++; } ~Walk() { walking--; } };

TypeState* state_of(int32_t class_id)
{
	if (class_id >= 0 && class_id < 1024) return low[class_id] ? &types[low[class_id] - 1] : NULL;
	for (uint32_t i = 0; i < type_count; i++) if (types[i].info->class_id == class_id) return &types[i];
	return NULL;
}
}

void muse_type_register(const MuseTypeInfo* type)
{
	if (state_of(type->class_id) != NULL) { muse_warn_once("tipo registrado dos veces", type->name); return; }
	if (type_count == MAX_TYPES) muse_fatal("demasiados tipos");
	TypeState& s = types[type_count++];
	s.info = type;
	s.all = *type;
	for (const MuseTypeInfo* b = type->base; b != NULL; b = b->base)
	{
#define INHERIT(f) if (s.all.f == NULL) s.all.f = b->f;
		INHERIT(construct) INHERIT(read) INHERIT(awake) INHERIT(clone) INHERIT(activate) INHERIT(visit) INHERIT(destruct)
#undef INHERIT
	}
	if (type->class_id >= 0 && type->class_id < 1024) low[type->class_id] = (uint8_t)type_count;
	by_class.count = 0;                // una clase puede haber quedado casada con su base
	if (by_class.slots) memset((void*)by_class.slots, 0, by_class.size * sizeof(*by_class.slots));
}

const MuseTypeInfo* muse_type_by_id(int32_t class_id) { TypeState* s = state_of(class_id); return s ? s->info : NULL; }

bool muse_type_is(const MuseTypeInfo* type, int32_t class_id)
{
	if (class_id == MUSE_CLASS_Object) return type != NULL;
	for (; type != NULL; type = type->base) if (type->class_id == class_id) return true;
	return false;
}

Il2CppClass* muse_type_class(const MuseTypeInfo* type)
{
	TypeState* s = type ? state_of(type->class_id) : NULL;
	if (s == NULL || s->searched) return s ? s->klass : NULL;
	s->searched = true;
	if (type->image == NULL) return NULL;
	const Il2CppAssembly* a = il2cpp_domain_assembly_open(il2cpp_domain_get(), type->image);
	s->klass = a ? il2cpp_class_from_name(il2cpp_assembly_get_image(a), type->space, type->name) : NULL;
	if (s->klass == NULL) muse_warn_once("clase gestionada ausente", type->name);
	return s->klass;
}

const MuseTypeInfo* muse_type_by_class(Il2CppClass* klass)
{
	if (klass == NULL) return NULL;
	if (const MuseTypeInfo** known = by_class.find(klass)) return *known;
	const MuseTypeInfo* found = NULL;
	const MuseTypeInfo* script = muse_type_by_id(MUSE_CLASS_MonoBehaviour);
	Il2CppClass* scriptable = NULL;
	if (const Il2CppAssembly* core = il2cpp_domain_assembly_open(il2cpp_domain_get(), "UnityEngine.CoreModule"))
		scriptable = il2cpp_class_from_name(il2cpp_assembly_get_image(core), "UnityEngine", "ScriptableObject");
	for (Il2CppClass* k = klass; k != NULL && found == NULL; k = il2cpp_class_get_parent(k))
	{
		if (k == scriptable) found = script;
		for (uint32_t i = 0; i < type_count && found == NULL; i++) if (muse_type_class(types[i].info) == k) found = types[i].info;
	}
	by_class.put(klass) = found;
	return found;
}

const MuseTypeInfo* own::functions(const MuseObject* object) { return &state_of(object->type->class_id)->all; }

// ---- Vida
namespace
{
struct Entry { MuseObject* object; uint32_t at; };    // at: su sitio en TypeState::objects
Table<MuseId, Entry> published;
int32_t last_created;                  // negativo; también lo piden los hilos de carga
}

MuseObject* muse_object_new(const MuseTypeInfo* type, MuseId id)
{
	TypeState* s = type ? state_of(type->class_id) : NULL;
	if (s == NULL || (type->flags & MUSE_TYPE_ABSTRACT)) { muse_warn_once("no se puede crear", type ? type->name : NULL); return NULL; }
	MuseObject* o = (MuseObject*)muse_alloc(type->size, MUSE_MEM_OBJECT);
	o->id = id != 0 ? id : __atomic_sub_fetch(&last_created, 1, __ATOMIC_RELAXED);
	o->type = type;
	if (muse_type_is(type, MUSE_CLASS_Behaviour)) ((MuseBehaviour*)o)->enabled = true;
	if (s->all.construct) s->all.construct(o);
	return o;
}

void muse_object_publish(MuseObject* object)
{
	if (object == NULL || (object->flags & MUSE_OBJECT_PUBLISHED)) return;
	TypeState* s = state_of(object->type->class_id);
	Entry& entry = published.put(object->id);
	if (entry.object != NULL) muse_fatal("identificador repetido: %d, clases %d y %d", (int)object->id, (int)entry.object->type->class_id, (int)object->type->class_id);
	entry.object = object;
	if (walking == 0 && s->objects.count > 64 && s->objects.count > s->live * 2)
	{
		uint32_t n = 0;
		for (uint32_t i = 0; i < s->objects.count; i++) if (MuseObject* o = s->objects[i]) { published.find(o->id)->at = n; s->objects[n++] = o; }
		s->objects.count = n;
	}
	entry.at = s->objects.count;
	s->objects.push(object, MUSE_MEM_MISC);
	s->live++;
	object->flags |= MUSE_OBJECT_PUBLISHED;
}

MuseObject* muse_object_find(MuseId id)
{
	const Entry* entry = published.find(id);
	return entry ? entry->object : NULL;
}

MuseObject* own::find_as(MuseId id, int32_t class_id)
{
	MuseObject* o = muse_object_find(id);
	return o != NULL && muse_type_is(o->type, class_id) ? o : NULL;
}

uint32_t muse_object_count(int32_t class_id)
{
	if (class_id == 0) return published.count;
	uint32_t n = 0;
	for (uint32_t i = 0; i < type_count; i++) if (types[i].live != 0 && muse_type_is(types[i].info, class_id)) n += types[i].live;
	return n;
}

void muse_object_each(int32_t class_id, bool (*visit)(MuseObject* object, void* user), void* user)
{
	Walk walk;
	uint32_t ends[MAX_TYPES];
	const uint32_t n = type_count;
	for (uint32_t t = 0; t < n; t++) ends[t] = muse_type_is(types[t].info, class_id) ? types[t].objects.count : 0;
	for (uint32_t t = 0; t < n; t++)
		for (uint32_t i = 0; i < ends[t]; i++)
		{
			// La matriz se relee en cada vuelta: visit puede publicar y moverla.
			if (i + 8 < ends[t]) __builtin_prefetch(types[t].objects[i + 8]);
			MuseObject* o = types[t].objects[i];
			if (o != NULL && !visit(o, user)) return;
		}
}

const char* muse_object_name(const MuseObject* object)
{
	if (object == NULL) return "";
	if (is_component(object) && ((const MuseComponent*)object)->game_object != NULL) object = ((const MuseComponent*)object)->game_object;
	return object->name != NULL ? object->name : "";
}

void muse_object_set_name(MuseObject* object, const char* utf8)
{
	if (object != NULL && is_component(object) && ((MuseComponent*)object)->game_object != NULL) object = ((MuseComponent*)object)->game_object;
	if (object == NULL) return;
	char* name = muse_strdup(utf8, MUSE_MEM_OBJECT);
	muse_free(object->name);
	object->name = name;
}

void own::release(MuseObject* object)
{
	TypeState* s = state_of(object->type->class_id);
	if (s->all.destruct) s->all.destruct(object);
	if (object->flags & MUSE_OBJECT_PUBLISHED)
	{
		s->objects[published.find(object->id)->at] = NULL;
		published.erase(object->id);
		s->live--;
		while (walking == 0 && s->objects.count != 0 && s->objects[s->objects.count - 1] == NULL) s->objects.count--;
	}
	if (object->root != 0)
	{
		Il2CppObject* managed = muse_root_get(object->root);
		if (managed != NULL) muse_set<muse_fields::Object_m_CachedPtr>(managed, 0);
		muse_root_free(object->root);
	}
	muse_free(object->name);
	muse_free(object);
}

// ---- Destrucción
namespace
{
struct Pending { MuseId id; double when; };
MuseArray<Pending> pending;

// Motivos por los que Unity se niega a destruir algo suelto.
bool refused(MuseObject* object, bool allow_assets, bool now)
{
	if ((object->flags & MUSE_OBJECT_PERSISTENT) && !allow_assets) { muse_warn_once("Destroy de un asset sin permiso", object->type->name); return true; }
	if (!is_component(object)) return false;
	if (is_transform(object)) { muse_warn_once("no se puede destruir una transformación suelta", object->type->name); return true; }
	if (now && component_needed((MuseComponent*)object)) { muse_warn_once("no se puede destruir un componente que otro exige", object->type->name); return true; }
	return false;
}
}

void muse_object_destroy(MuseObject* object, float delay)
{
	if (!alive(object) || refused(object, false, false)) return;
	if (!(delay > 0)) { delay = 0; object->flags |= MUSE_OBJECT_PENDING; }
	const Pending p = { object->id, muse_clock.time + delay };
	pending.push(p, MUSE_MEM_MISC);
}

void muse_object_destroy_now(MuseObject* object, bool allow_assets)
{
	if (object == NULL) return;
	if (!(object->flags & MUSE_OBJECT_PUBLISHED)) { release(object); return; }     // leído y nunca publicado
	if (!alive(object) || refused(object, allow_assets, true)) return;
	const MuseId id = object->id;
	muse_object_destroy_set(&id, 1);
}

void muse_object_destroy_pending(double time)
{
	// Un OnDestroy puede añadir a la cola: lo que ya venza sale en esta misma pasada.
	uint32_t keep = 0;
	List<MuseId> ready;
	do
	{
		ready.count = keep = 0;
		for (uint32_t i = 0; i < pending.count; i++)
			if (pending[i].when <= time) ready.add(pending[i].id);
			else pending[keep++] = pending[i];
		pending.count = keep;
		for (uint32_t i = 0; i < ready.count; i++)
		{
			muse_object_destroy_now(muse_object_find(ready[i]), false);
			// Si se rechazó (otro componente lo necesita), vuelve a ser un objeto normal.
			MuseObject* o = muse_object_find(ready[i]);
			if (alive(o)) o->flags &= ~(uint32_t)MUSE_OBJECT_PENDING;
		}
	}
	while (ready.count != 0 && pending.count != keep);
}

void muse_object_destroy_set(const MuseId* ids, uint32_t count)
{
	muse_hierarchy_link(ids, count);
	List<MuseId> tops, branch, loose, scripts, held, parents;
	// Lo que cuelga de otro del conjunto sale con él: cada rama se recorre una vez, venga en el orden que venga.
	for (uint32_t i = 0; i < count; i++) if (MuseGameObject* go = find_game_object(ids[i])) go->flags |= MUSE_OBJECT_MARK;
	for (uint32_t i = 0; i < count; i++)
	{
		const MuseGameObject* go = find_game_object(ids[i]);
		if (!alive(go)) continue;
		const MuseTransform* up = go->transform ? go->transform->parent : NULL;
		while (up != NULL && (up->game_object == NULL || !(up->game_object->flags & MUSE_OBJECT_MARK))) up = up->parent;
		if (up == NULL) tops.add(go->id);
	}
	for (uint32_t i = 0; i < count; i++) if (MuseGameObject* go = find_game_object(ids[i])) go->flags &= ~(uint32_t)MUSE_OBJECT_MARK;
	// Todo queda marcado antes del primer mensaje: desde C# ya no se le puede añadir, mover ni volver a destruir nada.
	for (uint32_t i = 0; i < tops.count; i++)
	{
		MuseGameObject* go = find_game_object(tops[i]);
		if (!alive(go)) continue;
		const uint32_t from = branch.count;
		collect(go, false, &branch);
		for (uint32_t k = from; k < branch.count; k++)
		{
			go = find_game_object(branch[k]);
			go->flags |= MUSE_OBJECT_DESTROYING;
			for (uint32_t c = 0; c < go->components.count; c++) go->components[c]->flags |= MUSE_OBJECT_DESTROYING;
		}
	}
	for (uint32_t i = 0; i < count; i++)
	{
		MuseObject* o = muse_object_find(ids[i]);
		if (!alive(o) || (is_component(o) && is_transform(o) && ((MuseComponent*)o)->game_object != NULL)) continue;
		o->flags |= MUSE_OBJECT_DESTROYING;
		loose.add(o->id);
	}

	// Mensajes de todo el conjunto: primero OnDisable, después OnDestroy. Cualquiera de ellos puede destruir al padre o al
	// dueño de lo que aquí se destruye, y entonces la llamada interior ya lo soltó: desde aquí todo se vuelve a buscar.
	deactivate(branch.data, branch.count);
	for (uint32_t i = 0; i < loose.count; i++)
	{
		MuseObject* o = muse_object_find(loose[i]);
		if (o != NULL && is_component(o)) component_stop((MuseComponent*)o);
	}
	for (uint32_t i = 0; i < branch.count; i++)
	{
		MuseGameObject* go = find_game_object(branch[i]);
		for (uint32_t c = 0; go != NULL && c < go->components.count; c++) if (is_script(go->components[c])) scripts.add(go->components[c]->id);
	}
	for (uint32_t i = 0; i < loose.count; i++) if (find_script(loose[i]) != NULL) scripts.add(loose[i]);
	for (uint32_t i = 0; i < scripts.count; i++) if (const MuseMonoBehaviour* b = find_script(scripts[i])) if (MUSE_GAME(holds, false, b)) held.add(scripts[i]);      // antes: farewell borra el estado
	for (uint32_t i = 0; i < scripts.count; i++) farewell(scripts[i]);
	for (uint32_t i = 0; i < held.count; i++) if (MuseMonoBehaviour* b = find_script(held[i])) MUSE_GAME_DO(release, b);

	// Se suelta de abajo arriba. Las raíces del conjunto salen de su lista empezando por la última: así no se desplaza nada.
	for (uint32_t i = branch.count; i-- > 0;)
	{
		const MuseGameObject* go = find_game_object(branch[i]);
		MuseTransform* t = go ? go->transform : NULL;
		if (t == NULL || (t->parent != NULL && t->parent->game_object != NULL && (t->parent->game_object->flags & MUSE_OBJECT_DESTROYING))) continue;
		if (t->parent != NULL && (parents.count == 0 || parents[parents.count - 1] != t->parent->id)) parents.add(t->parent->id);
		orphan(t);
	}
	for (uint32_t i = branch.count; i-- > 0;)
	{
		MuseGameObject* go = find_game_object(branch[i]);
		if (go == NULL) continue;
		for (uint32_t c = go->components.count; c-- > 0;)
		{
			MuseComponent* component = go->components[c];
			if (is_transform(component)) ((MuseTransform*)component)->children.clear();
			if (is_script(component)) script_forget((MuseMonoBehaviour*)component);
			release(component);
		}
		go->components.clear();
		go->transform = NULL;
		release(go);
	}
	for (uint32_t i = loose.count; i-- > 0;)
	{
		MuseObject* o = muse_object_find(loose[i]);
		if (o == NULL) continue;
		if (is_script(o)) script_forget((MuseMonoBehaviour*)o);
		if (is_component(o)) component_detach((MuseComponent*)o);
		release(o);
	}
	for (uint32_t i = 0; i < parents.count; i++) children_changed((MuseTransform*)find_as(parents[i], MUSE_CLASS_Transform));
}

// ---- Módulo
namespace
{
bool component_read(MuseObject* o, MuseReader* r) { muse_component_read((MuseComponent*)o, r); return !r->failed; }
bool behaviour_read(MuseObject* o, MuseReader* r) { muse_behaviour_read((MuseBehaviour*)o, r); return !r->failed; }
void component_visit(MuseObject* o, MuseVisitor* v) { muse_visit(v, muse_id(((MuseComponent*)o)->game_object)); }

bool init()
{
	muse_type_register(&object_type);
	muse_type_register(&component_type);
	muse_type_register(&behaviour_type);
	return true;
}

void report()
{
	MUSE_LOG("objetos: publicados=%u raices=%u pendientes de destruir=%u", published.count, muse_root_count(), pending.count);
	for (uint32_t i = 0; i < type_count; i++) if (types[i].live != 0) MUSE_LOG("  %u %s", types[i].live, types[i].info->name);
}
}

#define CORE "UnityEngine.CoreModule", "UnityEngine"
const MuseTypeInfo own::object_type = { MUSE_CLASS_Object, "Object", NULL, sizeof(MuseObject), MUSE_TYPE_ABSTRACT, CORE, 0, NULL, NULL, NULL, NULL, NULL, NULL, NULL };
const MuseTypeInfo own::component_type = { MUSE_CLASS_Component, "Component", &object_type, sizeof(MuseComponent), MUSE_TYPE_ABSTRACT | MUSE_TYPE_COMPONENT, CORE, 0, NULL, component_read, NULL, NULL, NULL, component_visit, NULL };
const MuseTypeInfo own::behaviour_type = { MUSE_CLASS_Behaviour, "Behaviour", &component_type, sizeof(MuseBehaviour), MUSE_TYPE_ABSTRACT | MUSE_TYPE_COMPONENT | MUSE_TYPE_ENABLED, CORE, 0, NULL, behaviour_read, NULL, NULL, NULL, NULL, NULL };

const MuseModule muse_module_object = { "object", init, NULL, NULL, report, NULL };
