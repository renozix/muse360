// Los dos gestores de sucesos del juego viven toda la partida, y muchos paneles se apuntan a ellos y no se borran al destruirse. Cada
// canción dejaba así una lista de canciones, una tienda y una batalla enteras: unos 3 MB que no volvían. Al soltar una escena se quitan
// los oyentes cuyo objeto ya no existe; con ellos vivos, el suceso correría además sobre un panel destruido.
#include "musedash.h"
#include "muse_script.h"
#include "muse_scene.h"
#include <stdlib.h>

namespace
{
// Lo que guarda Dictionary con claves de una palabra: cuántas ha llegado a usar y la tabla.
struct Entry { int32_t hash, next; void* key; Il2CppObject* value; };

Il2CppObject* object_in(Il2CppObject* self, FieldInfo* field)
{
	Il2CppObject* value = NULL;
	il2cpp_field_get_value(self, field, &value);
	return value;
}
bool derived(Il2CppClass* k, Il2CppClass* base) { return base != NULL && il2cpp_class_is_subclass_of(k, base, false); }

// Un objeto de Unity destruido, o una función anónima que solo servía a uno.
bool gone(Il2CppObject* target)
{
	static Il2CppClass* base;
	if (base == NULL) base = muse_script_find("UnityEngine.CoreModule", "UnityEngine", "Object");
	if (target == NULL) return false;
	Il2CppClass* k = il2cpp_object_get_class(target);
	if (derived(k, base)) return muse_native(target) == NULL;
	if (strstr(il2cpp_class_get_name(k), "DisplayClass") == NULL) return false;
	FieldInfo* owner = il2cpp_class_get_field_from_name(k, "<>4__this");
	if (owner == NULL || il2cpp_class_is_valuetype(il2cpp_class_from_type(il2cpp_field_get_type(owner)))) return false;
	Il2CppObject* self = object_in(target, owner);
	return self != NULL && derived(il2cpp_object_get_class(self), base) && muse_native(self) == NULL;
}

// La misma lista de llamadas sin los oyentes que ya no existen; NULL si no queda ninguno.
Il2CppObject* without_gone(Il2CppObject* call, uint32_t* removed)
{
	static const MethodInfo* remove;
	if (remove == NULL)
	{
		Il2CppClass* k = muse_script_find("mscorlib", "System", "Delegate");
		remove = k != NULL ? il2cpp_class_get_method_from_name(k, "Remove", 2) : NULL;
		if (remove == NULL) { muse_warn_once("oyentes: no se encuentra Delegate.Remove", NULL); return call; }
	}
	Il2CppArray* all = ((Il2CppMulticastDelegate*)call)->delegates;
	const uint32_t count = all != NULL ? (uint32_t)il2cpp_array_length(all) : 1;
	Il2CppObject* left = call;
	for (uint32_t i = 0; i < count && left != NULL; i++)
	{
		Il2CppObject* one = all != NULL ? muse_items<Il2CppObject*>(all)[i] : call;
		if (one == NULL || !gone(((Il2CppDelegate*)one)->target)) continue;
		void* a[] = { left, one };
		Il2CppException* thrown = NULL;
		Il2CppObject* next = il2cpp_runtime_invoke(remove, NULL, a, &thrown);
		if (thrown != NULL) return left;
		if (next != left) ++*removed;
		left = next;
	}
	return left;
}

void clean_trigger(Il2CppObject* trigger, uint32_t* removed)
{
	static Il2CppClass* call;
	if (call == NULL) call = muse_script_find("mscorlib", "System", "MulticastDelegate");
	for (Il2CppClass* k = il2cpp_object_get_class(trigger); k != NULL; k = il2cpp_class_get_parent(k))
	{
		void* at = NULL;
		while (FieldInfo* f = il2cpp_class_get_fields(k, &at))
		{
			if ((il2cpp_field_get_flags(f) & 0x10) != 0 || !derived(il2cpp_class_from_type(il2cpp_field_get_type(f)), call)) continue;      // 0x10: estático
			Il2CppObject* now = object_in(trigger, f);
			if (now == NULL) continue;
			Il2CppObject* left = without_gone(now, removed);
			if (left != now) il2cpp_field_set_value(trigger, f, left);
		}
	}
}

Il2CppObject* instance_of(Il2CppClass* k)
{
	const MethodInfo* get = k != NULL ? il2cpp_class_get_method_from_name(k, "get_instance", 0) : NULL;
	Il2CppException* thrown = NULL;
	Il2CppObject* self = get != NULL ? il2cpp_runtime_invoke(get, NULL, NULL, &thrown) : NULL;
	return thrown == NULL ? self : NULL;
}

// La tabla de un diccionario de claves de una palabra y cuántas entradas ha llegado a usar; NULL si está vacía o no tiene esa forma.
Entry* entries_of(Il2CppObject* table, const char* name, int32_t* count)
{
	Il2CppClass* d = il2cpp_object_get_class(table);
	FieldInfo* list = il2cpp_class_get_field_from_name(d, "_entries");
	FieldInfo* used = il2cpp_class_get_field_from_name(d, "_count");
	if (list == NULL) list = il2cpp_class_get_field_from_name(d, "entries");
	if (used == NULL) used = il2cpp_class_get_field_from_name(d, "count");
	Il2CppArray* items = list != NULL ? (Il2CppArray*)object_in(table, list) : NULL;
	*count = 0;
	if (items == NULL || used == NULL) return NULL;
	if (il2cpp_array_element_size(il2cpp_object_get_class((Il2CppObject*)items)) != sizeof(Entry)) { muse_warn_once("oyentes: la tabla no tiene la forma esperada", name); return NULL; }
	il2cpp_field_get_value(table, used, count);
	if ((uint32_t)*count > il2cpp_array_length(items)) *count = (int32_t)il2cpp_array_length(items);
	return muse_items<Entry>(items);
}

// El gestor de recursos apunta por su nombre lo primero que se carga, y no borra lo que ya se soltó: cada partitura se quedaba entera.
void forget_resources(uint32_t* removed)
{
	Il2CppClass* k = muse_script_find("PeroTools2.Resources", "PeroTools2.Resources", "ResourcesManager");
	Il2CppObject* manager = instance_of(k);
	FieldInfo* f = manager != NULL ? il2cpp_class_get_field_from_name(k, "m_LoadedAssetHandles") : NULL;
	Il2CppObject* table = f != NULL ? object_in(manager, f) : NULL;
	if (table == NULL) { if (f == NULL) muse_warn_once("oyentes: no se encuentra el gestor de recursos", NULL); return; }
	const MethodInfo* drop = il2cpp_class_get_method_from_name(il2cpp_object_get_class(table), "Remove", 1);
	int32_t n = 0;
	// Quitar una entrada no mueve las demás.
	const Entry* e = entries_of(table, "m_LoadedAssetHandles", &n);
	for (int32_t i = 0; drop != NULL && i < n; i++)
	{
		if (e[i].hash < 0 || !gone(e[i].value)) continue;
		void* a[] = { e[i].key };
		Il2CppException* thrown = NULL;
		il2cpp_runtime_invoke(drop, table, a, &thrown);
		if (thrown == NULL) ++*removed;
	}
}

void clean_manager(const char* space, const char* const* tables, int count, uint32_t* removed)
{
	Il2CppClass* k = muse_script_find("Assembly-CSharp", space, "EventManager");
	if (k == NULL) k = muse_script_find("PeroTools2", space, "EventManager");
	Il2CppObject* manager = instance_of(k);
	if (manager == NULL) { muse_warn_once("oyentes: no se encuentra el gestor de sucesos", space); return; }
	for (int t = 0; t < count; t++)
	{
		FieldInfo* f = il2cpp_class_get_field_from_name(k, tables[t]);
		Il2CppObject* table = f != NULL ? object_in(manager, f) : NULL;
		if (table == NULL) { if (f == NULL) muse_warn_once("oyentes: falta la tabla", tables[t]); continue; }
		int32_t n = 0;
		const Entry* e = entries_of(table, tables[t], &n);
		for (int32_t i = 0; i < n; i++) if (e[i].hash >= 0 && e[i].value != NULL) clean_trigger(e[i].value, removed);
	}
}
}

void listeners_clean()
{
	static const char* const old_tables[] = { "m_EventTriggers" };
	static const char* const new_tables[] = { "m_EventTriggers", "m_NoArgEventTriggers" };
	const int64_t begin = muse_time_us();
	uint32_t removed = 0, forgotten = 0;
	clean_manager("Assets.Scripts.PeroTools.Managers", old_tables, 1, &removed);
	clean_manager("PeroTools2.Events", new_tables, 2, &removed);
	forget_resources(&forgotten);
	MUSE_LOG("oyentes: quitados %u de objetos destruidos y %u recursos soltados, %u us", (unsigned)removed, (unsigned)forgotten, (unsigned)(muse_time_us() - begin));
}
