// Objetos del motor: identidad, tipo, unión con el objeto gestionado y destrucción. Dueño: objetos.
#pragma once
#include "muse_base.h"
#include "muse_native_keys.gen.h"

struct MuseObject;
struct MuseReader;       // muse_serial.h
struct MuseRemap;        // muse_serial.h
struct MuseVisitor;

enum MuseTypeFlags
{
	MUSE_TYPE_ABSTRACT = 1,        // no se crea (Component, Renderer, Texture...)
	MUSE_TYPE_COMPONENT = 2,       // cuelga de un GameObject
	MUSE_TYPE_ASSET = 4,           // vive en un archivo; lo suelta la limpieza de recursos
	MUSE_TYPE_SETTINGS = 8,        // uno por programa o por escena; no se ve desde C#
	MUSE_TYPE_SINGLE = 16,         // como mucho uno por GameObject
	MUSE_TYPE_ENABLED = 32         // deriva de Behaviour o de Renderer: tiene m_Enabled
};

// Por qué se llama a awake.
enum MuseAwakeReason { MUSE_AWAKE_LOAD, MUSE_AWAKE_CREATE, MUSE_AWAKE_CLONE };

// Clase nativa. Tabla fija que registra el dueño de la clase. Las funciones que falten (NULL) se heredan de base.
struct MuseTypeInfo
{
	int32_t class_id;
	const char* name;
	const MuseTypeInfo* base;
	uint32_t size;                 // sizeof de la estructura; la memoria llega a cero
	uint32_t flags;
	const char *image, *space;     // dónde está la clase gestionada del mismo nombre
	uint64_t schema;               // clave que tienen que traer los datos; otra es error de carga. 0: no sale en los datos
	// Hilo de carga o principal: no tocan il2cpp ni otros objetos.
	void (*construct)(MuseObject* object);                               // valores de un componente recién añadido
	bool (*read)(MuseObject* object, MuseReader* reader);                // los campos, en el orden del esquema
	// Solo hilo principal.
	void (*awake)(MuseObject* object, int reason);                       // ya publicado, con las referencias resolubles
	void (*clone)(MuseObject* to, const MuseObject* from, const MuseRemap* remap);
	void (*activate)(MuseObject* object, bool active);                   // entra o sale de "activo y habilitado"
	void (*visit)(MuseObject* object, MuseVisitor* visitor);             // referencias nativas, para la limpieza
	void (*destruct)(MuseObject* object);                                // suelta lo suyo; no llama a código gestionado
};

// Marcas de MuseObject. Los 8 bits bajos son HideFlags.
enum MuseObjectFlags
{
	MUSE_OBJECT_HIDE_MASK = 0xFF,
	MUSE_OBJECT_PUBLISHED = 0x100,     // se encuentra por identificador y desde C#
	MUSE_OBJECT_PENDING = 0x200,       // en la cola de Destroy
	MUSE_OBJECT_DESTROYING = 0x400,
	MUSE_OBJECT_PERSISTENT = 0x800,    // sale de un archivo (asset)
	MUSE_OBJECT_MARK = 0x1000,         // de la limpieza de recursos
	MUSE_OBJECT_UNLINKED = 0x2000      // jerarquía recién leída: sus punteros llevan identificadores hasta muse_hierarchy_link
};

// Cabecera de todo objeto. Se hereda con herencia simple y sin funciones virtuales. Object.GetInstanceID lee id en C# con un
// puntero y el desplazamiento de GetOffsetOfInstanceIDInCPlusPlusObject.
struct MuseObject
{
	MuseId id;
	const MuseTypeInfo* type;
	uint32_t flags;
	uint32_t root;                     // índice de muse_root_* con su objeto gestionado; 0 si no se ha pedido
	char* name;                        // GameObject y assets; en un componente es NULL y vale el del GameObject
	uint32_t series;                   // serie de datos de la que salió (MuseSeries::index), 0 si ninguna
	int64_t path_id;
};
static_assert(offsetof(MuseObject, id) == 0, "GetInstanceID lee el identificador en el desplazamiento 0");

// ---- Tipos
void muse_type_register(const MuseTypeInfo* type);
const MuseTypeInfo* muse_type_by_id(int32_t class_id);
// Sube por las clases base hasta la primera que sea del motor. Un guion da MonoBehaviour. NULL si no es un Object.
const MuseTypeInfo* muse_type_by_class(Il2CppClass* klass);
Il2CppClass* muse_type_class(const MuseTypeInfo* type);                 // clase gestionada, buscada una vez
bool muse_type_is(const MuseTypeInfo* type, int32_t class_id);          // la propia o una base

// ---- Vida
// Reserva y construye sin publicar: vale en el hilo de carga. id 0 pide uno negativo.
MuseObject* muse_object_new(const MuseTypeInfo* type, MuseId id);
void muse_object_publish(MuseObject* object);                           // solo hilo principal
MuseObject* muse_object_find(MuseId id);                                // NULL si no existe, no está publicado o se destruyó
uint32_t muse_object_count(int32_t class_id);                           // publicados; 0 = todos
// Recorre los publicados de una clase y sus derivadas. Admite crear y destruir durante el recorrido: lo creado no se visita.
// visit devuelve false para parar.
void muse_object_each(int32_t class_id, bool (*visit)(MuseObject* object, void* user), void* user);
const char* muse_object_name(const MuseObject* object);
void muse_object_set_name(MuseObject* object, const char* utf8);

// Object.Destroy: a la cola, con plazo en segundos de tiempo escalado. DestroyImmediate: ya.
void muse_object_destroy(MuseObject* object, float delay);
void muse_object_destroy_now(MuseObject* object, bool allow_assets);
void muse_object_destroy_pending(double time);                          // dueño del momento: el jugador
// Destruye un conjunto ya cerrado (una escena o un bundle), con sus mensajes primero.
void muse_object_destroy_set(const MuseId* ids, uint32_t count);

// ---- Referencias nativas: siempre por identificador, nunca un puntero guardado. La única excepción es la jerarquía
// (GameObject, componentes, padres e hijos), que se deshace junta.
template<class T> inline T* muse_ref(MuseId id) { return id ? (T*)muse_object_find(id) : (T*)NULL; }
inline MuseId muse_id(const MuseObject* object) { return object ? object->id : 0; }

// ---- Unión con el objeto gestionado
// Tabla única de referencias fuertes, en memoria que el recolector recorre. El índice 0 es nulo.
uint32_t muse_root_new(Il2CppObject* object);
Il2CppObject* muse_root_get(uint32_t root);
void muse_root_set(uint32_t root, Il2CppObject* object);
void muse_root_free(uint32_t root);
uint32_t muse_root_count();

// Objeto gestionado de uno nativo; lo crea la primera vez sin ejecutar constructor (salvo MonoBehaviour y ScriptableObject,
// que sí lo ejecutan). Después siempre es el mismo, porque su GetHashCode y las tablas del juego dependen de ello.
// m_CachedPtr se escribe ANTES de ejecutar el constructor: el de ScriptableObject llama a CreateScriptableObject(this), que solo
// crea un objeto nativo si m_CachedPtr es cero (new desde C#). Sin eso habría dos nativos para el mismo objeto gestionado.
Il2CppObject* muse_managed(MuseObject* object);
Il2CppObject* muse_managed_id(MuseId id);
// Une uno que ya creó C# (new GameObject(), new Material(...)). Escribe m_CachedPtr.
void muse_managed_bind(MuseObject* object, Il2CppObject* managed);
inline MuseObject* muse_native(Il2CppObject* managed) { return managed ? (MuseObject*)muse_get<muse_fields::Object_m_CachedPtr>(managed) : (MuseObject*)NULL; }
// self de una llamada interna: si es nulo o ya se destruyó, NullReferenceException.
template<class T> inline T* muse_self(Il2CppObject* managed) { MuseObject* o = muse_native(managed); if (o == NULL) muse_throw_null(NULL); return (T*)o; }
// Parámetro que puede ser nulo o estar destruido.
template<class T> inline T* muse_argument(Il2CppObject* managed) { return (T*)muse_native(managed); }
// Matriz gestionada (elemento de la clase pedida) con los objetos de una lista.
Il2CppArray* muse_managed_array(Il2CppClass* element, const MuseId* ids, uint32_t count);
inline Il2CppClass* muse_class_of(Il2CppReflectionType* type) { return type ? il2cpp_class_from_type(type->type) : (Il2CppClass*)NULL; }

// ---- Limpieza de recursos (Resources.UnloadUnusedAssets, cambio de escena)
struct MuseVisitor { void (*visit)(MuseVisitor* visitor, MuseId id); };
inline void muse_visit(MuseVisitor* v, MuseId id) { if (id) v->visit(v, id); }
// Marca desde las escenas y, para lo que sostiene C#, desde estáticos y guiones vivos (il2cpp_unity_liveness_*). No mira la
// pila: solo se llama en la fase de integración, sin código gestionado debajo. Devuelve cuántos soltó.
// La función que recibe los objetos corre con los demás hilos parados y con el bit bajo de klass marcado: no reserva memoria,
// no escribe en el registro y no llama a il2cpp; solo lee m_CachedPtr y marca.
extern bool muse_unload_check;                          // prueba: comparar cada limpieza con el recorrido lento
uint32_t muse_object_unload_unused();
// Quien guarde identificadores fuera de los objetos (operaciones a medias, cachés) se apunta aquí y los visita. Corre con los
// demás hilos parados: mismas reglas que la función de arriba.
void muse_unload_add_roots(void (*visit)(MuseVisitor* visitor));
