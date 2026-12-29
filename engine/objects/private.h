// Interno del paquete objetos: listas y tablas propias y lo que sus archivos se llaman entre sí.
#pragma once
#include "muse_player.h"
#include "muse_serial.h"
#include "muse_icalls.gen.h"
#include "il2cpp-class-internals.h"
#include <algorithm>

namespace own
{
// Lista local: se libera también si una excepción gestionada cruza la función.
template<class T> struct List : MuseArray<T>
{
	List() { this->data = NULL; this->count = this->capacity = 0; }
	~List() { this->clear(); }
	void add(const T& value) { this->push(value, MUSE_MEM_MISC); }
private:
	List(const List&);
	List& operator=(const List&);
};

// Lista de objetos para lo que dura una llamada. Aprovecha el hueco de otra ya terminada: pedir memoria costaba más que buscar.
struct IdList : MuseArray<MuseId>
{
	IdList();
	~IdList();
	void add(MuseId id) { push(id, MUSE_MEM_MISC); }
private:
	IdList(const IdList&);
	IdList& operator=(const IdList&);
};

// Tabla de dispersión con sondeo lineal; clave entera o puntero, nunca 0. Vale como variable estática sin constructor.
template<class K, class V> struct Table
{
	struct Slot { K key; V value; };
	Slot* slots;
	uint32_t size, count;

	static uint32_t bits(int32_t k) { return (uint32_t)k; }
	static uint32_t bits(uint32_t k) { return k; }
	static uint32_t bits(uint64_t k) { return (uint32_t)(k ^ k >> 32); }
	static uint32_t bits(const void* k) { return (uint32_t)(uintptr_t)k >> 2; }
	uint32_t home(K key) const { const uint32_t h = bits(key) * 2654435769u; return (h ^ h >> 15) & (size - 1); }
	V* find(K key) const
	{
		if (count == 0) return NULL;
		for (uint32_t i = home(key); slots[i].key != 0; i = (i + 1) & (size - 1)) if (slots[i].key == key) return &slots[i].value;
		return NULL;
	}
	V& put(K key)
	{
		if ((count + 1) * 4 > size * 3) grow();
		uint32_t i = home(key);
		for (; slots[i].key != 0; i = (i + 1) & (size - 1)) if (slots[i].key == key) return slots[i].value;
		slots[i].key = key;
		count++;
		return slots[i].value;
	}
	void erase(K key)
	{
		if (count == 0) return;
		uint32_t i = home(key);
		for (; slots[i].key != key; i = (i + 1) & (size - 1)) if (slots[i].key == 0) return;
		// Se cierra el hueco retrocediendo a los que quedarían fuera de alcance.
		for (uint32_t j = i;;)
		{
			j = (j + 1) & (size - 1);
			if (slots[j].key == 0) break;
			if (((j - home(slots[j].key)) & (size - 1)) >= ((j - i) & (size - 1))) { slots[i] = slots[j]; i = j; }
		}
		memset((void*)&slots[i], 0, sizeof(Slot));
		count--;
	}
	void grow()
	{
		Slot* old = slots;
		const uint32_t n = size;
		size = n ? n * 2 : 64;
		slots = (Slot*)muse_alloc(size * sizeof(Slot), MUSE_MEM_MISC);
		for (uint32_t i = 0; i < n; i++)
			if (old[i].key != 0)
			{
				uint32_t k = home(old[i].key);
				while (slots[k].key != 0) k = (k + 1) & (size - 1);
				slots[k] = old[i];
			}
		muse_free(old);
	}
};

// Fuera de línea: quien mete en la lista una marca de su pila la saca antes de volver, y el compilador no lo ve.
__attribute__((noinline)) inline void insert_before(MuseLink* at, MuseLink* link) { link->next = at; link->previous = at->previous; at->previous->next = link; at->previous = link; }
inline void unlink(MuseLink* link)
{
	if (link->next == NULL) return;
	link->previous->next = link->next; link->next->previous = link->previous;
	link->next = link->previous = NULL;
}

// ---- object.cpp
extern const MuseTypeInfo object_type, component_type, behaviour_type, game_object_type, transform_type, rect_type;
const MuseTypeInfo* functions(const MuseObject* object);                 // con lo heredado ya puesto
void release(MuseObject* object);                                        // sin mensajes
inline bool alive(const MuseObject* o) { return o != NULL && (o->flags & (MUSE_OBJECT_PUBLISHED | MUSE_OBJECT_DESTROYING)) == MUSE_OBJECT_PUBLISHED; }
inline bool is_component(const MuseObject* o) { return muse_type_is(o->type, MUSE_CLASS_Component); }
inline bool is_script(const MuseObject* o) { return o->type->class_id == MUSE_CLASS_MonoBehaviour; }
inline bool is_transform(const MuseObject* o) { return o->type->class_id == MUSE_CLASS_Transform || o->type->class_id == MUSE_CLASS_RectTransform; }
MuseObject* find_as(MuseId id, int32_t class_id);
inline MuseGameObject* find_game_object(MuseId id) { return (MuseGameObject*)find_as(id, MUSE_CLASS_GameObject); }
inline MuseMonoBehaviour* find_script(MuseId id) { return (MuseMonoBehaviour*)find_as(id, MUSE_CLASS_MonoBehaviour); }

// ---- managed.cpp
MuseObject* self(Il2CppObject* managed, int32_t class_id);               // NullReferenceException si es nulo o se destruyó
inline MuseGameObject* self_game_object(Il2CppObject* m) { return (MuseGameObject*)self(m, MUSE_CLASS_GameObject); }
inline MuseComponent* self_component(Il2CppObject* m) { return (MuseComponent*)self(m, MUSE_CLASS_Component); }
inline MuseTransform* self_transform(Il2CppObject* m) { return (MuseTransform*)self(m, MUSE_CLASS_Transform); }
inline MuseMonoBehaviour* self_script(Il2CppObject* m) { return (MuseMonoBehaviour*)self(m, MUSE_CLASS_MonoBehaviour); }
Il2CppClass* native_class(const MuseObject* object);                     // clase gestionada que le toca, NULL si falta
void fill_list(Il2CppObject* list, const MuseId* ids, uint32_t count);   // List<T>: la vacía y la llena
bool is_a(Il2CppClass* klass, const MuseObject* object);
void each_loose_root(void (*visit)(Il2CppObject* object, void* user), void* user);   // raíces que no son de un objeto del motor

// ---- script.cpp
struct Script : MuseScript { bool is_component; Il2CppClass* exclusive; const MethodInfo* constructor; };           // exclusive: clase con DisallowMultipleComponent
Il2CppClass** needed_by(Il2CppClass* klass, uint32_t* count);           // [RequireComponent], también de las clases del motor
const MethodInfo* find_method(Il2CppClass* klass, const char* name, int args, bool is_static);
bool invoke(const MethodInfo* method, Il2CppObject* self, Il2CppObject* value, const char* where, Il2CppObject** coroutine);
bool usable(const MuseMonoBehaviour* script);                            // GameObject activo, o ScriptableObject
void wake(MuseId script);                                                // Awake si falta y OnEnable si toca
void enable(MuseMonoBehaviour* script);
void disable(MuseMonoBehaviour* script);
void farewell(MuseId script);                                            // OnDestroy

// ---- coroutine.cpp
void script_stop(MuseMonoBehaviour* script);                             // corta corrutinas
void script_forget(MuseMonoBehaviour* script);                           // y además Invoke: se destruye

// ---- game_object.cpp
MuseGameObject* game_object_bare(const char* name);                      // sin Transform ni publicar
void component_attach(MuseGameObject* object, MuseComponent* component);
void component_detach(MuseComponent* component);
void collect(MuseGameObject* object, bool only_active, MuseArray<MuseId>* list);     // la rama, padres antes que hijos
void activate_branch(MuseGameObject* object);                            // su padre ya está activo
void deactivate(const MuseId* game_objects, uint32_t count);
void component_stop(MuseComponent* component);
bool component_needed(MuseComponent* component);                         // otro del mismo objeto lo exige

// ---- transform.cpp
MuseArray<MuseTransform*>* siblings(MuseTransform* transform);           // la lista en la que está; NULL en un prefab suelto
void rects_changed(MuseTransform* branch);                                // tras cambiar de padre: vuelve a resolver y avisa
void adopt(MuseTransform* parent, MuseTransform* child);                 // sin avisos ni cambio de pose
void orphan(MuseTransform* transform);
void place(MuseTransform* transform, MuseTransform* parent, bool world_stays);         // cambio de padre sin mensajes
void children_changed(MuseTransform* parent);

// ---- rect.cpp
void rect_init(MuseTransform* branch);                                   // calcula la rama entera sin avisar
void rect_update(MuseRectTransform* transform);
void rect_from_position(MuseRectTransform* transform);                   // position manda: rehace anchored
inline MuseRectTransform* as_rect(MuseTransform* t) { return t != NULL && t->type->class_id == MUSE_CLASS_RectTransform ? (MuseRectTransform*)t : NULL; }

// ---- scene.cpp
void set_scene(MuseTransform* branch, int32_t scene);
}
