// Unión con los objetos gestionados: tabla de raíces, creación, listas y las llamadas de UnityEngine.Object.
#include "private.h"
#include "gc/GarbageCollector.h"

using namespace own;

// ---- Raíces. Trozos fijos de memoria que el recolector recorre y nunca recoge; los índices libres se apilan aparte.
namespace
{
enum { CHUNK_BITS = 12, CHUNK = 1 << CHUNK_BITS, MAX_CHUNKS = 256 };
Il2CppObject** chunks[MAX_CHUNKS];
uint32_t next_root = 1;                // el 0 es nulo
MuseArray<uint32_t> free_roots;

inline Il2CppObject** root_slot(uint32_t root) { return &chunks[root >> CHUNK_BITS][root & (CHUNK - 1)]; }
}

uint32_t muse_root_new(Il2CppObject* object)
{
	if (object == NULL) return 0;
	uint32_t root;
	if (free_roots.count != 0) root = free_roots[--free_roots.count];
	else
	{
		root = next_root++;
		if (root >> CHUNK_BITS >= MAX_CHUNKS) muse_fatal("tabla de raices llena");
		Il2CppObject**& chunk = chunks[root >> CHUNK_BITS];
		if (chunk == NULL)
		{
			chunk = (Il2CppObject**)il2cpp::gc::GarbageCollector::AllocateFixed(CHUNK * sizeof(void*), NULL);
			if (chunk == NULL) muse_fatal("sin memoria para la tabla de raices");
		}
	}
	muse_root_set(root, object);
	return root;
}

Il2CppObject* muse_root_get(uint32_t root) { return root ? *root_slot(root) : NULL; }
void muse_root_set(uint32_t root, Il2CppObject* object) { if (root) il2cpp_gc_wbarrier_set_field(NULL, (void**)root_slot(root), object); }
void muse_root_free(uint32_t root)
{
	if (root == 0) return;
	*root_slot(root) = NULL;           // borrar no necesita barrera
	free_roots.push(root, MUSE_MEM_MISC);
}
uint32_t muse_root_count() { return next_root - 1 - free_roots.count; }

void own::each_loose_root(void (*visit)(Il2CppObject* object, void* user), void* user)
{
	Il2CppClass* base = muse_type_class(muse_type_by_id(MUSE_CLASS_Object));
	for (uint32_t i = 1; i < next_root; i++)
	{
		Il2CppObject* o = *root_slot(i);
		if (o != NULL && !il2cpp_class_is_subclass_of(il2cpp_object_get_class(o), base, false)) visit(o, user);
	}
}

// ---- Objetos
Il2CppClass* own::native_class(const MuseObject* object)
{
	if (is_script(object)) { MuseScript* s = ((const MuseMonoBehaviour*)object)->script; return s ? s->klass : NULL; }
	for (const MuseTypeInfo* t = object->type; t != NULL; t = t->base) if (Il2CppClass* k = muse_type_class(t)) return k;
	return NULL;
}

bool own::is_a(Il2CppClass* klass, const MuseObject* object)
{
	// La interfaz pregunta lo mismo por cada antepasado de cada elemento. La respuesta para dos clases no cambia nunca.
	struct Known { const Il2CppClass *wanted, *own; bool yes; };
	static Known known[1024];
	Il2CppClass* own_class = native_class(object);
	if (own_class == NULL || own_class == klass) return own_class != NULL;
	if (!muse_is_main_thread()) return il2cpp_class_is_assignable_from(klass, own_class);
	Known& k = known[((((uint32_t)(uintptr_t)klass >> 3) * 31 + ((uint32_t)(uintptr_t)own_class >> 3)) * 2654435769u) >> 22];
	if (k.wanted == klass && k.own == own_class) return k.yes;
	const bool yes = il2cpp_class_is_assignable_from(klass, own_class);
	k.wanted = klass; k.own = own_class; k.yes = yes;
	return yes;
}

Il2CppObject* muse_managed(MuseObject* object)
{
	if (object == NULL || !(object->flags & MUSE_OBJECT_PUBLISHED)) return NULL;
	if (object->root != 0) return muse_root_get(object->root);
	// También si se está destruyendo: OnDisable y OnDestroy pueden ser los primeros en pedir su GameObject.
	Il2CppClass* klass = native_class(object);
	if (klass == NULL) { muse_warn_once("objeto sin clase gestionada", object->type->name); return NULL; }
	Il2CppObject* managed = il2cpp_object_new(klass);
	muse_managed_bind(object, managed);
	if (is_script(object))
	{
		// Ya buscado: il2cpp_runtime_object_init compara nombres de métodos en cada objeto. Se llama por la misma vía.
		const MethodInfo* m = ((Script*)((MuseMonoBehaviour*)object)->script)->constructor;
		muse_guard("constructor", [&] { if (m != NULL) il2cpp_runtime_invoke(m, managed, NULL, NULL); else il2cpp_runtime_object_init(managed); });
	}
	return managed;
}

Il2CppObject* muse_managed_id(MuseId id) { return id ? muse_managed(muse_object_find(id)) : NULL; }

void muse_managed_bind(MuseObject* object, Il2CppObject* managed)
{
	muse_set<muse_fields::Object_m_CachedPtr>(managed, (intptr_t)object);
	if (object->root != 0) muse_root_set(object->root, managed); else object->root = muse_root_new(managed);
}

MuseObject* own::self(Il2CppObject* managed, int32_t class_id)
{
	MuseObject* o = muse_self<MuseObject>(managed);
	if (!muse_type_is(o->type, class_id)) muse_throw_argument(NULL);
	return o;
}

Il2CppArray* muse_managed_array(Il2CppClass* element, const MuseId* ids, uint32_t count)
{
	Il2CppArray* a = il2cpp_array_new(element, count);
	for (uint32_t i = 0; i < count; i++) il2cpp_gc_wbarrier_set_field((Il2CppObject*)a, (void**)&muse_items<Il2CppObject*>(a)[i], muse_managed_id(ids[i]));
	return a;
}

void own::fill_list(Il2CppObject* list, const MuseId* ids, uint32_t count)
{
	Il2CppArray* items = muse_get<muse_fields::List_1__items>(list);
	const uint32_t before = (uint32_t)muse_get<muse_fields::List_1__size>(list);
	if (il2cpp_array_length(items) < count)
	{
		items = il2cpp_array_new_specific(il2cpp_object_get_class((Il2CppObject*)items), count);
		muse_set_ref<muse_fields::List_1__items>(list, items);
	}
	Il2CppObject** to = muse_items<Il2CppObject*>(items);
	for (uint32_t i = 0; i < count; i++) il2cpp_gc_wbarrier_set_field((Il2CppObject*)items, (void**)&to[i], muse_managed_id(ids[i]));
	for (uint32_t i = count; i < before && i < il2cpp_array_length(items); i++) to[i] = NULL;
	muse_set<muse_fields::List_1__size>(list, (int32_t)count);
	muse_ref<muse_fields::List_1__version>(list)++;
}

// ---- UnityEngine.Object
int32_t muse_Object_GetOffsetOfInstanceIDInCPlusPlusObject() { return offsetof(MuseObject, id); }
Il2CppString* muse_Object_GetName(Il2CppObject* obj) { return muse_string_new(muse_object_name(muse_self<MuseObject>(obj))); }

void muse_Object_SetName(Il2CppObject* obj, Il2CppString* name)
{
	MuseObject* o = muse_self<MuseObject>(obj);
	char* text = muse_string_dup(name, MUSE_MEM_OBJECT);
	muse_object_set_name(o, text);
	muse_free(text);
}

Il2CppString* muse_Object_ToString(Il2CppObject* obj)
{
	MuseObject* o = muse_argument<MuseObject>(obj);
	if (o == NULL) return muse_string_new("null");
	Il2CppClass* k = il2cpp_object_get_class(obj);
	const char *space = il2cpp_class_get_namespace(k), *type = il2cpp_class_get_name(k), *name = muse_object_name(o);
	const size_t n = strlen(space) + strlen(type) + strlen(name) + 5;
	List<char> text;
	text.resize((uint32_t)n, MUSE_MEM_MISC);
	strcpy(text.data, name); strcat(text.data, " (");
	if (*space) { strcat(text.data, space); strcat(text.data, "."); }
	strcat(text.data, type); strcat(text.data, ")");
	return muse_string_new(text.data);
}

int32_t muse_Object_get_hideFlags(Il2CppObject* self) { return (int32_t)(muse_self<MuseObject>(self)->flags & MUSE_OBJECT_HIDE_MASK); }
void muse_Object_set_hideFlags(Il2CppObject* self, int32_t value)
{
	MuseObject* o = muse_self<MuseObject>(self);
	o->flags = (o->flags & ~(uint32_t)MUSE_OBJECT_HIDE_MASK) | ((uint32_t)value & MUSE_OBJECT_HIDE_MASK);
}

void muse_Object_Destroy(Il2CppObject* obj, float t) { if (MuseObject* o = muse_argument<MuseObject>(obj)) muse_object_destroy(o, t); }
void muse_Object_DestroyImmediate(Il2CppObject* obj, bool allowDestroyingAssets) { muse_object_destroy_now(muse_argument<MuseObject>(obj), allowDestroyingAssets); }
Il2CppObject* muse_Object_FindObjectFromInstanceID(int32_t instanceID) { return muse_managed_id(instanceID); }

Il2CppArray* muse_Object_FindObjectsOfType(Il2CppReflectionType* type)
{
	Il2CppClass* klass = muse_class_of(type);
	if (klass == NULL) muse_throw_argument("type");
	const MuseTypeInfo* native = muse_type_by_class(klass);
	struct Search { Il2CppClass* klass; List<MuseId> found; } search;
	search.klass = klass;
	// Ni assets, ni prefabs, ni nada que cuelgue de un objeto inactivo.
	muse_object_each(native ? native->class_id : (int32_t)MUSE_CLASS_Component, [](MuseObject* o, void* user) -> bool
	{
		Search* s = (Search*)user;
		if (!alive(o) || (o->flags & MUSE_OBJECT_PERSISTENT)) return true;
		const MuseGameObject* go = o->type->class_id == MUSE_CLASS_GameObject ? (MuseGameObject*)o : is_component(o) ? ((MuseComponent*)o)->game_object : NULL;
		if (go != NULL && !go->active_in_hierarchy) return true;
		if (is_a(s->klass, o)) s->found.add(o->id);
		return true;
	}, &search);
	return muse_managed_array(klass, search.found.data, search.found.count);
}

// ---- ScriptableObject
static MuseMonoBehaviour* scriptable(Il2CppClass* klass)
{
	MuseMonoBehaviour* s = muse_behaviour_new(muse_script_of(klass), 0);
	if (s != NULL) muse_object_publish(s);
	return s;
}

// La llama el constructor de C#. Si el objeto lo está creando el motor, el puntero ya está puesto y no hay nada que hacer.
void muse_ScriptableObject_CreateScriptableObject(Il2CppObject* self_)
{
	if (self_ == NULL || muse_native(self_) != NULL) return;
	if (muse_is_main_thread())
	{
		if (MuseMonoBehaviour* s = scriptable(il2cpp_object_get_class(self_))) muse_managed_bind(s, self_);
		return;
	}
	// Las tablas del motor son del hilo principal: hasta el fotograma siguiente queda como nulo falso.
	muse_defer([](void* argument)
	{
		const uint32_t handle = (uint32_t)(uintptr_t)argument;
		Il2CppObject* o = il2cpp_gchandle_get_target(handle);
		il2cpp_gchandle_free(handle);
		muse_ScriptableObject_CreateScriptableObject(o);
	}, (void*)(uintptr_t)il2cpp_gchandle_new(self_, false));
}

Il2CppObject* muse_ScriptableObject_CreateScriptableObjectInstanceFromType(Il2CppReflectionType* type, bool applyDefaultsAndReset)
{
	Il2CppClass* klass = muse_class_of(type);
	if (klass == NULL || il2cpp_class_is_abstract(klass) || muse_type_by_class(klass) != muse_type_by_id(MUSE_CLASS_MonoBehaviour)) return NULL;
	MuseScript* script = muse_script_of(klass);
	if (script == NULL || ((Script*)script)->is_component) { muse_warn_once("CreateInstance de una clase que no es ScriptableObject", NULL); return NULL; }
	MuseMonoBehaviour* s = scriptable(klass);
	if (s == NULL) return NULL;
	const MuseId id = s->id;
	Il2CppObject* managed = muse_managed(s);
	wake(id);
	return managed;
}
