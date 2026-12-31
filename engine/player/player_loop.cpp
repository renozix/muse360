// UnityEngine.LowLevel.PlayerLoop: la lista de sistemas que un guion puede leer, ampliar y devolver.
//
// El fotograma del motor es fijo (loop.cpp). Aquí cada una de las siete fases de Unity lleva dentro un solo sistema del motor, que
// representa todo lo que hace en ella, y los que añade C# corren antes o después de él. Quien lee la lista copia ese sistema sin
// mirarlo: se reconoce al volver por updateFunction, que lleva su número y no una dirección.
#include "player.h"

namespace
{
enum { STAGES = 7, OWN = 0x4D50 };                       // OWN: marca de updateFunction en los sistemas del motor
struct Stage { const char *name, *inner; int first, last; };
// inner: sistema de Unity que da nombre al del motor, si el enlazador lo conserva; quien busca un sitio lo hace por nombre.
const Stage stages[STAGES] = {
	{ "Initialization", "PlayerUpdateTime", MUSE_PHASE_TIME, MUSE_PHASE_TIME },
	{ "EarlyUpdate", "ScriptRunDelayedStartupFrame", MUSE_PHASE_WEB, MUSE_PHASE_START_EARLY },
	{ "FixedUpdate", "ScriptRunDelayedFixedFrameRate", MUSE_PHASE_FIXED_UPDATE, MUSE_PHASE_FIXED_COROUTINES },
	{ "PreUpdate", "SendMouseEvents", MUSE_PHASE_MOUSE, MUSE_PHASE_MOUSE },
	{ "Update", "ScriptRunDelayedTasks", MUSE_PHASE_UPDATE, MUSE_PHASE_TASKS },
	{ "PreLateUpdate", "ScriptRunBehaviourLateUpdate", MUSE_PHASE_ANIMATION, MUSE_PHASE_LATE_UPDATE },
	{ "PostLateUpdate", "PlayerSendFrameComplete", MUSE_PHASE_DESTROY, MUSE_PHASE_MEMORY },
};

struct System
{
	const Il2CppType* type;                              // NULL en la raíz; los de los metadatos no se mueven
	uint32_t root;                                       // muse_root_* del delegado; 0 si no tiene
	intptr_t function, condition;
	int32_t inside;                                      // cuántos lleva dentro, a cualquier hondura; van detrás
};
struct Entry { uint32_t root; int8_t stage; bool after; };
MuseArray<System> systems;
MuseArray<Entry> added;                                  // los delegados, en su orden
uint32_t version;

Il2CppClass* element;
const Il2CppType* stage_type[STAGES];
const Il2CppType* inner_type[STAGES];

System system_of(const Il2CppType* type, intptr_t function, int32_t inside) { System s = { type, 0, function, 0, inside }; return s; }

bool open()
{
	if (element != NULL) return true;
	const Il2CppAssembly* core = il2cpp_domain_assembly_open(il2cpp_domain_get(), "UnityEngine.CoreModule");
	const Il2CppImage* image = core ? il2cpp_assembly_get_image(core) : NULL;
	if (image == NULL) return false;
	for (int i = 0; i < STAGES; i++)
	{
		Il2CppClass* k = il2cpp_class_from_name(image, "UnityEngine.PlayerLoop", stages[i].name);
		if (k == NULL) { muse_warn_once("PlayerLoop: falta una fase", stages[i].name); return false; }
		stage_type[i] = inner_type[i] = il2cpp_class_get_type(k);
		void* next = NULL;
		while (Il2CppClass* n = il2cpp_class_get_nested_types(k, &next)) if (strcmp(il2cpp_class_get_name(n), stages[i].inner) == 0) inner_type[i] = il2cpp_class_get_type(n);
	}
	element = il2cpp_class_from_name(image, "UnityEngine.LowLevel", "PlayerLoopSystemInternal");
	if (element == NULL) return false;
	systems.push(system_of(NULL, 0, STAGES * 2), MUSE_MEM_MISC);
	for (int i = 0; i < STAGES; i++)
	{
		systems.push(system_of(stage_type[i], 0, 1), MUSE_MEM_MISC);
		systems.push(system_of(inner_type[i], OWN + i, 0), MUSE_MEM_MISC);
	}
	return true;
}

int stage_of(const Il2CppType* type)
{
	for (int i = 0; type != NULL && i < STAGES; i++) if (il2cpp_class_from_type(type) == il2cpp_class_from_type(stage_type[i])) return i;
	return -1;
}

void run(int stage, bool after)
{
	// Un sistema puede cambiar la lista: los que quedan de la vieja ya no se llaman en este punto.
	const uint32_t from = version;
	for (uint32_t i = 0; from == version && i < added.count; i++)
	{
		if (added[i].stage != stage || added[i].after != after) continue;
		Il2CppObject* call = muse_root_get(added[i].root);
		if (call == NULL) continue;
		const MethodInfo* invoke = il2cpp_class_get_method_from_name(il2cpp_object_get_class(call), "Invoke", 0);
		Il2CppException* error = NULL;
		il2cpp_runtime_invoke(invoke, call, NULL, &error);
		if (error != NULL) muse_report_exception("PlayerLoop", error);
	}
}
}

// loop.cpp avisa al entrar y al salir de cada fase del motor.
void player_loop_before(int phase) { if (added.count) for (int i = 0; i < STAGES; i++) if (stages[i].first == phase) run(i, false); }
void player_loop_after(int phase) { if (added.count) for (int i = 0; i < STAGES; i++) if (stages[i].last == phase) run(i, true); }

Il2CppArray* muse_PlayerLoop_GetCurrentPlayerLoopInternal()
{
	ONLY_MAIN();
	if (!open()) muse_throw("System", "NotSupportedException", "PlayerLoop is not available.");
	Il2CppArray* a = (Il2CppArray*)il2cpp_array_new(element, systems.count);
	for (uint32_t i = 0; i < systems.count; i++)
	{
		const System s = systems[i];
		Il2CppObject* type = s.type ? il2cpp_type_get_object(s.type) : NULL;
		MusePlayerLoopSystemInternal* to = &muse_items<MusePlayerLoopSystemInternal>(a)[i];
		il2cpp_gc_wbarrier_set_field((Il2CppObject*)a, (void**)&to->type, type);
		il2cpp_gc_wbarrier_set_field((Il2CppObject*)a, (void**)&to->updateDelegate, muse_root_get(s.root));
		to->updateFunction = s.function;
		to->loopConditionFunction = s.condition;
		to->numSubSystems = s.inside;
	}
	return a;
}

void muse_PlayerLoop_SetPlayerLoopInternal(Il2CppArray* loop)
{
	ONLY_MAIN();
	if (loop == NULL) muse_throw_null("loop");
	if (!open()) muse_throw("System", "NotSupportedException", "PlayerLoop is not available.");
	const MusePlayerLoopSystemInternal* from = muse_items<MusePlayerLoopSystemInternal>(loop);
	const uint32_t count = il2cpp_array_length(loop);
	for (uint32_t i = 0; i < systems.count; i++) if (systems[i].root) muse_root_free(systems[i].root);
	systems.count = added.count = 0;
	version++;
	uint32_t seen = 0, end = 0;                          // end: dónde acaba la fase de primer nivel que se está leyendo
	int stage = 0;
	bool after = false;
	for (uint32_t i = 0; i < count; i++)
	{
		System s = system_of(from[i].type ? from[i].type->type : NULL, from[i].updateFunction, from[i].numSubSystems);
		s.condition = from[i].loopConditionFunction;
		if (from[i].updateDelegate != NULL) s.root = muse_root_new((Il2CppObject*)from[i].updateDelegate);
		systems.push(s, MUSE_MEM_MISC);
		if (i > 0 && i >= end)
		{
			// Lo que cuelga de la raíz sin ser una fase conocida corre al acabar la última que se leyó.
			const int known = stage_of(s.type);
			if (known >= 0) { stage = known; after = false; }
			else after = true;
			end = i + 1 + (uint32_t)(s.inside > 0 ? s.inside : 0);
		}
		if (s.function >= OWN && s.function < OWN + STAGES) { seen |= 1u << (s.function - OWN); after = true; }
		if (s.root != 0) { const Entry e = { s.root, (int8_t)stage, after }; added.push(e, MUSE_MEM_MISC); }
	}
	if (seen != (1u << STAGES) - 1) muse_warn_once("PlayerLoop.SetPlayerLoop", "quita sistemas del motor, que siguen corriendo");
	MUSE_LOG("PlayerLoop: sistemas=%u de C#=%u", systems.count, added.count);
}
