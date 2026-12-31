// AnimatorController y AnimatorOverrideController: lectura, etiquetas y propiedades que animan sus clips.
#include "animation.h"
#include <math.h>

// ---- Propiedades
namespace
{
// Los atributos nativos son números propios de Unity o el CRC32 del nombre del campo.
struct Known { int32_t class_id; uint32_t attribute; uint8_t kind, part; };
const Known known[] = {
	{ MUSE_CLASS_GameObject, 2086281974u, PROPERTY_ACTIVE, 0 },
	{ MUSE_CLASS_RectTransform, 1460864421u, PROPERTY_RECT, 0 }, { MUSE_CLASS_RectTransform, 538195251u, PROPERTY_RECT, 1 },          // m_AnchoredPosition
	{ MUSE_CLASS_RectTransform, 1967290853u, PROPERTY_RECT, 2 }, { MUSE_CLASS_RectTransform, 38095219u, PROPERTY_RECT, 3 },           // m_SizeDelta
	{ MUSE_CLASS_RectTransform, 3640387206u, PROPERTY_RECT, 4 }, { MUSE_CLASS_RectTransform, 2033536083u, PROPERTY_RECT, 5 },         // m_Pivot.x, m_LocalPosition.z
	{ MUSE_CLASS_RectTransform, 3105711241u, PROPERTY_RECT, 5 },                                                                       // m_AnchoredPosition.z: la misma
	{ MUSE_CLASS_CanvasGroup, 1574349066u, PROPERTY_ALPHA, 0 },
	{ MUSE_CLASS_SpriteRenderer, 0, PROPERTY_SPRITE, 0 },
	{ MUSE_CLASS_SpriteRenderer, 2526845255u, PROPERTY_SPRITE_COLOR, 0 }, { MUSE_CLASS_SpriteRenderer, 4215373228u, PROPERTY_SPRITE_COLOR, 1 },
	{ MUSE_CLASS_SpriteRenderer, 2334886179u, PROPERTY_SPRITE_COLOR, 2 }, { MUSE_CLASS_SpriteRenderer, 304273561u, PROPERTY_SPRITE_COLOR, 3 },
	{ MUSE_CLASS_AudioSource, 3305885265u, PROPERTY_ENABLED, 0 }, { MUSE_CLASS_AudioSource, 2720275347u, PROPERTY_PLAY_ON_AWAKE, 0 },
	{ MUSE_CLASS_Camera, 2389637943u, PROPERTY_CAMERA_SIZE, 0 },
};
// "dummy" en un GameObject: relleno que Spine pone en los clips que solo llevan la cuenta del tiempo.
enum { CUSTOM_MATERIAL = 22, HASH_DUMMY = 1341452863, HASH_ENABLED = 3305885265u, EULER_ZXY = 4 };

bool classify(const ClipBinding& b, Property* p)
{
	p->path = b.path; p->attribute = b.attribute; p->script = b.script; p->class_id = b.class_id;
	p->width = 1; p->part = 0;
	if (b.class_id == MUSE_CLASS_Transform)
	{
		if (b.attribute < 1 || b.attribute > 4 || (b.attribute == 4 && b.custom != EULER_ZXY)) return false;
		static const uint8_t kinds[] = { PROPERTY_POSITION, PROPERTY_ROTATION, PROPERTY_SCALE, PROPERTY_ROTATION };
		p->kind = kinds[b.attribute - 1];
		p->width = p->kind == PROPERTY_ROTATION ? 4 : 3;
		if (p->kind == PROPERTY_ROTATION) p->attribute = 2;       // ángulos y cuaterniones son la misma propiedad
		return true;
	}
	if (b.class_id == MUSE_CLASS_MonoBehaviour) { p->kind = b.reference ? PROPERTY_FIELD_REFERENCE : b.attribute == HASH_ENABLED ? PROPERTY_ENABLED : PROPERTY_FIELD; return true; }
	if (b.custom == CUSTOM_MATERIAL && !b.reference) { p->kind = PROPERTY_MATERIAL; p->part = b.attribute >> 28 & 3; return true; }
	if (b.class_id == MUSE_CLASS_ParticleSystem && !b.reference) { p->kind = PROPERTY_PARTICLE; return true; }
	for (const Known& k : known) if (k.class_id == b.class_id && k.attribute == b.attribute && (k.kind == PROPERTY_SPRITE) == b.reference) { p->kind = k.kind; p->part = k.part; return true; }
	return false;
}
}

void layout_build(Layout* l, const MuseId* clips, uint32_t count)
{
	layout_clear(l);
	l->built = true;
	l->uses.resize(count, MUSE_MEM_ANIMATION);
	for (uint32_t i = 0; i < count; i++)
	{
		l->uses[i].clip = clips[i];
		const ClipData* c = muse_ref<ClipData>(clips[i]);
		if (c == NULL) continue;
		l->uses[i].property.resize(c->bindings.count, MUSE_MEM_ANIMATION);
		for (uint32_t k = 0; k < c->bindings.count; k++)
		{
			Property p = Property();
			uint32_t at = 0xFFFF;
			if (!classify(c->bindings[k], &p)) { if (p.attribute != HASH_DUMMY) muse_warn_once("propiedad animada sin escribir", muse_type_by_id(p.class_id) ? muse_type_by_id(p.class_id)->name : NULL); }
			else
			{
				for (at = 0; at < l->properties.count; at++) { const Property& q = l->properties[at]; if (q.path == p.path && q.attribute == p.attribute && q.class_id == p.class_id && q.script == p.script) break; }
				if (at == l->properties.count) { p.at = l->floats; l->floats += p.width; l->properties.push(p, MUSE_MEM_ANIMATION); }
			}
			l->uses[i].property[k] = (uint16_t)at;
		}
	}
}

void layout_clear(Layout* l)
{
	for (uint32_t i = 0; i < l->uses.count; i++) l->uses[i].property.clear();
	l->uses.clear();
	l->properties.clear();
	l->floats = 0;
	l->built = false;
}

void layout_sample(const Layout* l, uint32_t use, float time, float* pose, uint8_t* mask)
{
	const Layout::Use& u = l->uses[use];
	const ClipData* c = muse_ref<ClipData>(u.clip);
	if (c == NULL || c->bindings.count != u.property.count) return;
	for (uint32_t i = 0; i < u.property.count; i++)
	{
		if (u.property[i] == 0xFFFF) continue;
		const Property& p = l->properties[u.property[i]];
		const ClipBinding& b = c->bindings[i];
		float* to = pose + p.at;
		if (b.reference)
		{
			const uint32_t k = (uint32_t)(clip_sample(c, b.curve, time) + 0.5f);
			const MuseId id = k < c->references.count ? c->references[k] : 0;
			memcpy(to, &id, 4);
		}
		else
		{
			for (uint32_t k = 0; k < b.width; k++) to[k] = clip_sample(c, b.curve + k, time);
			if (p.kind == PROPERTY_ROTATION && b.width == 3)
			{
				const float r = (float)M_PI / 180;
				const MuseVector3 angles = { to[0] * r, to[1] * r, to[2] * r };
				MuseQuaternion q;
				muse_quaternion_from_euler(&q, &angles);
				to[0] = q.x; to[1] = q.y; to[2] = q.z; to[3] = q.w;
			}
			else if (p.kind == PROPERTY_ROTATION)
			{
				const float n = sqrtf(to[0] * to[0] + to[1] * to[1] + to[2] * to[2] + to[3] * to[3]);
				if (n > 1e-6f) for (int k = 0; k < 4; k++) to[k] /= n;
			}
		}
		mask[u.property[i]] = 1;
	}
}

void property_mix(const Property& p, float* to, const float* a, const float* b, float t)
{
	if (p.kind == PROPERTY_SPRITE || p.kind == PROPERTY_FIELD_REFERENCE || t <= 0 || t >= 1) { memmove(to, t >= 0.5f ? b : a, p.width * 4); return; }
	if (p.kind != PROPERTY_ROTATION) { for (int i = 0; i < p.width; i++) to[i] = a[i] + (b[i] - a[i]) * t; return; }
	const MuseQuaternion from = { a[0], a[1], a[2], a[3] }, until = { b[0], b[1], b[2], b[3] };
	MuseQuaternion q;
	muse_quaternion_slerp(&q, &from, &until, t);
	to[0] = q.x; to[1] = q.y; to[2] = q.z; to[3] = q.w;
}

// ---- Lectura
namespace
{
bool odd_value(uint32_t v, bool* odd) { if (v != 0) *odd = true; return v != 0; }

void read_conditions(Machine* m, MuseReader* r, uint32_t* first, uint32_t* count)
{
	*first = m->conditions.count;
	*count = muse_read_count(r, 16);
	for (uint32_t i = 0; i < *count && !r->failed; i++)
	{
		Condition c;
		c.mode = muse_read_u32(r); c.parameter = muse_read_u32(r); c.threshold = muse_read_f32(r);
		muse_read_u32(r);
		m->conditions.push(c, MUSE_MEM_ANIMATION);
	}
}

void read_transition(Machine* m, MuseReader* r)
{
	Transition t;
	read_conditions(m, r, &t.first_condition, &t.condition_count);
	t.target = muse_read_u32(r); t.full = muse_read_u32(r); t.id = muse_read_u32(r); t.user = muse_read_u32(r);
	t.duration = muse_read_f32(r); t.offset = muse_read_f32(r); t.exit = muse_read_f32(r);
	t.has_exit = muse_read_bool(r); t.fixed = muse_read_bool(r);
	muse_read_align(r);
	t.interruption = muse_read_i32(r);
	t.ordered = muse_read_bool(r); t.to_self = muse_read_bool(r);
	muse_read_align(r);
	m->transitions.push(t, MUSE_MEM_ANIMATION);
}

// Un solo nodo por árbol: su clip. Los árboles de verdad no salen en los datos.
int32_t read_motion(MuseReader* r, bool* odd)
{
	int32_t motion = -1;
	const uint32_t trees = muse_read_count(r, 4);
	for (uint32_t t = 0; t < trees && !r->failed; t++)
	{
		const uint32_t nodes = muse_read_count(r, 56);
		for (uint32_t n = 0; n < nodes && !r->failed; n++)
		{
			muse_read_bytes(r, 12);
			for (int k = 0; k < 7; k++)                                  // hijos, umbrales y tablas de mezcla
			{
				if (k == 6) { for (uint32_t c = muse_read_count(r, 4); c != 0 && !r->failed; c--) for (uint32_t e = muse_read_count(r, 4); e != 0 && !r->failed; e--) muse_read_u32(r); continue; }
				const uint32_t c = muse_read_count(r, 4);
				const uint32_t size = c * (k == 2 || k == 4 ? 8 : 4);
				if (size > r->size - r->at) r->failed = true; else r->at += size;
			}
			for (uint32_t c = muse_read_count(r, 4); c != 0 && !r->failed; c--) muse_read_u32(r);
			muse_read_u8(r); muse_read_align(r);
			const int32_t clip = muse_read_i32(r);
			muse_read_f32(r);
			const float offset = muse_read_f32(r);
			const bool mirror = muse_read_bool(r);
			muse_read_align(r);
			if (offset != 0 || mirror) *odd = true;
			if (t == 0 && n == 0) motion = clip;
		}
		if (nodes > 1) { *odd = true; motion = -1; }
	}
	if (trees > 1) *odd = true;
	return motion;
}

void read_machine(Machine* m, MuseReader* r, bool* odd)
{
	for (uint32_t n = muse_read_count(r, 56); n != 0 && !r->failed; n--)
	{
		State s;
		s.first = m->transitions.count;
		s.count = muse_read_count(r, 44);
		for (uint32_t i = 0; i < s.count && !r->failed; i++) read_transition(m, r);
		uint32_t trees = muse_read_count(r, 4);
		int32_t used = -1;
		for (uint32_t i = 0; i < trees; i++) { const int32_t v = muse_read_i32(r); if (i == 0) used = v; }
		if (trees > 1) *odd = true;                                      // capas sincronizadas
		const int32_t clip = read_motion(r, odd);
		s.motion = used >= 0 ? clip : -1;
		s.name = muse_read_u32(r); s.path = muse_read_u32(r); s.full = muse_read_u32(r); s.tag = muse_read_u32(r);
		s.speed_parameter = muse_read_u32(r);
		for (int i = 0; i < 3; i++) odd_value(muse_read_u32(r), odd);    // parámetros de espejo, desfase y tiempo
		s.speed = muse_read_f32(r);
		if (muse_read_f32(r) != 0) *odd = true;                          // desfase del ciclo
		muse_read_u8(r);
		s.write_defaults = muse_read_bool(r);
		muse_read_u8(r);                                                 // m_Loop repite lo del clip
		if (muse_read_bool(r)) *odd = true;                              // espejo
		muse_read_align(r);
		m->states.push(s, MUSE_MEM_ANIMATION);
	}
	m->any_first = m->transitions.count;
	m->any_count = muse_read_count(r, 44);
	for (uint32_t i = 0; i < m->any_count && !r->failed; i++) read_transition(m, r);
	for (uint32_t n = muse_read_count(r, 12); n != 0 && !r->failed; n--)
	{
		Selector s;
		s.first = m->exits.count;
		s.count = muse_read_count(r, 8);
		for (uint32_t i = 0; i < s.count && !r->failed; i++)
		{
			SelectorExit e;
			e.target = muse_read_u32(r);
			read_conditions(m, r, &e.first_condition, &e.condition_count);
			m->exits.push(e, MUSE_MEM_ANIMATION);
		}
		muse_read_u32(r);
		s.entry = muse_read_bool(r);
		muse_read_align(r);
		m->selectors.push(s, MUSE_MEM_ANIMATION);
	}
	m->start = muse_read_u32(r);
	if (muse_read_u32(r) > 1) *odd = true;
}

bool read_controller(MuseObject* o, MuseReader* r)
{
	ControllerData* c = (ControllerData*)o;
	bool odd = false;
	c->name = muse_read_string(r, MUSE_MEM_OBJECT);
	muse_read_u32(r);
	for (uint32_t n = muse_read_count(r, 40); n != 0 && !r->failed; n--)
	{
		Layer l;
		l.machine = muse_read_u32(r);
		odd_value(muse_read_u32(r), &odd);
		muse_read_bytes(r, 12);                                          // m_BodyMask: solo en humanoides
		for (uint32_t k = muse_read_count(r, 8); k != 0 && !r->failed; k--) { muse_read_u32(r); muse_read_u32(r); odd = true; }
		l.name = muse_read_u32(r);
		l.additive = muse_read_i32(r) == 1;
		l.weight = muse_read_f32(r);
		if (muse_read_bool(r)) odd = true;
		muse_read_bool(r);
		muse_read_align(r);
		c->layers.push(l, MUSE_MEM_ANIMATION);
	}
	c->machines.resize(muse_read_count(r, 20), MUSE_MEM_ANIMATION);
	for (uint32_t i = 0; i < c->machines.count && !r->failed; i++) read_machine(&c->machines[i], r, &odd);
	struct Row { uint32_t index; };
	MuseArray<Row> rows = MuseArray<Row>();
	for (uint32_t n = muse_read_count(r, 12); n != 0 && !r->failed; n--)
	{
		Parameter p;
		p.id = muse_read_u32(r); p.type = muse_read_i32(r); p.value.i = 0;
		const Row row = { muse_read_u32(r) };
		c->parameters.push(p, MUSE_MEM_ANIMATION);
		rows.push(row, MUSE_MEM_ANIMATION);
	}
	static const uint32_t skipped[3] = { 12, 16, 12 };                    // valores de posición, giro y escala
	for (uint32_t size : skipped) { const uint32_t n = muse_read_count(r, size); if (n) odd = true; if (n * size > r->size - r->at) r->failed = true; else r->at += n * size; }
	for (int kind = 0; kind < 3; kind++)
	{
		const uint32_t n = muse_read_count(r, kind == 2 ? 1 : 4);
		for (uint32_t i = 0; i < n; i++)
		{
			Value v;
			if (kind == 2) v.i = muse_read_u8(r); else v.i = muse_read_i32(r);
			for (uint32_t k = 0; k < rows.count; k++)
			{
				Parameter& p = c->parameters[k];
				const int of = p.type == PARAMETER_FLOAT ? 0 : p.type == PARAMETER_INT ? 1 : 2;
				if (of == kind && rows[k].index == i) p.value = v;
			}
		}
	}
	muse_read_align(r);
	rows.clear();
	for (uint32_t n = muse_read_count(r, 8); n != 0 && !r->failed; n--)
	{
		Label l;
		l.hash = muse_read_u32(r); l.text = muse_read_string(r, MUSE_MEM_ANIMATION);
		c->labels.push(l, MUSE_MEM_ANIMATION);
	}
	for (uint32_t n = muse_read_count(r, 12); n != 0 && !r->failed; n--) c->clips.push(muse_read_reference(r), MUSE_MEM_ANIMATION);
	muse_read_align(r);
	for (uint32_t n = muse_read_count(r, 16); n != 0 && !r->failed; n--)
	{
		BehaviourRange b;
		b.state = muse_read_u32(r); b.layer = muse_read_u32(r); b.first = muse_read_u32(r); b.count = muse_read_u32(r);
		c->ranges.push(b, MUSE_MEM_ANIMATION);
	}
	for (uint32_t n = muse_read_count(r, 4); n != 0 && !r->failed; n--) c->range_items.push(muse_read_u32(r), MUSE_MEM_ANIMATION);
	muse_read_align(r);
	for (uint32_t n = muse_read_count(r, 12); n != 0 && !r->failed; n--) c->behaviours.push(muse_read_reference(r), MUSE_MEM_ANIMATION);
	muse_read_align(r);
	muse_read_bool(r); muse_read_align(r);
	c->odd = odd;                                        // el aviso, en el hilo principal
	for (uint32_t i = 0; i < c->layers.count; i++) if (c->layers[i].machine >= c->machines.count) r->failed = true;
	return !r->failed;
}

void awake_controller(MuseObject* o, int)
{
	if (((ControllerData*)o)->odd) muse_warn_once("AnimatorController con árboles de mezcla, máscaras, capas sincronizadas o estados con parámetros de espejo, desfase o tiempo: esa parte está sin escribir", NULL);
}
void visit_controller(MuseObject* o, MuseVisitor* v)
{
	const ControllerData* c = (ControllerData*)o;
	for (uint32_t i = 0; i < c->clips.count; i++) muse_visit(v, c->clips[i]);
	for (uint32_t i = 0; i < c->behaviours.count; i++) muse_visit(v, c->behaviours[i]);
}
void destruct_controller(MuseObject* o)
{
	ControllerData* c = (ControllerData*)o;
	layout_clear(&c->layout);
	for (uint32_t i = 0; i < c->machines.count; i++) { Machine& m = c->machines[i]; m.states.clear(); m.transitions.clear(); m.conditions.clear(); m.selectors.clear(); m.exits.clear(); }
	for (uint32_t i = 0; i < c->labels.count; i++) muse_free(c->labels[i].text);
	c->layers.clear(); c->machines.clear(); c->parameters.clear(); c->labels.clear(); c->clips.clear(); c->behaviours.clear(); c->ranges.clear(); c->range_items.clear();
}

bool read_override(MuseObject* o, MuseReader* r)
{
	OverrideData* c = (OverrideData*)o;
	c->name = muse_read_string(r, MUSE_MEM_OBJECT);
	c->controller = muse_read_reference(r);
	for (uint32_t n = muse_read_count(r, 24) * 2; n != 0 && !r->failed; n--) c->pairs.push(muse_read_reference(r), MUSE_MEM_ANIMATION);
	muse_read_align(r);
	return !r->failed;
}
void visit_override(MuseObject* o, MuseVisitor* v)
{
	const OverrideData* c = (OverrideData*)o;
	muse_visit(v, c->controller);
	for (uint32_t i = 0; i < c->pairs.count; i++) muse_visit(v, c->pairs[i]);
}
void destruct_override(MuseObject* o) { OverrideData* c = (OverrideData*)o; layout_clear(&c->layout); c->pairs.clear(); }

#define IMAGE "UnityEngine.AnimationModule", "UnityEngine"
MuseTypeInfo runtime_type = { MUSE_CLASS_RuntimeAnimatorController, "RuntimeAnimatorController", NULL, sizeof(RuntimeData), MUSE_TYPE_ABSTRACT | MUSE_TYPE_ASSET, IMAGE, 0, NULL, NULL, NULL, NULL, NULL, NULL, NULL };
// AnimatorController es del editor: desde C# se ve como RuntimeAnimatorController.
MuseTypeInfo controller_type = { MUSE_CLASS_AnimatorController, "AnimatorController", &runtime_type, sizeof(ControllerData), MUSE_TYPE_ASSET, NULL, NULL, 0x01c3135b41f90a45ull,
	NULL, read_controller, awake_controller, NULL, NULL, visit_controller, destruct_controller };
MuseTypeInfo override_type = { MUSE_CLASS_AnimatorOverrideController, "AnimatorOverrideController", &runtime_type, sizeof(OverrideData), MUSE_TYPE_ASSET, IMAGE, 0x6c7ef2a6dbe223f1ull,
	NULL, read_override, NULL, NULL, NULL, visit_override, destruct_override };
}

void controller_types()
{
	runtime_type.base = muse_type_by_id(MUSE_CLASS_Object);
	muse_type_register(&runtime_type);
	muse_type_register(&controller_type);
	muse_type_register(&override_type);
}

const ControllerData* controller_base(MuseId id)
{
	const MuseObject* o = muse_object_find(id);
	if (o != NULL && o->type->class_id == MUSE_CLASS_AnimatorOverrideController) o = muse_object_find(((const OverrideData*)o)->controller);
	return o != NULL && o->type->class_id == MUSE_CLASS_AnimatorController ? (const ControllerData*)o : NULL;
}

Layout* controller_layout(MuseId id)
{
	const ControllerData* base = controller_base(id);
	if (base == NULL) return NULL;
	RuntimeData* own = (RuntimeData*)muse_object_find(id);
	if (own->layout.built) return &own->layout;
	AnimList<MuseId> clips;
	for (uint32_t i = 0; i < base->clips.count; i++) clips.add(base->clips[i]);
	if (own != base)
	{
		const OverrideData* o = (const OverrideData*)own;
		for (uint32_t i = 0; i < clips.count; i++)
			for (uint32_t k = 0; k + 1 < o->pairs.count; k += 2) if (o->pairs[k] == clips[i] && o->pairs[k + 1] != 0) { clips[i] = o->pairs[k + 1]; break; }
	}
	layout_build(&own->layout, clips.data, clips.count);
	return &own->layout;
}

const char* controller_label(const ControllerData* c, uint32_t hash)
{
	for (uint32_t i = 0; i < c->labels.count; i++) if (c->labels[i].hash == hash) return c->labels[i].text;
	return "";
}

Il2CppArray* muse_RuntimeAnimatorController_get_animationClips(Il2CppObject* self)
{
	const MuseObject* o = muse_self<MuseObject>(self);
	const Layout* l = controller_layout(o->id);
	AnimList<MuseId> clips;
	for (uint32_t i = 0; l != NULL && i < l->uses.count; i++) clips.add(l->uses[i].clip);
	return muse_managed_array(muse_type_class(muse_type_by_id(MUSE_CLASS_AnimationClip)), clips.data, clips.count);
}
