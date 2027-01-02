// Prueba del paquete con guiones reales de UnityEngine.UI y objetos creados por código.
#include "common.h"
#include "muse_ui.h"
#include "muse_serial.h"

// ---- Mensajes apuntados
namespace
{
struct Event { char who; int message; };
List<Event>* events;
Table<Il2CppObject*, int>* names;      // objeto gestionado a letra
int throwing_message = -1;
char throwing_name;
void (*on_event)(char who, int message);

void clear_events() { events->count = 0; }

template<int M> void record(Il2CppObject* self, const MethodInfo*)
{
	const int* who = names->find(self);
	const Event e = { (char)(who ? *who : '?'), M };
	events->add(e);
	if (on_event) on_event(e.who, M);
	if (M == throwing_message && e.who == throwing_name) muse_throw("System", "InvalidOperationException", "prueba");
}
typedef void (*Recorder)(Il2CppObject*, const MethodInfo*);
template<int M> struct Fill { static void go(Recorder* r) { r[M] = record<M>; Fill<M - 1>::go(r); } };
template<> struct Fill<-1> { static void go(Recorder*) { } };

const char* message_name(int m)
{
	static const char* const n[] = {
#define X(name, args) #name,
		MUSE_MESSAGES(X)
#undef X
	};
	return n[m];
}

// Cambia los mensajes de una clase real por los que apuntan. args 0: los de uno y dos parámetros no hacen falta aquí.
MuseScript* patch(Il2CppClass* k, int32_t order)
{
	static Recorder recorders[MUSE_MSG_COUNT];
	Fill<MUSE_MSG_COUNT - 1>::go(recorders);
	MuseScript* s = muse_script_of(k);
	static MethodInfo* fakes;
	if (fakes == NULL)
	{
		const MethodInfo* model = il2cpp_class_get_method_from_name(ui("LayoutElement"), "OnEnable", 0);
		fakes = (MethodInfo*)muse_alloc(MUSE_MSG_COUNT * sizeof(MethodInfo), MUSE_MEM_MISC);
		for (int i = 0; i < MUSE_MSG_COUNT; i++) { fakes[i] = *model; fakes[i].name = message_name(i); fakes[i].methodPointer = (Il2CppMethodPointer)recorders[i]; }
	}
	for (int i = 0; i < MUSE_MSG_COUNT; i++) s->messages[i] = &fakes[i];
	s->start_is_coroutine = false;
	s->order = order;
	return s;
}

// "a:Awake a:OnEnable ..." con las letras y los mensajes que interesan.
void expect(const char* title, const char* text, const char* skip = "OnTransformChildrenChanged OnTransformParentChanged OnBeforeTransformParentChanged OnRectTransformDimensionsChange")
{
	uint32_t i = 0;
	bool ok = true;
	const char* p = text;
	for (; i < events->count; i++)
	{
		const char* m = message_name((*events)[i].message);
		if (strstr(skip, m) != NULL) continue;
		while (*p == ' ') p++;
		const size_t n = strlen(m);
		if (p[0] != (*events)[i].who || p[1] != ':' || strncmp(p + 2, m, n) != 0 || (p[2 + n] != ' ' && p[2 + n] != 0)) { ok = false; break; }
		p += 2 + n;
	}
	while (*p == ' ') p++;
	ok = ok && *p == 0;
	if (check(ok, title)) return;
	MUSE_LOG("  se esperaba %s", text);
	for (uint32_t k = 0; k < events->count; k++) MUSE_LOG("  %u %c:%s", k, (*events)[k].who, message_name((*events)[k].message));
}

MuseGameObject* object(const char* name, MuseGameObject* parent = NULL)
{
	MuseGameObject* go = muse_game_object_new(name, 0);
	if (parent) muse_transform_set_parent(go->transform, parent->transform, false);
	return go;
}
MuseMonoBehaviour* add_named(MuseGameObject* go, Il2CppClass* k, char letter)
{
	// Awake corre dentro de AddComponent: la letra se pone antes, con el objeto apagado.
	const bool active = go->active_self;
	const MuseId id = go->id;
	if (active) muse_game_object_set_active(go, false);
	MuseMonoBehaviour* b = (MuseMonoBehaviour*)muse_component_add(go, k);
	if (b != NULL) names->put(muse_managed(b)) = letter;
	if (active) muse_game_object_set_active(find_game_object(id), true);
	return b;
}

// ---- Orden de mensajes
void test_order()
{
	Il2CppClass *early = ui("ContentSizeFitter"), *plain = ui("LayoutElement"), *late = ui("ToggleGroup");
	patch(early, -100); patch(plain, 0); patch(late, 50);
	clear_events();
	MuseGameObject* root = object("raiz");
	muse_game_object_set_active(root, false);
	MuseGameObject* child = object("hijo", root);
	MuseMonoBehaviour* a = add_named(root, late, 'a');
	MuseMonoBehaviour* b = add_named(root, plain, 'b');
	MuseMonoBehaviour* c = add_named(child, early, 'c');
	MuseMonoBehaviour* d = add_named(child, plain, 'd');
	muse_behaviour_set_enabled(d, false);
	expect("inactivo no recibe nada", "");
	muse_game_object_set_active(root, true);
	expect("Awake seguido de OnEnable por orden de ejecucion", "c:Awake c:OnEnable b:Awake b:OnEnable d:Awake a:Awake a:OnEnable");
	clear_events();
	frame(0.02f);
	expect("primer fotograma", "c:Start b:Start a:Start c:FixedUpdate b:FixedUpdate a:FixedUpdate c:Update b:Update a:Update c:LateUpdate b:LateUpdate a:LateUpdate");
	clear_events();
	muse_behaviour_set_enabled(d, true);
	expect("habilitar", "d:OnEnable");
	clear_events();
	muse_tick(MUSE_TICK_UPDATE);
	expect("Start antes del primer Update", "d:Start c:Update b:Update d:Update a:Update");
	clear_events();
	muse_behaviour_set_enabled(b, false);
	muse_behaviour_set_enabled(b, true);
	muse_tick(MUSE_TICK_UPDATE);
	expect("volver a habilitar lo manda al final de su grupo y no repite Start", "b:OnDisable b:OnEnable c:Update d:Update b:Update a:Update");
	clear_events();

	throwing_message = MUSE_MSG_Update; throwing_name = 'c';
	const uint32_t before = muse_exception_count();
	muse_tick(MUSE_TICK_UPDATE);
	throwing_message = -1;
	expect("una excepcion en Update no corta a los demas", "c:Update d:Update b:Update a:Update");
	CHECK(muse_exception_count() == before + 1 && c->script->failures == 1);
	clear_events();

	// Awake que lanza: deshabilitado y sin OnEnable.
	throwing_message = MUSE_MSG_Awake; throwing_name = 'e';
	MuseGameObject* bad = object("malo");
	MuseMonoBehaviour* e = add_named(bad, plain, 'e');
	throwing_message = -1;
	expect("Awake que lanza", "e:Awake");
	CHECK(!e->enabled && (e->state & MUSE_BEHAVIOUR_BROKEN));
	muse_object_destroy_now(bad, false);
	clear_events();

	muse_game_object_set_active(child, false);
	expect("apagar una rama", "c:OnDisable d:OnDisable");
	clear_events();
	muse_game_object_set_active(child, true);
	expect("encenderla no repite Awake", "c:OnEnable d:OnEnable");
	clear_events();
	bool quit = true;
	muse_broadcast(MUSE_MSG_OnApplicationQuit, &quit);
	expect("a todos", "a:OnApplicationQuit b:OnApplicationQuit c:OnApplicationQuit d:OnApplicationQuit");
	clear_events();
	muse_object_destroy(a, 0);
	expect("Destroy no destruye en el acto", "");
	CHECK(alive(a) && muse_object_find(a->id) == a);
	frame(0.02f);
	expect("Destroy al empezar el fotograma siguiente", "a:OnDisable a:OnDestroy c:FixedUpdate b:FixedUpdate d:FixedUpdate c:Update b:Update d:Update c:LateUpdate b:LateUpdate d:LateUpdate");
	clear_events();
	muse_object_destroy_now(root, false);
	expect("destruir la rama: primero OnDisable, luego OnDestroy", "b:OnDisable c:OnDisable d:OnDisable b:OnDestroy c:OnDestroy d:OnDestroy");
	clear_events();
}

// Un guion que destruye, apaga y crea durante los mensajes.
MuseId target;
MuseGameObject* made;
void test_reentry()
{
	Il2CppClass *one = ui("LayoutElement"), *two = ui("ToggleGroup");
	patch(one, 0); patch(two, 0);
	MuseGameObject *x = object("x"), *y = object("y"), *z = object("z");
	add_named(x, one, 'x'); add_named(y, one, 'y'); add_named(z, two, 'z');
	frame(0.02f);
	clear_events();
	target = y->id;
	on_event = [](char who, int m) { if (who == 'x' && m == MUSE_MSG_Update) { muse_object_destroy_now(muse_object_find(target), false); on_event = NULL; } };
	muse_tick(MUSE_TICK_UPDATE);
	expect("destruir al siguiente durante Update", "x:Update y:OnDisable y:OnDestroy z:Update");
	CHECK(muse_object_find(target) == NULL);
	clear_events();
	target = x->id;
	on_event = [](char who, int m) { if (who == 'x' && m == MUSE_MSG_Update) { muse_object_destroy_now(muse_object_find(target), false); on_event = NULL; } };
	muse_tick(MUSE_TICK_UPDATE);
	expect("destruirse a si mismo durante Update", "x:Update x:OnDisable x:OnDestroy z:Update");
	clear_events();
	on_event = [](char who, int m) { if (who == 'z' && m == MUSE_MSG_Update) { on_event = NULL; made = object("nuevo"); add_named(made, ui("LayoutElement"), 'n'); } };
	muse_tick(MUSE_TICK_UPDATE);
	expect("lo creado durante Update espera al siguiente", "z:Update n:Awake n:OnEnable");
	clear_events();
	muse_tick(MUSE_TICK_UPDATE);
	expect("y entonces arranca", "n:Start z:Update n:Update");
	clear_events();
	// OnDisable puede ser el primero en pedir desde C# el GameObject que se destruye.
	MuseGameObject* fresh = object("sin pedir");
	add_named(fresh, two, 'f');
	target = fresh->id;
	static bool given, seen_active;
	given = false; seen_active = true;
	on_event = [](char who, int m) { if (who == 'f' && m == MUSE_MSG_OnDisable) { MuseGameObject* g = (MuseGameObject*)muse_object_find(target); given = muse_managed(g) != NULL; seen_active = g->active_in_hierarchy; on_event = NULL; } };
	muse_object_destroy_now(fresh, false);
	CHECK(given && !seen_active && muse_object_find(target) == NULL);
	clear_events();
	// Apagarse en Awake: ni OnEnable ni Start, y el siguiente despierta igual.
	MuseGameObject* p = object("p");
	muse_game_object_set_active(p, false);
	MuseGameObject* q = object("q", p);
	add_named(q, one, 'q'); add_named(p, two, 'p');
	muse_script_of(two)->order = 10;
	target = q->id;
	on_event = [](char who, int m) { if (who == 'q' && m == MUSE_MSG_Awake) { on_event = NULL; muse_game_object_set_active(find_game_object(target), false); } };
	muse_game_object_set_active(p, true);
	frame(0.02f);
	expect("apagarse en Awake", "q:Awake p:Awake p:OnEnable p:Start", "FixedUpdate LateUpdate Update");
	MuseObject* all[] = { made, z, p };
	for (int i = 0; i < 3; i++) muse_object_destroy_now(all[i], false);
	on_event = NULL;
	clear_events();
}

// ---- Nulo falso
bool is_null(Il2CppObject* o)
{
	Il2CppObject* none = NULL;
	const MethodInfo* m = il2cpp_class_get_method_from_name(core("Object"), "op_Equality", 2);
	void* args[2] = { o, none };
	Il2CppException* e = NULL;
	Il2CppObject* r = il2cpp_runtime_invoke(m, NULL, args, &e);
	return e == NULL && *(bool*)il2cpp_object_unbox(r);
}

void test_false_null()
{
	Il2CppClass* k = ui("LayoutElement");
	MuseGameObject* go = object("nulo");
	const uint32_t roots = muse_root_count();
	Il2CppObject* managed = muse_managed(go);
	CHECK(muse_root_count() == roots + 1 && muse_managed(go) == managed && muse_native(managed) == go);
	const uint32_t pin = muse_root_new(managed);
	MuseComponent* c = muse_component_add(go, k);
	Il2CppObject* component = muse_managed(c);
	const uint32_t pin2 = muse_root_new(component);
	CHECK(!is_null(managed) && !is_null(component));
	const int32_t id = go->id;
	CHECK(*(int32_t*)il2cpp_object_unbox(call(managed, "GetInstanceID")) == id && id < 0);
	muse_Object_Destroy(managed, 0);
	CHECK(!is_null(managed));
	muse_object_destroy_pending(muse_clock.time);
	CHECK(is_null(managed) && is_null(component) && muse_native(managed) == NULL && muse_object_find(id) == NULL);
	CHECK(!muse_guard("esperada", [&] { muse_GameObject_SetActive(managed, true); }));
	muse_root_free(pin); muse_root_free(pin2);

	// new GameObject() desde C#.
	Il2CppObject* made_by_code = il2cpp_object_new(core("GameObject"));
	const uint32_t pin3 = muse_root_new(made_by_code);
	muse_guard("GameObject..ctor", [&] { il2cpp_runtime_object_init(made_by_code); });
	CHECK(!is_null(made_by_code) && strcmp(muse_object_name(muse_native(made_by_code)), "New Game Object") == 0);
	const float wait = 0.5f;
	muse_Object_Destroy(made_by_code, wait);
	muse_object_destroy_pending(muse_clock.time + 0.4);
	CHECK(!is_null(made_by_code));
	muse_object_destroy_pending(muse_clock.time + 0.6);
	CHECK(is_null(made_by_code));
	muse_root_free(pin3);

	Il2CppObject* immediate = muse_managed(object("ya"));
	const uint32_t pin4 = muse_root_new(immediate);
	muse_Object_DestroyImmediate(immediate, false);
	CHECK(is_null(immediate));
	muse_root_free(pin4);

	// ScriptableObject por los dos caminos: new y CreateInstance. Los dos, un solo objeto nativo.
	CHECK(muse_root_count() == roots);
	// Una clase concreta que derive de ScriptableObject, la que haya.
	Il2CppClass *scriptable = core("ScriptableObject"), *concrete = NULL;
	size_t count;
	const Il2CppAssembly** assemblies = il2cpp_domain_get_assemblies(il2cpp_domain_get(), &count);
	for (size_t a = 0; a < count && concrete == NULL; a++)
	{
		const Il2CppImage* image = il2cpp_assembly_get_image(assemblies[a]);
		if (strstr(il2cpp_image_get_name(image), "TextMeshPro") == NULL) continue;
		for (size_t i = 0; i < il2cpp_image_get_class_count(image) && concrete == NULL; i++)
		{
			Il2CppClass* k = (Il2CppClass*)il2cpp_image_get_class(image, i);
			if (il2cpp_class_is_subclass_of(k, scriptable, false) && !il2cpp_class_is_abstract(k) && !il2cpp_class_is_generic(k)) concrete = k;
		}
	}
	if (!CHECK(concrete != NULL)) return;
	const uint32_t scripts = muse_object_count(MUSE_CLASS_MonoBehaviour);
	Il2CppObject* made_new = il2cpp_object_new(concrete);
	const uint32_t pin5 = muse_root_new(made_new);
	muse_guard("ScriptableObject..ctor", [&] { il2cpp_runtime_object_init(made_new); });
	CHECK(!is_null(made_new) && muse_object_count(MUSE_CLASS_MonoBehaviour) == scripts + 1 && muse_managed(muse_native(made_new)) == made_new);
	Il2CppObject* instance = muse_ScriptableObject_CreateScriptableObjectInstanceFromType((Il2CppReflectionType*)il2cpp_type_get_object(il2cpp_class_get_type(concrete)), true);
	const uint32_t pin6 = muse_root_new(instance);
	CHECK(!is_null(instance) && instance != made_new && muse_object_count(MUSE_CLASS_MonoBehaviour) == scripts + 2 && !muse_MonoBehaviour_IsObjectMonoBehaviour(instance));
	muse_Object_DestroyImmediate(made_new, false); muse_Object_DestroyImmediate(instance, false);
	CHECK(is_null(made_new) && is_null(instance));
	muse_root_free(pin5); muse_root_free(pin6);
	CHECK(muse_root_count() == roots);
}

// ---- Componentes
void test_components()
{
	MuseGameObject* go = object("componentes");
	const MuseId old = go->transform->id;
	go->transform->position.x = 7;
	MuseTransform* child = object("hijo", go)->transform;
	MuseComponent* e = muse_component_add(go, ui("ContentSizeFitter"));          // exige RectTransform
	CHECK(e != NULL && go->transform->type->class_id == MUSE_CLASS_RectTransform && go->components[0] == go->transform && go->components[1] == e);
	CHECK(muse_object_find(old) == NULL && go->transform->children.count == 1 && child->parent == go->transform && near_to(go->transform->position.x, 7));
	MuseGameObject* single = object("unicos");
	MuseComponent* group = muse_component_add(single, ui("VerticalLayoutGroup"));
	CHECK(group != NULL && muse_component_add(single, ui("HorizontalLayoutGroup")) == NULL);      // DisallowMultipleComponent en su base
	CHECK(muse_component_add(single, core("Transform")) == NULL && muse_component_add(single, core("ScriptableObject")) == NULL && muse_component_add(single, ui("Graphic")) == NULL);
	muse_object_destroy_now(single, false);
	muse_object_destroy_now(go->transform, false);
	CHECK(go->transform != NULL && alive(go->transform));
	Il2CppObject* found = NULL;
	struct { Il2CppObject* value; char after; } slot = { NULL, 0 };
	muse_GameObject_GetComponentFastPath(muse_managed(go), (Il2CppReflectionType*)il2cpp_type_get_object(il2cpp_class_get_type(ui("ILayoutController"))), (intptr_t)&slot + sizeof(void*));
	found = slot.value;
	CHECK(found == muse_managed(e));                                            // por interfaz
	MuseGameObject* leaf = child->game_object;
	muse_component_add(leaf, ui("LayoutElement"));
	List<MuseId> list;
	muse_component_list(go, core("Behaviour"), MUSE_SEARCH_CHILDREN, &list);
	CHECK(list.count == 2 && list[0] == e->id);
	muse_game_object_set_active(leaf, false);
	list.count = 0; muse_component_list(go, core("Behaviour"), MUSE_SEARCH_CHILDREN, &list);
	CHECK(list.count == 1);
	list.count = 0; muse_component_list(go, core("Behaviour"), MUSE_SEARCH_CHILDREN | MUSE_SEARCH_INACTIVE, &list);
	CHECK(list.count == 2);
	list.count = 0; muse_component_list(leaf, core("Behaviour"), MUSE_SEARCH_CHILDREN, &list);
	CHECK(list.count == 1);                                                     // el propio objeto cuenta aunque esté apagado
	list.count = 0; muse_component_list(leaf, core("Transform"), MUSE_SEARCH_PARENTS | MUSE_SEARCH_INACTIVE, &list);
	CHECK(list.count == 2 && list[1] == go->transform->id);
	Il2CppArray* all = muse_Object_FindObjectsOfType((Il2CppReflectionType*)il2cpp_type_get_object(il2cpp_class_get_type(ui("ContentSizeFitter"))));
	CHECK(il2cpp_array_length(all) == 1 && muse_items<Il2CppObject*>(all)[0] == muse_managed(e));
	muse_game_object_set_active(leaf, true);
	CHECK(muse_native(muse_GameObject_Find(muse_string_new("componentes/hijo"))) == leaf);
	CHECK(muse_native(muse_GameObject_Find(muse_string_new("/hijo"))) == NULL);
	CHECK(muse_native(muse_Transform_FindRelativeTransformWithPath(muse_managed(go->transform), muse_string_new("hijo"), false)) == leaf->transform);
	// Exigido por otro: no se destruye solo; quitado el que lo exige, sí se podría.
	Il2CppObject* typed = il2cpp_object_new(il2cpp_class_from_type(il2cpp_field_get_type(field(ui("ToggleGroup"), "m_Toggles"))));
	il2cpp_runtime_object_init(typed);
	const uint32_t typed_root = muse_root_new(typed);
	const MuseId ids[2] = { e->id, go->transform->id };
	fill_list(typed, ids, 2);
	CHECK(muse_get<muse_fields::List_1__size>(typed) == 2 && muse_items<Il2CppObject*>(muse_get<muse_fields::List_1__items>(typed))[0] == muse_managed(e));
	fill_list(typed, ids, 1);
	CHECK(muse_get<muse_fields::List_1__size>(typed) == 1 && muse_items<Il2CppObject*>(muse_get<muse_fields::List_1__items>(typed))[1] == NULL);
	muse_root_free(typed_root);
	// SendMessage con parámetro de tipo valor, a un método real.
	MuseComponent* element = muse_component_get(leaf, ui("LayoutElement"));
	float width = 12;
	Il2CppObject* boxed = il2cpp_value_box(il2cpp_class_from_name(il2cpp_get_corlib(), "System", "Single"), &width);
	muse_GameObject_SendMessage(muse_managed(leaf), muse_string_new("set_minWidth"), boxed, 0);
	CHECK(near_to(*(float*)il2cpp_object_unbox(call(muse_managed(element), "get_minWidth")), 12));
	CHECK(!muse_message_named(go, "no existe", NULL, 2, false));
	muse_object_destroy_now(go, false);
}

// ---- Transformaciones
uint32_t seed = 12345;
float random_in(float a, float b) { seed = seed * 1664525 + 1013904223; return a + (b - a) * (float)(seed >> 8) / 16777216.f; }

bool matrix_near(const MuseMatrix4x4* a, const MuseMatrix4x4* b, float e)
{
	for (int i = 0; i < 16; i++) if (!near_to((&a->m00)[i], (&b->m00)[i], e)) return false;
	return true;
}

void test_transform()
{
	unsigned bad_inverse = 0, bad_rotation = 0, bad_parent = 0, bad_world = 0;
	const MuseMatrix4x4 identity = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
	for (int round = 0; round < 60; round++)
	{
		MuseGameObject* chain[5];
		for (int i = 0; i < 5; i++)
		{
			chain[i] = object("t", i ? chain[i - 1] : NULL);
			const float s = random_in(0.5f, 2);
			const MuseVector3 p = { random_in(-5, 5), random_in(-5, 5), random_in(-5, 5) }, scale = { random_in(-1, 1) < 0 ? -s : s, random_in(-1, 1) < 0 ? -s : s, random_in(-1, 1) < 0 ? -s : s };
			const MuseQuaternion q = { random_in(-1, 1), random_in(-1, 1), random_in(-1, 1), random_in(0.1f, 1) };
			muse_transform_set_local(chain[i]->transform, &p, &q, &scale);
		}
		MuseTransform* t = chain[4]->transform;
		MuseMatrix4x4 m;
		muse_matrix_multiply(&m, muse_transform_world(t), muse_transform_world_inverse(t));
		bad_inverse += !matrix_near(&m, &identity, 5e-3f);
		// Con escalas iguales salvo el signo no hay cizalla: quitar el giro de mundo deja una matriz diagonal.
		MuseQuaternion q;
		muse_transform_world_pose(t, NULL, &q);
		const MuseQuaternion back = { -q.x, -q.y, -q.z, q.w };
		const MuseMatrix4x4 world = *muse_transform_world(t);
		for (int i = 0; i < 3; i++)
		{
			const MuseVector3 v = { (&world.m00)[i * 4], (&world.m00)[i * 4 + 1], (&world.m00)[i * 4 + 2] };
			MuseVector3 r;
			muse_quaternion_rotate(&back, &v, &r);
			for (int k = 0; k < 3; k++) if (k != i && !near_to((&r.x)[k], 0, 2e-2f)) bad_rotation++;
		}
		muse_transform_set_parent(t, chain[1]->transform, true);
		bad_parent += !matrix_near(&world, muse_transform_world(t), 2e-2f);
		muse_transform_set_parent(t, NULL, true);
		bad_parent += !matrix_near(&world, muse_transform_world(t), 2e-2f);
		muse_transform_set_parent(t, chain[3]->transform, false);
		const MuseVector3 where = { 1, 2, 3 };
		const MuseQuaternion turned = { 0.5f, 0.5f, -0.5f, 0.5f };
		muse_transform_set_world(t, &where, &turned);
		MuseVector3 p;
		muse_transform_world_pose(t, &p, &q);
		const float same = fabsf(q.x * turned.x + q.y * turned.y + q.z * turned.z + q.w * turned.w);
		bad_world += !near_to(p.x, 1, 1e-2f) || !near_to(p.y, 2, 1e-2f) || !near_to(p.z, 3, 1e-2f) || !near_to(same, 1, 1e-2f);
		muse_object_destroy_now(chain[0], false);
	}
	MUSE_LOG("transformaciones: inversa=%u giro=%u padre=%u mundo=%u", bad_inverse, bad_rotation, bad_parent, bad_world);
	CHECK(bad_inverse == 0 && bad_rotation == 0 && bad_parent == 0 && bad_world == 0);

	MuseGameObject *a = object("a"), *b = object("b", a), *c = object("c", a), *d = object("d", a);
	uint32_t version = c->transform->version;
	muse_transform_world(c->transform);
	const MuseVector3 p = { 1, 0, 0 };
	muse_transform_set_local(a->transform, &p, NULL, NULL);
	CHECK(c->transform->version != version && near_to(muse_transform_world(c->transform)->m03, 1));
	muse_transform_set_sibling(d->transform, 0);
	CHECK(a->transform->children[0] == d->transform && muse_transform_sibling(c->transform) == 2 && muse_transform_sibling(b->transform) == 1);
	muse_transform_set_sibling(d->transform, -1);
	CHECK(muse_transform_sibling(d->transform) == 2);
	CHECK(!muse_transform_set_parent(a->transform, d->transform, true));        // a un descendiente no
	// Escala nula: la inversa anula el eje y no da infinitos.
	const MuseVector3 flat = { 2, 2, 0 };
	muse_transform_set_local(b->transform, NULL, NULL, &flat);
	const MuseMatrix4x4* i = muse_transform_world_inverse(b->transform);
	CHECK(near_to(i->m00, 0.5f) && i->m22 == 0);
	muse_object_destroy_now(a, false);
}

void test_rect()
{
	MuseGameObject *root = object("lienzo"), *panel = object("panel", root), *item = object("item", panel);
	MuseRectTransform* r[3];
	MuseGameObject* gos[3] = { root, panel, item };
	for (int i = 0; i < 3; i++) r[i] = (MuseRectTransform*)muse_component_add(gos[i], core("RectTransform"));
	CHECK(near_to(r[0]->rect.m_Width, 100) && near_to(r[0]->rect.m_XMin, -50));
	const MuseVector2 size = { 1280, 720 };
	const MuseVector3 one = { 1, 1, 1 }, centre = { 640, 360, 0 };
	muse_rect_drive(r[0], 0, &size, &one, &centre);
	CHECK(near_to(r[0]->rect.m_XMin, -640) && near_to(r[0]->rect.m_Height, 720));
	r[1]->anchor_min.x = 0; r[1]->anchor_min.y = 0; r[1]->anchor_max.x = 1; r[1]->anchor_max.y = 0.5f;
	r[1]->size_delta.x = -20; r[1]->size_delta.y = -10; r[1]->pivot.x = 0; r[1]->pivot.y = 1; r[1]->anchored.x = 10; r[1]->anchored.y = -5;
	muse_rect_changed(r[1]);
	// Ancho 1280-20, alto 360-10; el pivote cae en la esquina superior izquierda de la mitad de abajo, corrido por anchored.
	CHECK(near_to(r[1]->rect.m_Width, 1260) && near_to(r[1]->rect.m_Height, 350) && near_to(r[1]->rect.m_XMin, 0) && near_to(r[1]->rect.m_YMin, -350));
	CHECK(near_to(r[1]->position.x, -630) && near_to(r[1]->position.y, -5));
	r[2]->anchor_min.x = r[2]->anchor_max.x = 1; r[2]->anchor_min.y = r[2]->anchor_max.y = 1; r[2]->anchored.x = -30; r[2]->anchored.y = -40;
	muse_rect_changed(r[2]);
	CHECK(near_to(r[2]->position.x, 1230) && near_to(r[2]->position.y, -40));
	const MuseVector3* p = &r[2]->position;
	MuseVector3 world;
	muse_transform_world_pose(r[2], &world, NULL);
	CHECK(near_to(world.x, 640 - 630 + p->x) && near_to(world.y, 360 - 5 + p->y));
	const MuseVector3 to = { 100, -100, 0 };
	muse_transform_set_local(r[2], &to, NULL, NULL);
	CHECK(near_to(r[2]->anchored.x, 100 - 1260) && near_to(r[2]->anchored.y, -100));
	const float w = r[1]->rect.m_Width;
	const MuseVector2 half = { 640, 720 };
	muse_rect_drive(r[0], 0, &half, &one, &centre);
	CHECK(near_to(r[1]->rect.m_Width, w - 640) && near_to(r[2]->anchored.x, 100 - 1260) && near_to(r[2]->position.x, 620 + 100 - 1260));
	muse_transform_set_parent(r[2], r[0], true);
	MuseVector3 after;
	muse_transform_world_pose(r[2], &world, NULL);
	muse_transform_set_parent(r[2], r[1], true);
	muse_transform_world_pose(r[2], &after, NULL);
	CHECK(near_to(world.x, after.x, 0.01f) && near_to(world.y, after.y, 0.01f));

	// Aviso de cambio de tamaño, en el acto desde los setters de C#.
	patch(ui("LayoutElement"), 0);
	add_named(item, ui("LayoutElement"), 'i'); add_named(panel, ui("LayoutElement"), 'p');
	clear_events();
	MuseVector2 v = { -100, -10 };
	muse_RectTransform_set_sizeDelta_Injected(muse_managed(r[1]), &v);
	expect("cambio de tamano", "p:OnRectTransformDimensionsChange", "");
	clear_events();
	r[2]->anchor_min.x = 0;
	muse_rect_changed(r[2]); muse_rect_flush();
	clear_events();
	v.x = -50;
	muse_RectTransform_set_sizeDelta_Injected(muse_managed(r[1]), &v);
	expect("y el del hijo estirado", "p:OnRectTransformDimensionsChange i:OnRectTransformDimensionsChange", "");
	muse_object_destroy_now(root, false);
	clear_events();
}

// ---- uGUI sin cambiarle nada: la disposición vertical coloca a sus hijos por las alturas que piden
void test_layout()
{
	MuseGameObject* column = object("columna");
	muse_game_object_set_active(column, false);
	MuseComponent* group = muse_component_add(column, ui("VerticalLayoutGroup"));
	MuseRectTransform* frame_rect = (MuseRectTransform*)column->transform;
	const MuseVector2 size = { 200, 300 };
	frame_rect->size_delta = size;
	muse_rect_changed(frame_rect);
	bool yes = true, no = false;
	call(muse_managed(group), "set_childControlWidth", &yes); call(muse_managed(group), "set_childControlHeight", &yes); call(muse_managed(group), "set_childForceExpandHeight", &no);
	MuseRectTransform* rows[2];
	float heights[2] = { 30, 50 };
	for (int i = 0; i < 2; i++)
	{
		MuseGameObject* row = object("fila", column);
		MuseComponent* element = muse_component_add(row, ui("LayoutElement"));
		rows[i] = (MuseRectTransform*)row->transform;
		call(muse_managed(element), "set_preferredHeight", &heights[i]);
	}
	const uint32_t before = muse_exception_count();
	muse_game_object_set_active(column, true);
	frame(0.02f);
	muse_guard("Canvas.SendWillRenderCanvases", [] { muse_call_Canvas_SendWillRenderCanvases(); });
	MUSE_LOG("disposicion: %d,%d %dx%d y %d,%d %dx%d", (int)rows[0]->anchored.x, (int)rows[0]->anchored.y, (int)rows[0]->rect.m_Width, (int)rows[0]->rect.m_Height,
		(int)rows[1]->anchored.x, (int)rows[1]->anchored.y, (int)rows[1]->rect.m_Width, (int)rows[1]->rect.m_Height);
	CHECK(near_to(rows[0]->rect.m_Width, 200) && near_to(rows[0]->rect.m_Height, 30) && near_to(rows[0]->anchored.x, 100) && near_to(rows[0]->anchored.y, -15));
	CHECK(near_to(rows[1]->rect.m_Height, 50) && near_to(rows[1]->anchored.y, -55) && near_to(rows[1]->position.y, 150 - 55));
	const MuseVector2 wide = { 400, 300 };
	MuseVector2 v = wide;
	muse_RectTransform_set_sizeDelta_Injected(muse_managed(frame_rect), &v);
	muse_guard("Canvas.SendWillRenderCanvases", [] { muse_call_Canvas_SendWillRenderCanvases(); });
	CHECK(near_to(rows[0]->rect.m_Width, 400));
	muse_transform_set_sibling(rows[1], 0);
	muse_guard("Canvas.SendWillRenderCanvases", [] { muse_call_Canvas_SendWillRenderCanvases(); });
	CHECK(near_to(rows[1]->anchored.y, -25) && near_to(rows[0]->anchored.y, -65) && muse_exception_count() == before);
	muse_object_destroy_now(column, false);
}

// ---- Corrutinas
Il2CppObject* enumerator_of(Il2CppObject** items, uint32_t n)
{
	Il2CppArray* a = il2cpp_array_new(il2cpp_defaults.object_class, n);
	for (uint32_t i = 0; i < n; i++) il2cpp_gc_wbarrier_set_field((Il2CppObject*)a, (void**)&muse_items<Il2CppObject*>(a)[i], items[i]);
	return call((Il2CppObject*)a, "GetEnumerator");
}
int32_t position(uint32_t root)
{
	Il2CppObject* e = muse_root_get(root);
	int32_t v = -99;
	il2cpp_field_get_value(e, field(il2cpp_object_get_class(e), "_index"), &v);
	return v;
}
Il2CppObject* waiter(const char* name, float seconds = 0)
{
	Il2CppObject* o = il2cpp_object_new(core(name));
	if (seconds != 0) muse_set<muse_fields::WaitForSeconds_m_Seconds>(o, seconds);
	return o;
}

void test_coroutines()
{
	Il2CppClass* k = ui("LayoutElement");
	MuseGameObject* go = object("corrutinas");
	MuseMonoBehaviour* b = add_named(go, k, 'k');
	Il2CppObject* self = muse_managed(b);
	Il2CppObject* two[2] = { NULL, NULL };
	Il2CppObject* inner = enumerator_of(two, 2);
	const uint32_t inner_root = muse_root_new(inner);
	Il2CppObject* other = enumerator_of(two, 1);
	const uint32_t other_root = muse_root_new(other);
	Il2CppObject* started = muse_MonoBehaviour_StartCoroutineManaged2(self, other);
	CHECK(started != NULL && position(other_root) == 0);                        // el primer tramo, dentro de StartCoroutine
	MuseOperation* op = muse_operation_new(MUSE_OP_UNLOAD_UNUSED, "AsyncOperation");
	Il2CppObject* steps[7] = { NULL, waiter("WaitForSeconds", 0.05f), waiter("WaitForFixedUpdate"), waiter("WaitForEndOfFrame"), started, inner, muse_operation_managed(op) };
	const uint32_t main_root = muse_root_new(enumerator_of(steps, 7));
	Il2CppObject* handle = muse_MonoBehaviour_StartCoroutineManaged2(self, muse_root_get(main_root));
	const uint32_t handle_root = muse_root_new(handle);
	CHECK(position(main_root) == 0 && muse_coroutine_count() == 2);
	muse_coroutine_resume(MUSE_RESUME_UPDATE);
	CHECK(position(main_root) == 0);                                            // yield null no vuelve en el mismo fotograma
	muse_clock.frame++; muse_clock.time += 0.02;
	muse_coroutine_resume(MUSE_RESUME_UPDATE);
	CHECK(position(main_root) == 1 && position(other_root) == 1 && muse_coroutine_count() == 1);
	muse_clock.frame++; muse_clock.time += 0.02;
	muse_coroutine_resume(MUSE_RESUME_UPDATE);
	CHECK(position(main_root) == 1);                                            // 0,02 de 0,05 s
	muse_clock.frame++; muse_clock.time += 0.04;
	muse_coroutine_resume(MUSE_RESUME_UPDATE);
	CHECK(position(main_root) == 2);
	muse_coroutine_resume(MUSE_RESUME_END_OF_FRAME); muse_clock.frame++; muse_coroutine_resume(MUSE_RESUME_UPDATE);
	CHECK(position(main_root) == 2);
	muse_coroutine_resume(MUSE_RESUME_FIXED);
	CHECK(position(main_root) == 3);
	muse_coroutine_resume(MUSE_RESUME_FIXED); muse_clock.frame++; muse_coroutine_resume(MUSE_RESUME_UPDATE);
	CHECK(position(main_root) == 3);
	muse_coroutine_resume(MUSE_RESUME_END_OF_FRAME);
	CHECK(position(main_root) == 4);                                            // la otra corrutina ya acabó: un fotograma
	muse_clock.frame++; muse_coroutine_resume(MUSE_RESUME_UPDATE);
	CHECK(position(main_root) == 5 && position(inner_root) == 0 && muse_coroutine_count() == 2);
	muse_clock.frame++; muse_coroutine_resume(MUSE_RESUME_UPDATE);
	CHECK(position(main_root) == 5 && position(inner_root) == 1);
	muse_clock.frame++; muse_coroutine_resume(MUSE_RESUME_UPDATE);
	CHECK(position(main_root) == 6 && muse_coroutine_count() == 1);             // al acabar la interior sigue en el acto
	muse_clock.frame++; muse_coroutine_resume(MUSE_RESUME_UPDATE);
	CHECK(position(main_root) == 6);
	muse_coroutine_operation_done(op->id);
	CHECK(position(main_root) == 7 && muse_coroutine_count() == 0);

	// Esperar a una corrutina en marcha: sigue en el momento en que esa acaba.
	const uint32_t slow = muse_root_new(enumerator_of(two, 2));
	Il2CppObject* wait_slow[1] = { muse_MonoBehaviour_StartCoroutineManaged2(self, muse_root_get(slow)) };
	const uint32_t waiting = muse_root_new(enumerator_of(wait_slow, 1));
	muse_MonoBehaviour_StartCoroutineManaged2(self, muse_root_get(waiting));
	muse_clock.frame++; muse_coroutine_resume(MUSE_RESUME_UPDATE);
	CHECK(position(waiting) == 0 && position(slow) == 1);
	muse_clock.frame++; muse_coroutine_resume(MUSE_RESUME_UPDATE);
	CHECK(position(waiting) == 1 && muse_coroutine_count() == 0);

	// StopCoroutine por objeto y por enumerador; apagar el objeto corta todas; deshabilitar el guion, no.
	Il2CppObject* first = muse_MonoBehaviour_StartCoroutineManaged2(self, enumerator_of(two, 2));
	const uint32_t by_enumerator = muse_root_new(enumerator_of(two, 2));
	muse_MonoBehaviour_StartCoroutineManaged2(self, muse_root_get(by_enumerator));
	muse_MonoBehaviour_StartCoroutineManaged2(self, enumerator_of(two, 2));
	CHECK(muse_coroutine_count() == 3);
	muse_MonoBehaviour_StopCoroutineManaged(self, first);
	CHECK(muse_coroutine_count() == 2);
	muse_MonoBehaviour_StopCoroutineFromEnumeratorManaged(self, muse_root_get(by_enumerator));
	CHECK(muse_coroutine_count() == 1);
	muse_behaviour_set_enabled(b, false);
	CHECK(muse_coroutine_count() == 1);
	muse_game_object_set_active(go, false);
	CHECK(muse_coroutine_count() == 0 && muse_MonoBehaviour_StartCoroutineManaged2(self, enumerator_of(two, 2)) == NULL);
	muse_game_object_set_active(go, true);
	muse_behaviour_set_enabled(b, true);

	// Invoke, repetido y cancelado. OnValidate no está entre los mensajes; se usa un método real sin parámetros.
	muse_MonoBehaviour_InvokeDelayed(self, muse_string_new("CalculateLayoutInputHorizontal"), 0.1f, 0);
	muse_MonoBehaviour_InvokeDelayed(self, muse_string_new("CalculateLayoutInputVertical"), 0.1f, 0.1f);
	CHECK(muse_MonoBehaviour_Internal_IsInvokingAll(self) && muse_MonoBehaviour_IsInvoking(self, muse_string_new("CalculateLayoutInputVertical")));
	muse_invoke_run(muse_clock.time + 0.15);
	CHECK(!muse_MonoBehaviour_IsInvoking(self, muse_string_new("CalculateLayoutInputHorizontal")) && muse_MonoBehaviour_IsInvoking(self, muse_string_new("CalculateLayoutInputVertical")));
	muse_MonoBehaviour_CancelInvoke(self, muse_string_new("CalculateLayoutInputVertical"));
	CHECK(!muse_MonoBehaviour_Internal_IsInvokingAll(self));

	const uint32_t roots[] = { inner_root, other_root, main_root, handle_root, slow, waiting, by_enumerator };
	for (unsigned i = 0; i < sizeof(roots) / sizeof(roots[0]); i++) muse_root_free(roots[i]);
	muse_object_destroy_now(go, false);
	clear_events();
}

// ---- Excepciones hacia C#
unsigned heard, heard_text;
void listener(Il2CppString* message, Il2CppString* trace, int32_t type, const MethodInfo*)
{
	heard += type == 4;
	heard_text += message != NULL && trace != NULL && il2cpp_string_length(message) > 0;
	muse_throw("System", "InvalidOperationException", "un oyente que tambien falla");
}

void test_exceptions()
{
	Il2CppClass* application = core("Application");
	Il2CppDelegate* d = (Il2CppDelegate*)il2cpp_object_new(il2cpp_class_from_type(il2cpp_field_get_type(field(application, "s_LogCallbackHandler"))));
	static MethodInfo m;
	m = *il2cpp_class_get_method_from_name(application, "CallLogCallback", 4);
	m.parameters_count = 3;
	m.methodPointer = (Il2CppMethodPointer)listener;
	d->method_ptr = m.methodPointer; d->method = &m;
	il2cpp_field_static_set_value(field(application, "s_LogCallbackHandler"), d);
	const uint32_t before = muse_exception_count();
	muse_guard("prueba", [] { muse_throw("System", "InvalidOperationException", "prueba"); });
	il2cpp_field_static_set_value(field(application, "s_LogCallbackHandler"), NULL);
	CHECK(heard == 1 && heard_text == 1 && muse_exception_count() == before + 1);
}

// ---- Limpieza de recursos
struct Flare : MuseObject { };
MuseObject* asset(const MuseTypeInfo* type) { MuseObject* o = muse_object_new(type, 0); muse_object_publish(o); return o; }

void test_unload()
{
	static const MuseTypeInfo flare = { 121, "Flare", muse_type_by_id(MUSE_CLASS_Object), sizeof(Flare), MUSE_TYPE_ASSET, "UnityEngine.CoreModule", "UnityEngine", 0, 0, 0, 0, 0, 0, 0, 0 };
	muse_type_register(&flare);
	enum { LOOSE, STATIC, FIELD, HANDLE, HIDDEN, COROUTINE, CHAIN, NATIVE, COUNT };
	MuseId id[COUNT];
	for (int i = 0; i < COUNT; i++) { MuseObject* o = asset(&flare); id[i] = o->id; muse_managed(o); }
	muse_object_find(id[HIDDEN])->flags |= 32;
	Il2CppClass* graphic = ui("Graphic");
	il2cpp_runtime_class_init(graphic);
	// Los campos son de otro tipo de recurso: la limpieza solo mira la clase del objeto que encuentra.
	il2cpp_field_static_set_value(field(graphic, "s_WhiteTexture"), muse_managed_id(id[STATIC]));
	const uint32_t handle = il2cpp_gchandle_new(muse_managed_id(id[HANDLE]), false);
	MuseGameObject* go = object("sostiene");
	MuseMonoBehaviour* b = add_named(go, ui("ToggleGroup"), 's');
	// m_Toggles es una lista: el recurso cuelga de una matriz dentro de una lista dentro de un guion.
	Il2CppObject* list = NULL;
	il2cpp_field_get_value(muse_managed(b), field(ui("ToggleGroup"), "m_Toggles"), &list);
	Il2CppArray* items = il2cpp_array_new(il2cpp_defaults.object_class, 3);
	muse_items<Il2CppObject*>(items)[2] = muse_managed_id(id[FIELD]);
	muse_set_ref<muse_fields::List_1__items>(list, items);
	Il2CppObject* held[2] = { NULL, muse_managed_id(id[COROUTINE]) };
	muse_coroutine_start(b, enumerator_of(held, 2), NULL);
	// Un prefab hecho a mano, sin nadie que lo use, y lo que solo sostiene la raíz nativa de un recurso suelto.
	MuseGameObject* prefab = object("prefab");
	object("hijo del prefab", prefab);
	const MuseId prefab_id = prefab->id;
	orphan(prefab->transform);
	set_scene(prefab->transform, 0);
	prefab->active_in_hierarchy = prefab->transform->children[0]->game_object->active_in_hierarchy = false;
	static MuseId visited;
	visited = id[NATIVE];
	muse_unload_add_roots([](MuseVisitor* v) { muse_visit(v, visited); });
	const int64_t from = muse_time_us();
	const uint32_t gone = muse_object_unload_unused();
	MUSE_LOG("limpieza: sueltos=%u en %d us", gone, (int)(muse_time_us() - from));
	CHECK(muse_object_find(id[LOOSE]) == NULL && muse_object_find(id[CHAIN]) == NULL && muse_object_find(prefab_id) == NULL);
	CHECK(muse_object_find(id[STATIC]) && muse_object_find(id[FIELD]) && muse_object_find(id[HANDLE]) && muse_object_find(id[HIDDEN]) && muse_object_find(id[COROUTINE]) && muse_object_find(id[NATIVE]));
	CHECK(gone == 3 && alive(go) && alive(b));
	visited = 0;
	il2cpp_field_static_set_value(field(graphic, "s_WhiteTexture"), NULL);
	il2cpp_gchandle_free(handle);
	muse_object_find(id[HIDDEN])->flags &= ~32u;
	muse_object_destroy_now(go, false);
	CHECK(muse_object_unload_unused() == 6 && muse_object_count(121) == 0);
}

// ---- Copias
uint32_t sendings;
void count_sending(Il2CppObject*, const MethodInfo*) { sendings++; }
uint32_t sent_by_copy(MuseGameObject* model)
{
	sendings = 0;
	MuseGameObject* copy = (MuseGameObject*)muse_instantiate(model, NULL, false, NULL, NULL);
	CHECK(copy != NULL && call(muse_managed(muse_component_get(copy, ui("ScrollRect"))), "get_content") == muse_managed(copy->transform->children[0]));
	if (copy) muse_object_destroy_now(copy, false);
	return sendings;
}
// En un tramo abierto cada modelo se prepara una sola vez, sin mezclarse con otros modelos ni con otros tramos.
void test_sent(MuseGameObject* model, MuseComponent* scroller)
{
	if (muse_script_of(ui("ScrollRect"))->plan == NULL) { MUSE_LOG("tramos: sin plan de campos no hay nada que contar"); return; }
	Il2CppClass* event = il2cpp_object_get_class(call(muse_managed(scroller), "get_onValueChanged"));
	VirtualInvokeData* slot = NULL;
	for (int i = 0; i < event->vtable_count && slot == NULL; i++)
	{
		const char* name = event->vtable[i].method ? event->vtable[i].method->name : NULL;
		const char* end = name ? strstr(name, "OnBeforeSerialize") : NULL;
		if (end != NULL && end[17] == 0) slot = &event->vtable[i];
	}
	CHECK(slot != NULL);
	if (slot == NULL) return;
	const VirtualInvokeData original = *slot;
	static MethodInfo counted;
	counted = *original.method;
	counted.methodPointer = slot->methodPtr = (Il2CppMethodPointer)count_sending;
	slot->method = &counted;
	const uint32_t each = sent_by_copy(model);
	CHECK(each > 0 && sent_by_copy(model) == each);                          // fuera de un tramo, siempre
	const int scope = muse_sent_begin();
	CHECK(scope != 0 && sent_by_copy(model) == each && sent_by_copy(model) == 0);
	const int inner = muse_sent_begin();
	CHECK(sent_by_copy(model) == each && sent_by_copy(model) == 0);          // el de dentro empieza de cero
	muse_sent_end(inner);
	CHECK(sent_by_copy(model) == 0);
	for (MuseId i = 1; i < 20; i++) muse_sent_add(0x7f000000 + i);           // más modelos de los que caben: los que sobran se preparan siempre
	CHECK(muse_sent(0x7f000001) && !muse_sent(0x7f000013) && muse_sent(model->id));
	muse_sent_end(0);
	CHECK(sent_by_copy(model) == 0);
	muse_sent_begin();                                                       // sin cerrar: lo cierra el de fuera
	muse_sent_end(scope);
	CHECK(!muse_sent(model->id) && sent_by_copy(model) == each);
	*slot = original;
}

// La geometría de un VertexHelper mandada directa tiene que dejar el elemento igual que pasando por la malla.
void test_lists()
{
	static const char* const names_of[9] = { "m_Positions", "m_Colors", "m_Uv0S", "m_Uv1S", "m_Uv2S", "m_Uv3S", "m_Normals", "m_Tangents", "m_Indices" };
	Il2CppClass *helper = ui("VertexHelper"), *mesh = core("Mesh"), *renderer = find_class("UnityEngine.UIModule", "UnityEngine", "CanvasRenderer");
	Il2CppObject* h = il2cpp_object_new(helper);
	il2cpp_runtime_object_init(h);
	const uint32_t keep = muse_root_new(h);
	for (int i = 0; i < 6; i++)
	{
		const float f = (float)i;
		MuseVector3 at = { f, f * 2 + 1, -f }, normal = { 0.25f * f, 1, 0.5f };
		uint8_t color[4] = { (uint8_t)(i * 40), 10, (uint8_t)(200 - i), 128 };
		MuseVector2 uv[4] = { { f / 8, 0.5f }, { 1, f }, { f + 2, 3 }, { -f, f / 3 } };
		MuseVector4 tangent = { 1, f, 0, -1 };
		void* args[8] = { &at, color, &uv[0], &uv[1], &uv[2], &uv[3], &normal, &tangent };
		Il2CppException* e = NULL;
		const MethodInfo* add = il2cpp_class_get_method_from_name(helper, "AddVert", 8);
		CHECK(add != NULL);
		if (add == NULL) return;
		il2cpp_runtime_invoke(add, h, args, &e);
		CHECK(e == NULL);
	}
	const MethodInfo* triangle = il2cpp_class_get_method_from_name(helper, "AddTriangle", 3);
	for (int32_t i = 0; i < 4; i++)
	{
		int32_t a = i, b = i + 1, c = 5 - i;
		void* args[3] = { &a, &b, &c };
		il2cpp_runtime_invoke(triangle, h, args, NULL);
	}
	MuseGameObject *through = object("por la malla"), *straight = object("directo");
	MuseCanvasRenderer *one = (MuseCanvasRenderer*)muse_component_add(through, renderer), *two = (MuseCanvasRenderer*)muse_component_add(straight, renderer);
	Il2CppObject* m = il2cpp_object_new(mesh);
	il2cpp_runtime_object_init(m);
	const uint32_t keep_mesh = muse_root_new(m);
	call(helper, h, "FillMesh", m);
	call(renderer, muse_managed(one), "SetMesh", m);
	Il2CppObject* lists[9];
	for (int i = 0; i < 9; i++) il2cpp_field_get_value(h, field(helper, names_of[i]), &lists[i]);
	CHECK(muse_canvas_renderer_set_lists(muse_managed(two), lists, lists[8]));
	CHECK(one->vertex_count == 6 && one->index_count == 12 && two->vertex_count == 6 && two->index_count == 12);
	CHECK(memcmp((const void*)one->vertices, (const void*)two->vertices, 6 * sizeof(RUiVertex)) == 0 && memcmp(one->indices, two->indices, 24) == 0);
	// Listas que no casan: se rechazan y lo que había sigue ahí.
	Il2CppObject* short_list = lists[2];
	call(short_list, "Clear");
	CHECK(!muse_canvas_renderer_set_lists(muse_managed(two), lists, lists[8]) && two->vertex_count == 6 && two->index_count == 12);
	call(h, "Clear");
	CHECK(muse_canvas_renderer_set_lists(muse_managed(two), lists, lists[8]) && two->vertex_count == 0 && two->index_count == 0);
	lists[4] = NULL;
	CHECK(!muse_canvas_renderer_set_lists(muse_managed(two), lists, lists[8]));
	muse_object_destroy_now(through, false); muse_object_destroy_now(straight, false);
	muse_object_destroy_now(muse_native(m), false);
	muse_root_free(keep); muse_root_free(keep_mesh);
}

void test_instantiate()
{
	MuseGameObject *root = object("original"), *child = object("dentro", root), *outside = object("fuera");
	muse_component_add(child, core("RectTransform"));
	MuseMonoBehaviour* scroll = add_named(root, ui("LayoutElement"), 'o');
	muse_component_add(outside, core("RectTransform"));
	const MuseVector3 p = { 3, 4, 5 };
	muse_transform_set_local(root->transform, &p, NULL, NULL);
	float width = 42;
	call(muse_managed(scroll), "set_minWidth", &width);
	child->layer = 5; child->tag = 5;
	muse_game_object_set_active(child, false);
	clear_events();
	MuseGameObject* copy = (MuseGameObject*)muse_instantiate(root, NULL, false, NULL, NULL);
	CHECK(copy != NULL && copy != root && strcmp(copy->name, "original(Clone)") == 0 && copy->transform->children.count == 1 && near_to(copy->transform->position.y, 4));
	MuseGameObject* inner = copy->transform->children[0]->game_object;
	CHECK(inner != child && inner->layer == 5 && inner->tag == 5 && !inner->active_self && strcmp(inner->name, "dentro") == 0 && copy->active_in_hierarchy);
	MuseMonoBehaviour* twin = (MuseMonoBehaviour*)muse_component_get(copy, ui("LayoutElement"));
	CHECK(twin != NULL && twin != scroll && twin->running && (twin->state & MUSE_BEHAVIOUR_AWAKE));
	const float copied = *(float*)il2cpp_object_unbox(call(muse_managed(twin), "get_minWidth"));
	if (muse_script_of(ui("LayoutElement"))->plan != NULL) CHECK(near_to(copied, 42));
	else MUSE_LOG("copias: sin plan de campos no se copian los de C#");
	// Referencias de C#: la de dentro pasa a la copia y la de fuera se queda.
	MuseGameObject *view = object("vista"), *content = object("contenido", view);
	MuseComponent* scroller = muse_component_add(view, ui("ScrollRect"));
	muse_component_add(content, core("RectTransform"));
	call(muse_managed(scroller), "set_content", muse_managed(content->transform));
	call(muse_managed(scroller), "set_viewport", muse_managed(outside->transform));
	MuseGameObject* second = (MuseGameObject*)muse_instantiate(view, NULL, false, NULL, NULL);
	Il2CppObject* twin_scroller = muse_managed(muse_component_get(second, ui("ScrollRect")));
	if (muse_script_of(ui("ScrollRect"))->plan != NULL)
	{
		CHECK(call(twin_scroller, "get_content") == muse_managed(second->transform->children[0]) && call(twin_scroller, "get_viewport") == muse_managed(outside->transform));
		CHECK(call(twin_scroller, "get_onValueChanged") != NULL && call(twin_scroller, "get_onValueChanged") != call(muse_managed(scroller), "get_onValueChanged"));
	}
	test_sent(view, scroller);
	muse_object_destroy_now(view, false); muse_object_destroy_now(second, false);
	const MuseVector3 at = { 1, 1, 1 };
	const MuseQuaternion none = { 0, 0, 0, 1 };
	MuseComponent* by_component = (MuseComponent*)muse_instantiate(scroll, outside->transform, false, &at, &none);
	CHECK(by_component != NULL && by_component->type == scroll->type && by_component->game_object->transform->parent == outside->transform);
	MuseVector3 world;
	muse_transform_world_pose(by_component->game_object->transform, &world, NULL);
	CHECK(near_to(world.x, 1) && near_to(world.z, 1));
	muse_object_destroy_now(copy, false); muse_object_destroy_now(root, false); muse_object_destroy_now(outside, false);
	clear_events();
}

// ---- Escenas
void test_scenes()
{
	MuseSceneInfo* first = muse_scene_active();
	MuseGameObject* early = object("temprano");
	const int32_t handle = muse_scene_new("carpeta/prueba.unity", -1);
	CHECK(strcmp(muse_scene_get(handle)->name, "prueba") == 0 && early->scene == handle && muse_scene_count() == 1);
	(void)first;
	muse_scene_set_active(handle);
	MuseGameObject* kept = object("persistente");
	muse_Object_DontDestroyOnLoad(muse_managed(kept->transform));
	CHECK(kept->scene == muse_scene_persistent() && muse_scene_count() == 1 && kept->active_in_hierarchy);
	const int32_t second = muse_scene_new("otra", -1);
	muse_scene_activate(second, NULL, 0, 0);
	CHECK(muse_scene_count() == 1 && muse_scene_active()->handle == second && muse_scene_get(handle) == NULL && alive(kept));
	muse_object_destroy_now(kept, false);
	// En los datos el padre puede ir antes o después que sus hijos: los nativos de los dos despiertan una vez, también los inactivos.
	static MuseId woken[4];
	static uint32_t times;
	Il2CppClass* renderer = find_class("UnityEngine.UIModule", "UnityEngine", "CanvasRenderer");
	MuseTypeInfo* t = NULL;
	MuseId given[4];
	for (int side = 0; side < 2; side++)
	{
		MuseGameObject *up = object("arriba"), *down = object("abajo", up);
		t = (MuseTypeInfo*)functions(muse_component_add(up, renderer));
		muse_component_add(down, renderer);
		down->active_self = false;
		orphan(up->transform);
		set_scene(up->transform, 0);
		up->active_in_hierarchy = down->active_in_hierarchy = false;
		given[side * 2] = side ? down->id : up->id; given[side * 2 + 1] = side ? up->id : down->id;
	}
	times = 0;
	void (*usual)(MuseObject*, int) = t->awake;
	t->awake = [](MuseObject* o, int) { if (times < 4) woken[times] = o->id; times++; };
	const int32_t third = muse_scene_new("orden", -1);
	muse_scene_activate(third, given, 4, 1);
	t->awake = usual;
	CHECK(times == 4);
	for (uint32_t i = 0; i < 4 && i < times; i++) for (uint32_t k = 0; k < i; k++) CHECK(woken[i] != woken[k]);
	for (int side = 0; side < 2; side++) muse_object_destroy_now(muse_object_find(given[side * 2 + side]), false);
}

// ---- Cantidad
void test_many()
{
	Il2CppClass* k = ui("LayoutElement");
	uint32_t roots[3];
	size_t memory[3];
	enum { TOTAL = 10000 };
	List<MuseId> ids;
	ids.reserve(TOTAL, MUSE_MEM_MISC);
	for (int round = 0; round < 3; round++)
	{
		const int64_t t0 = muse_time_us();
		ids.count = 0;
		for (int i = 0; i < TOTAL; i++)
		{
			MuseGameObject* go = muse_game_object_new("uno", 0);
			ids.add(go->id);
			muse_managed(go);
			if (i % 4 == 0) muse_component_add(go, k);
			if (i % 10 != 0) muse_transform_set_parent(go->transform, find_game_object(ids[i - i % 10])->transform, false);
		}
		clear_events();
		const int64_t t1 = muse_time_us();
		muse_start_pending();
		for (int i = 0; i < TOTAL; i += 10) muse_object_destroy(muse_object_find(ids[i]), 0);
		muse_object_destroy_pending(muse_clock.time);
		clear_events();
		const int64_t t2 = muse_time_us();
		unsigned left = 0;
		for (int i = 0; i < TOTAL; i++) left += muse_object_find(ids[i]) != NULL;
		CHECK(left == 0);
		roots[round] = muse_root_count();
		memory[round] = muse_memory_used(MUSE_MEM_OBJECT);
		MUSE_LOG("cantidad: vuelta %d crear=%d ms destruir=%d ms raices=%u objetos=%u memoria=%u", round, (int)((t1 - t0) / 1000), (int)((t2 - t1) / 1000), roots[round], muse_object_count(0), (unsigned)memory[round]);
	}
	CHECK(roots[1] == roots[0] && roots[2] == roots[0] && memory[1] == memory[0] && memory[2] == memory[0]);
}
}

int main()
{
	if (!begin()) return 2;
	events = new List<Event>;
	names = (Table<Il2CppObject*, int>*)muse_alloc(sizeof(*names), MUSE_MEM_MISC);
	struct { const char* name; void (*run)(); } tests[] = { { "disposicion", test_layout }, { "orden", test_order }, { "reentrada", test_reentry }, { "nulo falso", test_false_null }, { "componentes", test_components },
		{ "transformaciones", test_transform }, { "rectangulos", test_rect }, { "corrutinas", test_coroutines }, { "excepciones", test_exceptions }, { "copias", test_instantiate }, { "geometria directa", test_lists },
		{ "limpieza", test_unload }, { "escenas", test_scenes }, { "cantidad", test_many } };
	for (unsigned i = 0; i < sizeof(tests) / sizeof(tests[0]); i++)
	{
		const unsigned before = failures;
		muse_guard(tests[i].name, tests[i].run);
		MUSE_LOG("%s: %s", tests[i].name, failures == before ? "bien" : "MAL");
	}
	return finish("objetos");
}
