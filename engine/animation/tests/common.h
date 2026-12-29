// Clips y controladores hechos a mano para las pruebas del paquete.
#pragma once
#include "objects/tests/common.h"
#include "animation/animation.h"

static inline ClipData* clip_new(const char* name, float length, bool loop)
{
	ClipData* c = (ClipData*)muse_object_new(muse_type_by_id(MUSE_CLASS_AnimationClip), 0);
	c->name = muse_strdup(name, MUSE_MEM_OBJECT);
	c->length = length;
	c->loop = loop;
	muse_object_publish(c);
	return c;
}
static inline void add_curve(ClipData* c, float from, float to)            // una recta de punta a punta
{
	const ClipCurve curve = { c->keys.count, 1 };
	const ClipKey key = { 0, 0, 0, c->length > 0 ? (to - from) / c->length : 0, from };
	c->curves.push(curve, MUSE_MEM_ANIMATION);
	c->keys.push(key, MUSE_MEM_ANIMATION);
}
static inline void add_binding(ClipData* c, uint32_t path, uint32_t attribute, int32_t class_id, uint8_t width, uint8_t custom = 0, bool reference = false)
{
	ClipBinding b = ClipBinding();
	b.path = path; b.attribute = attribute; b.class_id = class_id; b.width = width; b.custom = custom; b.reference = reference;
	b.curve = c->curves.count;
	c->bindings.push(b, MUSE_MEM_ANIMATION);
}
static inline ClipData* mover(const char* name, float length, bool loop, float from, float to, uint32_t path = 0)
{
	ClipData* c = clip_new(name, length, loop);
	add_binding(c, path, 1, MUSE_CLASS_Transform, 3);
	add_curve(c, from, to); add_curve(c, 0, 0); add_curve(c, 0, 0);
	return c;
}
static inline void add_event(ClipData* c, float time, const char* function, const char* text = "", float number = 0, int32_t integer = 0)
{
	const ClipEvent e = { time, muse_strdup(function, MUSE_MEM_ANIMATION), muse_strdup(text, MUSE_MEM_ANIMATION), 0, number, integer, false };
	c->events.push(e, MUSE_MEM_ANIMATION);
}

struct Maker
{
	ControllerData* c;
	uint32_t layer;
	explicit Maker(const char* name) : layer(0) { c = (ControllerData*)muse_object_new(muse_type_by_id(MUSE_CLASS_AnimatorController), 0); c->name = muse_strdup(name, MUSE_MEM_OBJECT); }
	Machine& m() { return c->machines[layer]; }
	void add_layer(const char* name, float weight, bool additive = false)
	{
		layer = c->layers.count;
		const Layer l = { layer, anim_hash(name), weight, additive };
		c->layers.push(l, MUSE_MEM_ANIMATION);
		c->machines.resize(layer + 1, MUSE_MEM_ANIMATION);
		label(name);
	}
	void label(const char* text) { const Label l = { anim_hash(text), muse_strdup(text, MUSE_MEM_ANIMATION) }; c->labels.push(l, MUSE_MEM_ANIMATION); }
	void add_parameter(const char* name, int32_t type, float value = 0)
	{
		Parameter p;
		p.id = anim_hash(name); p.type = type; p.value.i = 0;
		if (type == PARAMETER_FLOAT) p.value.f = value; else p.value.i = (int32_t)value;
		c->parameters.push(p, MUSE_MEM_ANIMATION);
		label(name);
	}
	// Las transiciones se añaden con las de su estado seguidas; las de cualquier estado, al final.
	uint32_t add_state(const char* name, MuseId clip, float speed = 1, bool defaults = true)
	{
		State s = State();
		s.name = s.path = anim_hash(name);
		s.full = anim_crc(anim_hash("Base."), name, (uint32_t)strlen(name));
		s.tag = anim_hash("");
		s.speed = speed;
		s.write_defaults = defaults;
		s.motion = -1;
		if (clip != 0) { s.motion = (int32_t)c->clips.count; c->clips.push(clip, MUSE_MEM_ANIMATION); }
		s.first = m().transitions.count;
		m().states.push(s, MUSE_MEM_ANIMATION);
		m().any_first = m().transitions.count;
		return m().states.count - 1;
	}
	Transition& add_transition(uint32_t target, float duration, bool fixed, bool has_exit, float exit, const char* parameter = NULL, uint32_t mode = 1, float threshold = 0)
	{
		Transition t = Transition();
		t.first_condition = m().conditions.count;
		if (parameter) { const Condition k = { mode, anim_hash(parameter), threshold }; m().conditions.push(k, MUSE_MEM_ANIMATION); t.condition_count = 1; }
		t.target = target; t.duration = duration; t.fixed = fixed; t.has_exit = has_exit; t.exit = exit; t.ordered = t.to_self = true;
		t.id = anim_hash("salto");
		m().transitions.push(t, MUSE_MEM_ANIMATION);
		return m().transitions[m().transitions.count - 1];
	}
	Transition& from_state(uint32_t target, float duration, bool fixed, bool has_exit, float exit, const char* parameter = NULL, uint32_t mode = 1, float threshold = 0)
	{
		add_transition(target, duration, fixed, has_exit, exit, parameter, mode, threshold);
		m().states[m().states.count - 1].count++;
		m().any_first++;
		return m().transitions[m().transitions.count - 1];
	}
	Transition& from_any(uint32_t target, float duration, bool fixed, const char* parameter, uint32_t mode = 1, float threshold = 0) { m().any_count++; return add_transition(target, duration, fixed, false, 0, parameter, mode, threshold); }
	MuseId done() { muse_object_publish(c); return c->id; }
};

static inline MuseAnimator* animated(MuseId controller, float x, MuseGameObject** object = NULL, int32_t update_mode = 0)
{
	static Il2CppClass* const k = find_class("UnityEngine.AnimationModule", "UnityEngine", "Animator");
	MuseGameObject* go = muse_game_object_new("prueba", muse_scene_active()->handle);
	const MuseVector3 p = { x, 0, 0 };
	muse_transform_set_local(go->transform, &p, NULL, NULL);
	MuseAnimator* a = (MuseAnimator*)muse_component_add(go, k);
	a->update_mode = update_mode;
	muse_Animator_set_runtimeAnimatorController(muse_managed(a), muse_managed_id(controller));
	if (object) *object = go;
	return a;
}
static inline MuseGameObject* child_of(MuseGameObject* parent, const char* name)
{
	MuseGameObject* go = muse_game_object_new(name, muse_scene_active()->handle);
	muse_transform_set_parent(go->transform, parent->transform, false);
	return go;
}
static inline float x_of(const MuseComponent* c) { return c->game_object->transform->position.x; }
