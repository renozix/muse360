// Corrutinas e Invoke.
#include "private.h"

using namespace own;

namespace
{
enum Kind { KIND_NEXT = 1, KIND_SECONDS, KIND_FIXED, KIND_END, KIND_COROUTINE, KIND_OPERATION, KIND_NESTED };

struct Coroutine
{
	MuseLink wait;                     // cola en la que espera; debe ser el primer campo
	MuseLink sibling;                  // las de su guion
	MuseLink waiters;                  // las que esperan a que esta acabe
	Coroutine* nested;                 // la que lanzó con yield return de otro enumerador: se corta con ella
	MuseId owner, operation;
	uint32_t root, frame, users;       // usuarios: estar en marcha y el objeto gestionado
	double due;
	char* method;
	bool done;
};

MuseLink updates, fixed_steps, frame_ends, operations;     // cabezas; se cierran sobre sí mismas al iniciar el uso
uint32_t running;

MuseLink* queue(MuseLink* head) { if (head->next == NULL) head->next = head->previous = head; return head; }
inline Coroutine* of_sibling(MuseLink* link) { return (Coroutine*)((char*)link - offsetof(Coroutine, sibling)); }

void drop(Coroutine* c)
{
	if (--c->users != 0) return;
	while (c->waiters.next != &c->waiters) unlink(c->waiters.next);
	muse_free(c->method);
	muse_free(c);
}

struct Hold
{
	Coroutine* c;
	explicit Hold(Coroutine* c_) : c(c_) { c->users++; }
	~Hold() { drop(c); }
};

void advance(Coroutine* c);

void end(Coroutine* c, bool resume)
{
	if (c->done) return;
	Hold hold(c);
	c->done = true;
	unlink(&c->wait);
	unlink(&c->sibling);
	muse_root_free(c->root);
	c->root = 0;
	running--;
	if (c->nested != NULL) { Coroutine* n = c->nested; c->nested = NULL; end(n, false); drop(n); }
	drop(c);                           // el uso de estar en marcha
	// La que esperaba sigue en el acto. Si esta se cortó o lanzó, se queda esperando para siempre, como en Unity.
	while (resume && c->waiters.next != &c->waiters)
	{
		Coroutine* next = (Coroutine*)c->waiters.next;
		unlink(&next->wait);
		advance(next);
	}
}

int kind_of(Il2CppClass* klass)
{
	static Table<Il2CppClass*, int> kinds;
	if (int* known = kinds.find(klass)) return *known;
	static const struct { const char* name; int kind; } names[] =
		{ { "WaitForSeconds", KIND_SECONDS }, { "WaitForFixedUpdate", KIND_FIXED }, { "WaitForEndOfFrame", KIND_END }, { "Coroutine", KIND_COROUTINE }, { "AsyncOperation", KIND_OPERATION } };
	const Il2CppImage* core = il2cpp_assembly_get_image(il2cpp_domain_assembly_open(il2cpp_domain_get(), "UnityEngine.CoreModule"));
	int kind = KIND_NEXT;
	for (uint32_t i = 0; i < sizeof(names) / sizeof(names[0]) && kind == KIND_NEXT; i++)
		if (il2cpp_class_is_subclass_of(klass, il2cpp_class_from_name(core, "UnityEngine", names[i].name), false)) kind = names[i].kind;
	if (kind == KIND_NEXT && il2cpp_class_is_assignable_from(il2cpp_class_from_name(il2cpp_get_corlib(), "System.Collections", "IEnumerator"), klass)) kind = KIND_NESTED;
	return kinds.put(klass) = kind;
}

// La cola de Update va por plazo: el recorrido se para en el primero que no ha vencido.
void wait_until(Coroutine* c, double due)
{
	c->due = due;
	c->frame = muse_clock.frame;
	MuseLink* at = queue(&updates);
	while (at->previous != &updates && ((Coroutine*)at->previous)->due > due) at = at->previous;
	insert_before(at, &c->wait);
}

Coroutine* create(MuseMonoBehaviour* owner, Il2CppObject* enumerator, const char* method)
{
	Coroutine* c = (Coroutine*)muse_alloc(sizeof(Coroutine), MUSE_MEM_OBJECT);
	c->owner = owner->id;
	c->root = muse_root_new(enumerator);
	c->users = 1;
	c->waiters.next = c->waiters.previous = &c->waiters;
	c->method = method ? muse_strdup(method, MUSE_MEM_OBJECT) : NULL;
	if (owner->coroutines == NULL)
	{
		MuseLink* head = (MuseLink*)muse_alloc(sizeof(MuseLink), MUSE_MEM_OBJECT);
		owner->coroutines = queue(head);
	}
	insert_before((MuseLink*)owner->coroutines, &c->sibling);
	running++;
	return c;
}

void wait_for(Coroutine* c, Il2CppObject* value)
{
	switch (value ? kind_of(il2cpp_object_get_class(value)) : KIND_NEXT)
	{
	case KIND_SECONDS: wait_until(c, muse_clock.time + muse_get<muse_fields::WaitForSeconds_m_Seconds>(value)); return;
	case KIND_FIXED: insert_before(queue(&fixed_steps), &c->wait); return;
	case KIND_END: insert_before(queue(&frame_ends), &c->wait); return;
	case KIND_COROUTINE:
	{
		Coroutine* other = (Coroutine*)muse_get<muse_fields::Coroutine_m_Ptr>(value);
		if (other == NULL || other->done || other == c) break;
		insert_before(&other->waiters, &c->wait);
		return;
	}
	case KIND_OPERATION:
	{
		MuseOperation* op = muse_operation_of(value);
		if (op == NULL || op->state == MUSE_OP_DONE) break;
		c->operation = op->id;
		insert_before(queue(&operations), &c->wait);
		return;
	}
	case KIND_NESTED:
	{
		MuseMonoBehaviour* owner = find_script(c->owner);
		Coroutine* n = create(owner, value, NULL);
		Hold hold(n);
		advance(n);
		if (c->done) { end(n, false); return; }            // el tramo interior pudo cortar a la exterior
		if (n->done) break;
		n->users++;
		c->nested = n;
		insert_before(&n->waiters, &c->wait);
		return;
	}
	}
	wait_until(c, muse_clock.time);
}

void advance(Coroutine* c)
{
	Hold hold(c);
	if (c->nested != NULL) { Coroutine* n = c->nested; c->nested = NULL; drop(n); }
	bool more = false;
	Il2CppObject* value = NULL;
	const bool ok = muse_guard("corrutina", [&]
	{
		Il2CppObject* enumerator = muse_root_get(c->root);
		muse_call_SetupCoroutine_InvokeMoveNext(enumerator, (intptr_t)&more);
		if (!more || c->done) return;
		static const MethodInfo* current = il2cpp_class_get_method_from_name(il2cpp_class_from_name(il2cpp_get_corlib(), "System.Collections", "IEnumerator"), "get_Current", 0);
		const MethodInfo* m = il2cpp_object_get_virtual_method(enumerator, current);
		value = ((Il2CppObject* (*)(Il2CppObject*, const MethodInfo*))m->methodPointer)(enumerator, m);
	});
	if (c->done) return;               // se cortó a sí misma, o su guion se fue
	if (!ok || !more) end(c, ok); else wait_for(c, value);
}

Coroutine* start(MuseMonoBehaviour* owner, Il2CppObject* enumerator, const char* method)
{
	if (!alive(owner) || enumerator == NULL) return NULL;
	if (owner->game_object == NULL || !owner->game_object->active_in_hierarchy) { muse_warn_once("corrutina en un GameObject inactivo", NULL); return NULL; }
	Coroutine* c = create(owner, enumerator, method);
	c->users++;                        // el que llama
	advance(c);
	return c;
}

void stop_where(MuseMonoBehaviour* owner, bool (*match)(Coroutine* c, void* user), void* user)
{
	MuseLink* head = owner ? (MuseLink*)owner->coroutines : NULL;
	if (head == NULL) return;
	for (MuseLink* link = head->next; link != head;)
	{
		Coroutine* c = of_sibling(link);
		if (!match(c, user)) { link = link->next; continue; }
		end(c, false);
		link = head->next;             // cortar una puede llevarse a la que lanzó
	}
}

// Da una vuelta a la cola sin contar a las que entren durante la pasada.
template<class F> void sweep(MuseLink* head, F due)
{
	MuseLink stop = { NULL, NULL }, cursor = { NULL, NULL };
	insert_before(queue(head), &stop);
	for (MuseLink* link = head->next; link != &stop;)
	{
		Coroutine* c = (Coroutine*)link;
		if (!due(c)) { link = link->next; continue; }
		insert_before(link->next, &cursor);
		unlink(link);
		advance(c);
		link = cursor.next;
		unlink(&cursor);
	}
	unlink(&stop);
}
}

Il2CppObject* muse_coroutine_start(MuseMonoBehaviour* owner, Il2CppObject* enumerator, const char* method)
{
	Coroutine* c = start(owner, enumerator, method);
	if (c == NULL) return NULL;
	static Il2CppClass* klass = il2cpp_class_from_name(il2cpp_assembly_get_image(il2cpp_domain_assembly_open(il2cpp_domain_get(), "UnityEngine.CoreModule")), "UnityEngine", "Coroutine");
	Il2CppObject* managed = il2cpp_object_new(klass);
	muse_set<muse_fields::Coroutine_m_Ptr>(managed, (intptr_t)c);          // hereda el uso del que llama
	return managed;
}

void muse_coroutine_stop_all(MuseMonoBehaviour* owner) { stop_where(owner, [](Coroutine*, void*) { return true; }, NULL); }

void muse_coroutine_resume(int when)
{
	if (when == MUSE_RESUME_FIXED) return sweep(&fixed_steps, [](Coroutine*) { return true; });
	if (when == MUSE_RESUME_END_OF_FRAME) return sweep(&frame_ends, [](Coroutine*) { return true; });
	// Por plazo, y a igualdad en el orden de llegada. Las que se pausen ahora llevan el fotograma actual y esperan al siguiente.
	// Se vuelve siempre al principio porque una pausa nueva puede colarse delante de la marca de fin.
	MuseLink* head = queue(&updates);
	for (MuseLink* link = head->next; link != head && ((Coroutine*)link)->due <= muse_clock.time;)
	{
		Coroutine* c = (Coroutine*)link;
		if (c->frame == muse_clock.frame) { link = link->next; continue; }
		unlink(link);
		advance(c);
		link = head->next;
	}
}

void muse_coroutine_operation_done(MuseId operation) { sweep(&operations, [=](Coroutine* c) { return c->operation == operation; }); }
uint32_t muse_coroutine_count() { return running; }

// ---- Invoke
namespace
{
struct Invoke { uint32_t serial; MuseId owner; char* method; double due; float repeat; };
MuseArray<Invoke> invokes;
uint32_t last_invoke;

Invoke* invoke_find(uint32_t serial)
{
	for (uint32_t i = 0; i < invokes.count; i++) if (invokes[i].serial == serial) return &invokes[i];
	return NULL;
}

// method NULL: todos los del guion. Devuelve cuántos había.
uint32_t invoke_each(MuseId owner, const char* method, bool remove)
{
	uint32_t found = 0;
	for (uint32_t i = 0; i < invokes.count;)
	{
		if (invokes[i].owner != owner || (method != NULL && strcmp(invokes[i].method, method) != 0)) { i++; continue; }
		found++;
		if (!remove) { i++; continue; }
		muse_free(invokes[i].method);
		invokes.remove(i);
	}
	return found;
}

struct Name
{
	char* text;
	explicit Name(Il2CppString* s) : text(muse_string_dup(s, MUSE_MEM_MISC)) { }
	~Name() { muse_free(text); }
};
}

void muse_invoke_run(double time)
{
	struct Due { double when; uint32_t serial; };
	List<Due> ready;
	for (uint32_t i = 0; i < invokes.count; i++) if (invokes[i].due <= time) { const Due d = { invokes[i].due, invokes[i].serial }; ready.add(d); }
	std::sort(ready.data, ready.data + ready.count, [](const Due& a, const Due& b) { return a.when != b.when ? a.when < b.when : a.serial < b.serial; });
	for (uint32_t i = 0; i < ready.count; i++)
	{
		Invoke* v = invoke_find(ready[i].serial);
		if (v == NULL) continue;       // otro lo canceló en esta pasada
		MuseMonoBehaviour* b = find_script(v->owner);
		const MethodInfo* m = alive(b) && b->script ? find_method(b->script->klass, v->method, 0, false) : NULL;
		if (m == NULL) muse_warn_once("Invoke de un metodo ausente", NULL);
		if (v->repeat > 0) v->due += v->repeat;
		else { muse_free(v->method); invokes.remove((uint32_t)(v - invokes.data)); }
		MuseScript* script = b ? b->script : NULL;
		if (m != NULL && !invoke(m, muse_managed(b), NULL, "Invoke", NULL)) script->failures++;
	}
}

void own::script_stop(MuseMonoBehaviour* script) { muse_coroutine_stop_all(script); }
void own::script_forget(MuseMonoBehaviour* script)
{
	muse_coroutine_stop_all(script);
	muse_free(script->coroutines);
	script->coroutines = NULL;
	if (invokes.count != 0) invoke_each(script->id, NULL, true);
}

// ---- Llamadas
Il2CppObject* muse_MonoBehaviour_StartCoroutineManaged2(Il2CppObject* self, Il2CppObject* enumerator) { return muse_coroutine_start(self_script(self), enumerator, NULL); }

Il2CppObject* muse_MonoBehaviour_StartCoroutineManaged(Il2CppObject* self, Il2CppString* methodName, Il2CppObject* value)
{
	MuseMonoBehaviour* b = self_script(self);
	Name name(methodName);
	const MethodInfo* m = find_method(b->script->klass, name.text, value ? 1 : -1, false);
	if (m == NULL) { muse_warn_once("StartCoroutine de un metodo ausente", NULL); return NULL; }
	Il2CppObject* started = NULL;
	invoke(m, self, value, "StartCoroutine", &started);
	return started;
}

void muse_MonoBehaviour_StopCoroutineManaged(Il2CppObject* self, Il2CppObject* routine)
{
	MuseMonoBehaviour* b = self_script(self);
	Coroutine* c = routine ? (Coroutine*)muse_get<muse_fields::Coroutine_m_Ptr>(routine) : NULL;
	if (c != NULL && !c->done && c->owner == b->id) end(c, false);
}

void muse_MonoBehaviour_StopCoroutineFromEnumeratorManaged(Il2CppObject* self, Il2CppObject* routine)
{
	stop_where(self_script(self), [](Coroutine* c, void* user) { return muse_root_get(c->root) == (Il2CppObject*)user; }, routine);
}

void muse_MonoBehaviour_StopCoroutine(Il2CppObject* self, Il2CppString* methodName)
{
	MuseMonoBehaviour* b = self_script(self);
	Name name(methodName);
	stop_where(b, [](Coroutine* c, void* user) { return c->method != NULL && strcmp(c->method, (const char*)user) == 0; }, name.text);
}

void muse_MonoBehaviour_StopAllCoroutines(Il2CppObject* self) { muse_coroutine_stop_all(self_script(self)); }

// Llega del hilo de los finalizadores: la cuenta de usos es del principal.
void muse_Coroutine_ReleaseCoroutine(intptr_t ptr) { if (ptr) muse_defer([](void* c) { drop((Coroutine*)c); }, (void*)ptr); }

void muse_MonoBehaviour_InvokeDelayed(Il2CppObject* self_, Il2CppString* methodName, float time, float repeatRate)
{
	const Invoke v = { ++last_invoke, self_script(self_)->id, muse_string_dup(methodName, MUSE_MEM_OBJECT), muse_clock.time + time, repeatRate };
	invokes.push(v, MUSE_MEM_MISC);
}
void muse_MonoBehaviour_CancelInvoke(Il2CppObject* self_, Il2CppString* methodName) { const MuseId id = self_script(self_)->id; Name name(methodName); invoke_each(id, name.text, true); }
void muse_MonoBehaviour_Internal_CancelInvokeAll(Il2CppObject* self_) { invoke_each(self_script(self_)->id, NULL, true); }
bool muse_MonoBehaviour_IsInvoking(Il2CppObject* self_, Il2CppString* methodName) { const MuseId id = self_script(self_)->id; Name name(methodName); return invoke_each(id, name.text, false) != 0; }
bool muse_MonoBehaviour_Internal_IsInvokingAll(Il2CppObject* self_) { return invoke_each(self_script(self_)->id, NULL, false) != 0; }

void muse_coroutine_report()
{
	static const char* const kinds[] = { "una operacion", "WaitForFixedUpdate", "un fotograma o un tiempo", "WaitForEndOfFrame" };
	MuseLink* const heads[] = { &operations, &fixed_steps, &updates, &frame_ends };
	for (int k = 0; k < 4; k++)
		for (MuseLink* l = queue(heads[k])->next; l != heads[k]; l = l->next)
		{
			const Coroutine* c = (const Coroutine*)l;
			Il2CppObject* body = muse_root_get(c->root);
			if (body == NULL) continue;
			Il2CppClass* klass = il2cpp_object_get_class(body);
			// El compilador de C# guarda el paso en un campo que acaba en "state".
			int32_t step = -99;
			void* at = NULL;
			while (FieldInfo* f = il2cpp_class_get_fields(klass, &at)) if (strstr(il2cpp_field_get_name(f), "state") != NULL && il2cpp_type_get_type(il2cpp_field_get_type(f)) == IL2CPP_TYPE_I4) il2cpp_field_get_value(body, f, &step);
			MUSE_LOG("  corrutina de %s tipo %08x paso %d: espera %s", il2cpp_image_get_name(il2cpp_class_get_image(klass)), (unsigned)klass->token, step, kinds[k]);
		}
}
