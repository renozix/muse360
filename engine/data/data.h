// Lo que comparten los archivos de este paquete y nadie más ve.
#pragma once
#include "muse_async.h"
#include "muse_scene.h"
#include <pthread.h>

struct DatosLock
{
	pthread_mutex_t* mutex;
	explicit DatosLock(pthread_mutex_t* m) : mutex(m) { pthread_mutex_lock(m); }
	~DatosLock() { pthread_mutex_unlock(mutex); }
};

// ---- Series. MuseSeries es fija por contrato; lo privado va en una matriz paralela detrás de ella, en el mismo bloque.
struct SeriesType { Il2CppClass* klass; const MusePlan* plan; bool resolved; };
struct SeriesLink { MuseSeries* series; uint32_t generation; };
enum { STATE_NONE = 0, STATE_LOADED = 0xFFFF };          // otro valor: etiqueta del lote que lo está cargando
struct SeriesExtra
{
	MuseId base;                                         // el objeto i tiene el identificador base + i
	uint32_t object_count, block_count, name_hash;
	uint16_t* state;
	SeriesLink* links;                                   // uno por externo
	SeriesType* types;                                   // solo hilo principal
};
SeriesExtra* series_extra(const MuseSeries* series);
MuseSeries* series_external(const MuseSeries* series, uint32_t index);
// Identificador de un objeto por su posición en la tabla.
inline MuseId series_id(const MuseSeries* series, uint32_t object) { return series_extra(series)->base + (MuseId)object; }

// Los bytes sueltos de un objeto. Apuntan al bloque retenido o, si cruzan de bloque, a una copia.
struct ObjectBytes { const uint8_t* data; uint32_t size; void* copy; uint8_t* block; };
bool object_bytes_open(MuseSeries* series, uint32_t object, ObjectBytes* out);
void object_bytes_close(ObjectBytes* bytes);
// Adelanta la lectura de los bloques [first, first + count) juntando los que van seguidos en el archivo.
bool series_fetch(MuseSeries* series, uint32_t first, uint32_t count);
void series_cache_trim(uint32_t keep_bytes);             // suelta bloques que nadie retiene

struct ObjectRow { int32_t class_id; uint32_t type; uint64_t schema; bool missing_script; };
ObjectRow object_row(const MuseSeries* series, uint32_t object);
// Clase gestionada de un objeto sin cargarlo. NULL si no tiene. Solo hilo principal.
Il2CppClass* object_class(MuseSeries* series, uint32_t object);
SeriesType* series_type(MuseSeries* series, uint32_t type);
Il2CppClass* native_class(int32_t class_id);
Il2CppClass* engine_class(const char* name);             // clase de UnityEngine, en el módulo en que esté

extern pthread_mutex_t datos_tables;                     // recursivo: series, identificadores y estados
bool datos_init();

// ---- Planes: lo que la carga necesita y el contrato no lleva.
enum PlanCopy { COPY_RAW, COPY_REVERSED, COPY_FIELDS };  // Color32 viene como un u32: hay que invertir sus bytes
struct PlanExtra { uint8_t copy, align; };
struct PlanFull : MusePlan
{
	uint32_t first;                                      // primer nodo del esquema
	PlanExtra* extra;                                    // uno por campo
};
inline const PlanFull* plan_full(const MusePlan* plan) { return (const PlanFull*)plan; }
uint32_t plan_unmatched();                               // campos de datos sin campo en su clase, sin contar la cabecera
bool plan_is(Il2CppClass* klass, const char* name);      // desciende de UnityEngine.<name>
Il2CppObject* plan_new_object(Il2CppClass* klass);       // con su constructor sin parámetros, si lo tiene
Il2CppClass* plan_object_class();                        // UnityEngine.Object
Il2CppObject* plan_new_element(const MusePlan* plan);    // como plan_new_object, con el constructor ya buscado
Il2CppArray* plan_container(char* base, const MusePlanField* field, uint32_t count);
uint32_t plan_stride(const MusePlanField* element);
void plan_received(const MusePlan* plan, Il2CppObject* object);          // OnAfterDeserialize, si la clase lo pide
void plan_sending(const MusePlan* plan, Il2CppObject* object);           // OnBeforeSerialize
bool plan_too_deep(const MusePlanField* field, int depth);
inline void set_reference(void* slot, void* value) { il2cpp_gc_wbarrier_set_field(NULL, (void**)slot, value); }
inline Il2CppObject*& object_at(char* base, uint32_t offset) { return *(Il2CppObject**)(base + offset); }

// ---- Lotes y trabajo
bool worker_cancel(void (*work)(void*), void* argument); // true si aún estaba en la cola y ya no
// Olvida los objetos que ya no existen, para que el lote siguiente los vuelva a leer. No hace nada con lotes a medias: a esos
// les vale comprobar uno por uno lo que daban por cargado.
void batch_sweep(MusePack* only);
void batch_destroy(MuseArray<MuseId>* ids);           // los destruye y los olvida
void batch_visit(MuseVisitor* visitor);
bool batch_idle();
const char* const* script_names(const MuseSeries* series, uint32_t type, const char* names[3]);

// ---- Contenedores: el de un bundle y el de Resources tienen la misma forma.
enum { MATCH_EXACT, MATCH_NAMED, MATCH_FOLDER, MATCH_ALL };   // la ruta; además archivo y sin extensión; lo que cuelga; todo
void container_find(MusePack* pack, const char* name, uint32_t length, int match, Il2CppClass* klass, bool components, MuseArray<MuseId>* found);
MuseId object_component(MuseSeries* series, uint32_t object, Il2CppClass* klass);
// Operación ya empezada que carga esos objetos y los deja en results.
MuseOperation* load_operation(int kind, const char* managed_class, const MuseId* ids, uint32_t count);
void object_forget(MuseId id);                           // ya no está cargado
bool resources_init();
// Lo que ocupan los archivos abiertos: bloques sueltos que nadie retiene, metadatos tal como se leen y tablas propias del motor.
struct DatosCounts { uint32_t packs, series, loose_bytes, metadata_bytes, table_bytes; };
void datos_counts(DatosCounts* out);

// ---- Avisos con número de clase, que no es texto del juego
void warn_class(const char* what, int32_t class_id);
