// AsyncOperation, hilos de carga e integración en el hilo principal. Dueño: datos.
#pragma once
#include "muse_bundle.h"

enum MuseOperationKind { MUSE_OP_BUNDLE, MUSE_OP_ASSET, MUSE_OP_RESOURCE, MUSE_OP_SCENE_LOAD, MUSE_OP_SCENE_UNLOAD, MUSE_OP_UNLOAD_UNUSED, MUSE_OP_WEB };
enum MuseOperationState { MUSE_OP_QUEUED, MUSE_OP_WORKING, MUSE_OP_READY, MUSE_OP_INTEGRATING, MUSE_OP_DONE };

// Una operación. Tiene dos dueños: la cola, hasta que acaba, y el objeto gestionado, hasta InternalDestroy (que llega desde
// el hilo de los finalizadores y pasa por muse_defer). Se libera cuando la sueltan los dos.
struct MuseOperation
{
	MuseId id;
	int32_t kind;
	volatile int32_t state;                          // READY lo escribe el hilo de carga; lo demás, el principal
	volatile float work_progress;
	int32_t priority, arrival;
	bool allow_activation, failed, released;
	uint32_t root;                                   // objeto gestionado, en la tabla de raíces mientras no acabe
	void (*work)(MuseOperation* op);                 // hilo de carga; NULL si no hay nada que leer
	bool (*integrate)(MuseOperation* op, int64_t until_us);              // principal; true al acabar
	void (*cancel)(MuseOperation* op);               // libera context
	void* context;
	MuseArray<MuseId> results;                       // el 0 es asset, assetBundle o la escena
	uint32_t poll_frame, polls;
};
MuseOperation* muse_operation_new(int kind, const char* managed_class);  // AsyncOperation, AssetBundleRequest, ResourceRequest...
Il2CppObject* muse_operation_managed(MuseOperation* op);
MuseOperation* muse_operation_of(Il2CppObject* managed);
void muse_operation_start(MuseOperation* op);
// Progreso que ve C#: 0 a 0,9 leyendo e integrando; 0,9 fijo si espera allowSceneActivation; 1 al acabar.
float muse_operation_progress(const MuseOperation* op);
// isDone desde el principal. AssetBundleResource y otros esperan con "while (!isDone) Sleep(1)" dentro de Awake, sin dejar
// correr el fotograma: a partir de MUSE_POLLS_TO_FORCE preguntas en el mismo fotograma se termina la operación ahí mismo.
enum { MUSE_POLLS_TO_FORCE = 8 };
bool muse_operation_is_done(MuseOperation* op);
// Termina ya, bloqueando. Lo usan isDone, asset y assetBundle. false en las cargas de escena, que no se pueden forzar.
bool muse_operation_force(MuseOperation* op);
// Fase UpdatePreloading: integra las listas por prioridad con ese presupuesto y avisa a las acabadas en el fotograma
// anterior (InvokeCompletionEvent), nunca dentro de la llamada que creó la operación.
void muse_async_update(int64_t budget_us);
uint32_t muse_async_pending();

// Hilos propios: uno lee y uno descomprime. Pila de 128 KiB, sin registrar en el recolector.
void muse_worker_start();
void muse_worker_stop();
void muse_worker_push(void (*work)(void*), void* argument, int priority);
