// Máquina de estados con datos hechos a mano. Las secuencias esperadas están calculadas en papel, una por cada paso.
#include "common.h"

static bool eq(float got, float want, const char* what, int line)
{
	checks++;
	if (fabsf(got - want) <= 1e-3f) return true;
	failures++;
	MUSE_LOG("FALLO (linea %d): %s da %f y toca %f", line, what, got, want);
	return false;
}
#define EQ(got, want) eq(got, want, #got, __LINE__)
static void tick(float dt) { muse_clock.unscaled_delta = dt; muse_animator_update(dt, false); }
static bool in_state(MuseAnimator* a, const char* name, int layer = 0)
{
	MuseAnimatorStateInfo i;
	muse_Animator_GetAnimatorStateInfo(muse_managed(a), layer, 0, &i);
	return i.m_Name == (int32_t)anim_hash(name);
}
static float time_of(MuseAnimator* a, int which = 0) { MuseAnimatorStateInfo i; muse_Animator_GetAnimatorStateInfo(muse_managed(a), 0, which, &i); return i.m_NormalizedTime; }
static void set(MuseAnimator* a, const char* name) { muse_Animator_SetTriggerString(muse_managed(a), muse_string_new(name)); }

// ---- Llamadas a C# apuntadas: se cambia el invocador de métodos de bibliotecas públicas.
struct Record { char what; float number; char text[16]; int32_t state, layer; float time; };
static Record records[64];
static uint32_t recorded;
static MuseGameObject* switch_off;
static Record* note(char what) { static Record spare; Record* r = recorded < 64 ? &records[recorded++] : &spare; memset(r, 0, sizeof(*r)); r->what = what; return r; }
static void* on_float(Il2CppMethodPointer, const MethodInfo*, void*, void** args) { note('f')->number = *(float*)args[0]; return NULL; }
static void* on_int(Il2CppMethodPointer, const MethodInfo*, void*, void** args) { note('i')->number = (float)*(int32_t*)args[0]; return NULL; }
static void* on_text(Il2CppMethodPointer, const MethodInfo*, void*, void** args) { muse_string_utf8((Il2CppString*)args[0], note('t')->text, 16); return NULL; }
static void* on_plain(Il2CppMethodPointer, const MethodInfo*, void*, void**) { note('p'); if (switch_off) muse_game_object_set_active(switch_off, false); return NULL; }
template<char C> static void* on_state(Il2CppMethodPointer, const MethodInfo*, void*, void** args)
{
	const MuseAnimatorStateInfo* i = (const MuseAnimatorStateInfo*)args[1];
	Record* r = note(C);
	r->state = i->m_Name; r->time = i->m_NormalizedTime; r->layer = *(int32_t*)args[2];
	if (muse_native((Il2CppObject*)args[0]) == NULL) r->what = '?';
	return NULL;
}
static void patch(Il2CppClass* k, const char* name, int args, InvokerMethod invoker)
{
	MethodInfo* m = (MethodInfo*)il2cpp_class_get_method_from_name(k, name, args);
	if (m == NULL) muse_fatal("prueba: falta el metodo %s", name);
	m->invoker_method = invoker;
}
static bool order(const char* want)
{
	char got[65];
	for (uint32_t i = 0; i < recorded; i++) got[i] = records[i].what;
	got[recorded] = 0;
	const bool ok = strcmp(got, want) == 0;
	if (!ok) MUSE_LOG("  avisos: %s y tocaba %s", got, want);
	return ok;
}

static void hashes()
{
	struct { const char* text; uint32_t crc; } known[] = { { "", 0 }, { "123456789", 0xCBF43926u }, { "m_IsActive", 2086281974u }, { "m_Alpha", 1574349066u } };
	for (const auto& k : known) CHECK((uint32_t)muse_Animator_StringToHash(muse_string_new(k.text)) == k.crc);
	CHECK(anim_crc(anim_hash("1234"), "56789", 5) == 0xCBF43926u);
	char large[400];
	memset(large, 'a', 399); large[399] = 0;
	CHECK((uint32_t)muse_Animator_StringToHash(muse_string_new(large)) == anim_hash(large));
	// ñ en UTF-8 son dos bytes: CRC32 calculado con zlib.
	CHECK((uint32_t)muse_Animator_StringToHash(muse_string_new("\xC3\xB1")) == 0x1d681568u);
}

static void exits()
{
	Maker k("salidas");
	k.add_layer("Base", 0);
	k.add_parameter("ir", PARAMETER_TRIGGER);
	k.add_state("A", mover("a", 1, false, 0, 1)->id);
	k.from_state(1, 0, true, true, 1);
	k.add_state("B", mover("b", 2, true, 10, 20)->id);
	k.from_state(2, 0, true, true, 0.5f, "ir");
	k.add_state("C", 0);
	k.from_state(0, 0.5f, true, true, 0.25f);
	MuseAnimator* a = animated(k.done(), 5);
	EQ(x_of(a), 5);
	{
		// Antes del primer paso ya se sabe en qué estado empieza y cuánto dura, y preguntarlo no mueve nada.
		MuseAnimatorStateInfo i;
		muse_Animator_GetAnimatorStateInfo(muse_managed(a), 0, 0, &i);
		CHECK(in_state(a, "A")); EQ(i.m_Length, 1); EQ(i.m_NormalizedTime, 0); EQ(x_of(a), 5);
		CHECK(muse_Animator_GetAnimatorClipInfoCount(muse_managed(a), 0, true) == 1);
	}
	tick(0.3f); CHECK(in_state(a, "A")); EQ(x_of(a), 0);                 // el primer paso no avanza
	tick(0.3f); EQ(x_of(a), 0.3f);
	tick(0.3f); tick(0.3f); EQ(x_of(a), 0.9f);
	tick(0.3f); CHECK(in_state(a, "B")); EQ(time_of(a), 0.1f); EQ(x_of(a), 11);              // sobran 0,2 s de los 2 de B
	tick(1); EQ(x_of(a), 16);                                            // 0,6: la salida de esta vuelta ya pasó
	set(a, "ir");
	tick(0.5f); CHECK(in_state(a, "B")); EQ(time_of(a), 0.85f);
	tick(0.8f); CHECK(in_state(a, "B")); EQ(time_of(a), 1.25f); EQ(x_of(a), 12.5f);
	tick(0.6f); CHECK(in_state(a, "C")); EQ(time_of(a), 0.1f); EQ(x_of(a), 5);                // sin clip vuelve el valor inicial
	CHECK(!muse_Animator_GetBoolID(muse_managed(a), (int32_t)anim_hash("ir")));
	CHECK(!muse_Animator_IsInTransition(muse_managed(a), 0));
	tick(0.25f);                                                         // C pasa por 0,25 y sobran 0,1
	CHECK(in_state(a, "C") && muse_Animator_IsInTransition(muse_managed(a), 0));
	MuseAnimatorTransitionInfo t;
	muse_Animator_GetAnimatorTransitionInfo(muse_managed(a), 0, &t);
	EQ(t.m_NormalizedTime, 0.2f); EQ(t.m_Duration, 0.5f);
	CHECK(t.m_HasFixedDuration && !t.m_AnyState && t.m_TransitionType == 1 && t.m_Name == (int32_t)anim_hash("salto"));
	EQ(x_of(a), 5 + (0.1f - 5) * 0.2f);
	Il2CppObject* list = il2cpp_object_new(il2cpp_class_from_type(il2cpp_method_get_param(il2cpp_class_get_method_from_name(find_class("UnityEngine.AnimationModule", "UnityEngine", "Animator"), "GetNextAnimatorClipInfo", 2), 1)));
	il2cpp_runtime_object_init(list);
	for (int turn = 0; turn < 2; turn++)                                 // la segunda vez cabe en la misma matriz
	{
		muse_Animator_GetAnimatorClipInfoInternal(muse_managed(a), 0, false, list);
		CHECK(muse_get<muse_fields::List_1__size>(list) == 1);
		EQ(muse_items<MuseAnimatorClipInfo>(muse_get<muse_fields::List_1__items>(list))[0].m_Weight, 0.2f);
	}
	muse_Animator_GetAnimatorClipInfoInternal(muse_managed(a), 0, true, list); CHECK(muse_get<muse_fields::List_1__size>(list) == 0);      // C no tiene clip
	tick(0.2f); EQ(x_of(a), 5 + (0.3f - 5) * 0.6f); EQ(time_of(a, 1), 0.3f);
	tick(0.25f); CHECK(in_state(a, "A") && !muse_Animator_IsInTransition(muse_managed(a), 0)); EQ(x_of(a), 0.55f);

	// Tiempo de salida 0: al completar la vuelta. Por encima de 1: una vez cumplido.
	Maker z("cero");
	z.add_layer("Base", 0);
	z.add_state("A", mover("a", 1, true, 0, 1)->id);
	z.from_state(1, 0, true, true, 0);
	z.add_state("B", mover("b", 1, true, 10, 11)->id);
	z.from_state(0, 0, true, true, 1.5f);
	a = animated(z.done(), 0);
	tick(0); tick(0.9f); CHECK(in_state(a, "A"));
	tick(0.2f); CHECK(in_state(a, "B")); EQ(x_of(a), 10.1f);
	tick(1.3f); CHECK(in_state(a, "B")); EQ(x_of(a), 10.4f);
	tick(0.2f); CHECK(in_state(a, "A")); EQ(x_of(a), 0.1f);
}

static void any_state()
{
	Maker k("cualquiera");
	k.add_layer("Base", 0);
	k.add_parameter("uno", PARAMETER_TRIGGER); k.add_parameter("dos", PARAMETER_TRIGGER); k.add_parameter("nivel", PARAMETER_FLOAT, 0.25f);
	k.add_state("A", mover("a", 1, true, 0, 0)->id);
	k.add_state("B", mover("b", 1, true, 10, 10)->id);
	k.add_state("C", mover("c", 1, true, 100, 100)->id);
	k.from_any(1, 1, true, "uno");
	k.from_any(2, 0, true, "dos");
	k.from_any(0, 0, true, "nivel", 3, 5);
	k.m().transitions[2].to_self = false;
	MuseAnimator* a = animated(k.done(), 0);
	Il2CppObject* m = muse_managed(a);
	tick(0); tick(0.1f);
	set(a, "uno");
	tick(0.1f); CHECK(muse_Animator_IsInTransition(m, 0)); EQ(x_of(a), 0);
	tick(0.4f); EQ(x_of(a), 4);
	set(a, "dos");                                                       // sin interrupción espera a que acabe la mezcla
	tick(0.4f); EQ(x_of(a), 8); CHECK(muse_Animator_GetBoolID(m, (int32_t)anim_hash("dos")));
	tick(0.4f); CHECK(in_state(a, "B")); EQ(x_of(a), 10);
	tick(0.1f); CHECK(in_state(a, "C")); EQ(x_of(a), 100);
	muse_Animator_SetFloatID(m, (int32_t)anim_hash("nivel"), 6);
	tick(0.1f); CHECK(in_state(a, "A")); const float t = time_of(a);
	tick(0.1f); CHECK(in_state(a, "A") && time_of(a) > t);              // no pasa a sí mismo
	set(a, "uno"); muse_Animator_ResetTriggerString(m, muse_string_new("uno"));
	muse_Animator_SetFloatID(m, (int32_t)anim_hash("nivel"), 0);
	tick(0.1f); CHECK(!muse_Animator_IsInTransition(m, 0));

	Il2CppArray* list = muse_Animator_get_parameters(m);
	CHECK(il2cpp_array_length(list) == 3);
	Il2CppObject* p = muse_items<Il2CppObject*>(list)[2];
	char text[16];
	muse_string_utf8(muse_get<muse_fields::AnimatorControllerParameter_m_Name>(p), text, 16);
	CHECK(strcmp(text, "nivel") == 0 && muse_get<muse_fields::AnimatorControllerParameter_m_Type>(p) == PARAMETER_FLOAT);
	EQ(muse_get<muse_fields::AnimatorControllerParameter_m_DefaultFloat>(p), 0.25f);
}

static void interruptions()
{
	for (int source = 0; source <= 2; source++)
	{
		Maker k("interrumpe");
		k.add_layer("Base", 0);
		k.add_parameter("ya", PARAMETER_TRIGGER); k.add_parameter("otra", PARAMETER_TRIGGER);
		k.add_state("A", mover("a", 1, true, 0, 0)->id);
		if (source == 1) k.from_state(2, 1, true, false, 0, "otra");      // va antes: puede interrumpir a la siguiente
		k.from_state(1, 1, true, false, 0, "ya").interruption = source;
		k.add_state("B", mover("b", 1, true, 10, 10)->id);
		if (source == 2) k.from_state(2, 1, true, false, 0, "otra");
		k.add_state("C", mover("c", 1, true, 100, 100)->id);
		MuseAnimator* a = animated(k.done(), 0);
		tick(0); set(a, "ya"); tick(0.1f); tick(0.5f); EQ(x_of(a), 5);
		set(a, "otra");
		tick(0.1f);
		if (source == 0) { EQ(x_of(a), 6); continue; }
		EQ(x_of(a), 5);                                                  // la pose mezclada queda fija
		CHECK(in_state(a, "A") && muse_Animator_IsInTransition(muse_managed(a), 0));
		tick(0.5f); EQ(x_of(a), 5 + 95 * 0.5f);
		tick(0.5f); CHECK(in_state(a, "C")); EQ(x_of(a), 100);
	}
}

static void speeds()
{
	Maker k("velocidad");
	k.add_layer("Base", 0);
	k.add_state("atras", mover("a", 2, false, 0, 10)->id, -1);
	k.from_state(1, 0, true, true, 1);
	k.add_state("quieto", mover("b", 1, true, 7, 8)->id, 0);
	const MuseId c = k.done();
	MuseAnimator *a = animated(c, 0), *b = animated(c, 0, NULL, 2), *f = animated(c, 0, NULL, 1);
	muse_Animator_set_speed(muse_managed(a), 2);
	muse_clock.unscaled_delta = 0; muse_animator_update(0, false); muse_animator_update(0, true);
	EQ(x_of(a), 10); EQ(x_of(b), 10); EQ(x_of(f), 10);
	muse_clock.unscaled_delta = 0.6f;
	muse_animator_update(0.4f, false);
	EQ(x_of(a), 6); EQ(x_of(b), 7); EQ(x_of(f), 10);                    // doble velocidad, sin escalar, y paso fijo aparte
	muse_animator_update(0.2f, true);
	EQ(x_of(f), 9); EQ(x_of(a), 6);
	muse_animator_update(1, false);
	CHECK(in_state(a, "quieto")); EQ(x_of(a), 7);
	muse_animator_update(5, false); EQ(x_of(a), 7);
	muse_behaviour_set_enabled(b, false); const float x = x_of(b);
	muse_animator_update(1, false); EQ(x_of(b), x);
	muse_behaviour_set_enabled(b, true); EQ(time_of(b), 0.9f);
}

// Un parámetro que multiplica la velocidad: sin tocarlo vale lo que diga el controlador, y en negativo el clip corre al revés.
static void speed_parameters()
{
	Maker k("velocidad por parametro");
	k.add_layer("Base", 0);
	k.add_parameter("paso", PARAMETER_FLOAT, 2);
	k.add_state("mueve", mover("a", 1, false, 0, 10)->id);
	k.m().states[0].speed_parameter = anim_hash("paso");
	MuseAnimator* a = animated(k.done(), 0);
	tick(0); EQ(x_of(a), 0);
	tick(0.25f); EQ(x_of(a), 5);
	MuseAnimatorStateInfo i;
	muse_Animator_GetAnimatorStateInfo(muse_managed(a), 0, 0, &i);
	EQ(i.m_Speed, 1); EQ(i.m_SpeedMultiplier, 2); EQ(i.m_Length, 0.5f);
	muse_Animator_SetFloatString(muse_managed(a), muse_string_new("paso"), -1);
	muse_Animator_Play(muse_managed(a), (int32_t)anim_hash("mueve"), 0, 0);
	tick(0); EQ(x_of(a), 10);
	tick(0.25f); EQ(x_of(a), 7.5f);
	tick(5); EQ(x_of(a), 0);
	muse_Animator_SetFloatString(muse_managed(a), muse_string_new("paso"), 0);
	muse_Animator_Play(muse_managed(a), (int32_t)anim_hash("mueve"), 0, 0.5f);
	tick(1); tick(1); EQ(x_of(a), 5);
}

static void play_and_layers()
{
	Maker k("capas");
	k.add_layer("Base", 0);
	k.add_state("A", mover("a", 1, true, 0, 1)->id);
	k.add_state("B", mover("b", 1, false, 10, 20)->id);
	k.add_layer("Encima", 0.5f);
	k.add_state("vacio", 0);
	k.add_state("cien", mover("c", 1, true, 100, 100)->id);
	const MuseId id = k.done();
	MuseAnimator* a = animated(id, 0);
	Il2CppObject* m = muse_managed(a);
	CHECK(muse_Animator_get_layerCount(m) == 2 && muse_Animator_get_isInitialized(m) && muse_Animator_get_hasBoundPlayables(m));
	char text[16];
	muse_string_utf8(muse_Animator_GetLayerName(m, 1), text, 16); CHECK(strcmp(text, "Encima") == 0);
	EQ(muse_Animator_GetLayerWeight(m, 0), 1); EQ(muse_Animator_GetLayerWeight(m, 1), 0.5f);
	tick(0); tick(0.25f); EQ(x_of(a), 0.25f);
	const float none = -INFINITY;
	muse_Animator_Play(m, (int32_t)anim_hash("A"), 0, none);             // ya suena: sigue
	tick(0.25f); EQ(x_of(a), 0.5f);
	muse_Animator_Play(m, (int32_t)anim_hash("A"), 0, 0);
	EQ(x_of(a), 0.5f); tick(0.25f); EQ(x_of(a), 0); tick(0.25f); EQ(x_of(a), 0.25f);
	muse_Animator_Play(m, (int32_t)anim_hash("Base.B"), -1, 0.5f);
	muse_Animator_Update(m, 0); EQ(x_of(a), 15);
	tick(3); EQ(x_of(a), 20); EQ(time_of(a), 3.5f);                     // sin bucle se queda en el final y el tiempo sigue
	muse_Animator_Play(m, 0, 0, 0.1f); tick(0); EQ(x_of(a), 11);         // 0 es el estado actual
	CHECK(muse_Animator_HasState(m, 1, (int32_t)anim_hash("cien")) && !muse_Animator_HasState(m, 0, (int32_t)anim_hash("cien")) && !muse_Animator_HasState(m, 7, 0));
	muse_Animator_Play(m, (int32_t)anim_hash("cien"), -1, 0);
	tick(0); CHECK(in_state(a, "cien", 1)); EQ(x_of(a), 11 + 89 * 0.5f);
	muse_Animator_SetLayerWeight(m, 1, 1); tick(0); EQ(x_of(a), 100);
	muse_Animator_SetLayerWeight(m, 1, 0); tick(0); EQ(x_of(a), 11);
	CHECK(muse_Animator_GetAnimatorClipInfoCount(m, 0, true) == 1 && muse_Animator_GetAnimatorClipInfoCount(m, 0, false) == 0);
	Il2CppArray* clips = muse_Animator_GetCurrentAnimatorClipInfo(m, 0);
	CHECK(il2cpp_array_length(clips) == 1 && muse_AnimatorClipInfo_InstanceIDToAnimationClipPPtr(muse_items<MuseAnimatorClipInfo>(clips)[0].m_ClipInstanceID) != NULL);
	CHECK(il2cpp_array_length(muse_RuntimeAnimatorController_get_animationClips(muse_managed_id(id))) == 3);

	// Volver a poner el mismo controlador no reinicia; Rebind y apagar el objeto, sí.
	muse_Animator_set_runtimeAnimatorController(m, muse_managed_id(id)); CHECK(in_state(a, "B"));
	muse_Animator_Rebind(m, true); EQ(x_of(a), 0); tick(0); CHECK(in_state(a, "A"));
	tick(0.5f);
	muse_game_object_set_active(a->game_object, false); CHECK(!muse_Animator_get_isInitialized(m));
	tick(0.25f); EQ(x_of(a), 0.5f);
	muse_game_object_set_active(a->game_object, true); tick(0.25f); EQ(time_of(a), 0); EQ(x_of(a), 0);

	// Sustituto: el mismo estado con otro clip.
	OverrideData* o = (OverrideData*)muse_object_new(muse_type_by_id(MUSE_CLASS_AnimatorOverrideController), 0);
	o->controller = id;
	o->pairs.push(((ControllerData*)muse_object_find(id))->clips[0], MUSE_MEM_ANIMATION);
	o->pairs.push(mover("otro", 1, true, 50, 60)->id, MUSE_MEM_ANIMATION);
	muse_object_publish(o);
	muse_Animator_set_runtimeAnimatorController(m, muse_managed(o));
	tick(0); tick(0.5f); CHECK(in_state(a, "A")); EQ(x_of(a), 55);
	CHECK(muse_Animator_get_runtimeAnimatorController(m) == muse_managed(o) && il2cpp_object_get_class(muse_managed(o)) == find_class("UnityEngine.AnimationModule", "UnityEngine", "AnimatorOverrideController"));

	// Sin WriteDefaults lo que un estado no anima se queda como lo dejó el anterior.
	for (int defaults = 0; defaults < 2; defaults++)
	{
		Maker w("restos");
		w.add_layer("Base", 0);
		w.add_state("A", mover("a", 1, false, 3, 4)->id, 1, defaults != 0);
		w.from_state(1, 0, true, true, 1);
		w.add_state("nada", 0, 1, defaults != 0);
		MuseAnimator* r = animated(w.done(), 9);
		tick(0); tick(0.5f); EQ(x_of(r), 3.5f); tick(0.6f); CHECK(in_state(r, "nada")); EQ(x_of(r), defaults ? 9 : 3.5f);
	}
	// Un clon arranca su propia máquina.
	MuseGameObject* copy = (MuseGameObject*)muse_instantiate(a->game_object, NULL, false, NULL, NULL);
	MuseAnimator* q = (MuseAnimator*)muse_component_get_native(copy, MUSE_CLASS_Animator);
	CHECK(q != NULL && q != a && q->controller == a->controller && q->graph != NULL && q->graph != a->graph);
}

static void events()
{
	Il2CppClass* element = ui("LayoutElement");
	patch(element, "set_minWidth", 1, on_float);
	patch(element, "set_layoutPriority", 1, on_int);
	patch(ui("Text"), "set_text", 1, on_text);
	patch(element, "SetDirty", 0, on_plain);
	ClipData* c = mover("eventos", 1, true, 0, 1);
	add_event(c, 0, "set_text", "hola");
	add_event(c, 0.25f, "set_minWidth", "", 2.5f);
	add_event(c, 0.5f, "set_layoutPriority", "", 0, 7);
	add_event(c, 0.75f, "nadie");
	add_event(c, 1.5f, "SetDirty");                                      // tras el final: cuenta en el final
	ClipData* once = mover("una", 1, false, 0, 1);
	add_event(once, 1, "SetDirty");
	Maker k("avisa");
	k.add_layer("Base", 0);
	k.add_state("A", c->id);
	k.add_state("B", once->id);
	k.add_state("alreves", c->id, -1);
	MuseGameObject* go;
	MuseAnimator* a = animated(k.done(), 0, &go);
	muse_component_add(go, element); muse_component_add(go, ui("Text"));
	Il2CppObject* m = muse_managed(a);
	recorded = 0;
	tick(0); CHECK(order("t") && strcmp(records[0].text, "hola") == 0);
	tick(0.2f); CHECK(order("t"));
	tick(0.2f); CHECK(order("tf")); EQ(records[1].number, 2.5f);
	tick(0.11f); CHECK(order("tfi")); EQ(records[2].number, 7);
	tick(0.6f); CHECK(order("tfipt"));                                   // el del final antes que el de la vuelta siguiente
	recorded = 0; tick(2); CHECK(order("fiptfipt"));
	muse_Animator_Play(m, (int32_t)anim_hash("B"), 0, 0);
	recorded = 0; tick(0); tick(0.9f); CHECK(order("")); tick(0.2f); CHECK(order("p")); tick(1); CHECK(order("p"));
	muse_Animator_Play(m, (int32_t)anim_hash("alreves"), 0, 0);
	recorded = 0; tick(0); CHECK(order("p")); tick(0.6f); CHECK(order("pi")); tick(0.3f); CHECK(order("pif"));

	// Un evento puede apagar el objeto que lo mandó.
	muse_Animator_Play(m, (int32_t)anim_hash("B"), 0, 0.5f);
	tick(0); switch_off = go; recorded = 0;
	tick(0.6f); CHECK(order("p") && !go->active_in_hierarchy && a->graph == NULL);
	tick(1); switch_off = NULL;
}

static void behaviours()
{
	Il2CppClass* trigger = find_class("UniRx", "UniRx.Triggers", "ObservableStateMachineTrigger");
	patch(trigger, "OnStateEnter", 3, on_state<'E'>);
	patch(trigger, "OnStateUpdate", 3, on_state<'U'>);
	patch(trigger, "OnStateExit", 3, on_state<'X'>);
	Il2CppObject* made = il2cpp_object_new(trigger);
	il2cpp_runtime_object_init(made);
	const MuseId source = muse_id(muse_native(made));
	CHECK(source != 0);
	Maker k("guiones");
	k.add_layer("Base", 0);
	k.add_state("A", mover("a", 1, false, 0, 1)->id);
	k.from_state(1, 0.5f, true, true, 1);
	k.add_state("B", mover("b", 1, false, 0, 1)->id);
	k.from_state(0, 0, true, true, 1);
	k.c->behaviours.push(source, MUSE_MEM_ANIMATION);
	k.c->range_items.push(0, MUSE_MEM_ANIMATION);
	for (int i = 0; i < 2; i++) { const BehaviourRange r = { k.m().states[i].full, 0, 0, 1 }; k.c->ranges.push(r, MUSE_MEM_ANIMATION); }
	const uint32_t before = muse_object_count(MUSE_CLASS_MonoBehaviour);
	MuseAnimator* a = animated(k.done(), 0);
	recorded = 0;
	tick(0); CHECK(order("E") && records[0].state == (int32_t)anim_hash("A") && records[0].layer == 0);
	CHECK(muse_object_count(MUSE_CLASS_MonoBehaviour) == before + 1);   // una copia para los dos estados
	recorded = 0; tick(0.5f); CHECK(order("U")); EQ(records[0].time, 0.5f);
	recorded = 0; tick(0.6f); CHECK(order("EU") && records[0].state == (int32_t)anim_hash("B") && records[1].state == (int32_t)anim_hash("A"));
	recorded = 0; tick(0.2f); CHECK(order("UU"));
	recorded = 0; tick(0.3f); CHECK(order("XU") && records[0].state == (int32_t)anim_hash("A") && records[1].state == (int32_t)anim_hash("B"));
	recorded = 0; tick(0.6f); CHECK(order("EX") && records[0].state == (int32_t)anim_hash("A") && records[1].state == (int32_t)anim_hash("B"));
	muse_game_object_set_active(a->game_object, false);
	muse_object_destroy_pending(muse_clock.time + 1);
	CHECK(muse_object_count(MUSE_CLASS_MonoBehaviour) == before);
}

static uint32_t applied;
static void on_applied(Il2CppObject*, const MethodInfo*) { applied++; }

static void writes()
{
	MuseGameObject* go;
	ClipData* c = clip_new("campos", 1, false);
	const uint32_t path = anim_hash("hijo/imagen");
	add_binding(c, path, anim_hash("m_Color.a"), MUSE_CLASS_MonoBehaviour, 1); add_curve(c, 0, 1);
	add_binding(c, path, anim_hash("m_Type"), MUSE_CLASS_MonoBehaviour, 1); add_curve(c, 0, 3);
	add_binding(c, path, anim_hash("m_Preserve"), MUSE_CLASS_MonoBehaviour, 1); add_curve(c, 1, 1);      // no existe
	add_binding(c, path, anim_hash("m_PreserveAspect"), MUSE_CLASS_MonoBehaviour, 1); add_curve(c, 1, 1);
	add_binding(c, path, anim_hash("m_Sprite"), MUSE_CLASS_MonoBehaviour, 1, 0, true); add_curve(c, 0, 0);
	add_binding(c, path, 1460864421u, MUSE_CLASS_RectTransform, 1, 28); add_curve(c, 0, 40);
	add_binding(c, path, 1967290853u, MUSE_CLASS_RectTransform, 1, 28); add_curve(c, 100, 200);
	add_binding(c, path, 1574349066u, MUSE_CLASS_CanvasGroup, 1); add_curve(c, 0, 2);
	add_binding(c, anim_hash("hijo"), 2086281974u, MUSE_CLASS_GameObject, 1); add_curve(c, 1, 1);
	add_binding(c, anim_hash("apagado"), 2086281974u, MUSE_CLASS_GameObject, 1); add_curve(c, 0, 0);
	add_binding(c, anim_hash("hijo"), 4, MUSE_CLASS_Transform, 3, 4); add_curve(c, 0, 0); add_curve(c, 0, 90); add_curve(c, 0, 0);
	add_binding(c, anim_hash("no hay"), 1, MUSE_CLASS_Transform, 3); add_curve(c, 0, 0); add_curve(c, 0, 0); add_curve(c, 0, 0);
	c->references.push(0, MUSE_MEM_ANIMATION);
	Maker k("campos");
	k.add_layer("Base", 0);
	k.add_state("A", c->id);
	const MuseId id = k.done();
	go = muse_game_object_new("prueba", muse_scene_active()->handle);
	MuseGameObject *child = child_of(go, "hijo"), *image = child_of(child, "imagen"), *off = child_of(go, "apagado");
	MuseMonoBehaviour* b = (MuseMonoBehaviour*)muse_component_add(image, ui("Image"));
	MuseCanvasGroup* group = (MuseCanvasGroup*)muse_component_add(image, muse_type_class(muse_type_by_id(MUSE_CLASS_CanvasGroup)));
	static MethodInfo fake = *b->script->messages[MUSE_MSG_OnDidApplyAnimationProperties];
	fake.methodPointer = (Il2CppMethodPointer)on_applied;
	b->script->messages[MUSE_MSG_OnDidApplyAnimationProperties] = &fake;
	MuseAnimator* a = (MuseAnimator*)muse_component_add(go, find_class("UnityEngine.AnimationModule", "UnityEngine", "Animator"));
	muse_Animator_set_runtimeAnimatorController(muse_managed(a), muse_managed_id(id));
	Il2CppObject* m = muse_managed(b);
	uint32_t alpha, type, aspect;
	const MusePlanField* f = muse_plan_find(b->script->plan, "m_Color.a", &alpha);
	CHECK(f != NULL && muse_plan_find(b->script->plan, "m_Type", &type) && muse_plan_find(b->script->plan, "m_PreserveAspect", &aspect));
	MuseRectTransform* rect = (MuseRectTransform*)image->transform;
	tick(0); CHECK(applied == 1 && !off->active_self && child->active_self);
	tick(0); CHECK(applied == 1);                                        // nada cambió: no se avisa
	tick(0.4f); CHECK(applied == 2);
	EQ(*(float*)((char*)m + alpha), 0.4f);
	CHECK(*(int32_t*)((char*)m + type) == 1 && *((bool*)m + aspect));   // 1,2 redondeado
	EQ(rect->anchored.x, 16); EQ(rect->size_delta.x, 140); EQ(group->alpha, 0.8f);
	EQ(child->transform->rotation.y, sinf(18 * (float)M_PI / 180)); EQ(child->transform->rotation.w, cosf(18 * (float)M_PI / 180));
	tick(0.4f); EQ(group->alpha, 1); EQ(rect->rect.m_Width, 180);
	muse_transform_set_local(child->transform, NULL, NULL, NULL);
	*(float*)((char*)m + alpha) = 0; tick(0); EQ(*(float*)((char*)m + alpha), 0.8f);                      // el clip manda sobre lo que escriba otro

	// Un objeto que se apaga a sí mismo suelta su máquina.
	ClipData* s = clip_new("suicida", 1, false);
	add_binding(s, 0, 2086281974u, MUSE_CLASS_GameObject, 1);
	const ClipCurve curve = { 0, 2 };
	const ClipKey keys[2] = { { 0, 0, 0, 0, 1 }, { 0.5f, 0, 0, 0, 0 } };
	s->curves.push(curve, MUSE_MEM_ANIMATION); s->keys.push(keys[0], MUSE_MEM_ANIMATION); s->keys.push(keys[1], MUSE_MEM_ANIMATION);
	Maker w("suicida");
	w.add_layer("Base", 0);
	w.add_state("A", s->id);
	a = animated(w.done(), 0);
	tick(0); tick(0.4f); CHECK(a->game_object->active_self && a->graph != NULL);
	tick(0.2f); CHECK(!a->game_object->active_self && a->graph == NULL);
}

static void culling()
{
	Maker k("recorte");
	k.add_layer("Base", 0);
	k.add_state("A", mover("a", 1, true, 0, 1)->id);
	const MuseId id = k.done();
	MuseGameObject* go;
	MuseAnimator* a = animated(id, 0, &go);
	MuseRenderer* r = (MuseRenderer*)muse_component_add(go, core("SpriteRenderer"));
	muse_Animator_Rebind(muse_managed(a), false);
	a->culling_mode = 1;
	tick(0); tick(0.25f); EQ(x_of(a), 0); EQ(time_of(a), 0.25f);        // no se ve: el tiempo corre y la transformación no
	r->visible = true; tick(0.25f); EQ(x_of(a), 0.5f);
	r->visible = false; a->culling_mode = 0; tick(0.25f); EQ(x_of(a), 0.75f);
}

static void legacy()
{
	Il2CppClass* animation = find_class("UnityEngine.AnimationModule", "UnityEngine", "Animation");
	MuseGameObject* go = muse_game_object_new("antigua", muse_scene_active()->handle);
	muse_component_add(go, ui("LayoutElement"));
	MuseComponent* c = muse_component_add(go, animation);
	Il2CppObject* m = muse_managed(c);
	CHECK(muse_Animation_GetStateCount(m) == 0 && !muse_Animation_PlayDefaultAnimation(m, 0) && muse_Animation_get_clip(m) == NULL);
	// El componente no tiene cómo añadir clips desde C# en esta compilación: se lee uno vacío y se rellena a mano.
	ClipData *a = mover("uno", 1, false, 0, 10), *b = mover("dos", 2, false, 100, 200), *modern = mover("moderno", 1, false, 0, 1);
	a->legacy = b->legacy = true; b->wrap = 2;
	add_event(a, 0.5f, "SetDirty");
	uint8_t data[96];
	memset(data, 0, sizeof(data));
	MuseReader r;
	memset(&r, 0, sizeof(r));
	r.data = data; r.size = 12 + 4 + 12 + 4 + 4 + 4 + 4;
	MuseComponent* read = (MuseComponent*)muse_object_new(muse_type_by_id(MUSE_CLASS_Animation), 0);
	CHECK(read->type->read(read, &r) && r.at == r.size);
	muse_free(read);
	struct Head : MuseBehaviour { MuseId clip; MuseArray<MuseId> clips; };                 // principio de AnimationData
	Head* h = (Head*)c;
	h->clip = a->id;
	h->clips.push(a->id, MUSE_MEM_ANIMATION); h->clips.push(b->id, MUSE_MEM_ANIMATION); h->clips.push(modern->id, MUSE_MEM_ANIMATION);
	CHECK(muse_Animation_GetStateCount(m) == 3 && muse_Animation_GetStateAtIndex(m, 3) == NULL && muse_Animation_GetState(m, muse_string_new("tres")) == NULL);
	Il2CppObject* state = muse_Animation_GetState(m, muse_string_new("dos"));
	CHECK(state != NULL && state == muse_Animation_GetStateAtIndex(m, 1));
	recorded = 0;
	tick(0.1f); CHECK(muse_Animation_IsPlaying(m, muse_string_new("uno")));      // playAutomatically
	muse_Animation_INTERNAL_CALL_Stop(m);
	CHECK(muse_Animation_Play(m, muse_string_new("uno"), 0) && muse_Animation_IsPlaying(m, muse_string_new("uno")));
	recorded = 0;
	tick(0.1f); EQ(x_of(c), 0);
	tick(0.4f); EQ(x_of(c), 4); CHECK(order(""));
	tick(0.2f); EQ(x_of(c), 6); CHECK(order("p"));
	tick(0.6f); EQ(x_of(c), 10); CHECK(order("p") && !muse_Animation_get_isPlaying(m));
	tick(0.1f); EQ(x_of(c), 10);
	muse_AnimationState_set_speed(state, 2);
	CHECK(muse_Animation_Play(m, muse_string_new("dos"), 4));
	muse_AnimationState_set_normalizedTime(state, 0.25f);
	tick(0); EQ(x_of(c), 125);
	tick(0.25f); EQ(x_of(c), 150);
	tick(0.75f); EQ(x_of(c), 125);                                       // 2,5 s de un bucle de 2
	muse_AnimationState_set_time(state, 1); muse_AnimationState_set_speed(state, 0); tick(1); EQ(x_of(c), 150);
	CHECK(!muse_Animation_Play(m, muse_string_new("moderno"), 0));
	muse_object_destroy_now(go, true);
	CHECK(muse_get<muse_fields::TrackedReference_m_Ptr>(state) == 0);
}

// Clips escritos byte a byte, en el orden en que los deja el horneado.
struct Writer
{
	uint8_t data[4096];
	uint32_t at;
	Writer() : at(0) { memset(data, 0, sizeof(data)); }
	void u32(uint32_t v) { data[at] = (uint8_t)(v >> 24); data[at + 1] = (uint8_t)(v >> 16); data[at + 2] = (uint8_t)(v >> 8); data[at + 3] = (uint8_t)v; at += 4; }
	void f32(float v) { union { float f; uint32_t u; } n; n.f = v; u32(n.u); }
	void text(const char* v) { const uint32_t n = (uint32_t)strlen(v); u32(n); memcpy(data + at, v, n); at = (at + n + 3) & ~3u; }
	void zeros(uint32_t words) { at += words * 4; }
	// Dos claves de width valores, de a hacia b, con la pendiente que se diga en las dos puntas.
	void curve(uint32_t width, const float* a, const float* b, float length, float slope)
	{
		u32(2);
		for (int k = 0; k < 2; k++)
		{
			f32(k ? length : 0);
			for (uint32_t i = 0; i < width; i++) f32(k ? b[i] : a[i]);
			for (uint32_t i = 0; i < 2 * width; i++) f32(slope);
			u32(0); zeros(2 * width);
		}
		u32(2); u32(2); u32(4);
	}
	void head(const char* name, bool legacy) { text(name); data[at] = legacy; at += 4; }
	// Desde la frecuencia hasta el final, con las curvas densas y constantes que se den.
	void tail(float length, uint32_t frames, uint32_t dense, const float* samples, uint32_t constants, const float* constant)
	{
		f32(60); u32(0); zeros(7);
		zeros(10 + 7 + 1); zeros(2 * (10 + 1 + 4)); zeros(2); zeros(40 + 3);
		u32(0); u32(0);                              // de tramos, ninguna
		u32(frames); u32(dense); f32(30); f32(0);
		u32(frames * dense);
		for (uint32_t i = 0; i < frames * dense; i++) f32(samples[i]);
		u32(constants);
		for (uint32_t i = 0; i < constants; i++) f32(constant[i]);
		f32(0); f32(length); zeros(4); zeros(3); zeros(3);
	}
	ClipData* read()
	{
		MuseReader r;
		memset(&r, 0, sizeof(r));
		r.data = data; r.size = at;
		ClipData* c = (ClipData*)muse_object_new(muse_type_by_id(MUSE_CLASS_AnimationClip), 0);
		CHECK(c->type->read(c, &r) && r.at == at);
		muse_object_publish(c);
		return c;
	}
};

static void reading()
{
	const float r2 = 0.70710678f, none[4] = { 0, 0, 0, 1 }, turned[4] = { 0, 0, r2, r2 }, small[3] = { 0, 0, 1 }, large[3] = { 2, 4, 1 }, zero = 0, one = 1;
	Writer w;
	w.head("antiguo", true);
	w.u32(1); w.curve(4, none, turned, 2, 0); w.text("");                // giro
	w.u32(0);                                                            // giros comprimidos
	w.u32(1); w.curve(3, small, large, 1, 0); w.text("hijo");            // ángulos
	w.u32(1); w.curve(3, small, large, 1, 0); w.text("");                // posición
	w.u32(1); w.curve(3, small, large, 1, 0); w.text("hijo");            // escala
	w.u32(1); w.curve(1, &zero, &one, 1, INFINITY); w.text("m_IsActive"); w.text("hijo"); w.u32(MUSE_CLASS_GameObject); w.zeros(3);
	w.u32(0);                                                            // de referencias
	w.tail(1, 0, 0, NULL, 0, NULL);
	w.zeros(1 + 1 + 1 + 1);                                              // uniones, referencias, marcas y eventos
	ClipData* c = w.read();
	EQ(c->length, 2);
	CHECK(c->legacy && c->bindings.count == 5 && c->curves.count == 4 + 3 + 3 + 3 + 1);
	MuseGameObject* go = muse_game_object_new("raiz", muse_scene_active()->handle);
	MuseGameObject* child = child_of(go, "hijo");
	Layout l = Layout();
	Bound b = Bound();
	layout_build(&l, &c->id, 1);
	CHECK(l.properties.count == 5);
	bound_open(&b, &l, go->transform);
	MuseArray<uint8_t> mask = MuseArray<uint8_t>();
	mask.resize(l.properties.count, MUSE_MEM_MISC);
	layout_sample(&l, 0, 0.5f, b.values.data, mask.data);
	bound_write(&b, &l, NULL, true);
	EQ(go->transform->position.x, 1); EQ(go->transform->position.y, 2); EQ(go->transform->position.z, 1);
	EQ(child->transform->scale.x, 1); EQ(child->transform->scale.y, 2); EQ(child->transform->scale.z, 1);
	CHECK(!child->active_self);                                          // pendiente infinita: a saltos
	layout_sample(&l, 0, 2, b.values.data, mask.data);
	bound_write(&b, &l, NULL, true);
	EQ(go->transform->rotation.z, r2); EQ(go->transform->rotation.w, r2);
	CHECK(child->active_self);
	mask.clear(); bound_close(&b); layout_clear(&l);

	// Densas y constantes: la unión de posición ocupa las tres densas, y la de escala las tres constantes.
	const float samples[9] = { 0, 10, 20, 3, 13, 23, 9, 19, 29 }, constants[3] = { 5, 6, 7 };
	Writer d;
	d.head("denso", false);
	d.zeros(7);
	d.tail(0.1f, 3, 3, samples, 3, constants);
	d.u32(2);
	for (uint32_t k = 0; k < 2; k++) { d.u32(0); d.u32(k ? 3 : 1); d.zeros(3); d.u32(MUSE_CLASS_Transform); d.zeros(1); }
	d.zeros(1 + 1 + 1);
	c = d.read();
	CHECK(c->bindings.count == 2 && c->curves.count == 6 && c->bindings[1].curve == 3);
	EQ(clip_sample(c, 0, -1), 0); EQ(clip_sample(c, 1, 0), 10);
	EQ(clip_sample(c, 0, 0.5f / 30), 1.5f); EQ(clip_sample(c, 2, 1.5f / 30), 26);
	EQ(clip_sample(c, 0, 2.0f / 30), 9); EQ(clip_sample(c, 2, 5), 29);
	EQ(clip_sample(c, 3, 0.05f), 5); EQ(clip_sample(c, 5, 0.05f), 7);
	muse_object_destroy_now(go, true);
}

int main()
{
	if (!begin()) return 2;
	muse_scene_set_active(muse_scene_new("prueba", -1));
	size_t memory = 0;
	for (int round = 0; round < 2; round++)
	{
		hashes(); exits(); any_state(); interruptions(); speeds(); speed_parameters(); reading(); play_and_layers(); events(); behaviours();
		if (round == 0) writes();
		culling(); legacy();
		MuseArray<MuseId> all = MuseArray<MuseId>();
		muse_object_each(0, [](MuseObject* o, void* user) -> bool { ((MuseArray<MuseId>*)user)->push(o->id, MUSE_MEM_MISC); return true; }, &all);
		muse_object_destroy_set(all.data, all.count);
		all.clear();
		muse_object_destroy_pending(1e30);
		const size_t used = muse_memory_used(MUSE_MEM_ANIMATION);
		MUSE_LOG("memoria de animación tras destruir todo: %u bytes", (unsigned)used);
		if (round == 1) CHECK(used == memory);
		memory = used;
	}
	return finish("animacion_maquina");
}
