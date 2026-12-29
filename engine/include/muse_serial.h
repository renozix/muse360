// Lectura de objetos horneados (.mub y .mue) y campos serializables de las clases gestionadas. Dueño: datos.
#pragma once
#include "muse_script.h"
#include "mub.h"

// ---- Lector de un objeto nativo. Sirve en el hilo de carga: no toca il2cpp. Los datos ya van en el orden de la consola.
// Todo acceso comprueba el tamaño; al pasarse, devuelve ceros y deja failed. El alineado es relativo al objeto.
struct MuseSeries;       // muse_bundle.h
struct MuseReader
{
	const uint8_t* data;
	uint32_t size, at;
	bool failed;
	const MuseSeries* series;                        // para traducir referencias
	MuseArray<MuseId>* references;                   // si no es NULL, cada referencia leída se añade aquí (cierre de la carga)
	MuseId object;
	int32_t resource;                                // índice del recurso del objeto, o -1
};
inline const uint8_t* muse_read_bytes(MuseReader* r, uint32_t n)
{
	static const uint8_t zero[64] = { 0 };
	if (r->failed || n > r->size - r->at) { r->failed = true; return n <= sizeof(zero) ? zero : NULL; }
	const uint8_t* p = r->data + r->at; r->at += n; return p;
}
inline void muse_read_align(MuseReader* r) { uint32_t to = (r->at + 3) & ~3u; if (to > r->size) r->failed = true; else r->at = to; }
inline uint8_t muse_read_u8(MuseReader* r) { return *muse_read_bytes(r, 1); }
inline bool muse_read_bool(MuseReader* r) { return *muse_read_bytes(r, 1) != 0; }
inline uint16_t muse_read_u16(MuseReader* r) { return mub_u16(muse_read_bytes(r, 2)); }
inline uint32_t muse_read_u32(MuseReader* r) { return mub_u32(muse_read_bytes(r, 4)); }
inline int32_t muse_read_i32(MuseReader* r) { return (int32_t)muse_read_u32(r); }
inline int64_t muse_read_i64(MuseReader* r) { return (int64_t)mub_u64(muse_read_bytes(r, 8)); }
inline float muse_read_f32(MuseReader* r) { union { uint32_t u; float f; } v; v.u = muse_read_u32(r); return v.f; }
inline void muse_read_floats(MuseReader* r, float* to, uint32_t n) { while (n--) *to++ = muse_read_f32(r); }
// Número de elementos de una matriz: falla si no caben con ese tamaño mínimo por elemento.
inline uint32_t muse_read_count(MuseReader* r, uint32_t least) { uint32_t n = muse_read_u32(r); if (r->failed || (least && n > (r->size - r->at) / least)) { r->failed = true; return 0; } return n; }
char* muse_read_string(MuseReader* r, int use);      // copia, con el alineado que le sigue
MuseId muse_read_reference(MuseReader* r);           // PPtr de 12 bytes a identificador
bool muse_read_done(MuseReader* r);                  // consumió exactamente sus bytes; si no, lo anota con la clase

// ---- Esquemas
bool muse_schemas_open(const uint8_t* data, uint32_t size);              // tipos.mue entero, que sigue siendo del que llama
const MubSchemas* muse_schemas();

// Quien copia muchas veces unos modelos sin tocarlos abre un tramo: cada modelo recibe OnBeforeSerialize solo antes de su primera copia.
// Solo hilo principal. begin devuelve 0 si no se puede abrir; end admite 0 y cierra también los tramos de dentro.
int muse_sent_begin();
void muse_sent_end(int scope);
bool muse_sent(MuseId root);                         // ya se copió en el tramo abierto
void muse_sent_add(MuseId root);

// ---- Planes: la lista de campos de una clase gestionada ya resuelta a desplazamientos. Una sola definición de "campo
// serializable" para cargar datos, Instantiate, JsonUtility y animación. Se crean una vez y no se liberan.
enum MuseFieldKind
{
	MUSE_FIELD_BITS = 1,       // bytes que se copian tal cual: números, enumeraciones, bool, estructuras sin referencias
	MUSE_FIELD_STRING,         // nunca queda nula
	MUSE_FIELD_REFERENCE,      // a un Object del motor
	MUSE_FIELD_CLASS,          // clase [Serializable]: siempre se crea, también vacía; profundidad máxima 7
	MUSE_FIELD_STRUCT,         // estructura [Serializable] con referencias dentro
	MUSE_FIELD_ARRAY,          // T[]
	MUSE_FIELD_LIST,           // List<T>
	MUSE_FIELD_VALUE,          // AnimationCurve, Gradient, RectOffset, GUIStyle: llevan estado nativo (muse_value.h)
	MUSE_FIELD_SKIP            // está en los datos y no en la clase
};
struct MusePlanField
{
	uint8_t kind, op;                                // MuseFieldKind y MubOp
	uint16_t node;                                   // nodo del esquema, relativo al primero
	uint32_t offset, size;                           // dentro del objeto o de la estructura sin caja
	Il2CppClass* klass;                              // del campo, o del elemento
	const MusePlan* inner;                           // clase, estructura o elemento
	const char* name;
};
struct MusePlan
{
	Il2CppClass* klass;
	uint64_t schema;                                 // 0: hecho solo con las reglas
	uint32_t count;
	const MusePlanField* fields;
};
const MusePlan* muse_plan_of_class(Il2CppClass* klass);                  // por las reglas de Unity 2019.4
// Casa por nombre los campos de un esquema con los de la clase. Una clase base también cuenta.
const MusePlan* muse_plan_of_data(Il2CppClass* klass, uint64_t schema);
// Campo por ruta con puntos ("m_Color.r"), para animación. offset sale relativo al objeto. NULL si no existe.
const MusePlanField* muse_plan_find(const MusePlan* plan, const char* path, uint32_t* offset);

// ---- Uso. Solo hilo principal. Toda referencia se escribe con la barrera del recolector.
// Llena un guion con sus datos y llama a OnAfterDeserialize. Los objetos a los que apunta ya están publicados.
bool muse_fill_managed(Il2CppObject* object, const MusePlan* plan, MuseReader* reader);
struct MuseRemap { const MuseId *from, *to; uint32_t count; };           // from ordenado
MuseId muse_remap(const MuseRemap* remap, MuseId id);                    // el mismo si no está en la tabla
void muse_clone_managed(Il2CppObject* to, Il2CppObject* from, const MusePlan* plan, const MuseRemap* remap, bool sent);     // sent: sin OnBeforeSerialize
Il2CppString* muse_json_write(Il2CppObject* object, bool pretty);        // JsonUtility
Il2CppObject* muse_json_read(const char* json, Il2CppObject* overwrite, Il2CppClass* klass);
