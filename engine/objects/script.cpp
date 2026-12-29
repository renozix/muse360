// Clases de guion, mensajes, Start, listas de Update y excepciones que escapan de C#.
#include "private.h"
#include "muse_player.h"
#include <stdio.h>

using namespace own;

// ---- Excepciones
namespace
{
uint32_t exceptions, exceptions_logged;
bool reporting;                        // un oyente que también falla no vuelve a entrar
}

uint32_t muse_exception_count() { return exceptions; }

extern void (*muse_on_throw)(Il2CppException*);          // vm/Exception.cpp
namespace { bool tracing; }

char muse_watch[64];
void muse_trace_start()
{
	tracing = true;
	muse_on_throw = [](Il2CppException* e) { muse_trace(il2cpp_class_get_name(il2cpp_object_get_class((Il2CppObject*)e))); };
}

void muse_trace(const char* what)
{
	enum { DEPTH = 24, PLACES = 64 };
	static uint32_t known[PLACES], count;
	if (!tracing) return;
	uint32_t pc[DEPTH], n = 0, key = 2166136261u;
	// Cadena de marcos de la ABI de PowerPC: el primero apunta al de quien llama y la dirección de vuelta va en su segunda palabra.
	for (uint32_t* frame = *(uint32_t**)__builtin_frame_address(0); n < DEPTH && ((uintptr_t)frame & 3) == 0 && (uintptr_t)frame >= 0x10000 && frame[0] > (uint32_t)(uintptr_t)frame; frame = (uint32_t*)(uintptr_t)frame[0])
	{
		pc[n] = frame[1];
		key = (key ^ pc[n++]) * 16777619u;
	}
	const uint32_t seen = __atomic_load_n(&count, __ATOMIC_ACQUIRE);
	for (uint32_t i = 0; i < seen && i < PLACES; i++) if (known[i] == key) return;
	const uint32_t at = __atomic_fetch_add(&count, 1u, __ATOMIC_ACQ_REL);
	if (at >= PLACES) return;
	known[at] = key;
	MUSE_LOG("pila: %s, fotograma %u", what, muse_clock.frame);
	for (uint32_t i = 0; i < n; i++) MUSE_LOG("pila: %08x", (unsigned)pc[i]);
}

void muse_report_exception(const char* what, Il2CppException* e)
{
	__atomic_fetch_add(&exceptions, 1u, __ATOMIC_RELAXED);
	// El mensaje puede llevar textos del juego: en el registro solo va el tipo, siguiendo las internas.
	if (__atomic_fetch_add(&exceptions_logged, 1u, __ATOMIC_RELAXED) < 200)
		for (Il2CppException* x = e; x != NULL; x = x->inner_ex) MUSE_LOG("motor: excepcion en %s: %s", what, il2cpp_class_get_name(il2cpp_object_get_class((Il2CppObject*)x)));
	const bool main = muse_is_main_thread();
	if (e == NULL || (main && reporting)) return;
	if (main) reporting = true;
	try
	{
		Il2CppString *message = NULL, *trace = NULL;
		muse_call_StackTraceUtility_ExtractStringFromExceptionInternal((Il2CppObject*)e, &message, &trace);
		muse_call_Application_CallLogCallback(message, trace, 4 /* LogType.Exception */, main);
	}
	catch (Il2CppExceptionWrapper& again)
	{
		MUSE_LOG("motor: excepcion al avisar de otra: %s", il2cpp_class_get_name(il2cpp_object_get_class((Il2CppObject*)again.ex)));
	}
	if (main) reporting = false;
}

// ---- Clases
namespace
{
Table<Il2CppClass*, Script*> scripts;
Table<uint64_t, int32_t> orders;       // solo los distintos de 0

struct MessageName { const char* name; uint32_t args; };
const MessageName message_names[MUSE_MSG_COUNT] =
{
#define X(name, args) { #name, args },
	MUSE_MESSAGES(X)
#undef X
};

Il2CppClass* core_class(const char* name)
{
	const Il2CppAssembly* a = il2cpp_domain_assembly_open(il2cpp_domain_get(), "UnityEngine.CoreModule");
	return a ? il2cpp_class_from_name(il2cpp_assembly_get_image(a), "UnityEngine", name) : NULL;
}

// Los tres nombres identifican un MonoScript. El ensamblado llega con o sin .dll según de dónde salga.
uint64_t script_key(const char* assembly, const char* space, const char* name)
{
	uint32_t n = (uint32_t)strlen(assembly);
	if (n > 4 && strcmp(assembly + n - 4, ".dll") == 0) n -= 4;
	const uint64_t key = (muse_hash64(assembly, n, false) * 31 + muse_hash64(space, (uint32_t)strlen(space), false)) * 31 + muse_hash64(name, (uint32_t)strlen(name), false);
	return key ? key : 1;
}

Il2CppReflectionType* reflection(Il2CppClass* k) { return (Il2CppReflectionType*)il2cpp_type_get_object(il2cpp_class_get_type(k)); }

// Componentes que exige una clase, propia o del motor, con los de sus bases y sin repetir.
struct Needs { Il2CppClass** list; uint32_t count; };
Table<Il2CppClass*, Needs> needs;

void read_attributes(Script* s)
{
	int32_t* order = orders.find(script_key(il2cpp_class_get_assemblyname(s->klass), il2cpp_class_get_namespace(s->klass), il2cpp_class_get_name(s->klass)));
	if (order != NULL) s->order = *order;
	else muse_guard("GetDefaultExecutionOrderFor", [&] { s->order = muse_call_AttributeHelperEngine_GetDefaultExecutionOrderFor(reflection(s->klass)); });
	if (!s->is_component) return;
	muse_guard("GetParentTypeDisallowingMultipleInclusion", [&]
	{
		s->exclusive = muse_class_of(muse_call_AttributeHelperEngine_GetParentTypeDisallowingMultipleInclusion(reflection(s->klass)));
		s->disallow_multiple = s->exclusive != NULL;
	});
	s->required = needed_by(s->klass, &s->required_count);
}
}

Il2CppClass** own::needed_by(Il2CppClass* klass, uint32_t* count)
{
	Needs* known = needs.find(klass);
	if (known == NULL)
	{
		Needs n = { NULL, 0 };
		muse_guard("GetRequiredComponents", [&]
		{
			Il2CppArray* types = muse_call_AttributeHelperEngine_GetRequiredComponents(reflection(klass));
			const uint32_t length = types ? il2cpp_array_length(types) : 0;
			if (length == 0) return;
			n.list = (Il2CppClass**)muse_alloc(length * sizeof(Il2CppClass*), MUSE_MEM_OBJECT);
			for (uint32_t i = 0; i < length; i++)
			{
				Il2CppClass* k = muse_class_of(muse_items<Il2CppReflectionType*>(types)[i]);
				bool seen = k == NULL;     // la matriz corta trae huecos
				for (uint32_t j = 0; j < n.count && !seen; j++) seen = n.list[j] == k;
				if (!seen) n.list[n.count++] = k;
			}
		});
		known = &(needs.put(klass) = n);
	}
	*count = known->count;
	return known->list;
}

MuseScript* muse_script_of(Il2CppClass* klass)
{
	if (klass == NULL) return NULL;
	if (Script** known = scripts.find(klass)) return *known;
	static Il2CppClass *behaviour, *scriptable, *receiver;
	if (behaviour == NULL) { behaviour = core_class("MonoBehaviour"); scriptable = core_class("ScriptableObject"); receiver = core_class("ISerializationCallbackReceiver"); }
	const bool component = il2cpp_class_is_subclass_of(klass, behaviour, false);
	if (!component && !il2cpp_class_is_subclass_of(klass, scriptable, false)) return NULL;

	Script* s = (Script*)muse_alloc(sizeof(Script), MUSE_MEM_OBJECT);
	s->klass = klass;
	s->is_component = component;
	for (Il2CppClass* k = klass; k != NULL && k != behaviour && k != scriptable; k = il2cpp_class_get_parent(k))
	{
		void* it = NULL;
		while (const MethodInfo* m = il2cpp_class_get_methods(k, &it))
		{
			if ((m->flags & 0x10 /* static */) || il2cpp_method_is_generic(m) || m->methodPointer == NULL) continue;
			const char* name = il2cpp_method_get_name(m);
			for (int i = 0; i < MUSE_MSG_COUNT; i++)
				if (s->messages[i] == NULL && message_names[i].args == il2cpp_method_get_param_count(m) && strcmp(message_names[i].name, name) == 0) { s->messages[i] = m; break; }
		}
	}
	const MethodInfo* start = s->messages[MUSE_MSG_Start];
	s->start_is_coroutine = start != NULL && start->return_type->type != IL2CPP_TYPE_VOID;
	s->receives_serialization = receiver != NULL && il2cpp_class_is_assignable_from(receiver, klass);
	s->constructor = il2cpp_class_get_method_from_name(klass, ".ctor", 0);
	scripts.put(klass) = s;            // antes de llamar a C#, que puede volver a preguntar
	read_attributes(s);
	s->plan = muse_plan_of_class(klass);
	return s;
}

Il2CppClass* muse_script_find(const char* assembly, const char* space, const char* name)
{
	char image[128];
	snprintf(image, sizeof(image), "%s", assembly);
	const size_t n = strlen(image);
	if (n > 4 && strcmp(image + n - 4, ".dll") == 0) image[n - 4] = 0;
	const Il2CppAssembly* a = il2cpp_domain_assembly_open(il2cpp_domain_get(), image);
	return a ? il2cpp_class_from_name(il2cpp_assembly_get_image(a), space, name) : NULL;
}

void muse_script_set_order(const char* assembly, const char* space, const char* name, int32_t order)
{
	if (order != 0) orders.put(script_key(assembly, space, name)) = order;
}

// ---- Mensajes
bool muse_message(MuseMonoBehaviour* behaviour, int message, void* first, void* second)
{
	MuseScript* s = behaviour ? behaviour->script : NULL;
	const MethodInfo* m = s ? s->messages[message] : NULL;
	Il2CppObject* self = m ? muse_managed(behaviour) : NULL;
	if (self == NULL) return true;
	const MuseId id = behaviour->id;
	MuseSpan span(s->klass, message);
	const bool ok = muse_guard(message_names[message].name, [&]
	{
		Il2CppObject* result = NULL;
		switch (message)
		{
		case MUSE_MSG_OnApplicationFocus: case MUSE_MSG_OnApplicationPause:
			((void (*)(Il2CppObject*, bool, const MethodInfo*))m->methodPointer)(self, *(const bool*)first, m); break;
		case MUSE_MSG_OnAnimatorIK:
			((void (*)(Il2CppObject*, int32_t, const MethodInfo*))m->methodPointer)(self, *(const int32_t*)first, m); break;
		case MUSE_MSG_Start:
			if (s->start_is_coroutine) { result = ((Il2CppObject* (*)(Il2CppObject*, const MethodInfo*))m->methodPointer)(self, m); break; }
			// fallthrough
		default:
			if (message_names[message].args == 0) ((void (*)(Il2CppObject*, const MethodInfo*))m->methodPointer)(self, m);
			else if (message_names[message].args == 1) ((void (*)(Il2CppObject*, void*, const MethodInfo*))m->methodPointer)(self, first, m);
			else ((void (*)(Il2CppObject*, void*, void*, const MethodInfo*))m->methodPointer)(self, first, second, m);
		}
		if (result != NULL) muse_coroutine_start(find_script(id), result, message_names[message].name);
	});
	if (!ok) s->failures++;
	return ok;
}

// Quién oye el mensaje, en el orden de gather. Aún no corre código del juego: se mira cada objeto una sola vez.
static void listeners(const MuseGameObject* go, int message, bool recursive, IdList* targets)
{
	for (uint32_t c = 0; c < go->components.count; c++)
	{
		if (!is_script(go->components[c])) continue;
		const MuseMonoBehaviour* b = (const MuseMonoBehaviour*)go->components[c];
		if ((b->state & MUSE_BEHAVIOUR_AWAKE) && b->script->messages[message] != NULL) targets->add(b->id);
	}
	for (uint32_t i = 0; recursive && go->transform != NULL && i < go->transform->children.count; i++)
	{
		const MuseGameObject* child = go->transform->children[i]->game_object;
		if (child->active_self) listeners(child, message, true, targets);
	}
}
void muse_message_object(MuseGameObject* object, int message, bool recursive)
{
	if (!alive(object) || !object->active_in_hierarchy) return;
	IdList targets;
	listeners(object, message, recursive, &targets);
	for (uint32_t i = 0; i < targets.count; i++)
	{
		MuseMonoBehaviour* b = find_script(targets[i]);
		if (alive(b) && usable(b)) muse_message(b, message, NULL, NULL);
	}
}

// Método por nombre, subiendo por las bases. args: 0 o 1 exige ese número; -1 admite los dos y prefiere el de un parámetro.
const MethodInfo* own::find_method(Il2CppClass* klass, const char* name, int args, bool is_static)
{
	const MethodInfo* other = NULL;
	for (Il2CppClass* k = klass; k != NULL; k = il2cpp_class_get_parent(k))
	{
		void* it = NULL;
		while (const MethodInfo* m = il2cpp_class_get_methods(k, &it))
		{
			const int n = (int)il2cpp_method_get_param_count(m);
			if (((m->flags & 0x10) != 0) != is_static || n > 1 || (args >= 0 && n != args) || strcmp(il2cpp_method_get_name(m), name) != 0 || il2cpp_method_is_generic(m)) continue;
			if (args >= 0 || n == 1) return m;
			if (other == NULL) other = m;
		}
		if (other != NULL) return other;
	}
	return NULL;
}

// Llama por la vía general, que desempaqueta los parámetros de tipo valor. Lo que devuelva un IEnumerator arranca como corrutina.
bool own::invoke(const MethodInfo* m, Il2CppObject* self, Il2CppObject* value, const char* where, Il2CppObject** coroutine)
{
	void* args[1] = { value };
	if (il2cpp_method_get_param_count(m) == 1)
	{
		Il2CppClass* want = il2cpp_class_from_type(il2cpp_method_get_param(m, 0));
		if (value == NULL ? il2cpp_class_is_valuetype(want) : !il2cpp_class_is_assignable_from(want, il2cpp_object_get_class(value)))
		{
			muse_warn_once("parametro que no casa con el metodo", where);
			return false;
		}
		if (il2cpp_class_is_valuetype(want)) args[0] = il2cpp_object_unbox(value);
	}
	Il2CppException* e = NULL;
	Il2CppObject* result = il2cpp_runtime_invoke(m, self, args, &e);
	if (e != NULL) { muse_report_exception(where, e); return false; }
	static Il2CppClass* enumerator = il2cpp_class_from_name(il2cpp_get_corlib(), "System.Collections", "IEnumerator");
	if (result != NULL && self != NULL && il2cpp_class_from_type(m->return_type) == enumerator)
	{
		MuseObject* owner = muse_native(self);
		Il2CppObject* started = owner != NULL && is_script(owner) ? muse_coroutine_start((MuseMonoBehaviour*)owner, result, m->name) : NULL;
		if (coroutine != NULL) *coroutine = started;
	}
	return true;
}

bool muse_message_named(MuseGameObject* object, const char* name, Il2CppObject* value, int scope, bool require_receiver)
{
	if (!alive(object)) return false;
	List<MuseId> list;
	if (scope == 2) collect(object, true, &list);
	else for (MuseGameObject* go = object; go != NULL; go = scope == 1 && go->transform && go->transform->parent ? go->transform->parent->game_object : NULL) list.add(go->id);
	bool received = false;
	for (uint32_t i = 0; i < list.count; i++)
	{
		MuseGameObject* go = find_game_object(list[i]);
		if (!alive(go) || !go->active_in_hierarchy) continue;
		List<MuseId> targets;
		for (uint32_t c = 0; c < go->components.count; c++) if (is_script(go->components[c])) targets.add(go->components[c]->id);
		for (uint32_t c = 0; c < targets.count; c++)
		{
			MuseMonoBehaviour* b = find_script(targets[c]);
			if (!alive(b) || b->script == NULL) continue;
			const MethodInfo* m = find_method(b->script->klass, name, -1, false);
			if (m == NULL) continue;
			received = true;
			MuseScript* s = b->script;
			if (!invoke(m, muse_managed(b), value, "SendMessage", NULL)) s->failures++;
		}
	}
	if (!received && require_receiver) muse_warn_once("SendMessage sin quien lo reciba", NULL);
	return received;
}

bool muse_invoke_named(Il2CppObject* self, Il2CppClass* klass, const char* name, const char* where)
{
	const MethodInfo* m = klass ? find_method(klass, name, 0, self == NULL) : NULL;
	if (m == NULL) { muse_warn_once("metodo por nombre ausente", where); return false; }
	if (self == NULL) il2cpp_runtime_class_init(m->klass);
	return invoke(m, self, NULL, where, NULL);
}

// ---- Vida de un guion
bool own::usable(const MuseMonoBehaviour* b)
{
	return b->script != NULL && (((Script*)b->script)->is_component ? b->game_object != NULL && b->game_object->active_in_hierarchy : true);
}

namespace
{
struct Bucket { int32_t order; MuseLink head; };
MuseArray<Bucket*> buckets[MUSE_TICK_COUNT];               // por orden de ejecución
const int tick_message[MUSE_TICK_COUNT] = { MUSE_MSG_FixedUpdate, MUSE_MSG_Update, MUSE_MSG_LateUpdate };
MuseArray<MuseId> to_start;
uint32_t arrivals;

Bucket* bucket(int tick, int32_t order)
{
	MuseArray<Bucket*>& list = buckets[tick];
	uint32_t i = 0;
	while (i < list.count && list[i]->order < order) i++;
	if (i < list.count && list[i]->order == order) return list[i];
	Bucket* b = (Bucket*)muse_alloc(sizeof(Bucket), MUSE_MEM_OBJECT);
	b->order = order;
	b->head.next = b->head.previous = &b->head;
	list.push(b, MUSE_MEM_OBJECT);
	for (uint32_t k = list.count - 1; k > i; k--) list[k] = list[k - 1];
	list[i] = b;
	return b;
}

struct Queued { int32_t order; uint32_t arrival; MuseId id; };
bool before(const Queued& a, const Queued& b) { return a.order != b.order ? a.order < b.order : a.arrival < b.arrival; }
}

void own::enable(MuseMonoBehaviour* b)
{
	if (b->running || !b->enabled || !(b->state & MUSE_BEHAVIOUR_AWAKE) || !alive(b) || !usable(b)) return;
	const MuseId id = b->id;
	b->running = true;
	b->arrival = ++arrivals;
	muse_message(b, MUSE_MSG_OnEnable, NULL, NULL);
	b = find_script(id);
	if (b == NULL || !b->running || !((Script*)b->script)->is_component) return;
	for (int t = 0; t < MUSE_TICK_COUNT; t++)
		if (b->script->messages[tick_message[t]] != NULL && b->ticks[t].next == NULL) insert_before(&bucket(t, b->script->order)->head, &b->ticks[t]);
	if (!(b->state & (MUSE_BEHAVIOUR_STARTED | MUSE_BEHAVIOUR_START_QUEUED)))
	{
		if (b->script->messages[MUSE_MSG_Start] == NULL) { b->state |= MUSE_BEHAVIOUR_STARTED; return; }
		b->state |= MUSE_BEHAVIOUR_START_QUEUED;
		to_start.push(id, MUSE_MEM_OBJECT);
	}
}

void own::disable(MuseMonoBehaviour* b)
{
	if (!b->running) return;
	b->running = false;
	for (int t = 0; t < MUSE_TICK_COUNT; t++) unlink(&b->ticks[t]);
	muse_message(b, MUSE_MSG_OnDisable, NULL, NULL);
}

void own::wake(MuseId id)
{
	MuseMonoBehaviour* b = find_script(id);
	if (!alive(b) || !usable(b)) return;
	if (!(b->state & MUSE_BEHAVIOUR_AWAKE))
	{
		b->state |= MUSE_BEHAVIOUR_AWAKE;
		const bool ok = muse_message(b, MUSE_MSG_Awake, NULL, NULL);
		b = find_script(id);
		if (b == NULL) return;
		// Un ScriptableObject sigue como estaba; un componente cuyo Awake falla queda deshabilitado.
		if (!ok && ((Script*)b->script)->is_component) { b->state |= MUSE_BEHAVIOUR_BROKEN; if (b->running) disable(b); b = find_script(id); if (b) b->enabled = false; return; }
	}
	enable(b);
}

void own::farewell(MuseId id)
{
	MuseMonoBehaviour* b = find_script(id);
	if (b == NULL || b->script == NULL) return;
	if (!((Script*)b->script)->is_component) disable(b);
	b = find_script(id);
	if (b == NULL || !(b->state & MUSE_BEHAVIOUR_AWAKE)) return;
	b->state &= ~(uint32_t)MUSE_BEHAVIOUR_AWAKE;          // antes de avisar: su OnDestroy puede destruir al padre y volver aquí
	muse_message(b, MUSE_MSG_OnDestroy, NULL, NULL);
}

void muse_start_pending()
{
	// Un Start puede habilitar otros: también arrancan antes de seguir.
	while (to_start.count != 0)
	{
		List<Queued> batch;
		for (uint32_t i = 0; i < to_start.count; i++)
		{
			MuseMonoBehaviour* b = find_script(to_start[i]);
			if (b == NULL) continue;
			b->state &= ~(uint32_t)MUSE_BEHAVIOUR_START_QUEUED;
			const Queued q = { b->script->order, b->arrival, b->id };
			batch.add(q);
		}
		to_start.count = 0;
		std::sort(batch.data, batch.data + batch.count, before);
		for (uint32_t i = 0; i < batch.count; i++)
		{
			MuseMonoBehaviour* b = find_script(batch[i].id);
			// Si ya no está en marcha, volverá a la cola cuando se habilite.
			if (!alive(b) || !b->running || (b->state & MUSE_BEHAVIOUR_STARTED) || (b->flags & MUSE_OBJECT_PENDING) || (b->game_object->flags & MUSE_OBJECT_PENDING)) continue;
			b->state |= MUSE_BEHAVIOUR_STARTED;
			muse_message(b, MUSE_MSG_Start, NULL, NULL);
		}
	}
}

void muse_tick(int tick)
{
	muse_start_pending();
	MuseArray<Bucket*>& list = buckets[tick];
	bool first = true;
	int32_t last = 0;
	for (;;)
	{
		// Se busca por orden y no por índice: un guion nuevo puede insertar un grupo durante el recorrido.
		Bucket* group = NULL;
		for (uint32_t i = 0; i < list.count && group == NULL; i++) if (first || list[i]->order > last) group = list[i];
		if (group == NULL) return;
		first = false;
		last = group->order;
		// end separa a los que se habiliten durante la pasada; cursor guarda el sitio aunque se vaya el que corre o el siguiente.
		MuseLink end = { NULL, NULL }, cursor = { NULL, NULL };
		insert_before(&group->head, &end);
		for (MuseLink* link = group->head.next; link != &end;)
		{
			insert_before(link->next, &cursor);
			MuseMonoBehaviour* b = (MuseMonoBehaviour*)((char*)(link - tick) - offsetof(MuseMonoBehaviour, ticks));
			if (b->state & MUSE_BEHAVIOUR_STARTED) muse_message(b, tick_message[tick], NULL, NULL);
			link = cursor.next;
			unlink(&cursor);
		}
		unlink(&end);
	}
}

void muse_broadcast(int message, void* argument)
{
	struct Call { int message; void* argument; } call = { message, argument };
	muse_object_each(MUSE_CLASS_MonoBehaviour, [](MuseObject* o, void* user) -> bool
	{
		MuseMonoBehaviour* b = (MuseMonoBehaviour*)o;
		const Call* c = (const Call*)user;
		if (alive(b) && (b->state & MUSE_BEHAVIOUR_AWAKE) && b->game_object != NULL && usable(b)) muse_message(b, c->message, c->argument, NULL);
		return true;
	}, &call);
}

// ---- Tipos nativos
namespace
{
void script_read_base(MuseMonoBehaviour* b, MuseReader* r)
{
	muse_behaviour_read(b, r);
	muse_read_reference(r);            // m_Script: la clase llega por la tabla de tipos del archivo
	b->name = muse_read_string(r, MUSE_MEM_OBJECT);
}

bool script_read(MuseObject* o, MuseReader* r) { script_read_base((MuseMonoBehaviour*)o, r); return !r->failed; }

// Los de un GameObject despiertan en lote, con su orden. Un ScriptableObject no espera a nadie.
void script_awake(MuseObject* o, int)
{
	const MuseMonoBehaviour* b = (MuseMonoBehaviour*)o;
	if (b->script != NULL && !((Script*)b->script)->is_component) wake(b->id);
}

// MonoScript: solo interesa su orden de ejecución.
struct MonoScript : MuseObject { int32_t order; char *assembly, *space, *class_name; };
bool mono_script_read(MuseObject* o, MuseReader* r)
{
	MonoScript* s = (MonoScript*)o;
	s->name = muse_read_string(r, MUSE_MEM_OBJECT);
	s->order = muse_read_i32(r);
	muse_read_bytes(r, 16);            // m_PropertiesHash
	s->class_name = muse_read_string(r, MUSE_MEM_OBJECT);
	s->space = muse_read_string(r, MUSE_MEM_OBJECT);
	s->assembly = muse_read_string(r, MUSE_MEM_OBJECT);
	return muse_read_done(r);
}
void mono_script_awake(MuseObject* o, int)
{
	const MonoScript* s = (MonoScript*)o;
	if (s->order != 0 && s->assembly && s->space && s->class_name) muse_script_set_order(s->assembly, s->space, s->class_name, s->order);
}
void mono_script_destruct(MuseObject* o)
{
	MonoScript* s = (MonoScript*)o;
	muse_free(s->assembly); muse_free(s->space); muse_free(s->class_name);
}

bool init()
{
	static const MuseTypeInfo behaviour = { MUSE_CLASS_MonoBehaviour, "MonoBehaviour", &behaviour_type, sizeof(MuseMonoBehaviour), MUSE_TYPE_COMPONENT | MUSE_TYPE_ENABLED,
		"UnityEngine.CoreModule", "UnityEngine", 0, NULL, script_read, script_awake, NULL, NULL, NULL, NULL };
	static const MuseTypeInfo mono_script = { MUSE_CLASS_MonoScript, "MonoScript", &object_type, sizeof(MonoScript), 0,
		NULL, NULL, 0xb3a168b8e33bdea5ull, NULL, mono_script_read, mono_script_awake, NULL, NULL, NULL, mono_script_destruct };
	muse_type_register(&behaviour);
	muse_type_register(&mono_script);
	return true;
}

// Orden de ejecución: MonoManager.m_Scripts lista los MonoScript del programa. Se cargan, dejan su orden al despertar y se sueltan.
bool settings()
{
	MuseReader r;
	if (muse_settings_read(MUSE_CLASS_MonoManager, &r) == NULL) { muse_warn_once("sin MonoManager: orden de ejecucion por atributos", NULL); return true; }
	List<MuseId> ids;
	const uint32_t n = muse_read_count(&r, 12);
	for (uint32_t i = 0; i < n; i++) if (MuseId id = muse_read_reference(&r)) ids.add(id);
	if (!muse_load_now(ids.data, ids.count)) muse_warn_once("MonoScript sin leer", NULL);
	uint32_t loaded = 0;
	for (uint32_t i = 0; i < ids.count; i++) loaded += muse_object_find(ids[i]) != NULL;
	muse_object_destroy_set(ids.data, ids.count);
	MUSE_LOG("guiones: MonoScript=%u leidos=%u con orden propio=%u", n, loaded, orders.count);
	return true;
}

void report()
{
	uint32_t failed = 0;
	for (uint32_t i = 0; i < scripts.size; i++) if (scripts.slots[i].key != NULL && scripts.slots[i].value->failures != 0) failed++;
	MUSE_LOG("guiones: clases=%u con fallos=%u excepciones=%u corrutinas=%u", scripts.count, failed, exceptions, muse_coroutine_count());
	muse_coroutine_report();
}
}

const MuseModule muse_module_script = { "script", init, settings, NULL, report, NULL };
