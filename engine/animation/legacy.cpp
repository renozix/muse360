// Animation y AnimationState, el sistema antiguo: cada estado es un clip marcado como antiguo que se escribe tal cual.
#include "animation.h"
#include <math.h>

namespace
{
enum { WRAP_DEFAULT = 0, WRAP_ONCE = 1, WRAP_LOOP = 2, WRAP_PINGPONG = 4, WRAP_CLAMP_FOREVER = 8 };
struct LegacyState
{
	MuseId clip;
	float time, speed, weight, previous;
	bool playing, fresh, bound_ready;
	uint32_t root;                                   // AnimationState gestionado
	Layout layout;
	Bound bound;
};
// Los estados van sueltos: C# guarda su dirección en TrackedReference.m_Ptr.
struct AnimationData : MuseBehaviour
{
	MuseId clip;
	MuseArray<MuseId> clips;
	MuseArray<LegacyState*> states;
	int32_t wrap, culling;
	bool automatic, physics, started;
};

LegacyState* state_for(AnimationData* a, MuseId clip)
{
	for (uint32_t i = 0; i < a->states.count; i++) if (a->states[i]->clip == clip) return a->states[i];
	LegacyState* s = (LegacyState*)muse_alloc(sizeof(LegacyState), MUSE_MEM_ANIMATION);
	s->clip = clip;
	s->speed = s->weight = 1;
	a->states.push(s, MUSE_MEM_ANIMATION);
	return s;
}
void make_states(AnimationData* a)
{
	for (uint32_t i = 0; i < a->clips.count; i++) if (muse_ref<ClipData>(a->clips[i]) != NULL) state_for(a, a->clips[i]);
	if (muse_ref<ClipData>(a->clip) != NULL) state_for(a, a->clip);
}
LegacyState* state_named(AnimationData* a, Il2CppString* name)
{
	make_states(a);
	char text[256];
	muse_string_utf8(name, text, sizeof(text));
	for (uint32_t i = 0; i < a->states.count; i++) if (strcmp(muse_object_name(muse_object_find(a->states[i]->clip)), text) == 0) return a->states[i];
	return NULL;
}

void rewind(LegacyState* s) { s->playing = false; s->time = s->previous = 0; }
void stop(AnimationData* a) { for (uint32_t i = 0; i < a->states.count; i++) rewind(a->states[i]); }

bool play(AnimationData* a, LegacyState* s, int32_t mode)
{
	const ClipData* c = s ? muse_ref<ClipData>(s->clip) : NULL;
	if (c == NULL) return false;
	if (!c->legacy) { muse_warn_once("Animation con un clip que no está marcado como antiguo: Unity tampoco lo reproduce", NULL); return false; }
	if (!muse_behaviour_active(a)) return false;
	if (mode != 0 && mode != 4) muse_warn_once("Animation.Play con un modo desconocido", NULL);
	for (uint32_t i = 0; i < a->states.count; i++) if (a->states[i] != s) rewind(a->states[i]);       // una sola capa: los dos modos paran lo demás
	if (!s->playing) s->fresh = true;
	s->playing = true;
	if (!s->bound_ready)
	{
		s->bound_ready = true;
		layout_build(&s->layout, &s->clip, 1);
		bound_open(&s->bound, &s->layout, a->game_object->transform);
	}
	return true;
}

void state_free(LegacyState* s)
{
	if (Il2CppObject* m = muse_root_get(s->root)) muse_set<muse_fields::TrackedReference_m_Ptr>(m, 0);
	muse_root_free(s->root);
	bound_close(&s->bound);
	layout_clear(&s->layout);
	muse_free(s);
}

// Instante del clip para un tiempo acumulado.
float wrapped(float time, float length, int32_t wrap)
{
	if (length <= 0) return 0;
	if (wrap == WRAP_LOOP) return time - floorf(time / length) * length;
	if (wrap == WRAP_PINGPONG) { const float t = time - floorf(time / (2 * length)) * 2 * length; return t > length ? 2 * length - t : t; }
	return time < 0 ? 0 : time > length ? length : time;
}

// Eventos en (from, to] de un clip en bucle, o entre los dos instantes si no lo está; con first, también el de partida.
void cross(const ClipData* c, float from, float to, int32_t wrap, bool first, AnimList<uint32_t>* fired)
{
	const float length = c->length;
	const int turns = wrap == WRAP_LOOP && length > 0 ? (int)floorf(to / length) : 0, start = wrap == WRAP_LOOP && length > 0 ? (int)floorf(from / length) : 0;
	for (int turn = start; turn <= turns && turn - start < 16; turn++)
		for (uint32_t i = 0; i < c->events.count; i++)
		{
			const float at = fminf(c->events[i].time, length) + turn * length;
			if (at <= to && (first ? at >= from : at > from)) fired->add(i);
		}
}

void update(MuseId id, float delta)                  // llama a C#
{
	AnimationData* a = muse_ref<AnimationData>(id);
	if (!a->started)
	{
		a->started = true;
		if (a->automatic && a->clip != 0) { make_states(a); play(a, state_for(a, a->clip), 0); }
	}
	LegacyState* s = NULL;
	for (uint32_t i = 0; i < a->states.count && s == NULL; i++) if (a->states[i]->playing) s = a->states[i];
	const ClipData* c = s ? muse_ref<ClipData>(s->clip) : NULL;
	if (c == NULL) return;
	const int32_t wrap = a->wrap != WRAP_DEFAULT ? a->wrap : c->wrap;
	const bool first = s->fresh;
	s->fresh = false;
	if (!first) s->time += delta * s->speed;
	const float time = s->time, previous = s->previous;
	s->previous = time;
	if (wrap == WRAP_PINGPONG && c->events.count) muse_warn_once("Animation con eventos en vaivén sin escribir", NULL);
	AnimList<uint32_t> fired;
	if (wrap != WRAP_PINGPONG && time >= previous) cross(c, previous, time, wrap, first, &fired);
	static MuseArray<uint8_t> mask;
	mask.resize(s->layout.properties.count, MUSE_MEM_ANIMATION);
	if (s->bound.values.count) layout_sample(&s->layout, 0, wrapped(time, c->length, wrap), s->bound.values.data, mask.data);
	const MuseId clip = c->id, go = a->game_object->id;
	// Una sola vez: al llegar al final escribe ese instante, para y vuelve a cero.
	if (!first && wrap <= WRAP_ONCE && (s->speed >= 0 ? time >= c->length : time <= 0)) rewind(s);
	if (s->weight > 0) bound_write(&s->bound, &s->layout, NULL, true);
	for (uint32_t i = 0; i < fired.count; i++) clip_fire(clip, fired[i], go);
}

void construct_animation(MuseObject* o) { ((AnimationData*)o)->automatic = true; }
bool read_animation(MuseObject* o, MuseReader* r)
{
	AnimationData* a = (AnimationData*)o;
	muse_behaviour_read(a, r);
	a->clip = muse_read_reference(r);
	for (uint32_t n = muse_read_count(r, 12); n != 0 && !r->failed; n--) a->clips.push(muse_read_reference(r), MUSE_MEM_ANIMATION);
	muse_read_align(r);
	a->wrap = muse_read_i32(r);
	a->automatic = muse_read_bool(r); a->physics = muse_read_bool(r);
	muse_read_align(r);
	a->culling = muse_read_i32(r);
	return !r->failed;
}
void clone_animation(MuseObject* to, const MuseObject* from, const MuseRemap*)
{
	AnimationData* a = (AnimationData*)to;
	const AnimationData* b = (const AnimationData*)from;
	a->clip = b->clip; a->wrap = b->wrap; a->automatic = b->automatic; a->physics = b->physics; a->culling = b->culling;
	for (uint32_t i = 0; i < b->clips.count; i++) a->clips.push(b->clips[i], MUSE_MEM_ANIMATION);
}
void activate_animation(MuseObject* o, bool on)
{
	AnimationData* a = (AnimationData*)o;
	if (on) { a->started = false; return; }
	stop(a);
	for (uint32_t i = 0; i < a->states.count; i++) { bound_close(&a->states[i]->bound); a->states[i]->bound_ready = false; }
}
void visit_animation(MuseObject* o, MuseVisitor* v)
{
	const AnimationData* a = (AnimationData*)o;
	muse_visit(v, muse_id(a->game_object));
	muse_visit(v, a->clip);
	for (uint32_t i = 0; i < a->clips.count; i++) muse_visit(v, a->clips[i]);
}
void destruct_animation(MuseObject* o)
{
	AnimationData* a = (AnimationData*)o;
	for (uint32_t i = 0; i < a->states.count; i++) state_free(a->states[i]);
	a->states.clear(); a->clips.clear();
}

MuseTypeInfo animation_type = { MUSE_CLASS_Animation, "Animation", NULL, sizeof(AnimationData), MUSE_TYPE_COMPONENT | MUSE_TYPE_SINGLE | MUSE_TYPE_ENABLED, "UnityEngine.AnimationModule", "UnityEngine", 0xc541c6dfb6478d2cull,
	construct_animation, read_animation, NULL, clone_animation, activate_animation, visit_animation, destruct_animation };

AnimationData* self_animation(Il2CppObject* self) { return muse_self<AnimationData>(self); }
LegacyState* self_state(Il2CppObject* self)
{
	LegacyState* s = self ? (LegacyState*)muse_get<muse_fields::TrackedReference_m_Ptr>(self) : NULL;
	if (s == NULL) muse_throw_null("AnimationState");
	return s;
}
Il2CppObject* managed_state(LegacyState* s)
{
	if (s == NULL) return NULL;
	if (s->root == 0)
	{
		const Il2CppAssembly* a = il2cpp_domain_assembly_open(il2cpp_domain_get(), "UnityEngine.AnimationModule");
		Il2CppClass* k = a ? il2cpp_class_from_name(il2cpp_assembly_get_image(a), "UnityEngine", "AnimationState") : NULL;
		if (k == NULL) { muse_warn_once("clase gestionada ausente", "AnimationState"); return NULL; }
		Il2CppObject* o = il2cpp_object_new(k);
		muse_set<muse_fields::TrackedReference_m_Ptr>(o, (intptr_t)s);
		s->root = muse_root_new(o);
	}
	return muse_root_get(s->root);
}
}

void legacy_types() { animation_type.base = muse_type_by_id(MUSE_CLASS_Behaviour); muse_type_register(&animation_type); }

void legacy_update(float delta)
{
	AnimList<MuseId> list;
	muse_object_each(MUSE_CLASS_Animation, [](MuseObject* o, void* user) -> bool { if (muse_behaviour_active((MuseBehaviour*)o)) ((AnimList<MuseId>*)user)->add(o->id); return true; }, &list);
	for (uint32_t i = 0; i < list.count; i++) { const AnimationData* a = muse_ref<AnimationData>(list[i]); if (a != NULL && muse_behaviour_active(a)) update(list[i], delta); }
}

// ---- C#
Il2CppObject* muse_Animation_GetState(Il2CppObject* self, Il2CppString* name) { return managed_state(state_named(self_animation(self), name)); }
Il2CppObject* muse_Animation_GetStateAtIndex(Il2CppObject* self, int32_t index)
{
	AnimationData* a = self_animation(self);
	make_states(a);
	return index >= 0 && (uint32_t)index < a->states.count ? managed_state(a->states[index]) : NULL;
}
int32_t muse_Animation_GetStateCount(Il2CppObject* self) { AnimationData* a = self_animation(self); make_states(a); return (int32_t)a->states.count; }
void muse_Animation_INTERNAL_CALL_Stop(Il2CppObject* self_) { stop(self_animation(self_)); }
bool muse_Animation_IsPlaying(Il2CppObject* self, Il2CppString* name) { const LegacyState* s = state_named(self_animation(self), name); return s != NULL && s->playing; }
bool muse_Animation_Play(Il2CppObject* self, Il2CppString* animation, int32_t mode)
{
	AnimationData* a = self_animation(self);
	LegacyState* s = state_named(a, animation);
	if (s == NULL) muse_warn_once("Animation.Play de un estado que no existe", NULL);
	return play(a, s, mode);
}
bool muse_Animation_PlayDefaultAnimation(Il2CppObject* self, int32_t mode)
{
	AnimationData* a = self_animation(self);
	make_states(a);
	return a->clip != 0 && muse_ref<ClipData>(a->clip) != NULL && play(a, state_for(a, a->clip), mode);
}
void muse_Animation_set_clip(Il2CppObject* self, Il2CppObject* value) { self_animation(self)->clip = muse_id(muse_argument<ClipData>(value)); }
void muse_Animation_set_playAutomatically(Il2CppObject* self, bool value) { self_animation(self)->automatic = value; }
void muse_Animation_AddClip(Il2CppObject* self, Il2CppObject* clip, Il2CppString* newName, int32_t firstFrame, int32_t lastFrame, bool)
{
	AnimationData* a = self_animation(self);
	const ClipData* c = muse_argument<ClipData>(clip);
	if (c == NULL) muse_throw_null("clip");
	char text[256];
	muse_string_utf8(newName, text, sizeof(text));
	if (strcmp(text, muse_object_name(c)) != 0) muse_warn_once("Animation.AddClip con otro nombre: el estado conserva el del clip", NULL);
	if (firstFrame > 0 || lastFrame < (int32_t)(c->length * c->rate)) muse_warn_once("Animation.AddClip con un tramo: entra el clip entero", NULL);
	for (uint32_t i = 0; i < a->clips.count; i++) if (a->clips[i] == c->id) return;
	a->clips.push(c->id, MUSE_MEM_ANIMATION);
}
// Sin mezcla de estados: con peso se ve entero y sin él no se ve.
void muse_Animation_Blend(Il2CppObject* self, Il2CppString* animation, float targetWeight, float)
{
	AnimationData* a = self_animation(self);
	LegacyState* s = state_named(a, animation);
	if (s == NULL) { muse_warn_once("Animation.Blend de un estado que no existe", NULL); return; }
	muse_warn_once("Animation.Blend: el cambio es inmediato", NULL);
	s->weight = targetWeight;
	if (targetWeight > 0 && !s->playing) play(a, s, 0);
}
Il2CppObject* muse_Animation_get_clip(Il2CppObject* self) { return muse_managed_id(self_animation(self)->clip); }
bool muse_Animation_get_isPlaying(Il2CppObject* self)
{
	const AnimationData* a = self_animation(self);
	for (uint32_t i = 0; i < a->states.count; i++) if (a->states[i]->playing) return true;
	return false;
}
void muse_AnimationState_set_speed(Il2CppObject* self, float value) { self_state(self)->speed = value; }
void muse_AnimationState_set_time(Il2CppObject* self, float value) { LegacyState* s = self_state(self); s->time = s->previous = value; }
void muse_AnimationState_set_normalizedTime(Il2CppObject* self, float value)
{
	LegacyState* s = self_state(self);
	const ClipData* c = muse_ref<ClipData>(s->clip);
	s->time = s->previous = c ? value * c->length : 0;
}
void muse_AnimationState_set_layer(Il2CppObject* self, int32_t value) { self_state(self); if (value != 0) muse_warn_once("AnimationState.layer: solo hay una capa", NULL); }
Il2CppObject* muse_AnimationState_get_clip(Il2CppObject* self) { return muse_managed_id(self_state(self)->clip); }
void muse_AnimationState_set_weight(Il2CppObject* self, float value)
{
	self_state(self)->weight = value;
	if (value > 0 && value < 1) muse_warn_once("AnimationState.weight parcial sin escribir: cuenta como 1", NULL);
}
