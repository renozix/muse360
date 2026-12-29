// Clases gestionadas vistas por el motor: mensajes, orden de ejecución, componentes exigidos y corrutinas. Dueño: objetos.
#pragma once
#include "muse_object.h"

// Mensajes que declara algún guion de la compilación de 2021 (out/mensajes.txt). X(nombre, parámetros)
#define MUSE_MESSAGES(X) \
	X(Awake, 0) X(OnEnable, 0) X(Start, 0) X(FixedUpdate, 0) X(Update, 0) X(LateUpdate, 0) X(OnDisable, 0) X(OnDestroy, 0) X(OnGUI, 0) \
	X(OnApplicationFocus, 1) X(OnApplicationPause, 1) X(OnApplicationQuit, 0) \
	X(OnTransformParentChanged, 0) X(OnBeforeTransformParentChanged, 0) X(OnTransformChildrenChanged, 0) \
	X(OnRectTransformDimensionsChange, 0) X(OnCanvasGroupChanged, 0) X(OnCanvasHierarchyChanged, 0) X(OnDidApplyAnimationProperties, 0) \
	X(OnBecameVisible, 0) X(OnBecameInvisible, 0) X(OnPreCull, 0) X(OnPreRender, 0) X(OnPostRender, 0) X(OnRenderObject, 0) X(OnRenderImage, 2) \
	X(OnAnimatorMove, 0) X(OnAnimatorIK, 1) X(OnParticleCollision, 1) X(OnParticleTrigger, 0) \
	X(OnTriggerEnter, 1) X(OnTriggerStay, 1) X(OnTriggerExit, 1)
enum MuseMessage
{
#define X(name, args) MUSE_MSG_##name,
	MUSE_MESSAGES(X)
#undef X
	MUSE_MSG_COUNT
};

struct MusePlan;         // muse_serial.h
struct MuseMonoBehaviour;
struct MuseGameObject;

// Una por clase derivada de MonoBehaviour o ScriptableObject; se crea la primera vez y no se libera.
struct MuseScript
{
	Il2CppClass* klass;
	const MethodInfo* messages[MUSE_MSG_COUNT];      // el más derivado con ese nombre y número de parámetros, o NULL
	// m_ExecutionOrder del MonoScript si no es 0; si lo es o no hay MonoScript, muse_call_AttributeHelperEngine_GetDefaultExecutionOrderFor.
	int32_t order;
	bool start_is_coroutine;                         // Start devuelve IEnumerator
	bool receives_serialization;                     // ISerializationCallbackReceiver
	bool disallow_multiple;                          // GetParentTypeDisallowingMultipleInclusion de la misma clase de C#
	uint32_t required_count;                         // GetRequiredComponents, con los de las clases base, sin repetir
	Il2CppClass** required;
	const MusePlan* plan;                            // campos serializables según las reglas de Unity (muse_plan_of_class)
	uint32_t failures;                               // excepciones que escaparon de sus mensajes
};
MuseScript* muse_script_of(Il2CppClass* klass);
// Clase por los tres nombres que trae cada tipo de un .mub. NULL si falta: el componente cuenta como nulo.
Il2CppClass* muse_script_find(const char* assembly, const char* space, const char* name);
// Orden de los MonoScript de globalgamemanagers.assets. Lo rellena el módulo al leer los ajustes.
void muse_script_set_order(const char* assembly, const char* space, const char* name, int32_t order);

// ---- Mensajes. Cada llamada va dentro de muse_guard: una excepción se anota y el motor sigue.
// Los parámetros de tipo valor van por puntero; las referencias, como Il2CppObject*. Devuelve false si lanzó.
bool muse_message(MuseMonoBehaviour* behaviour, int message, void* first, void* second);
// A todos los guiones vivos de un objeto, y a sus descendientes activos si recursive.
void muse_message_object(MuseGameObject* object, int message, bool recursive);
// GameObject.SendMessage y compañía: por nombre, con o sin parámetro. scope: 0 el objeto, 1 hacia arriba, 2 hacia abajo.
bool muse_message_named(MuseGameObject* object, const char* name, Il2CppObject* value, int scope, bool require_receiver);
// Ejecuta un método sin parámetros por nombre: Invoke, eventos de animación, RuntimeInitializeOnLoadMethod (self NULL).
bool muse_invoke_named(Il2CppObject* self, Il2CppClass* klass, const char* name, const char* where);

// ---- Corrutinas e Invoke. El primer tramo corre dentro de StartCoroutine.
enum MuseResume { MUSE_RESUME_FIXED, MUSE_RESUME_UPDATE, MUSE_RESUME_END_OF_FRAME };
Il2CppObject* muse_coroutine_start(MuseMonoBehaviour* owner, Il2CppObject* enumerator, const char* method);
void muse_coroutine_stop_all(MuseMonoBehaviour* owner);
void muse_coroutine_resume(int when);                 // en el orden en que cada una hizo su última pausa
void muse_coroutine_operation_done(MuseId operation); // despierta a la que hizo yield de una AsyncOperation
void muse_invoke_run(double time);                    // Invoke e InvokeRepeating
uint32_t muse_coroutine_count();

// ---- Excepciones que escaparon de C# (muse_report_exception, declarada en la frontera)
uint32_t muse_exception_count();
// Diagnóstico: con el rastro encendido, la primera vez que algo ocurre en un sitio se anota con la pila de llamadas, que en el PC se
// traduce con los símbolos. Las excepciones avisan al lanzarse, también las que el juego captura en silencio.
void muse_trace_start();
void muse_trace(const char* what);
extern char muse_watch[64];                            // diagnóstico: anota quién enciende los objetos cuyo nombre lo contenga
void muse_coroutine_report();                         // las que siguen en marcha: tipo del enumerador, paso y a qué esperan
