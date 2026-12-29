// AsyncOperation. La lectura va a los hilos de carga; aquí se integra por prioridad y se avisa un fotograma después de acabar.
#include "data.h"
#include "muse_player.h"
#include "muse_icalls.gen.h"

namespace
{
struct Operation : MuseOperation { Operation* next; bool notified, busy; };
Operation* all;                                          // vivas, también las acabadas que C# aún sostiene
uint32_t frame, last_id, arrival, waiting;               // waiting: empezadas y sin avisar
pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t ready = PTHREAD_COND_INITIALIZER;

void work(void* argument)
{
	MuseOperation* op = (MuseOperation*)argument;
	op->state = MUSE_OP_WORKING;
	op->work(op);
	DatosLock hold(&lock);
	op->state = MUSE_OP_READY;
	pthread_cond_broadcast(&ready);
}

void free_operation(Operation* op)
{
	for (Operation** p = &all; *p != NULL; p = &(*p)->next) if (*p == op) { *p = op->next; break; }
	if (op->cancel != NULL && op->context != NULL) op->cancel(op);
	muse_root_free(op->root);
	op->results.clear();
	muse_free(op);
}

void finish(Operation* op) { op->state = MUSE_OP_DONE; }

bool integrate(Operation* op, int64_t until)
{
	op->busy = true;
	op->state = MUSE_OP_INTEGRATING;
	const bool done = op->integrate == NULL || op->integrate(op, until);
	op->busy = false;
	if (done) finish(op);
	return done;
}

// completed sale en cuanto acaba, también dentro de una espera forzada: quien fuerza (WaitForCompletion) mira después si le
// llegó el aviso, y si llega un fotograma tarde completa dos veces o devuelve la operación sin resultado.
void notify(Operation* op)
{
	op->notified = true;
	waiting--;
	Il2CppObject* managed = muse_root_get(op->root);
	muse_root_free(op->root);
	op->root = 0;
	const MuseId id = op->id;
	const bool released = op->released;
	if (managed != NULL) muse_guard("AsyncOperation.completed", [&] { muse_call_AsyncOperation_InvokeCompletionEvent(managed); });
	muse_coroutine_operation_done(id);
	if (released) free_operation(op);
}

inline bool scene(const MuseOperation* op) { return op->kind == MUSE_OP_SCENE_LOAD || op->kind == MUSE_OP_SCENE_UNLOAD; }
}

MuseOperation* muse_operation_new(int kind, const char* managed_class)
{
	Il2CppClass* klass = engine_class(managed_class);
	if (klass == NULL)
	{
		const Il2CppAssembly* web = il2cpp_domain_assembly_open(il2cpp_domain_get(), "UnityEngine.UnityWebRequestModule");
		klass = web ? il2cpp_class_from_name(il2cpp_assembly_get_image(web), "UnityEngine.Networking", managed_class) : NULL;
	}
	if (klass == NULL) muse_fatal("operacion sin clase gestionada");
	Il2CppObject* managed = il2cpp_object_new(klass);
	Operation* op = (Operation*)muse_alloc(sizeof(Operation), MUSE_MEM_MISC);
	op->id = (MuseId)++last_id;
	op->kind = kind; op->allow_activation = true;
	muse_set<muse_fields::AsyncOperation_m_Ptr>(managed, (intptr_t)op);
	op->root = muse_root_new(managed);
	op->next = all; all = op;
	return op;
}

Il2CppObject* muse_operation_managed(MuseOperation* op) { return op ? muse_root_get(op->root) : NULL; }
MuseOperation* muse_operation_of(Il2CppObject* managed)
{
	MuseOperation* op = managed ? (MuseOperation*)muse_get<muse_fields::AsyncOperation_m_Ptr>(managed) : NULL;
	if (op == NULL) muse_throw_null(NULL);
	return op;
}

void muse_operation_start(MuseOperation* op)
{
	op->arrival = (int32_t)++arrival;
	waiting++;
	if (op->work == NULL) { op->state = MUSE_OP_READY; return; }
	op->state = MUSE_OP_QUEUED;
	muse_worker_push(work, op, op->priority);
}

float muse_operation_progress(const MuseOperation* op)
{
	if (op->state == MUSE_OP_DONE) return 1;
	if (op->kind == MUSE_OP_SCENE_LOAD && !op->allow_activation && op->state >= MUSE_OP_READY) return 0.9f;
	const float p = op->work_progress;
	return 0.9f * (p < 0 ? 0 : p > 1 ? 1 : p);
}

bool muse_operation_is_done(MuseOperation* op)
{
	if (op->state == MUSE_OP_DONE) return true;
	if (!muse_is_main_thread() || scene(op) || op->kind == MUSE_OP_UNLOAD_UNUSED) return false;
	if (op->poll_frame != frame) { op->poll_frame = frame; op->polls = 0; }
	return ++op->polls >= MUSE_POLLS_TO_FORCE && muse_operation_force(op);
}

bool muse_operation_force(MuseOperation* base)
{
	Operation* op = (Operation*)base;
	if (op->state == MUSE_OP_DONE) return true;
	if (scene(op) || op->kind == MUSE_OP_UNLOAD_UNUSED) { muse_warn_once("operacion que no se puede forzar", NULL); return false; }
	if (op->busy) return false;                          // la pide el código que ella misma está ejecutando
	if (op->state < MUSE_OP_READY)
	{
		if (worker_cancel(work, (MuseOperation*)op)) work((MuseOperation*)op);
		DatosLock hold(&lock);
		while (op->state < MUSE_OP_READY) pthread_cond_wait(&ready, &lock);
	}
	while (!integrate(op, INT64_MAX)) { }
	if (!op->notified) notify(op);
	return true;
}

void muse_async_update(int64_t budget)
{
	frame++;
	const int64_t until = muse_time_us() + budget;
	// Avisos. Cada uno ejecuta C#, que puede crear o soltar operaciones: se vuelve a empezar la búsqueda.
	for (;;)
	{
		Operation* next = NULL;
		for (Operation* op = all; op != NULL; op = op->next)
			if (op->state == MUSE_OP_DONE && !op->notified && (next == NULL || op->arrival < next->arrival)) next = op;
		if (next == NULL) break;
		notify(next);
	}
	// Las que devuelven false con tiempo por delante esperan algo de fuera: no se repiten en este fotograma.
	int32_t tried_priority = INT32_MAX, tried_arrival = 0;
	do
	{
		Operation* best = NULL;
		for (Operation* op = all; op != NULL; op = op->next)
		{
			if ((op->state != MUSE_OP_READY && op->state != MUSE_OP_INTEGRATING) || op->busy || (op->kind == MUSE_OP_SCENE_LOAD && !op->allow_activation)) continue;
			if (op->kind == MUSE_OP_UNLOAD_UNUSED && !batch_idle()) continue;
			if (op->priority > tried_priority || (op->priority == tried_priority && op->arrival <= tried_arrival)) continue;
			if (best == NULL || op->priority > best->priority || (op->priority == best->priority && op->arrival < best->arrival)) best = op;
		}
		if (best == NULL) break;
		tried_priority = best->priority; tried_arrival = best->arrival;
		__sync_synchronize();
		const bool scene_loaded = best->kind == MUSE_OP_SCENE_LOAD;
		// El cambio de escena limpia recursos por su cuenta: se olvidan los que soltó y los datos que quedaron a mano.
		if (!integrate(best, until)) continue;
		if (scene_loaded) { batch_sweep(NULL); series_cache_trim(0); }
		notify(best);
	}
	while (muse_time_us() < until);
}

uint32_t muse_async_pending() { return waiting; }

// ---- Llamadas internas
void muse_AsyncOperation_InternalDestroy(intptr_t ptr)
{
	if (ptr == 0) return;
	muse_defer([](void* argument)
	{
		Operation* op = (Operation*)argument;
		op->released = true;
		if (op->notified || op->arrival == 0) free_operation(op);
	}, (void*)ptr);
}
bool muse_AsyncOperation_get_isDone(Il2CppObject* self) { return muse_operation_is_done(muse_operation_of(self)); }
float muse_AsyncOperation_get_progress(Il2CppObject* self) { return muse_operation_progress(muse_operation_of(self)); }
void muse_AsyncOperation_set_priority(Il2CppObject* self, int32_t value) { muse_operation_of(self)->priority = value; }
bool muse_AsyncOperation_get_allowSceneActivation(Il2CppObject* self) { return muse_operation_of(self)->allow_activation; }
void muse_AsyncOperation_set_allowSceneActivation(Il2CppObject* self, bool value) { muse_operation_of(self)->allow_activation = value; }

namespace
{
void visit_results(MuseVisitor* v)
{
	for (Operation* op = all; op != NULL; op = op->next) for (uint32_t i = 0; i < op->results.count; i++) muse_visit(v, op->results[i]);
	batch_visit(v);
}
bool init() { muse_unload_add_roots(visit_results); muse_worker_start(); return datos_init(); }
void report() { uint32_t n = 0; for (Operation* op = all; op != NULL; op = op->next) n++; MUSE_LOG("operaciones: vivas=%u sin acabar=%u", n, waiting); }
}
const MuseModule muse_module_async = { "async", init, NULL, NULL, report, muse_worker_stop };
