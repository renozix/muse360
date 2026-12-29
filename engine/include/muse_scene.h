// Jerarquía, componentes, transformaciones, escenas y ciclo de vida. Dueño: objetos.
#pragma once
#include "muse_script.h"

struct MuseComponent;
struct MuseTransform;
struct MuseOperation;    // muse_async.h

struct MuseGameObject : MuseObject
{
	MuseArray<MuseComponent*> components;            // en el orden de los datos; el 0 es la transformación
	MuseTransform* transform;
	int32_t scene;                                   // identificador de escena; 0 en un prefab
	uint8_t layer;
	bool active_self, active_in_hierarchy;           // la segunda es siempre falsa en un prefab
	bool activating;                                 // dentro de un cambio de actividad
	uint16_t tag;
};

struct MuseComponent : MuseObject { MuseGameObject* game_object; };

struct MuseBehaviour : MuseComponent
{
	bool enabled;
	bool running;                                    // ya se le avisó con activate(true) u OnEnable
};

struct MuseLink { MuseLink *next, *previous; };

enum MuseBehaviourState { MUSE_BEHAVIOUR_AWAKE = 1, MUSE_BEHAVIOUR_STARTED = 2, MUSE_BEHAVIOUR_START_QUEUED = 4, MUSE_BEHAVIOUR_FILLED = 8, MUSE_BEHAVIOUR_BROKEN = 16 };
enum MuseTick { MUSE_TICK_FIXED, MUSE_TICK_UPDATE, MUSE_TICK_LATE, MUSE_TICK_COUNT };

// MonoBehaviour y ScriptableObject (este con game_object nulo).
struct MuseMonoBehaviour : MuseBehaviour
{
	MuseScript* script;
	uint32_t state;
	uint32_t arrival;                                // desempate estable dentro del mismo orden de ejecución
	MuseLink ticks[MUSE_TICK_COUNT];                 // listas por mensaje y orden; vacías si la clase no lo declara
	void* coroutines;                                // privado de muse_script.cpp
};

// ---- GameObject y componentes
MuseGameObject* muse_game_object_new(const char* name, int32_t scene);  // con Transform, activo, ya publicado
// AddComponent: pone antes los exigidos, respeta los únicos, construye, une y, si está activo, despierta. NULL si no se puede.
MuseComponent* muse_component_add(MuseGameObject* object, Il2CppClass* klass);
MuseComponent* muse_component_get(MuseGameObject* object, Il2CppClass* klass);
MuseComponent* muse_component_get_native(MuseGameObject* object, int32_t class_id);
// Guion sin publicar, con la clase puesta. Para uno leído de los datos vale también muse_object_new y escribir script.
MuseMonoBehaviour* muse_behaviour_new(MuseScript* script, MuseId id);
// Para MuseTypeInfo::read de cualquier componente: su GameObject (se consume y se descarta: lo une muse_hierarchy_link) y,
// en el segundo, también m_Enabled con su relleno.
void muse_component_read(MuseComponent* component, MuseReader* reader);
void muse_behaviour_read(MuseBehaviour* behaviour, MuseReader* reader);
// Une GameObject, componentes, padres e hijos de un lote ya publicado y resuelve sus rectángulos. Se llama antes de llenar los
// guiones y de despertar los nativos. Repetirla no hace nada.
void muse_hierarchy_link(const MuseId* objects, uint32_t count);
enum MuseSearch { MUSE_SEARCH_CHILDREN = 1, MUSE_SEARCH_PARENTS = 2, MUSE_SEARCH_INACTIVE = 4 };
void muse_component_list(MuseGameObject* object, Il2CppClass* klass, uint32_t search, MuseArray<MuseId>* found);
void muse_game_object_set_active(MuseGameObject* object, bool active);
void muse_behaviour_set_enabled(MuseBehaviour* behaviour, bool enabled);
inline bool muse_behaviour_active(const MuseBehaviour* b) { return b->enabled && b->game_object && b->game_object->active_in_hierarchy; }
// Object.Instantiate. pos y rot NULL conservan la pose. El resultado ya pasó por Awake y OnEnable si queda activo.
MuseObject* muse_instantiate(MuseObject* source, MuseTransform* parent, bool world_stays, const MuseVector3* position, const MuseQuaternion* rotation);

// ---- Transform. Las matrices de mundo se calculan al pedirlas; version cambia cada vez que cambia la de mundo.
struct MuseTransform : MuseComponent
{
	MuseQuaternion rotation;                         // local
	MuseVector3 position, scale;                     // local
	MuseTransform* parent;
	MuseArray<MuseTransform*> children;
	uint32_t sibling;                                // pista: la posición de verdad la da muse_transform_sibling
	uint32_t version;                                // quien la compare tiene que pedir la matriz al verla cambiar
	bool world_dirty, inverse_dirty, has_changed;
	MuseMatrix4x4 world, inverse;
};
const MuseMatrix4x4* muse_transform_world(MuseTransform* transform);
const MuseMatrix4x4* muse_transform_world_inverse(MuseTransform* transform);
void muse_transform_world_pose(MuseTransform* transform, MuseVector3* position, MuseQuaternion* rotation);
void muse_transform_set_local(MuseTransform* transform, const MuseVector3* position, const MuseQuaternion* rotation, const MuseVector3* scale); // NULL conserva
void muse_transform_set_world(MuseTransform* transform, const MuseVector3* position, const MuseQuaternion* rotation);
bool muse_transform_set_parent(MuseTransform* transform, MuseTransform* parent, bool world_stays);
uint32_t muse_transform_sibling(MuseTransform* transform);
void muse_transform_set_sibling(MuseTransform* transform, int32_t index);
void muse_transform_invalidate(MuseTransform* transform);                // la rama entera

// ---- RectTransform. position guarda la posición local ya resuelta; anchored manda al cambiar el padre.
struct MuseRectTransform : MuseTransform
{
	MuseVector2 anchor_min, anchor_max, anchored, size_delta, pivot;
	MuseRect rect;                                   // resultado: x, y, ancho y alto en el espacio propio
	bool rect_dirty, size_changed;
	MuseId driver;                                   // componente que fija los valores (Canvas raíz, disposición)
	uint32_t driven;                                 // DrivenTransformProperties
};
const MuseRect* muse_rect_get(MuseRectTransform* transform);
void muse_rect_changed(MuseRectTransform* transform);                    // tras tocar un campo: recalcula y marca descendientes
// El Canvas raíz fija tamaño, escala y posición de su rectángulo.
void muse_rect_drive(MuseRectTransform* transform, MuseId driver, const MuseVector2* size, const MuseVector3* scale, const MuseVector3* position);
void muse_rect_flush();                                                  // envía OnRectTransformDimensionsChange a los que cambiaron

// ---- Escenas
enum MuseSceneState { MUSE_SCENE_NONE, MUSE_SCENE_LOADING, MUSE_SCENE_LOADED, MUSE_SCENE_UNLOADING };
struct MuseSceneInfo
{
	int32_t handle;                                  // lo que lleva MuseScene::m_Handle
	int32_t state, build_index;                      // -1 si viene de un bundle
	char *path, *name;
	bool is_subscene;
	MuseArray<MuseTransform*> roots;                 // en orden de hermanos
	MuseId render_settings, lightmap_settings;       // objetos de ajustes propios de la escena
};
MuseSceneInfo* muse_scene_get(int32_t handle);
uint32_t muse_scene_count();
MuseSceneInfo* muse_scene_at(uint32_t index);
MuseSceneInfo* muse_scene_active();
bool muse_scene_set_active(int32_t handle);                              // avisa con Internal_ActiveSceneChanged
int32_t muse_scene_new(const char* path, int32_t build_index);
int32_t muse_scene_persistent();                                         // la de DontDestroyOnLoad
void muse_scene_move(MuseGameObject* root, int32_t handle);
// Pide una escena por nombre, ruta o índice (-1). mode: 0 Single, 1 Additive. NULL si no está en la compilación ni en un bundle abierto.
MuseOperation* muse_scene_load(const char* name_or_path, int32_t build_index, int mode, bool next_frame);
MuseOperation* muse_scene_unload(int32_t handle, int options);
// Último paso de la carga, en un solo fotograma: descarga las anteriores si es Single, publica, llena, despierta en un lote
// ordenado, activa y avisa con Internal_SceneLoaded.
void muse_scene_activate(int32_t handle, const MuseId* objects, uint32_t count, int mode);

// ---- Ciclo de vida (las llama el jugador)
void muse_start_pending();                                               // Start de los que siguen activos
void muse_tick(int tick);                                                // FixedUpdate, Update o LateUpdate por orden
void muse_broadcast(int message, void* argument);                        // OnApplicationFocus, Pause, Quit
// Despierta un lote ya publicado y lleno: nativos, y luego guiones con Awake seguido de OnEnable, por orden de ejecución.
void muse_awake_batch(const MuseId* game_objects, uint32_t count);
extern uint32_t muse_scene_loads;                        // escenas cargadas desde el arranque
