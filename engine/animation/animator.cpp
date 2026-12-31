// Animator: máquina de estados, mezcla de capas, eventos y StateMachineBehaviour. El orden de cada paso es el que documenta Unity:
// estados, eventos, avisos a los StateMachineBehaviour y escritura de propiedades.
#include "animation.h"
#include <math.h>

namespace
{
Il2CppClass* animation_class(const char* name)
{
	const Il2CppAssembly* a = il2cpp_domain_assembly_open(il2cpp_domain_get(), "UnityEngine.AnimationModule");
	return a ? il2cpp_class_from_name(il2cpp_assembly_get_image(a), "UnityEngine", name) : NULL;
}

struct Playing { int32_t state; float time, previous; bool fresh; };     // time en vueltas del clip; fresh: aún sin eventos, cuenta el instante inicial
struct Call { int32_t kind; uint32_t layer; uint32_t state; MuseAnimatorStateInfo info; };
enum { CALL_ENTER, CALL_UPDATE, CALL_EXIT };
struct Fired { MuseId clip; uint32_t event; };
struct Track
{
	Playing now, next;                               // next.state -1: sin transición
	int32_t transition;                              // índice en Machine::transitions
	bool from_any, started, asked;
	float elapsed, duration;                         // segundos de la transición
	float weight;
	int32_t asked_state;
	float asked_time;                                // Play y CrossFade: se atienden en el siguiente paso
	float asked_fade; bool asked_fixed;              // CrossFade: duración, en segundos o en vueltas del estado que sale
	MuseArray<float> frozen;                         // pose en la que se interrumpió una transición
	MuseArray<uint8_t> frozen_mask;
};
struct Instance { uint32_t state, layer; MuseId object; };
struct Graph
{
	Bound bound;
	MuseArray<Track> tracks;
	MuseArray<Value> parameters;
	MuseArray<uint8_t> spent;                        // disparadores usados en este paso
	MuseArray<Fired> fired;
	MuseArray<Call> calls;
	MuseArray<Instance> behaviours;
	bool prepared, written;
};
inline Graph* graph_of(const MuseAnimator* a) { return (Graph*)a->graph; }

void graph_free(MuseAnimator* a)
{
	Graph* g = graph_of(a);
	if (g == NULL) return;
	a->graph = NULL;
	for (uint32_t i = 0; i < g->behaviours.count; i++)
	{
		bool seen = false;                           // la misma instancia puede servir a varios estados
		for (uint32_t k = 0; k < i; k++) seen = seen || g->behaviours[k].object == g->behaviours[i].object;
		MuseObject* o = seen ? NULL : muse_object_find(g->behaviours[i].object);
		if (o != NULL && !(o->flags & MUSE_OBJECT_PERSISTENT)) muse_object_destroy(o, 0);
	}
	for (uint32_t i = 0; i < g->tracks.count; i++) { g->tracks[i].frozen.clear(); g->tracks[i].frozen_mask.clear(); }
	bound_close(&g->bound);
	g->tracks.clear(); g->parameters.clear(); g->spent.clear(); g->fired.clear(); g->calls.clear(); g->behaviours.clear();
	muse_free(g);
}

void graph_new(MuseAnimator* a)
{
	graph_free(a);
	const ControllerData* c = controller_base(a->controller);
	const Layout* l = controller_layout(a->controller);
	if (c == NULL || l == NULL || a->game_object == NULL || a->game_object->transform == NULL) return;
	Graph* g = (Graph*)muse_alloc(sizeof(Graph), MUSE_MEM_ANIMATION);
	g->tracks.resize(c->layers.count, MUSE_MEM_ANIMATION);
	for (uint32_t i = 0; i < c->layers.count; i++) { Track& t = g->tracks[i]; t.now.state = t.next.state = t.transition = -1; t.weight = i == 0 ? 1 : c->layers[i].weight; }
	g->parameters.resize(c->parameters.count, MUSE_MEM_ANIMATION);
	g->spent.resize(c->parameters.count, MUSE_MEM_ANIMATION);
	for (uint32_t i = 0; i < c->parameters.count; i++) g->parameters[i] = c->parameters[i].value;
	bound_open(&g->bound, l, a->game_object->transform);
	a->graph = g;
}

// ---- Máquina de estados. Sin C#: lo que haya que avisar queda en fired y calls.
struct Step
{
	const ControllerData* controller;
	const Layout* layout;
	Graph* graph;

	const Machine& machine(uint32_t layer) const { return controller->machines[controller->layers[layer].machine]; }
	const ClipData* clip(const State& s) const { return s.motion >= 0 && (uint32_t)s.motion < layout->uses.count ? muse_ref<ClipData>(layout->uses[s.motion].clip) : NULL; }
	// Un estado sin clip, o con uno de duración nula, dura un segundo.
	float length(const State& s) const { const ClipData* c = clip(s); return c != NULL && c->length > 0 ? c->length : 1; }

	float multiplier(const State& s) const
	{
		if (s.speed_parameter == 0) return 1;
		for (uint32_t p = 0; p < controller->parameters.count; p++) if (controller->parameters[p].id == s.speed_parameter) return graph->parameters[p].f;
		return 1;
	}
	// La velocidad con la que corre ahora. Un parámetro negativo la invierte, igual que una velocidad negativa del estado.
	float speed(const State& s) const { return s.speed * multiplier(s); }

	bool holds(const Machine& m, uint32_t first, uint32_t count, float time) const
	{
		for (uint32_t i = first; i < first + count; i++)
		{
			const Condition& c = m.conditions[i];
			uint32_t p = 0;
			while (p < controller->parameters.count && controller->parameters[p].id != c.parameter) p++;
			if (p == controller->parameters.count) return false;
			const Value v = graph->parameters[p];
			const bool number = controller->parameters[p].type == PARAMETER_FLOAT;
			const float f = number ? v.f : (float)v.i;
			bool ok;
			switch (c.mode)
			{
			case 1: ok = number ? v.f != 0 : v.i != 0; break;            // If
			case 2: ok = number ? v.f == 0 : v.i == 0; break;            // IfNot
			case 3: ok = f > c.threshold; break;
			case 4: ok = f < c.threshold; break;
			case 6: ok = f == c.threshold; break;
			case 7: ok = f != c.threshold; break;
			default: ok = false;
			}
			if (!ok) return false;
		}
		return true;
	}
	void spend(const Machine& m, uint32_t first, uint32_t count)
	{
		for (uint32_t i = first; i < first + count; i++)
			for (uint32_t p = 0; p < controller->parameters.count; p++)
				if (controller->parameters[p].id == m.conditions[i].parameter && controller->parameters[p].type == PARAMETER_TRIGGER) graph->spent[p] = 1;
	}
	// Las entradas y salidas de una máquina son estados sin duración: se siguen hasta dar con uno de verdad.
	// peek: solo se quiere saber cuál sería, sin gastar disparadores.
	int32_t resolve(const Machine& m, uint32_t target, bool peek = false)
	{
		for (int hops = 0; target >= SELECTOR_BASE && hops < 8; hops++)
		{
			const uint32_t index = target - SELECTOR_BASE;
			target = 0xFFFFFFFF;
			if (index >= m.selectors.count) break;
			const Selector& s = m.selectors[index];
			for (uint32_t i = s.first; i < s.first + s.count; i++)
				if (holds(m, m.exits[i].first_condition, m.exits[i].condition_count, 0)) { if (!peek) spend(m, m.exits[i].first_condition, m.exits[i].condition_count); target = m.exits[i].target; break; }
		}
		return target < m.states.count ? (int32_t)target : -1;
	}
	// El estado con el que empieza una capa.
	int32_t start(const Machine& m, bool peek)
	{
		uint32_t first = m.start;
		for (uint32_t i = 0; i < m.selectors.count; i++) if (m.selectors[i].entry) { first = SELECTOR_BASE + i; break; }
		const int32_t state = resolve(m, first, peek);
		return state >= 0 ? state : resolve(m, m.start, peek);
	}
	// Lo que suena para quien pregunta. En Unity un Animator recién encendido ya está en su estado inicial; aquí la máquina
	// arranca en el primer paso, y hasta entonces se contesta con el estado en que va a empezar. El juego mide así, nada más
	// crearlos, cuánto duran los textos de juicio: con cero los apagaba antes de que se vieran.
	Playing current(uint32_t layer)
	{
		const Track& t = graph->tracks[layer];
		if (t.started) return t.now;
		const Playing p = { start(machine(layer), true), 0, 0, false };
		return p;
	}

	MuseAnimatorStateInfo info(const Machine& m, const Playing& p) const
	{
		MuseAnimatorStateInfo v = MuseAnimatorStateInfo();
		if (p.state < 0) return v;
		const State& s = m.states[p.state];
		const ClipData* c = clip(s);
		v.m_Name = (int32_t)s.name; v.m_Path = (int32_t)s.path; v.m_FullPath = (int32_t)s.full; v.m_Tag = (int32_t)s.tag;
		v.m_NormalizedTime = p.time;
		v.m_Speed = s.speed;
		v.m_SpeedMultiplier = multiplier(s);
		v.m_Length = speed(s) != 0 ? length(s) / fabsf(speed(s)) : INFINITY;
		v.m_Loop = c != NULL && c->loop;
		return v;
	}
	void tell(int kind, uint32_t layer, const Playing& p)
	{
		if (p.state < 0 || controller->ranges.count == 0) return;
		const Machine& m = machine(layer);
		const Call c = { kind, layer, m.states[p.state].full, info(m, p) };
		graph->calls.push(c, MUSE_MEM_ANIMATION);
	}

	// Eventos en (previous, time], y también el instante de entrada. Con velocidad negativa el clip corre desde su final.
	void fire(const State& s, Playing& p)
	{
		const ClipData* c = clip(s);
		const bool fresh = p.fresh;
		p.fresh = false;
		if (c == NULL || c->events.count == 0 || (!fresh && p.time <= p.previous)) return;
		const float size = length(s);
		int first = (int)floorf(p.previous), last = (int)floorf(p.time);
		if (!c->loop) first = last = 0;
		if (last - first > 16) first = last - 16;
		for (int turn = first; turn <= last; turn++)
			for (uint32_t i = 0; i < c->events.count; i++)
			{
				const uint32_t k = speed(s) < 0 ? c->events.count - 1 - i : i;
				float at = c->events[k].time / size;
				at = at > 1 || c->length <= 0 ? (c->length <= 0 ? 0 : 1) : at;
				if (speed(s) < 0) at = 1 - at;
				at += turn;
				if (at > p.time || (fresh ? at < p.previous : at <= p.previous)) continue;
				const Fired f = { c->id, k };
				graph->fired.push(f, MUSE_MEM_ANIMATION);
			}
	}
	void advance(const Machine& m, Playing& p, float seconds)
	{
		const State& s = m.states[p.state];
		p.previous = p.time;
		p.time += seconds * fabsf(speed(s)) / length(s);
	}

	void enter(uint32_t layer, int32_t state, float time)
	{
		Track& t = graph->tracks[layer];
		const Playing old = t.now, half = t.next;
		t.next.state = t.transition = -1;
		const Playing p = { state, time, time, true };
		t.now = p;
		tell(CALL_ENTER, layer, t.now);
		if (old.state >= 0) tell(CALL_EXIT, layer, old);
		if (half.state >= 0) tell(CALL_EXIT, layer, half);
	}

	// CrossFade: una transición que no está en el controlador. Si había otra en marcha, sale del estado de partida de aquella.
	void cross(uint32_t layer)
	{
		Track& t = graph->tracks[layer];
		const Machine& m = machine(layer);
		if (t.next.state >= 0) tell(CALL_EXIT, layer, t.next);
		t.transition = -1;
		t.from_any = false;
		t.elapsed = 0;
		t.duration = t.asked_fixed ? t.asked_fade : t.asked_fade * length(m.states[t.now.state]);
		const Playing p = { t.asked_state, t.asked_time, t.asked_time, true };
		t.next = p;
		tell(CALL_ENTER, layer, t.next);
	}

	// La primera transición de la lista que toca. late: segundos del paso que ya son del estado siguiente.
	int32_t find(const Machine& m, uint32_t first, uint32_t count, const Playing& p, bool any, float* late) const
	{
		for (uint32_t i = first; i < first + count; i++)
		{
			const Transition& t = m.transitions[i];
			if (!t.has_exit && t.condition_count == 0) continue;
			if (any && !t.to_self && (int32_t)t.target == p.state) continue;
			*late = 0;
			if (t.has_exit)
			{
				// Hasta 1 se mira en cada vuelta; por encima, una sola vez cumplido.
				float cross;
				if (t.exit <= 1) { cross = floorf(p.time - t.exit) + t.exit; if (cross <= p.previous) continue; }
				else { cross = t.exit; if (p.time < cross) continue; if (cross < p.previous) cross = p.previous; }
				const State& s = m.states[p.state];
				if (speed(s) != 0) *late = (p.time - cross) * length(s) / fabsf(speed(s));
			}
			if (holds(m, t.first_condition, t.condition_count, 0)) return (int32_t)i;
		}
		return -1;
	}

	void begin(uint32_t layer, int32_t index, bool any, float late)
	{
		Track& t = graph->tracks[layer];
		const Machine& m = machine(layer);
		const Transition& x = m.transitions[index];
		spend(m, x.first_condition, x.condition_count);
		const int32_t target = resolve(m, x.target);
		if (target < 0) { muse_warn_once("transición de Animator sin destino", NULL); return; }
		t.duration = x.fixed ? x.duration : x.duration * length(m.states[t.now.state]);
		t.elapsed = 0;
		t.transition = index;
		t.from_any = any;
		const Playing p = { target, x.offset, x.offset, true };
		t.next = p;
		tell(CALL_ENTER, layer, t.next);
		advance(m, t.next, late);
		fade(layer, late);
	}
	void fade(uint32_t layer, float seconds)
	{
		Track& t = graph->tracks[layer];
		t.elapsed += seconds;
		if (t.elapsed < t.duration) return;
		tell(CALL_EXIT, layer, t.now);
		fire(machine(layer).states[t.now.state], t.now);
		t.now = t.next;
		t.next.state = t.transition = -1;
		t.frozen.clear(); t.frozen_mask.clear();
	}

	// Interrupción según el origen de la transición: 1 el estado que sale, 2 el que entra, 3 y 4 los dos en ese orden o al revés.
	bool interrupt(uint32_t layer)
	{
		Track& t = graph->tracks[layer];
		if (t.transition < 0) return false;
		const Machine& m = machine(layer);
		const Transition& x = m.transitions[t.transition];
		if (x.interruption == 0) return false;
		int32_t found = -1;
		float late = 0;
		bool any = false;
		for (int turn = 0; turn < 2 && found < 0; turn++)
		{
			const bool source = x.interruption == 1 || x.interruption == 3 ? turn == 0 : turn == 1;
			if (x.interruption <= 2 && turn == 1) continue;
			const Playing& p = source ? t.now : t.next;
			const State& s = m.states[p.state];
			// Con orden, desde el origen solo pasan las que van antes que la que está en marcha.
			uint32_t count = s.count;
			if (source && x.ordered && !t.from_any && (uint32_t)t.transition >= s.first && (uint32_t)t.transition < s.first + s.count) count = (uint32_t)t.transition - s.first;
			found = find(m, s.first, count, p, false, &late);
			if (found == t.transition) found = -1;
			if (found < 0 && source) { found = find(m, m.any_first, t.from_any && x.ordered ? (uint32_t)t.transition - m.any_first : m.any_count, p, true, &late); any = found >= 0; if (found == t.transition) found = -1; }
		}
		if (found < 0) return false;
		// La pose de este instante queda fija y la nueva transición sale de ella.
		MuseArray<float> pose = MuseArray<float>();
		MuseArray<uint8_t> mask = MuseArray<uint8_t>();
		pose.resize(layout->floats, MUSE_MEM_ANIMATION);
		mask.resize(layout->properties.count, MUSE_MEM_ANIMATION);
		compose(layer, graph->bound.defaults.data, pose.data, mask.data);
		t.frozen.clear(); t.frozen_mask.clear();
		t.frozen = pose; t.frozen_mask = mask;
		tell(CALL_EXIT, layer, t.next);
		begin(layer, found, any, late);
		return true;
	}

	void step(uint32_t layer, float seconds)
	{
		Track& t = graph->tracks[layer];
		const Machine& m = machine(layer);
		if (!t.started)
		{
			t.started = true;
			const int32_t state = start(m, false);
			if (state >= 0 && !t.asked) { enter(layer, state, 0); fire(m.states[state], t.now); return; }
		}
		if (t.asked)
		{
			t.asked = false;
			t.frozen.clear(); t.frozen_mask.clear();
			if (t.asked_fade > 0 && t.now.state >= 0) { cross(layer); fire(m.states[t.next.state], t.next); return; }
			enter(layer, t.asked_state, t.asked_time);
			fire(m.states[t.now.state], t.now);
			return;
		}
		if (t.now.state < 0) return;
		const int32_t was = t.now.state;
		advance(m, t.now, seconds);
		if (t.next.state >= 0)
		{
			advance(m, t.next, seconds);
			if (!interrupt(layer)) fade(layer, seconds);
		}
		else
		{
			float late = 0;
			bool any = true;
			int32_t found = find(m, m.any_first, m.any_count, t.now, true, &late);
			if (found < 0) { any = false; found = find(m, m.states[was].first, m.states[was].count, t.now, false, &late); }
			if (found >= 0)
			{
				// Lo que sobra del paso ya no es de este estado.
				const State& s = m.states[was];
				if (m.transitions[found].duration <= 0) t.now.time -= late * fabsf(speed(s)) / length(s);
				begin(layer, found, any, late);
			}
		}
		if (!t.now.fresh) tell(CALL_UPDATE, layer, t.now);
		if (t.next.state >= 0 && !t.next.fresh) tell(CALL_UPDATE, layer, t.next);
		fire(m.states[t.now.state], t.now);
		if (t.next.state >= 0) fire(m.states[t.next.state], t.next);
	}

	// ---- Pose
	void sample(const Machine& m, const Playing& p, float* pose, uint8_t* mask) const
	{
		const State& s = m.states[p.state];
		const ClipData* c = clip(s);
		if (c == NULL) return;
		float time = c->loop ? p.time - floorf(p.time) : p.time < 0 ? 0 : p.time > 1 ? 1 : p.time;
		if (speed(s) < 0) time = 1 - time;
		layout_sample(layout, (uint32_t)s.motion, time * c->length, pose, mask);
	}
	// La pose de una capa sobre lo que hay debajo. mask dice qué propiedades anima.
	void compose(uint32_t layer, const float* below, float* pose, uint8_t* mask) const
	{
		static MuseArray<float> other;
		static MuseArray<uint8_t> other_mask;
		const Track& t = graph->tracks[layer];
		const Machine& m = machine(layer);
		const uint32_t n = layout->properties.count;
		memset(mask, 0, n);
		if (t.frozen_mask.count == n && t.next.state >= 0 && n != 0) { memcpy(pose, t.frozen.data, layout->floats * 4); memcpy(mask, t.frozen_mask.data, n); }
		else sample(m, t.now, pose, mask);
		if (t.next.state < 0) return;
		other.resize(layout->floats, MUSE_MEM_ANIMATION);
		other_mask.resize(n, MUSE_MEM_ANIMATION);
		if (n) memset(other_mask.data, 0, n);
		sample(m, t.next, other.data, other_mask.data);
		const float w = t.duration > 0 ? t.elapsed / t.duration : 1;
		for (uint32_t i = 0; i < n; i++)
		{
			const Property& p = layout->properties[i];
			if (!mask[i] && !other_mask[i]) continue;
			property_mix(p, pose + p.at, mask[i] ? pose + p.at : below + p.at, other_mask[i] ? &other[p.at] : below + p.at, w);
			mask[i] = 1;
		}
	}
	void evaluate()
	{
		static MuseArray<float> pose;
		static MuseArray<uint8_t> mask;
		Bound& b = graph->bound;
		const uint32_t n = layout->properties.count;
		if (n == 0) return;
		pose.resize(layout->floats, MUSE_MEM_ANIMATION);
		mask.resize(n, MUSE_MEM_ANIMATION);
		// Con WriteDefaults, lo que no anima el estado vuelve a su valor inicial; sin él, se queda como estaba.
		const Track* base = graph->tracks.count ? &graph->tracks[0] : NULL;
		if (base == NULL || base->now.state < 0 || machine(0).states[base->now.state].write_defaults) memcpy(b.values.data, b.defaults.data, layout->floats * 4);
		for (uint32_t k = 0; k < graph->tracks.count; k++)
		{
			const Track& t = graph->tracks[k];
			if (t.now.state < 0 || t.weight <= 0) continue;
			compose(k, b.values.data, pose.data, mask.data);
			for (uint32_t i = 0; i < n; i++)
			{
				if (!mask[i]) continue;
				if (controller->layers[k].additive) { muse_warn_once("capa aditiva de Animator sin escribir", NULL); break; }
				const Property& p = layout->properties[i];
				property_mix(p, &b.values[p.at], &b.values[p.at], &pose[p.at], t.weight);
			}
		}
	}
};

bool step_of(MuseAnimator* a, Step* s)
{
	if (a == NULL || a->graph == NULL) return false;
	s->controller = controller_base(a->controller);
	s->layout = s->controller ? controller_layout(a->controller) : NULL;
	s->graph = graph_of(a);
	return s->layout != NULL && s->graph->tracks.count == s->controller->layers.count && s->graph->bound.slots.count == s->layout->properties.count;
}

// ---- StateMachineBehaviour. Una copia por Animator, como en Unity.
bool shared_between_animators(Il2CppClass* k)
{
	static Il2CppClass* const attribute = animation_class("SharedBetweenAnimatorsAttribute");
	return attribute != NULL && il2cpp_class_has_attribute(k, attribute);
}

void prepare(MuseId id)                              // llama a C#
{
	MuseAnimator* a = muse_ref<MuseAnimator>(id);
	Graph* g = a ? graph_of(a) : NULL;
	const ControllerData* c = g ? controller_base(a->controller) : NULL;
	if (g == NULL || g->prepared || c == NULL) return;
	g->prepared = true;
	if (c->ranges.count == 0) return;
	struct Made { MuseId from, to; };
	AnimList<Made> made;
	AnimList<Instance> list;
	for (uint32_t i = 0; i < c->behaviours.count; i++) { const Made m = { c->behaviours[i], 0 }; made.add(m); }
	for (uint32_t i = 0; i < c->ranges.count; i++)
		for (uint32_t k = 0; k < c->ranges[i].count; k++)
		{
			const uint32_t item = c->ranges[i].first + k, index = item < c->range_items.count ? c->range_items[item] : 0xFFFFFFFF;
			if (index >= made.count) continue;
			const Instance n = { c->ranges[i].state, c->ranges[i].layer, (MuseId)index };
			list.add(n);
		}
	for (uint32_t i = 0; i < made.count; i++)
	{
		MuseMonoBehaviour* from = muse_ref<MuseMonoBehaviour>(made[i].from);
		if (from == NULL || from->script == NULL) continue;
		made[i].to = shared_between_animators(from->script->klass) ? from->id : muse_id(muse_instantiate(from, NULL, false, NULL, NULL));
	}
	a = muse_ref<MuseAnimator>(id);
	g = a ? graph_of(a) : NULL;
	if (g == NULL) { for (uint32_t i = 0; i < made.count; i++) if (made[i].to != made[i].from) muse_object_destroy(muse_object_find(made[i].to), 0); return; }
	for (uint32_t i = 0; i < list.count; i++) { list[i].object = made[list[i].object].to; if (list[i].object) g->behaviours.push(list[i], MUSE_MEM_ANIMATION); }
}

void behave(MuseId id, const Call& call)
{
	static const char* const names[] = { "OnStateEnter", "OnStateUpdate", "OnStateExit" };
	AnimList<MuseId> targets;
	MuseAnimator* a = muse_ref<MuseAnimator>(id);
	const Graph* g = a ? graph_of(a) : NULL;
	for (uint32_t i = 0; g != NULL && i < g->behaviours.count; i++) if (g->behaviours[i].state == call.state && g->behaviours[i].layer == call.layer) targets.add(g->behaviours[i].object);
	for (uint32_t i = 0; i < targets.count; i++)
	{
		MuseMonoBehaviour* b = muse_ref<MuseMonoBehaviour>(targets[i]);
		a = muse_ref<MuseAnimator>(id);
		if (b == NULL || a == NULL || b->script == NULL) continue;
		// La clase base declara todos vacíos: solo se llama a los que alguien sustituyó.
		static Il2CppClass* const base = animation_class("StateMachineBehaviour");
		const MethodInfo* m = il2cpp_class_get_method_from_name(b->script->klass, names[call.kind], 3);
		const MethodInfo* other = il2cpp_class_get_method_from_name(b->script->klass, names[call.kind], 4);
		if (other != NULL && other->klass != base) muse_warn_once("StateMachineBehaviour con AnimatorControllerPlayable sin escribir", names[call.kind]);
		if (m == NULL || m->klass == base) continue;
		MuseAnimatorStateInfo info = call.info;
		int32_t layer = (int32_t)call.layer;
		void* args[3] = { muse_managed(a), &info, &layer };
		Il2CppException* e = NULL;
		il2cpp_runtime_invoke(m, muse_managed(b), args, &e);
		if (e != NULL) muse_report_exception(names[call.kind], e);
	}
}

// ---- Las tres partes de un paso. Entre ellas puede haber corrido C#: todo se vuelve a buscar.
void advance(MuseId id, float seconds)
{
	prepare(id);
	Step s;
	MuseAnimator* a = muse_ref<MuseAnimator>(id);
	if (!step_of(a, &s)) return;
	seconds *= a->speed;
	if (!(seconds > 0)) { if (seconds < 0) muse_warn_once("Animator.speed negativa: Unity solo la admite al reproducir una grabación", NULL); seconds = 0; }
	for (uint32_t i = 0; i < s.graph->tracks.count; i++) s.step(i, seconds);
	for (uint32_t i = 0; i < s.graph->spent.count; i++) if (s.graph->spent[i]) { s.graph->spent[i] = 0; s.graph->parameters[i].i = 0; }
}
void notify(MuseId id)
{
	MuseAnimator* a = muse_ref<MuseAnimator>(id);
	Graph* g = a ? graph_of(a) : NULL;
	if (g == NULL || (g->fired.count == 0 && g->calls.count == 0)) return;
	AnimList<Fired> fired;
	AnimList<Call> calls;
	(MuseArray<Fired>&)fired = g->fired; g->fired = MuseArray<Fired>();
	(MuseArray<Call>&)calls = g->calls; g->calls = MuseArray<Call>();
	const MuseId go = a->game_object->id;
	for (uint32_t i = 0; i < fired.count; i++) clip_fire(fired[i].clip, fired[i].event, go);
	for (uint32_t i = 0; i < calls.count; i++) behave(id, calls[i]);
}
void apply(MuseId id)
{
	Step s;
	MuseAnimator* a = muse_ref<MuseAnimator>(id);
	if (!step_of(a, &s) || !muse_behaviour_active(a)) return;
	s.evaluate();
	if (a->culling_mode == 2) muse_warn_once("Animator con CullCompletely: se recorta como CullUpdateTransforms", NULL);
	const bool transforms = a->culling_mode == 0 || !s.graph->written || bound_visible(&s.graph->bound);
	s.graph->written = true;
	// Escribir puede apagar el objeto y soltar el grafo: se trabaja con una copia de lo que hace falta.
	Bound* b = &s.graph->bound;
	bound_write(b, s.layout, NULL, transforms);
}

void construct_animator(MuseObject* o) { ((MuseAnimator*)o)->speed = 1; }
bool read_animator(MuseObject* o, MuseReader* r)
{
	MuseAnimator* a = (MuseAnimator*)o;
	muse_behaviour_read(a, r);
	a->avatar = muse_read_reference(r);
	a->controller = muse_read_reference(r);
	a->culling_mode = muse_read_i32(r);
	a->update_mode = muse_read_i32(r);
	muse_read_bytes(r, 2); muse_read_align(r);       // m_ApplyRootMotion, m_LinearVelocityBlending
	muse_read_bytes(r, 3); muse_read_align(r);
	return !r->failed;
}
void clone_animator(MuseObject* to, const MuseObject* from, const MuseRemap* remap)
{
	MuseAnimator* a = (MuseAnimator*)to;
	const MuseAnimator* b = (const MuseAnimator*)from;
	a->controller = muse_remap(remap, b->controller);
	a->avatar = b->avatar; a->speed = b->speed; a->update_mode = b->update_mode; a->culling_mode = b->culling_mode;
}
// Al apagar solo el componente se conserva el estado, como en Unity; al apagar su objeto se pierde.
void activate_animator(MuseObject* o, bool on)
{
	MuseAnimator* a = (MuseAnimator*)o;
	if (on) { if (a->graph == NULL) graph_new(a); }
	else if (a->enabled) graph_free(a);
}
void visit_animator(MuseObject* o, MuseVisitor* v)
{
	const MuseAnimator* a = (MuseAnimator*)o;
	muse_visit(v, muse_id(a->game_object));
	muse_visit(v, a->controller);
	muse_visit(v, a->avatar);
	const Graph* g = graph_of(a);
	if (g == NULL) return;
	for (uint32_t i = 0; i < g->behaviours.count; i++) muse_visit(v, g->behaviours[i].object);
	const RuntimeData* c = muse_ref<RuntimeData>(a->controller);
	if (c != NULL && c->layout.built) bound_visit(&g->bound, &c->layout, v);
}
void destruct_animator(MuseObject* o) { graph_free((MuseAnimator*)o); }

MuseTypeInfo animator_type = { MUSE_CLASS_Animator, "Animator", NULL, sizeof(MuseAnimator), MUSE_TYPE_COMPONENT | MUSE_TYPE_SINGLE | MUSE_TYPE_ENABLED, "UnityEngine.AnimationModule", "UnityEngine", 0x77d92a2cb65ef595ull,
	construct_animator, read_animator, NULL, clone_animator, activate_animator, visit_animator, destruct_animator };

// ---- Ayudas de las llamadas de C#
MuseAnimator* self_animator(Il2CppObject* self) { return muse_self<MuseAnimator>(self); }
Value* parameter(Il2CppObject* self, uint32_t id, int32_t type)
{
	const MuseAnimator* a = self_animator(self);
	Graph* g = graph_of(a);
	const ControllerData* c = g ? controller_base(a->controller) : NULL;
	if (c == NULL) { muse_warn_once("Animator sin controlador en marcha: se ignora el parámetro", NULL); return NULL; }
	for (uint32_t i = 0; i < c->parameters.count && i < g->parameters.count; i++)
		if (c->parameters[i].id == id)
		{
			const int32_t t = c->parameters[i].type;
			if (t == type || (t == PARAMETER_TRIGGER && type == PARAMETER_BOOL)) return &g->parameters[i];
			muse_warn_once("parámetro de Animator de otro tipo", NULL);
			return NULL;
		}
	muse_warn_once("parámetro de Animator que no existe", NULL);
	return NULL;
}
uint32_t hash_of(Il2CppString* name) { return (uint32_t)muse_Animator_StringToHash(name); }
void set_trigger(Il2CppObject* self, uint32_t id, bool on) { if (Value* v = parameter(self, id, PARAMETER_TRIGGER)) v->i = on; }

const Track* track(Il2CppObject* self, int32_t layer, Step* s)
{
	if (!step_of(self_animator(self), s) || layer < 0 || (uint32_t)layer >= s->graph->tracks.count) return NULL;
	return &s->graph->tracks[layer];
}
bool is_state(const State& s, uint32_t hash) { return s.name == hash || s.path == hash || s.full == hash; }
// Cuántos clips suenan (0 o 1) y con qué peso: durante una transición se reparten el total. Lo leen los esqueletos de Spine.
uint32_t clip_in(Il2CppObject* self, int32_t layer, bool current, MuseAnimatorClipInfo* info)
{
	Step s;
	const Track* t = track(self, layer, &s);
	if (t == NULL) return 0;
	const Playing p = current ? s.current(layer) : t->next;
	const ClipData* c = p.state < 0 ? NULL : s.clip(s.machine(layer).states[p.state]);
	if (c == NULL) return 0;
	const float w = t->next.state < 0 ? 0 : t->duration > 0 ? t->elapsed / t->duration : 1;
	info->m_ClipInstanceID = c->id;
	info->m_Weight = current ? 1 - w : w;
	return 1;
}

bool init()
{
	clip_types();
	controller_types();
	animator_type.base = muse_type_by_id(MUSE_CLASS_Behaviour);
	muse_type_register(&animator_type);
	legacy_types();
	return true;
}
void report() { MUSE_LOG("animación: %u KiB, clips=%u controladores=%u Animator=%u", (unsigned)(muse_memory_used(MUSE_MEM_ANIMATION) >> 10), muse_object_count(MUSE_CLASS_AnimationClip), muse_object_count(MUSE_CLASS_AnimatorController), muse_object_count(MUSE_CLASS_Animator)); }
}

const MuseModule muse_module_animation = { "animation", init, NULL, NULL, report, NULL };        // las fases las llama el jugador por muse_animator_update

void muse_animator_update(float delta, bool fixed)
{
	if (!fixed) legacy_update(delta);
	struct Turn { MuseId id; float seconds; };
	struct Pass { AnimList<Turn> list; float delta; bool fixed; } pass;
	pass.delta = delta;
	pass.fixed = fixed;
	muse_object_each(MUSE_CLASS_Animator, [](MuseObject* o, void* user) -> bool
	{
		const MuseAnimator* a = (const MuseAnimator*)o;
		Pass* p = (Pass*)user;
		if (a->graph != NULL && muse_behaviour_active(a) && (a->update_mode == 1) == p->fixed) { const Turn t = { a->id, a->update_mode == 2 ? muse_clock.unscaled_delta : p->delta }; p->list.add(t); }
		return true;
	}, &pass);
	for (uint32_t i = 0; i < pass.list.count; i++) advance(pass.list[i].id, pass.list[i].seconds);
	for (uint32_t i = 0; i < pass.list.count; i++) notify(pass.list[i].id);
	for (uint32_t i = 0; i < pass.list.count; i++) apply(pass.list[i].id);
}

// ---- C#
void muse_Animator_Update(Il2CppObject* self, float deltaTime)
{
	const MuseAnimator* a = self_animator(self);
	const MuseId id = a->id;
	if (a->graph == NULL || !muse_behaviour_active(a)) return;
	advance(id, deltaTime); notify(id); apply(id);
}
void muse_Animator_Rebind(Il2CppObject* self, bool writeDefaultValues)
{
	MuseAnimator* a = self_animator(self);
	const MuseId id = a->id;
	Step s;
	if (writeDefaultValues && step_of(a, &s))
	{
		if (s.layout->floats) memcpy(s.graph->bound.values.data, s.graph->bound.defaults.data, s.layout->floats * 4);
		bound_write(&s.graph->bound, s.layout, NULL, true);
	}
	a = muse_ref<MuseAnimator>(id);
	if (a == NULL) return;
	if (muse_behaviour_active(a)) graph_new(a); else graph_free(a);
}
static void ask(Il2CppObject* self, int32_t stateNameHash, int32_t layer, float normalizedTime, float fade, bool fixed)
{
	Step s;
	if (!step_of(self_animator(self), &s)) { MuseAnimator* a = self_animator(self); muse_warn_once("Animator.Play sin controlador en marcha", a->game_object != NULL ? a->game_object->name : NULL); return; }
	const uint32_t hash = (uint32_t)stateNameHash;
	for (uint32_t i = layer < 0 ? 0 : (uint32_t)layer; i < s.graph->tracks.count && (layer < 0 || i == (uint32_t)layer); i++)
	{
		Track& t = s.graph->tracks[i];
		const Machine& m = s.machine(i);
		int32_t found = -1;
		if (hash == 0) found = s.current(i).state;
		else for (uint32_t k = 0; k < m.states.count && found < 0; k++) if (is_state(m.states[k], hash)) found = (int32_t)k;
		if (found < 0) continue;
		const bool timed = isfinite(normalizedTime);
		// Sin instante, el estado que ya suena sigue como va.
		if (!timed && fade <= 0 && !t.asked && t.now.state == found && t.next.state < 0) return;
		t.asked = true;
		t.asked_state = found;
		t.asked_time = timed ? normalizedTime : 0;
		t.asked_fade = fade; t.asked_fixed = fixed;
		return;
	}
	muse_warn_once("Animator.Play de un estado que no existe", NULL);
}
void muse_Animator_Play(Il2CppObject* self, int32_t stateNameHash, int32_t layer, float normalizedTime) { ask(self, stateNameHash, layer, normalizedTime, 0, false); }
void muse_Animator_CrossFade(Il2CppObject* self, int32_t stateHashName, float normalizedTransitionDuration, int32_t layer, float normalizedTimeOffset, float normalizedTransitionTime)
{
	if (normalizedTransitionTime > 0) muse_warn_once("Animator.CrossFade empezado a medias: empieza de cero", NULL);
	ask(self, stateHashName, layer, normalizedTimeOffset, normalizedTransitionDuration, false);
}
void muse_Animator_CrossFadeInFixedTime(Il2CppObject* self, int32_t stateHashName, float fixedTransitionDuration, int32_t layer, float fixedTimeOffset, float)
{
	if (fixedTimeOffset > 0) muse_warn_once("Animator.CrossFadeInFixedTime con desfase: empieza por el principio", NULL);
	ask(self, stateHashName, layer, 0, fixedTransitionDuration, true);
}
bool muse_Animator_HasState(Il2CppObject* self, int32_t layerIndex, int32_t stateID)
{
	Step s;
	if (track(self, layerIndex, &s) == NULL) return false;
	const Machine& m = s.machine(layerIndex);
	for (uint32_t i = 0; i < m.states.count; i++) if (is_state(m.states[i], (uint32_t)stateID)) return true;
	return false;
}
bool muse_Animator_IsInTransition(Il2CppObject* self, int32_t layerIndex) { Step s; const Track* t = track(self, layerIndex, &s); return t != NULL && t->next.state >= 0; }

// stateInfoIndex: 0 el actual, 1 el siguiente, 2 el que interrumpió la transición, que aquí ya es el siguiente.
void muse_Animator_GetAnimatorStateInfo(Il2CppObject* self, int32_t layerIndex, int32_t stateInfoIndex, MuseAnimatorStateInfo* info)
{
	Step s;
	const Track* t = track(self, layerIndex, &s);
	*info = t == NULL || stateInfoIndex > 1 ? MuseAnimatorStateInfo() : s.info(s.machine(layerIndex), stateInfoIndex == 0 ? s.current(layerIndex) : t->next);
}
void muse_Animator_GetAnimatorTransitionInfo(Il2CppObject* self, int32_t layerIndex, MuseAnimatorTransitionInfo* info)
{
	Step s;
	const Track* t = track(self, layerIndex, &s);
	*info = MuseAnimatorTransitionInfo();
	if (t == NULL || t->next.state < 0) return;
	if (t->transition < 0)                           // la de un CrossFade: no tiene nombre
	{
		info->m_HasFixedDuration = true; info->m_Duration = t->duration;
		info->m_NormalizedTime = t->duration > 0 ? t->elapsed / t->duration : 1;
		return;
	}
	const Transition& x = s.machine(layerIndex).transitions[t->transition];
	info->m_FullPath = (int32_t)x.full; info->m_UserName = (int32_t)x.user; info->m_Name = (int32_t)x.id;
	info->m_HasFixedDuration = x.fixed; info->m_Duration = x.duration;
	info->m_NormalizedTime = t->duration > 0 ? t->elapsed / t->duration : 1;
	info->m_AnyState = t->from_any;
	info->m_TransitionType = x.target >= SELECTOR_BASE ? 4 : 1;
}
int32_t muse_Animator_GetAnimatorClipInfoCount(Il2CppObject* self, int32_t layerIndex, bool current) { MuseAnimatorClipInfo v; return (int32_t)clip_in(self, layerIndex, current, &v); }
Il2CppArray* muse_Animator_GetCurrentAnimatorClipInfo(Il2CppObject* self, int32_t layerIndex)
{
	MuseAnimatorClipInfo v;
	const uint32_t n = clip_in(self, layerIndex, true, &v);
	Il2CppArray* a = il2cpp_array_new(animation_class("AnimatorClipInfo"), n);
	if (n) muse_items<MuseAnimatorClipInfo>(a)[0] = v;
	return a;
}
void muse_Animator_GetAnimatorClipInfoInternal(Il2CppObject* self, int32_t layerIndex, bool isCurrent, Il2CppObject* clips)
{
	if (clips == NULL) muse_throw_null("clips");
	MuseAnimatorClipInfo v;
	const uint32_t n = clip_in(self, layerIndex, isCurrent, &v);
	Il2CppArray* items = muse_get<muse_fields::List_1__items>(clips);
	if (il2cpp_array_length(items) < n)
	{
		items = il2cpp_array_new(animation_class("AnimatorClipInfo"), 4);
		il2cpp_gc_wbarrier_set_field(clips, (void**)&muse_ref<muse_fields::List_1__items>(clips), (Il2CppObject*)items);
	}
	if (n) muse_items<MuseAnimatorClipInfo>(items)[0] = v;
	muse_set<muse_fields::List_1__size>(clips, (int32_t)n);
	muse_set<muse_fields::List_1__version>(clips, muse_get<muse_fields::List_1__version>(clips) + 1);
}
Il2CppObject* muse_AnimatorClipInfo_InstanceIDToAnimationClipPPtr(int32_t instanceID) { return muse_managed_id(instanceID); }

int32_t muse_Animator_get_layerCount(Il2CppObject* self) { const Graph* g = graph_of(self_animator(self)); return g ? (int32_t)g->tracks.count : 0; }
Il2CppString* muse_Animator_GetLayerName(Il2CppObject* self, int32_t layerIndex)
{
	const ControllerData* c = controller_base(self_animator(self)->controller);
	return muse_string_new(c != NULL && layerIndex >= 0 && (uint32_t)layerIndex < c->layers.count ? controller_label(c, c->layers[layerIndex].name) : "");
}
float muse_Animator_GetLayerWeight(Il2CppObject* self, int32_t layerIndex) { Step s; const Track* t = track(self, layerIndex, &s); return t ? t->weight : 0; }
void muse_Animator_SetLayerWeight(Il2CppObject* self, int32_t layerIndex, float weight)
{
	Step s;
	if (track(self, layerIndex, &s) != NULL && layerIndex > 0) s.graph->tracks[layerIndex].weight = weight < 0 ? 0 : weight > 1 ? 1 : weight;     // la capa base siempre pesa 1
}

float muse_Animator_GetFloatID(Il2CppObject* self, int32_t id) { const Value* v = parameter(self, (uint32_t)id, PARAMETER_FLOAT); return v ? v->f : 0; }
void muse_Animator_SetFloatID(Il2CppObject* self, int32_t id, float value) { if (Value* v = parameter(self, (uint32_t)id, PARAMETER_FLOAT)) v->f = value; }
int32_t muse_Animator_GetIntegerID(Il2CppObject* self, int32_t id) { const Value* v = parameter(self, (uint32_t)id, PARAMETER_INT); return v ? v->i : 0; }
void muse_Animator_SetIntegerID(Il2CppObject* self, int32_t id, int32_t value) { if (Value* v = parameter(self, (uint32_t)id, PARAMETER_INT)) v->i = value; }
bool muse_Animator_GetBoolID(Il2CppObject* self, int32_t id) { const Value* v = parameter(self, (uint32_t)id, PARAMETER_BOOL); return v && v->i != 0; }
void muse_Animator_SetBoolID(Il2CppObject* self, int32_t id, bool value) { if (Value* v = parameter(self, (uint32_t)id, PARAMETER_BOOL)) v->i = value; }
void muse_Animator_SetFloatString(Il2CppObject* self, Il2CppString* name, float value) { muse_Animator_SetFloatID(self, (int32_t)hash_of(name), value); }
void muse_Animator_SetIntegerString(Il2CppObject* self, Il2CppString* name, int32_t value) { muse_Animator_SetIntegerID(self, (int32_t)hash_of(name), value); }
void muse_Animator_SetBoolString(Il2CppObject* self, Il2CppString* name, bool value) { muse_Animator_SetBoolID(self, (int32_t)hash_of(name), value); }
void muse_Animator_SetTriggerID(Il2CppObject* self, int32_t id) { set_trigger(self, (uint32_t)id, true); }
void muse_Animator_SetTriggerString(Il2CppObject* self, Il2CppString* name) { set_trigger(self, hash_of(name), true); }
void muse_Animator_ResetTriggerString(Il2CppObject* self, Il2CppString* name) { set_trigger(self, hash_of(name), false); }
Il2CppArray* muse_Animator_get_parameters(Il2CppObject* self)
{
	const ControllerData* c = controller_base(self_animator(self)->controller);
	Il2CppClass* k = animation_class("AnimatorControllerParameter");
	const uint32_t n = c ? c->parameters.count : 0;
	Il2CppArray* list = il2cpp_array_new(k, n);
	for (uint32_t i = 0; i < n; i++)
	{
		using namespace muse_fields;
		const Parameter& p = c->parameters[i];
		Il2CppObject* o = il2cpp_object_new(k);
		il2cpp_gc_wbarrier_set_field((Il2CppObject*)list, (void**)&muse_items<Il2CppObject*>(list)[i], o);
		Il2CppString* name = muse_string_new(controller_label(c, p.id));
		il2cpp_gc_wbarrier_set_field(o, (void**)&muse_ref<AnimatorControllerParameter_m_Name>(o), (Il2CppObject*)name);
		muse_set<AnimatorControllerParameter_m_Type>(o, p.type);
		if (p.type == PARAMETER_FLOAT) muse_set<AnimatorControllerParameter_m_DefaultFloat>(o, p.value.f);
		else if (p.type == PARAMETER_INT) muse_set<AnimatorControllerParameter_m_DefaultInt>(o, p.value.i);
		else muse_set<AnimatorControllerParameter_m_DefaultBool>(o, p.value.i != 0);
	}
	return list;
}

bool muse_Animator_get_hasBoundPlayables(Il2CppObject* self) { return self_animator(self)->graph != NULL; }
bool muse_Animator_get_isInitialized(Il2CppObject* self) { return self_animator(self)->graph != NULL; }
bool muse_Animator_get_hasRootMotion(Il2CppObject* self) { self_animator(self); return false; }          // sin Avatar ni ApplyRootMotion en los datos
float muse_Animator_get_speed(Il2CppObject* self) { return self_animator(self)->speed; }
void muse_Animator_set_speed(Il2CppObject* self, float value) { self_animator(self)->speed = value; }
Il2CppObject* muse_Animator_get_runtimeAnimatorController(Il2CppObject* self) { return muse_managed_id(self_animator(self)->controller); }
void muse_Animator_set_runtimeAnimatorController(Il2CppObject* self, Il2CppObject* value)
{
	MuseAnimator* a = self_animator(self);
	const MuseId id = muse_id(muse_native(value));
	if (a->controller == id) return;
	graph_free(a);
	a->controller = id;
	if (muse_behaviour_active(a)) graph_new(a);
}
