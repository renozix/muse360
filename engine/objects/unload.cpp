// Limpieza de recursos: marca lo que sostienen las escenas y C#, y suelta lo demás.
#include "private.h"

using namespace own;

namespace
{
MuseArray<void (*)(MuseVisitor*)> extra_roots;

// Desde begin hasta end los demás hilos están parados: nada de aquí reserva memoria. La pila tiene sitio para todos los
// objetos y cada uno entra como mucho una vez, al marcarse.
struct Marker : MuseVisitor
{
	List<MuseObject*> stack;
	void* liveness;
	uint32_t seen, mix;             // cuántos y cuáles, para comparar dos recorridos

	void mark(MuseObject* o)
	{
		if (o == NULL || (o->flags & MUSE_OBJECT_MARK) || stack.count == stack.capacity) return;
		o->flags |= MUSE_OBJECT_MARK;
		stack.data[stack.count++] = o;
		seen++;
		mix += (uint32_t)o->id * 2654435761u;
	}
	void drain()
	{
		while (stack.count != 0)
		{
			MuseObject* o = stack.data[--stack.count];
			if (void (*f)(MuseObject*, MuseVisitor*) = functions(o)->visit) f(o, this);
			// Los campos de un guion, sean o no serializables. Lo que encuentra vuelve por found, que solo apila.
			if (is_script(o) && o->root != 0) il2cpp_unity_liveness_calculation_from_root(muse_root_get(o->root), liveness);
		}
	}
};

void found(Il2CppObject** objects, int count, void* user) { for (int i = 0; i < count; i++) ((Marker*)user)->mark(muse_native(objects[i])); }
void world_changed() { }

bool is_resource(const MuseObject* o)
{
	if (o->type->class_id == MUSE_CLASS_AssetBundle) return false;
	return (o->type->flags & MUSE_TYPE_ASSET) || (is_script(o) && ((MuseMonoBehaviour*)o)->script != NULL && !((Script*)((MuseMonoBehaviour*)o)->script)->is_component);
}
}

bool muse_unload_check;
extern "C" int muse_liveness_plain __attribute__((weak));

void muse_unload_add_roots(void (*visit)(MuseVisitor* visitor)) { extra_roots.push(visit, MUSE_MEM_MISC); }

// Marca y devuelve cuántos objetos se han marcado.
static uint32_t mark_all(uint32_t* mix)
{
	Marker m;
	m.seen = m.mix = 0;
	m.visit = [](MuseVisitor* v, MuseId id) { ((Marker*)v)->mark(muse_object_find(id)); };
	m.stack.reserve(muse_object_count(0) + 1, MUSE_MEM_MISC);

	// Raíces que hay que recoger con el mundo en marcha: lo que C# guarda en GCHandle y las raíces sueltas del motor, como
	// los enumeradores de las corrutinas.
	struct Held { Il2CppClass* base; List<Il2CppObject*> list; Marker* marker; } held;
	held.base = muse_type_class(&object_type);
	held.marker = &m;
	il2cpp_gchandle_foreach_get_target([](void* target, void* user)
	{
		Held* h = (Held*)user;
		Il2CppObject* o = (Il2CppObject*)target;
		if (o == NULL) return;
		if (il2cpp_class_is_subclass_of(il2cpp_object_get_class(o), h->base, false)) h->marker->mark(muse_native(o));
		h->list.add(o);
	}, &held);
	each_loose_root([](Il2CppObject* o, void* user) { ((Held*)user)->list.add(o); }, &held);

	const uint32_t expected = 131072;   // con 65536 la lista crecía a mitad: soltaba el mundo, desmarcaba y volvía a marcar todo
	m.liveness = il2cpp_unity_liveness_calculation_begin(held.base, (int)expected, found, &m, world_changed, world_changed);
	muse_object_each(0, [](MuseObject* o, void* user) -> bool
	{
		const bool in_scene = o->type->class_id == MUSE_CLASS_GameObject && ((MuseGameObject*)o)->scene != 0;
		if (in_scene || (o->type->flags & MUSE_TYPE_SETTINGS) || (o->flags & 32 /* HideFlags.DontUnloadUnusedAsset */)) ((Marker*)user)->mark(o);
		return true;
	}, &m);
	for (uint32_t i = 0; i < extra_roots.count; i++) extra_roots[i](&m);
	m.drain();
	il2cpp_unity_liveness_calculation_from_statics(m.liveness);
	m.drain();
	for (uint32_t i = 0; i < held.list.count; i++) { il2cpp_unity_liveness_calculation_from_root(held.list[i], m.liveness); m.drain(); }
	il2cpp_unity_liveness_calculation_end(m.liveness);
	*mix = m.mix;
	return m.seen;
}

uint32_t muse_object_unload_unused()
{
	uint32_t mix, plain_mix;
	const int64_t from = muse_time_us();
	uint32_t seen = mark_all(&mix);
	const int64_t took = muse_time_us() - from;
	if (muse_unload_check && &muse_liveness_plain != NULL)
	{
		// Prueba: el recorrido lento de il2cpp tiene que marcar lo mismo.
		muse_object_each(0, [](MuseObject* o, void*) -> bool { o->flags &= ~(uint32_t)MUSE_OBJECT_MARK; return true; }, NULL);
		muse_liveness_plain = 1;
		const uint32_t plain = mark_all(&plain_mix);
		muse_liveness_plain = 0;
		MUSE_LOG("limpieza: marcados=%u de %u en %u ms; %s", (unsigned)seen, (unsigned)muse_object_count(0), (unsigned)(took / 1000), seen == plain && mix == plain_mix ? "igual que el recorrido lento" : "FALLO: el recorrido lento marca otra cosa");
	}
	List<MuseId> unused;
	muse_object_each(0, [](MuseObject* o, void* user) -> bool
	{
		const bool marked = (o->flags & MUSE_OBJECT_MARK) != 0;
		o->flags &= ~(uint32_t)MUSE_OBJECT_MARK;
		if (marked || !alive(o)) return true;
		const MuseGameObject* go = o->type->class_id == MUSE_CLASS_GameObject ? (MuseGameObject*)o : NULL;
		// De un prefab basta la raíz: marcar cualquier parte suya la marca entera.
		if (go ? go->scene == 0 && (go->transform == NULL || go->transform->parent == NULL) : is_resource(o)) ((List<MuseId>*)user)->add(o->id);
		return true;
	}, &unused);
	muse_object_destroy_set(unused.data, unused.count);
	return unused.count;
}
