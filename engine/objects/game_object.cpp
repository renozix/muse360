// GameObject, componentes, búsqueda y activación.
#include "private.h"
#include "muse_render.h"

using namespace own;

namespace
{
enum { NATIVE_RUNNING = 0x4000 };      // marca de MuseObject para los nativos que no llevan enabled ni running

bool component_enabled(const MuseComponent* c)
{
	if (muse_type_is(c->type, MUSE_CLASS_Behaviour)) return ((const MuseBehaviour*)c)->enabled;
	return !muse_type_is(c->type, MUSE_CLASS_Renderer) || ((const MuseRenderer*)c)->enabled;
}

// Cambia la marca de "en marcha" y dice si hizo falta.
bool set_running(MuseComponent* c, bool on)
{
	bool* field = muse_type_is(c->type, MUSE_CLASS_Behaviour) ? &((MuseBehaviour*)c)->running : muse_type_is(c->type, MUSE_CLASS_Renderer) ? &((MuseRenderer*)c)->running : NULL;
	const bool was = field ? *field : (c->flags & NATIVE_RUNNING) != 0;
	if (was == on) return false;
	if (field) *field = on; else c->flags ^= NATIVE_RUNNING;
	return true;
}

void native_start(MuseComponent* c)
{
	if (c->type->class_id == MUSE_CLASS_MonoBehaviour || !component_enabled(c) || !set_running(c, true)) return;
	if (void (*f)(MuseObject*, bool) = functions(c)->activate) f(c, true);
}

struct Waking { int32_t order; uint32_t place; MuseId id; };
bool before(const Waking& a, const Waking& b) { return a.order != b.order ? a.order < b.order : a.place < b.place; }

void gather(MuseGameObject* object, bool only_active, MuseArray<MuseId>* list)
{
	list->push(object->id, MUSE_MEM_MISC);
	const MuseTransform* t = object->transform;
	for (uint32_t i = 0; t != NULL && i < t->children.count; i++)
	{
		MuseGameObject* child = t->children[i]->game_object;
		if (!only_active || child->active_self) gather(child, only_active, list);
	}
}

struct Activating
{
	MuseId id;
	explicit Activating(MuseGameObject* go) : id(go->id) { go->activating = true; }
	~Activating() { if (MuseGameObject* go = find_game_object(id)) go->activating = false; }
};

// Cambia la transformación simple por un RectTransform sin tocar la jerarquía ni la pose.
MuseComponent* become_rect(MuseGameObject* go)
{
	MuseTransform* old = go->transform;
	MuseRectTransform* rect = (MuseRectTransform*)muse_object_new(&rect_type, 0);
	rect->rotation = old->rotation; rect->position = old->position; rect->scale = old->scale;
	rect->parent = old->parent;
	rect->children = old->children;
	rect->version = old->version + 1;
	rect->sibling = old->sibling;
	if (MuseArray<MuseTransform*>* list = siblings(old)) (*list)[muse_transform_sibling(old)] = rect;
	memset((void*)&old->children, 0, sizeof(old->children));
	for (uint32_t i = 0; i < rect->children.count; i++) rect->children[i]->parent = rect;
	for (uint32_t i = 0; i < go->components.count; i++) if (go->components[i] == old) go->components[i] = rect;
	rect->game_object = go;
	go->transform = rect;
	muse_object_publish(rect);
	release(old);
	rect->world_dirty = false;            // nace pendiente, y así la marca no llegaría a los hijos
	muse_transform_invalidate(rect);
	rect_from_position(rect);
	rects_changed(rect);
	return rect;
}
}

// ---- Construcción
MuseGameObject* own::game_object_bare(const char* name)
{
	MuseGameObject* go = (MuseGameObject*)muse_object_new(&game_object_type, 0);
	muse_object_set_name(go, name);
	return go;
}

static MuseGameObject* game_object_make(const char* name, int32_t scene, Il2CppObject* managed)
{
	MuseSceneInfo* info = scene ? muse_scene_get(scene) : muse_scene_active();
	MuseGameObject* go = game_object_bare(name);
	MuseTransform* t = (MuseTransform*)muse_object_new(&transform_type, 0);
	component_attach(go, t);
	go->transform = t;
	go->scene = info->handle;
	go->active_in_hierarchy = true;
	info->roots.push(t, MUSE_MEM_OBJECT);
	muse_object_publish(go);
	muse_object_publish(t);
	if (managed != NULL) muse_managed_bind(go, managed);
	return go;
}

MuseGameObject* muse_game_object_new(const char* name, int32_t scene) { return game_object_make(name, scene, NULL); }

MuseMonoBehaviour* muse_behaviour_new(MuseScript* script, MuseId id)
{
	if (script == NULL) return NULL;
	MuseMonoBehaviour* b = (MuseMonoBehaviour*)muse_object_new(muse_type_by_id(MUSE_CLASS_MonoBehaviour), id);
	if (b != NULL) b->script = script;
	return b;
}

void muse_component_read(MuseComponent*, MuseReader* reader) { muse_read_reference(reader); }
void muse_behaviour_read(MuseBehaviour* behaviour, MuseReader* reader)
{
	muse_component_read(behaviour, reader);
	behaviour->enabled = muse_read_bool(reader);
	muse_read_align(reader);
}

void own::component_attach(MuseGameObject* object, MuseComponent* component)
{
	component->game_object = object;
	object->components.push(component, MUSE_MEM_OBJECT);
}

void own::component_detach(MuseComponent* component)
{
	MuseGameObject* go = component->game_object;
	component->game_object = NULL;
	for (uint32_t i = 0; go != NULL && i < go->components.count; i++) if (go->components[i] == component) { go->components.remove(i); return; }
}

MuseComponent* muse_component_add(MuseGameObject* object, Il2CppClass* klass)
{
	const MuseTypeInfo* type = muse_type_by_class(klass);
	if (!alive(object) || type == NULL || !(type->flags & MUSE_TYPE_COMPONENT) || (type->flags & MUSE_TYPE_ABSTRACT) || il2cpp_class_is_abstract(klass) || il2cpp_class_is_interface(klass))
	{
		muse_warn_once("AddComponent imposible", type ? type->name : NULL);
		return NULL;
	}
	const MuseId id = object->id;
	MuseScript* script = NULL;
	if (type->class_id == MUSE_CLASS_MonoBehaviour)
	{
		script = muse_script_of(klass);
		if (script == NULL || !((Script*)script)->is_component) { muse_warn_once("AddComponent de una clase que no es componente", NULL); return NULL; }
		if (((Script*)script)->exclusive != NULL && muse_component_get(object, ((Script*)script)->exclusive) != NULL) { muse_warn_once("AddComponent repetido de una clase unica", NULL); return NULL; }
	}
	else if ((type->flags & MUSE_TYPE_SINGLE) && muse_component_get_native(object, type->class_id) != NULL)
	{
		muse_warn_once("AddComponent repetido de un componente unico", type->name);
		return NULL;
	}
	uint32_t need_count;
	Il2CppClass** need = needed_by(klass, &need_count);
	for (uint32_t i = 0; i < need_count; i++)
	{
		if (muse_component_get(object, need[i]) == NULL) muse_component_add(object, need[i]);
		object = find_game_object(id);
		if (!alive(object)) return NULL;
	}
	if (type->class_id == MUSE_CLASS_RectTransform) return become_rect(object);

	MuseComponent* c = script ? muse_behaviour_new(script, 0) : (MuseComponent*)muse_object_new(type, 0);
	const MuseId made = c->id;
	component_attach(object, c);
	muse_object_publish(c);
	if (script != NULL) muse_managed(c);
	c = (MuseComponent*)muse_object_find(made);
	if (!alive(c)) return NULL;
	if (void (*f)(MuseObject*, int) = functions(c)->awake) f(c, MUSE_AWAKE_CREATE);
	if (c->game_object->active_in_hierarchy) { if (script != NULL) wake(made); else native_start(c); }
	return (MuseComponent*)muse_object_find(made);
}

bool own::component_needed(MuseComponent* component)
{
	const MuseGameObject* go = component->game_object;
	for (uint32_t i = 0; go != NULL && i < go->components.count; i++)
	{
		const MuseComponent* other = go->components[i];
		Il2CppClass* klass = other == component || (other->flags & (MUSE_OBJECT_PENDING | MUSE_OBJECT_DESTROYING)) ? NULL : native_class(other);
		if (klass == NULL) continue;
		uint32_t n;
		Il2CppClass** need = needed_by(klass, &n);
		for (uint32_t k = 0; k < n; k++)
		{
			if (!is_a(need[k], component)) continue;
			bool another = false;
			for (uint32_t j = 0; j < go->components.count && !another; j++) another = go->components[j] != component && is_a(need[k], go->components[j]);
			if (!another) return true;
		}
	}
	return false;
}

// ---- Búsqueda
MuseComponent* muse_component_get(MuseGameObject* object, Il2CppClass* klass)
{
	for (uint32_t i = 0; object != NULL && klass != NULL && i < object->components.count; i++) if (is_a(klass, object->components[i])) return object->components[i];
	return NULL;
}

MuseComponent* muse_component_get_native(MuseGameObject* object, int32_t class_id)
{
	for (uint32_t i = 0; object != NULL && i < object->components.count; i++) if (muse_type_is(object->components[i]->type, class_id)) return object->components[i];
	return NULL;
}

static void list_down(MuseGameObject* go, Il2CppClass* klass, bool inactive, MuseArray<MuseId>* found)
{
	// El objeto por el que se empieza cuenta aunque esté apagado, como en Unity; solo se saltan los hijos apagados.
	for (uint32_t i = 0; i < go->components.count; i++) if (is_a(klass, go->components[i])) found->push(go->components[i]->id, MUSE_MEM_MISC);
	for (uint32_t i = 0; go->transform != NULL && i < go->transform->children.count; i++)
	{
		MuseGameObject* child = go->transform->children[i]->game_object;
		if (inactive || child->active_self) list_down(child, klass, inactive, found);
	}
}

void muse_component_list(MuseGameObject* object, Il2CppClass* klass, uint32_t search, MuseArray<MuseId>* found)
{
	if (object == NULL || klass == NULL) return;
	const bool inactive = (search & MUSE_SEARCH_INACTIVE) != 0;
	if (search & MUSE_SEARCH_CHILDREN) return list_down(object, klass, inactive, found);
	for (MuseGameObject* go = object; go != NULL; go = (search & MUSE_SEARCH_PARENTS) && go->transform && go->transform->parent ? go->transform->parent->game_object : NULL)
		if (inactive || !(search & MUSE_SEARCH_PARENTS) || (go->scene ? go->active_in_hierarchy : go->active_self))
			for (uint32_t i = 0; i < go->components.count; i++) if (is_a(klass, go->components[i])) found->push(go->components[i]->id, MUSE_MEM_MISC);
}

void own::collect(MuseGameObject* object, bool only_active, MuseArray<MuseId>* list) { gather(object, only_active, list); }

namespace
{
enum { SPARE_LISTS = 8, SPARE_ROOM = 4096 };
struct Spare { MuseId* data; uint32_t capacity; };
Spare spare[SPARE_LISTS];
uint32_t spares;
}
own::IdList::IdList()
{
	data = NULL; count = capacity = 0;
	if (spares == 0 || !muse_is_main_thread()) return;
	const Spare s = spare[--spares];
	data = s.data; capacity = s.capacity;
}
own::IdList::~IdList()
{
	if (data == NULL || capacity > SPARE_ROOM || !muse_is_main_thread() || spares == SPARE_LISTS) { clear(); return; }
	const Spare s = { data, capacity };
	spare[spares++] = s;
}

// ---- Actividad
static void to_wake(const MuseGameObject* go, IdList* natives, List<Waking>* scripts)
{
	for (uint32_t c = 0; c < go->components.count; c++)
	{
		const MuseComponent* component = go->components[c];
		if (!is_script(component)) { natives->add(component->id); continue; }
		const MuseMonoBehaviour* b = (const MuseMonoBehaviour*)component;
		if (b->script == NULL) continue;
		const Waking w = { b->script->order, scripts->count, b->id };
		scripts->add(w);
	}
}
static void wake_all(const MuseId* game_objects, uint32_t count, const IdList& natives, List<Waking>& scripts)
{
	for (uint32_t i = 0; i < natives.count; i++)
	{
		MuseComponent* c = (MuseComponent*)muse_object_find(natives[i]);
		if (alive(c) && c->game_object->active_in_hierarchy) native_start(c);
	}
	std::sort(scripts.data, scripts.data + scripts.count, before);
	// El cambio de actividad acaba aquí: desde su Awake u OnEnable un guion ya puede apagar su propio objeto.
	for (uint32_t i = 0; i < count; i++) if (MuseGameObject* go = find_game_object(game_objects[i])) go->activating = false;
	for (uint32_t i = 0; i < scripts.count; i++) wake(scripts[i].id);
}
void muse_awake_batch(const MuseId* game_objects, uint32_t count)
{
	IdList natives;
	List<Waking> scripts;
	for (uint32_t i = 0; i < count; i++)
	{
		const MuseGameObject* go = find_game_object(game_objects[i]);
		if (go != NULL && go->active_in_hierarchy) to_wake(go, &natives, &scripts);
	}
	wake_all(game_objects, count, natives, scripts);
}

void own::component_stop(MuseComponent* c)
{
	if (is_script(c))
	{
		const MuseId id = c->id;
		disable((MuseMonoBehaviour*)c);
		if (MuseMonoBehaviour* b = find_script(id)) script_stop(b);
	}
	else if (set_running(c, false)) { if (void (*f)(MuseObject*, bool) = functions(c)->activate) f(c, false); }
}

// Mientras se recorre no corre código del juego, así que basta una pasada, en el mismo orden que gather.
static void branch_to_wake(MuseGameObject* go, IdList* branch, IdList* natives, List<Waking>* scripts)
{
	branch->add(go->id);
	go->active_in_hierarchy = true;
	to_wake(go, natives, scripts);
	const MuseTransform* t = go->transform;
	for (uint32_t i = 0; t != NULL && i < t->children.count; i++)
	{
		MuseGameObject* child = t->children[i]->game_object;
		if (child->active_self) branch_to_wake(child, branch, natives, scripts);
	}
}
void own::activate_branch(MuseGameObject* object)
{
	IdList branch, natives;
	List<Waking> scripts;
	branch_to_wake(object, &branch, &natives, &scripts);
	wake_all(branch.data, branch.count, natives, scripts);
}

void own::deactivate(const MuseId* game_objects, uint32_t count)
{
	IdList stopping;
	for (uint32_t i = 0; i < count; i++)
	{
		MuseGameObject* go = find_game_object(game_objects[i]);
		if (go == NULL || !go->active_in_hierarchy) continue;
		go->active_in_hierarchy = false;
		for (uint32_t c = 0; c < go->components.count; c++) stopping.add(go->components[c]->id);
	}
	for (uint32_t i = 0; i < stopping.count; i++) if (MuseComponent* c = (MuseComponent*)muse_object_find(stopping[i])) component_stop(c);
}

void muse_game_object_set_active(MuseGameObject* object, bool active)
{
	if (!alive(object) || object->active_self == active) return;
	if (active && muse_watch[0] && object->name && strstr(object->name, muse_watch)) muse_trace(object->name);
	if (object->activating) { muse_warn_once("SetActive durante otro SetActive del mismo objeto", NULL); return; }
	object->active_self = active;
	const MuseTransform* parent = object->transform ? object->transform->parent : NULL;
	const bool place_active = object->scene != 0 && (parent == NULL || parent->game_object->active_in_hierarchy);
	if (!place_active) return;
	Activating guard(object);
	if (active) return activate_branch(object);
	IdList branch;
	collect(object, true, &branch);
	deactivate(branch.data, branch.count);
}

void muse_behaviour_set_enabled(MuseBehaviour* behaviour, bool enabled)
{
	if (behaviour == NULL || behaviour->enabled == enabled) return;
	behaviour->enabled = enabled;
	if (is_script(behaviour)) { if (enabled) enable((MuseMonoBehaviour*)behaviour); else disable((MuseMonoBehaviour*)behaviour); }
	else if (!enabled) component_stop(behaviour);
	else if (alive(behaviour) && muse_behaviour_active(behaviour)) native_start(behaviour);
}

// ---- Tipo
namespace
{
void game_object_construct(MuseObject* o) { ((MuseGameObject*)o)->active_self = true; }
bool game_object_read(MuseObject* o, MuseReader* r)
{
	MuseGameObject* go = (MuseGameObject*)o;
	const uint32_t n = muse_read_count(r, 12);
	go->components.reserve(n, MUSE_MEM_OBJECT);
	for (uint32_t i = 0; i < n; i++) go->components.push((MuseComponent*)(intptr_t)muse_read_reference(r), MUSE_MEM_OBJECT);
	go->flags |= MUSE_OBJECT_UNLINKED;
	go->layer = (uint8_t)muse_read_u32(r);
	go->name = muse_read_string(r, MUSE_MEM_OBJECT);
	go->tag = muse_read_u16(r);
	go->active_self = muse_read_bool(r);
	return muse_read_done(r);
}
void game_object_clone(MuseObject* to, const MuseObject* from, const MuseRemap*)
{
	MuseGameObject* a = (MuseGameObject*)to;
	const MuseGameObject* b = (const MuseGameObject*)from;
	a->layer = b->layer; a->tag = b->tag; a->active_self = b->active_self;
}
void game_object_visit(MuseObject* o, MuseVisitor* v)
{
	const MuseGameObject* go = (MuseGameObject*)o;
	if (go->flags & MUSE_OBJECT_UNLINKED) return;
	for (uint32_t i = 0; i < go->components.count; i++) muse_visit(v, go->components[i]->id);
}
void game_object_destruct(MuseObject* o) { ((MuseGameObject*)o)->components.clear(); }

MuseGameObject* of(Il2CppObject* component)
{
	MuseGameObject* go = self_component(component)->game_object;
	if (go == NULL) muse_throw_null(NULL);
	return go;
}

Il2CppObject* get_managed(MuseGameObject* go, Il2CppReflectionType* type)
{
	Il2CppClass* klass = muse_class_of(type);
	if (klass == NULL) muse_throw_argument("type");
	return muse_managed(muse_component_get(go, klass));
}

// El resultado va en el campo anterior al de la dirección, que está en la pila del que llama.
void get_fast(MuseGameObject* go, Il2CppReflectionType* type, intptr_t after)
{
	Il2CppObject* found = get_managed(go, type);
	if (found != NULL) ((Il2CppObject**)after)[-1] = found;
}

void send(MuseGameObject* go, Il2CppString* method, Il2CppObject* value, int scope, int32_t options)
{
	char name[128];
	muse_string_utf8(method, name, sizeof(name));
	muse_message_named(go, name, value, scope, options == 0);
}

struct Tag { int32_t value; const char* name; };
const Tag unity_tags[] = { { 0, "Untagged" }, { 1, "Respawn" }, { 2, "Finish" }, { 3, "EditorOnly" }, { 5, "MainCamera" }, { 6, "Player" }, { 7, "GameController" } };

// Compara la ruta con el objeto y sus padres, de derecha a izquierda.
bool path_matches(const MuseGameObject* go, const char* path)
{
	const bool rooted = *path == '/';
	if (rooted) path++;
	const char* end = path + strlen(path);
	for (const MuseTransform* t = go->transform; t != NULL; t = t->parent)
	{
		const char* start = end;
		while (start > path && start[-1] != '/') start--;
		const char* name = muse_object_name(t);
		if (strlen(name) != (size_t)(end - start) || memcmp(name, start, end - start) != 0) return false;
		if (start == path) return !rooted || t->parent == NULL;
		end = start - 1;
	}
	return false;
}
}

const MuseTypeInfo own::game_object_type = { MUSE_CLASS_GameObject, "GameObject", &object_type, sizeof(MuseGameObject), 0, "UnityEngine.CoreModule", "UnityEngine",
	0xca4edea422e51f1aull, game_object_construct, game_object_read, NULL, game_object_clone, NULL, game_object_visit, game_object_destruct };

// ---- UnityEngine.GameObject
void muse_GameObject_Internal_CreateGameObject(Il2CppObject* self_, Il2CppString* name)
{
	char* text = name ? muse_string_dup(name, MUSE_MEM_MISC) : NULL;
	game_object_make(text ? text : "New Game Object", 0, self_);
	muse_free(text);
}

void muse_GameObject_SetActive(Il2CppObject* self, bool value) { muse_game_object_set_active(self_game_object(self), value); }
bool muse_GameObject_get_activeSelf(Il2CppObject* self) { return self_game_object(self)->active_self; }
bool muse_GameObject_get_activeInHierarchy(Il2CppObject* self) { return self_game_object(self)->active_in_hierarchy; }
void muse_GameObject_get_scene_Injected(Il2CppObject* self, MuseScene* ret) { ret->m_Handle = self_game_object(self)->scene; }
Il2CppObject* muse_GameObject_get_transform(Il2CppObject* self) { return muse_managed(self_game_object(self)->transform); }
int32_t muse_GameObject_get_layer(Il2CppObject* self) { return self_game_object(self)->layer; }
void muse_GameObject_set_layer(Il2CppObject* self, int32_t value)
{
	MuseGameObject* go = self_game_object(self);
	if ((uint32_t)value > 31) { muse_warn_once("capa fuera de 0..31", NULL); return; }
	go->layer = (uint8_t)value;
}

Il2CppString* muse_GameObject_get_tag(Il2CppObject* self)
{
	const int32_t tag = self_game_object(self)->tag;
	for (uint32_t i = 0; i < sizeof(unity_tags) / sizeof(unity_tags[0]); i++) if (unity_tags[i].value == tag) return muse_string_new(unity_tags[i].name);
	const int32_t i = tag - 20000;
	return muse_string_new(i >= 0 && i < muse_settings.tag_count ? muse_settings.tags[i] : "Untagged");
}
void muse_GameObject_set_tag(Il2CppObject* self, Il2CppString* value)
{
	MuseGameObject* go = self_game_object(self);
	char name[128];
	muse_string_utf8(value, name, sizeof(name));
	const int32_t tag = muse_tag_find(name);
	if (tag < 0) muse_throw("UnityEngine", "UnityException", "Tag is not defined.");
	go->tag = (uint16_t)tag;
}
bool muse_GameObject_CompareTag(Il2CppObject* self, Il2CppString* tag)
{
	const MuseGameObject* go = self_game_object(self);
	char name[128];
	muse_string_utf8(tag, name, sizeof(name));
	const int32_t value = muse_tag_find(name);
	if (value < 0) muse_warn_once("CompareTag con una etiqueta sin definir", NULL);
	return value == (int32_t)go->tag;
}

Il2CppObject* muse_GameObject_Find(Il2CppString* name)
{
	struct Search { const char* path; const char* last; MuseId found; } search = { NULL, NULL, 0 };
	char* path = muse_string_dup(name, MUSE_MEM_MISC);
	const char* slash = strrchr(path, '/');
	search.path = path; search.last = slash ? slash + 1 : path;
	if (*search.last) muse_object_each(MUSE_CLASS_GameObject, [](MuseObject* o, void* user) -> bool
	{
		Search* s = (Search*)user;
		const MuseGameObject* go = (MuseGameObject*)o;
		if (!go->active_in_hierarchy || !alive(go) || strcmp(go->name ? go->name : "", s->last) != 0 || !path_matches(go, s->path)) return true;
		s->found = go->id;
		return false;
	}, &search);
	muse_free(path);
	return muse_managed_id(search.found);
}

Il2CppObject* muse_GameObject_Internal_AddComponentWithType(Il2CppObject* self, Il2CppReflectionType* componentType)
{
	MuseGameObject* go = self_game_object(self);
	Il2CppClass* klass = muse_class_of(componentType);
	if (klass == NULL) muse_throw_argument("componentType");
	return muse_managed(muse_component_add(go, klass));
}

void muse_GameObject_GetComponentFastPath(Il2CppObject* self, Il2CppReflectionType* type, intptr_t oneFurtherThanResultValue) { get_fast(self_game_object(self), type, oneFurtherThanResultValue); }
void muse_GameObject_TryGetComponentFastPath(Il2CppObject* self, Il2CppReflectionType* type, intptr_t oneFurtherThanResultValue) { get_fast(self_game_object(self), type, oneFurtherThanResultValue); }
Il2CppObject* muse_GameObject_GetComponent(Il2CppObject* self, Il2CppReflectionType* type) { return get_managed(self_game_object(self), type); }

Il2CppObject* muse_GameObject_TryGetComponentInternal(Il2CppObject* self, Il2CppReflectionType* type) { return get_managed(self_game_object(self), type); }

Il2CppObject* muse_GameObject_GetComponentByName(Il2CppObject* self, Il2CppString* type)
{
	const MuseGameObject* go = self_game_object(self);
	char name[128];
	muse_string_utf8(type, name, sizeof(name));
	for (uint32_t i = 0; i < go->components.count; i++)
		for (Il2CppClass* k = native_class(go->components[i]); k != NULL; k = il2cpp_class_get_parent(k)) if (strcmp(il2cpp_class_get_name(k), name) == 0) return muse_managed(go->components[i]);
	return NULL;
}

Il2CppArray* muse_GameObject_GetComponentsInternal(Il2CppObject* self, Il2CppReflectionType* type, bool useSearchTypeAsArrayReturnType, bool recursive, bool includeInactive, bool reverse, Il2CppObject* resultList)
{
	MuseGameObject* go = self_game_object(self);
	Il2CppClass* klass = muse_class_of(type);
	if (klass == NULL) muse_throw_argument("type");
	IdList found;
	muse_component_list(go, klass, (recursive ? reverse ? MUSE_SEARCH_PARENTS : MUSE_SEARCH_CHILDREN : 0) | (includeInactive ? MUSE_SEARCH_INACTIVE : 0), &found);
	if (resultList == NULL) return muse_managed_array(useSearchTypeAsArrayReturnType ? klass : muse_type_class(&component_type), found.data, found.count);
	fill_list(resultList, found.data, found.count);
	return NULL;
}

Il2CppObject* muse_GameObject_GetComponentInChildren(Il2CppObject* self, Il2CppReflectionType* type, bool includeInactive)
{
	IdList found;
	muse_component_list(self_game_object(self), muse_class_of(type), MUSE_SEARCH_CHILDREN | (includeInactive ? MUSE_SEARCH_INACTIVE : 0), &found);
	return found.count ? muse_managed_id(found[0]) : NULL;
}
Il2CppObject* muse_GameObject_GetComponentInParent(Il2CppObject* self, Il2CppReflectionType* type)
{
	IdList found;
	muse_component_list(self_game_object(self), muse_class_of(type), MUSE_SEARCH_PARENTS, &found);
	return found.count ? muse_managed_id(found[0]) : NULL;
}

void muse_GameObject_SendMessage(Il2CppObject* self, Il2CppString* methodName, Il2CppObject* value, int32_t options) { send(self_game_object(self), methodName, value, 0, options); }
void muse_GameObject_BroadcastMessage(Il2CppObject* self, Il2CppString* methodName, Il2CppObject* parameter, int32_t options) { send(self_game_object(self), methodName, parameter, 2, options); }

// ---- UnityEngine.Component
Il2CppObject* muse_Component_get_gameObject(Il2CppObject* self) { return muse_managed(self_component(self)->game_object); }
Il2CppObject* muse_Component_get_transform(Il2CppObject* self) { return muse_managed(of(self)->transform); }
void muse_Component_GetComponentFastPath(Il2CppObject* self, Il2CppReflectionType* type, intptr_t oneFurtherThanResultValue) { get_fast(of(self), type, oneFurtherThanResultValue); }
void muse_Component_GetComponentsForListInternal(Il2CppObject* self, Il2CppReflectionType* searchType, Il2CppObject* resultList)
{
	IdList found;
	muse_component_list(of(self), muse_class_of(searchType), 0, &found);
	fill_list(resultList, found.data, found.count);
}
void muse_Component_SendMessage(Il2CppObject* self, Il2CppString* methodName, Il2CppObject* value, int32_t options) { send(of(self), methodName, value, 0, options); }
void muse_Component_BroadcastMessage(Il2CppObject* self, Il2CppString* methodName, Il2CppObject* parameter, int32_t options) { send(of(self), methodName, parameter, 2, options); }

// ---- UnityEngine.Behaviour y MonoBehaviour
bool muse_Behaviour_get_enabled(Il2CppObject* self) { return ((MuseBehaviour*)own::self(self, MUSE_CLASS_Behaviour))->enabled; }
void muse_Behaviour_set_enabled(Il2CppObject* self, bool value) { muse_behaviour_set_enabled((MuseBehaviour*)own::self(self, MUSE_CLASS_Behaviour), value); }
bool muse_Behaviour_get_isActiveAndEnabled(Il2CppObject* self)
{
	const MuseBehaviour* b = (MuseBehaviour*)own::self(self, MUSE_CLASS_Behaviour);
	return muse_behaviour_active(b) && (!is_script(b) || b->running);      // falso dentro de Awake y desde OnDisable
}
bool muse_MonoBehaviour_IsObjectMonoBehaviour(Il2CppObject* obj)
{
	const MuseObject* o = muse_native(obj);
	return o != NULL && is_script(o) && ((MuseMonoBehaviour*)o)->script != NULL && ((Script*)((MuseMonoBehaviour*)o)->script)->is_component;
}
Il2CppString* muse_MonoBehaviour_GetScriptClassName(Il2CppObject* self) { return muse_string_new(il2cpp_class_get_name(self_script(self)->script->klass)); }
// Sin OnGUI el valor no cambia nada; se conserva en las marcas para que lo leído sea lo escrito.
enum { NO_GUI_LAYOUT = 0x8000 };
bool muse_MonoBehaviour_get_useGUILayout(Il2CppObject* self) { return !(self_script(self)->flags & NO_GUI_LAYOUT); }
void muse_MonoBehaviour_set_useGUILayout(Il2CppObject* self, bool value)
{
	MuseMonoBehaviour* b = self_script(self);
	b->flags = value ? b->flags & ~(uint32_t)NO_GUI_LAYOUT : b->flags | NO_GUI_LAYOUT;
}
