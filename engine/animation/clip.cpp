// AnimationClip: curvas compiladas y antiguas en un solo formato de tramos cúbicos, tablas de curvas densas y eventos.
#include "animation.h"
#include <math.h>
#include <float.h>

uint32_t anim_crc(uint32_t seed, const char* text, uint32_t length)
{
	static const uint32_t table[16] = { 0, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c, 0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c };
	uint32_t c = ~seed;
	while (length--) { c ^= (uint8_t)*text++; c = c >> 4 ^ table[c & 15]; c = c >> 4 ^ table[c & 15]; }
	return ~c;
}

float clip_sample(const ClipData* clip, uint32_t curve, float time)
{
	const ClipCurve& c = clip->curves[curve];
	if (c.count == 0) return 0;
	if (c.count == CURVE_DENSE)                      // recta entre las dos muestras vecinas; fuera de la tabla, la del borde
	{
		const ClipDense& d = clip->dense;
		const float at = (time - d.begin) * d.rate, last = (float)(d.frames - 1);
		if (!(at > 0)) return d.samples[c.first];
		if (at >= last) return d.samples[(d.frames - 1) * d.width + c.first];
		const uint32_t frame = (uint32_t)at;
		const float *v = &d.samples[frame * d.width + c.first], *next = v + d.width;
		return *v + (*next - *v) * (at - (float)frame);
	}
	const ClipKey* k = &clip->keys[c.first];
	uint32_t a = 0, b = c.count;                     // el último con time <= el pedido; antes del primero, el primero
	while (b - a > 1) { const uint32_t m = (a + b) / 2; if (k[m].time <= time) a = m; else b = m; }
	k += a;
	const float d = time > k->time ? time - k->time : 0;
	return ((k->c3 * d + k->c2) * d + k->c1) * d + k->value;
}

namespace
{
enum { XFORM = 40, ATTRIBUTE_POSITION = 1, ATTRIBUTE_ROTATION = 2, ATTRIBUTE_SCALE = 3, ATTRIBUTE_EULER = 4 };       // los de Transform en las uniones
void skip(MuseReader* r, uint32_t bytes) { if (r->failed || bytes > r->size - r->at) r->failed = true; else r->at += bytes; }
void skip_array(MuseReader* r, uint32_t element) { skip(r, muse_read_count(r, element) * element); }
float finite(float v) { return isfinite(v) ? v : 0; }

// Las comprimidas y las antiguas de referencias no salen en ningún dato: se saltan enteras y el clip avisa al despertar.
bool skip_curves(MuseReader* r, const char* name)
{
	const MubSchemas* s = muse_schemas();
	uint32_t first, count;
	if (mub_schema(s, r->failed ? 0 : 0x0426d39a13e85e06ull, &first, &count) < 0) { r->failed = true; return false; }
	const uint32_t end = first + count;
	for (uint32_t i = first + 1; i < end; i += mub_node(s, i).subtree)
		if (strcmp(mub_node(s, i).name, name) == 0)
		{
			const bool some = r->size - r->at >= 4 && mub_u32(r->data + r->at) != 0;
			const uint32_t to = mub_skip(s, i, r->data, r->at, r->size);
			if (to == 0xFFFFFFFF) r->failed = true; else r->at = to;
			return some;
		}
	r->failed = true;
	return false;
}

void legacy_curve(ClipData* c, const MuseCurveKey* keys, uint32_t count)
{
	const ClipCurve curve = { c->keys.count, count };
	c->curves.push(curve, MUSE_MEM_ANIMATION);
	for (uint32_t i = 0; i < count; i++)
	{
		const MuseCurveKey& a = keys[i];
		ClipKey k = { a.time, 0, 0, 0, a.value };
		if (a.time > c->length) c->length = a.time;
		if (i + 1 < count && isfinite(a.out_slope) && isfinite(keys[i + 1].in_slope) && keys[i + 1].time > a.time)
		{
			const float dt = keys[i + 1].time - a.time, slope = (keys[i + 1].value - a.value) / dt, in = keys[i + 1].in_slope;
			k.c1 = a.out_slope;
			k.c2 = (3 * slope - 2 * a.out_slope - in) / dt;
			k.c3 = (a.out_slope + in - 2 * slope) / (dt * dt);
		}
		c->keys.push(k, MUSE_MEM_ANIMATION);
	}
}

// Lee una curva antigua y añade una de tramos por componente: cada clave trae juntos los width valores, y detrás los width de cada
// tangente. Devuelve el orden de los ángulos, que solo cuenta en las de giro.
int32_t read_legacy_curve(ClipData* c, MuseReader* r, uint32_t width, MuseArray<MuseCurveKey>* keys)
{
	const uint32_t count = muse_read_count(r, 8 + 20 * width);
	keys->resize(count * width, MUSE_MEM_ANIMATION);
	for (uint32_t i = 0; i < count; i++)
	{
		float time, v[3][4], weights[8];
		time = muse_read_f32(r);
		for (int k = 0; k < 3; k++) muse_read_floats(r, v[k], width);
		if (muse_read_i32(r) != 0) c->rate = -1;     // tangentes con peso: sin escribir
		muse_read_floats(r, weights, 2 * width);
		for (uint32_t k = 0; k < width; k++)
		{
			const MuseCurveKey key = { time, v[0][k], v[1][k], v[2][k], 0, 0, 0 };
			(*keys)[k * count + i] = key;
		}
	}
	muse_read_align(r);
	muse_read_i32(r); muse_read_i32(r);              // lo que hace fuera de las claves: manda el modo del clip
	const int32_t order = muse_read_i32(r);
	for (uint32_t k = 0; k < width; k++) legacy_curve(c, count ? &(*keys)[k * count] : NULL, count);
	return order;
}

uint32_t read_path(MuseReader* r)
{
	char* text = muse_read_string(r, MUSE_MEM_ANIMATION);
	const uint32_t hash = text ? anim_hash(text) : 0;
	muse_free(text);
	return hash;
}

// Giro, ángulos, posición o escala de un Transform. Quedan unidas como en los clips compilados.
void read_legacy_vectors(ClipData* c, MuseReader* r, uint32_t attribute)
{
	MuseArray<MuseCurveKey> keys = MuseArray<MuseCurveKey>();
	for (uint32_t n = muse_read_count(r, 20); n != 0 && !r->failed; n--)
	{
		ClipBinding b = ClipBinding();
		b.attribute = attribute;
		b.class_id = MUSE_CLASS_Transform;
		b.curve = c->curves.count;
		b.width = attribute == ATTRIBUTE_ROTATION ? 4 : 3;
		const int32_t order = read_legacy_curve(c, r, b.width, &keys);
		if (attribute == ATTRIBUTE_EULER) b.custom = (uint8_t)order;
		b.path = read_path(r);
		c->bindings.push(b, MUSE_MEM_ANIMATION);
	}
	muse_read_align(r);
	keys.clear();
}

void read_legacy_floats(ClipData* c, MuseReader* r)
{
	MuseArray<MuseCurveKey> keys = MuseArray<MuseCurveKey>();
	for (uint32_t n = muse_read_count(r, 40); n != 0 && !r->failed; n--)
	{
		ClipBinding b = ClipBinding();
		b.curve = c->curves.count;
		b.width = 1;
		read_legacy_curve(c, r, 1, &keys);
		b.attribute = read_path(r);
		b.path = read_path(r);
		b.class_id = muse_read_i32(r);
		b.script = muse_read_reference(r);
		c->bindings.push(b, MUSE_MEM_ANIMATION);
	}
	muse_read_align(r);
	keys.clear();
}

// Tramos por curva: cada bloque trae un instante y los coeficientes de las curvas que cambian en él. El primero está en
// -infinito y vale como si empezara en 0; el último, en +infinito, no trae ninguna.
void read_stream(ClipData* c, MuseReader* r)
{
	const uint32_t words = muse_read_count(r, 4);
	const uint8_t* p = r->data + r->at;
	skip(r, words * 4);
	const uint32_t total = muse_read_u32(r);
	if (r->failed || total > 100000) { r->failed = true; return; }
	c->curves.resize(total, MUSE_MEM_ANIMATION);
	for (int pass = 0; pass < 2; pass++)
	{
		for (uint32_t at = 0; at + 2 <= words;)
		{
			union { uint32_t u; float f; } time, v[4];
			time.u = mub_u32(p + at * 4);
			const uint32_t n = mub_u32(p + at * 4 + 4);
			at += 2;
			if (n > (words - at) / 5) { r->failed = true; return; }
			for (uint32_t i = 0; i < n; i++, at += 5)
			{
				const uint32_t curve = mub_u32(p + at * 4);
				if (curve >= total) { r->failed = true; return; }
				ClipCurve& to = c->curves[curve];
				if (pass == 0) { to.count++; continue; }
				for (int k = 0; k < 4; k++) v[k].u = mub_u32(p + (at + 1 + k) * 4);
				const ClipKey key = { time.f > 0 ? time.f : 0, finite(v[0].f), finite(v[1].f), finite(v[2].f), finite(v[3].f) };
				c->keys[to.first + to.count++] = key;
			}
		}
		if (pass != 0) break;
		uint32_t sum = 0;
		for (uint32_t i = 0; i < total; i++) { c->curves[i].first = sum; sum += c->curves[i].count; c->curves[i].count = 0; }
		c->keys.resize(sum, MUSE_MEM_ANIMATION);
	}
}

bool read_clip(MuseObject* o, MuseReader* r)
{
	ClipData* c = (ClipData*)o;
	c->name = muse_read_string(r, MUSE_MEM_OBJECT);
	c->legacy = muse_read_bool(r);
	const bool compressed = muse_read_bool(r);
	muse_read_u8(r); muse_read_align(r);
	bool odd = compressed;
	read_legacy_vectors(c, r, ATTRIBUTE_ROTATION);
	if (skip_curves(r, "m_CompressedRotationCurves")) odd = true;
	read_legacy_vectors(c, r, ATTRIBUTE_EULER);
	read_legacy_vectors(c, r, ATTRIBUTE_POSITION);
	read_legacy_vectors(c, r, ATTRIBUTE_SCALE);
	read_legacy_floats(c, r);
	if (c->rate < 0) odd = true;
	if (skip_curves(r, "m_PPtrCurves")) odd = true;
	c->rate = muse_read_f32(r);
	c->wrap = muse_read_i32(r);
	skip(r, 24 + 4);                                 // m_Bounds, m_MuscleClipSize
	const bool legacy_curves = c->curves.count != 0;

	skip(r, XFORM + 28);
	skip_array(r, 64);                               // m_GoalArray
	for (int hand = 0; hand < 2; hand++) { skip(r, XFORM); skip_array(r, 4); skip(r, 16); }
	skip_array(r, 4); skip_array(r, 12);
	skip(r, XFORM * 4 + 12);
	if (legacy_curves) { skip_array(r, 4); muse_read_u32(r); } else read_stream(c, r);
	// Van entre las de tramos y las constantes, y en ese orden las cuentan las uniones.
	ClipDense& dense = c->dense;
	dense.frames = muse_read_u32(r); dense.width = muse_read_u32(r);
	dense.rate = muse_read_f32(r); dense.begin = muse_read_f32(r);
	const uint32_t samples = muse_read_count(r, 4);
	if (legacy_curves || dense.width == 0) skip(r, samples * 4);
	else if (dense.frames == 0 || (uint64_t)dense.frames * dense.width != samples) r->failed = true;
	else
	{
		dense.samples.resize(samples, MUSE_MEM_ANIMATION);
		for (uint32_t i = 0; i < samples; i++) dense.samples[i] = finite(muse_read_f32(r));
		for (uint32_t i = 0; i < dense.width; i++) { const ClipCurve curve = { i, CURVE_DENSE }; c->curves.push(curve, MUSE_MEM_ANIMATION); }
	}
	for (uint32_t n = muse_read_count(r, 4); n != 0 && !r->failed; n--)
	{
		const ClipCurve curve = { c->keys.count, 1 };
		const ClipKey key = { 0, 0, 0, 0, finite(muse_read_f32(r)) };
		if (legacy_curves) continue;
		c->curves.push(curve, MUSE_MEM_ANIMATION);
		c->keys.push(key, MUSE_MEM_ANIMATION);
	}
	const float start = muse_read_f32(r), stop = muse_read_f32(r);
	if (!legacy_curves) c->length = stop > start ? stop - start : 0;
	skip(r, 4 * 4);
	skip_array(r, 4); skip_array(r, 8); skip_array(r, 4);
	muse_read_u8(r);
	c->loop = muse_read_bool(r);
	skip(r, 9); muse_read_align(r);

	uint32_t curve = 0;
	for (uint32_t n = muse_read_count(r, 28); n != 0 && !r->failed; n--)
	{
		ClipBinding b = ClipBinding();
		b.path = muse_read_u32(r);
		b.attribute = muse_read_u32(r);
		b.script = muse_read_reference(r);
		b.class_id = muse_read_i32(r);
		b.custom = muse_read_u8(r);
		b.reference = muse_read_bool(r);
		muse_read_align(r);
		b.width = b.class_id == MUSE_CLASS_Transform && b.attribute >= 1 && b.attribute <= 4 ? (b.attribute == 2 ? 4 : 3) : 1;
		b.curve = curve;
		curve += b.width;
		c->bindings.push(b, MUSE_MEM_ANIMATION);
	}
	muse_read_align(r);
	if (!legacy_curves && curve != c->curves.count) odd = true;
	for (uint32_t n = muse_read_count(r, 12); n != 0 && !r->failed; n--) c->references.push(muse_read_reference(r), MUSE_MEM_ANIMATION);
	muse_read_align(r);
	c->generic_root = muse_read_bool(r);
	c->motion_float = muse_read_bool(r);
	muse_read_align(r);
	for (uint32_t n = muse_read_count(r, 36); n != 0 && !r->failed; n--)
	{
		ClipEvent e;
		e.time = muse_read_f32(r);
		e.function = muse_read_string(r, MUSE_MEM_ANIMATION);
		e.text = muse_read_string(r, MUSE_MEM_ANIMATION);
		e.object = muse_read_reference(r);
		e.number = muse_read_f32(r);
		e.integer = muse_read_i32(r);
		e.required = muse_read_i32(r) == 0;
		c->events.push(e, MUSE_MEM_ANIMATION);
	}
	muse_read_align(r);
	// Mejor sin mover que con las curvas cambiadas de sitio. El aviso, en el hilo principal.
	if (odd) { c->bindings.clear(); c->curves.clear(); c->keys.clear(); c->dense.samples.clear(); c->rate = -c->rate; }
	return !r->failed;
}

void awake_clip(MuseObject* o, int)
{
	ClipData* c = (ClipData*)o;
	if (c->rate < 0) { c->rate = -c->rate; muse_warn_once("AnimationClip con curvas comprimidas, antiguas de referencias o con peso en las tangentes, sin escribir: no mueve nada", NULL); }
}
void construct_clip(MuseObject* o) { ((ClipData*)o)->rate = 60; }
void visit_clip(MuseObject* o, MuseVisitor* v)
{
	const ClipData* c = (ClipData*)o;
	for (uint32_t i = 0; i < c->references.count; i++) muse_visit(v, c->references[i]);
	for (uint32_t i = 0; i < c->bindings.count; i++) muse_visit(v, c->bindings[i].script);
	for (uint32_t i = 0; i < c->events.count; i++) muse_visit(v, c->events[i].object);
}
void destruct_clip(MuseObject* o)
{
	ClipData* c = (ClipData*)o;
	for (uint32_t i = 0; i < c->events.count; i++) { muse_free(c->events[i].function); muse_free(c->events[i].text); }
	c->events.clear(); c->curves.clear(); c->keys.clear(); c->dense.samples.clear(); c->bindings.clear(); c->references.clear();
}

MuseTypeInfo motion_type = { MUSE_CLASS_Motion, "Motion", NULL, sizeof(MuseObject), MUSE_TYPE_ABSTRACT | MUSE_TYPE_ASSET, "UnityEngine.AnimationModule", "UnityEngine", 0, NULL, NULL, NULL, NULL, NULL, NULL, NULL };
MuseTypeInfo clip_type = { MUSE_CLASS_AnimationClip, "AnimationClip", &motion_type, sizeof(ClipData), MUSE_TYPE_ASSET, "UnityEngine.AnimationModule", "UnityEngine", 0x0426d39a13e85e06ull,
	construct_clip, read_clip, awake_clip, NULL, NULL, visit_clip, destruct_clip };
ClipData* self_clip(Il2CppObject* self) { return muse_self<ClipData>(self); }
}

void clip_types()
{
	motion_type.base = muse_type_by_id(MUSE_CLASS_Object);
	muse_type_register(&motion_type);
	muse_type_register(&clip_type);
}

void clip_fire(MuseId id, uint32_t index, MuseId target)
{
	const ClipData* c = muse_ref<ClipData>(id);
	const MuseGameObject* go = muse_ref<MuseGameObject>(target);
	if (c == NULL || go == NULL || index >= c->events.count || c->events[index].function == NULL) return;
	const ClipEvent& e = c->events[index];
	// El parámetro lo decide el método que lo recibe.
	const MethodInfo* m = NULL;
	for (uint32_t i = 0; i < go->components.count && m == NULL; i++)
	{
		const MuseMonoBehaviour* b = (const MuseMonoBehaviour*)go->components[i];
		if (b->type->class_id != MUSE_CLASS_MonoBehaviour || b->script == NULL) continue;
		m = il2cpp_class_get_method_from_name(b->script->klass, e.function, -1);
	}
	if (m == NULL) { if (e.required) muse_warn_once("evento de animación sin quien lo reciba", NULL); return; }
	Il2CppObject* value = NULL;
	if (il2cpp_method_get_param_count(m) == 1)
	{
		Il2CppClass* want = il2cpp_class_from_type(il2cpp_method_get_param(m, 0));
		float number = e.number;
		int32_t integer = e.integer;
		if (want == il2cpp_defaults.string_class) value = (Il2CppObject*)muse_string_new(e.text ? e.text : "");
		else if (want == il2cpp_defaults.single_class) value = il2cpp_value_box(want, &number);
		else if (want == il2cpp_defaults.int32_class || il2cpp_class_is_enum(want)) value = il2cpp_value_box(want, &integer);
		else if (!il2cpp_class_is_valuetype(want) && strcmp(il2cpp_class_get_name(want), "AnimationEvent") != 0) value = muse_managed_id(e.object);
		else { muse_warn_once("evento de animación con un parámetro sin escribir", il2cpp_class_get_name(want)); return; }
	}
	muse_message_named(muse_ref<MuseGameObject>(target), e.function, value, 0, e.required);
}

// ---- C#
void muse_AnimationClip_Internal_CreateAnimationClip(Il2CppObject* self_)
{
	MuseObject* o = muse_object_new(&clip_type, 0);
	muse_object_publish(o);
	muse_managed_bind(o, self_);
}
bool muse_AnimationClip_get_empty(Il2CppObject* self) { const ClipData* c = self_clip(self); return c->bindings.count == 0 && c->events.count == 0; }
float muse_AnimationClip_get_frameRate(Il2CppObject* self) { return self_clip(self)->rate; }
void muse_AnimationClip_set_frameRate(Il2CppObject* self, float value) { self_clip(self)->rate = value; }
bool muse_AnimationClip_get_hasGenericRootTransform(Il2CppObject* self) { return self_clip(self)->generic_root; }
bool muse_AnimationClip_get_hasMotionCurves(Il2CppObject* self) { return self_clip(self)->motion_float; }
bool muse_AnimationClip_get_hasRootCurves(Il2CppObject* self) { self_clip(self); return false; }          // solo en clips humanoides
bool muse_AnimationClip_get_hasRootMotion(Il2CppObject* self) { const ClipData* c = self_clip(self); return c->generic_root || c->motion_float; }
bool muse_AnimationClip_get_legacy(Il2CppObject* self) { return self_clip(self)->legacy; }
void muse_AnimationClip_set_legacy(Il2CppObject* self, bool value) { self_clip(self)->legacy = value; }
int32_t muse_AnimationClip_get_wrapMode(Il2CppObject* self) { return self_clip(self)->wrap; }
// Entra detrás de los que ya había en el mismo instante.
void muse_AnimationClip_AddEventInternal(Il2CppObject* self, Il2CppObject* evt)
{
	using namespace muse_fields;
	ClipData* c = self_clip(self);
	if (evt == NULL) muse_throw_null("evt");
	ClipEvent e;
	Il2CppString *function = muse_get<AnimationEvent_m_FunctionName>(evt), *text = muse_get<AnimationEvent_m_StringParameter>(evt);
	e.time = muse_get<AnimationEvent_m_Time>(evt);
	e.function = function ? muse_string_dup(function, MUSE_MEM_ANIMATION) : NULL;
	e.text = text ? muse_string_dup(text, MUSE_MEM_ANIMATION) : NULL;
	e.object = muse_id(muse_argument<MuseObject>(muse_get<AnimationEvent_m_ObjectReferenceParameter>(evt)));
	e.number = muse_get<AnimationEvent_m_FloatParameter>(evt);
	e.integer = muse_get<AnimationEvent_m_IntParameter>(evt);
	e.required = muse_get<AnimationEvent_m_MessageOptions>(evt) == 0;
	c->events.push(e, MUSE_MEM_ANIMATION);
	for (uint32_t i = c->events.count - 1; i > 0 && c->events[i - 1].time > e.time; i--) { c->events[i] = c->events[i - 1]; c->events[i - 1] = e; }
}
float muse_AnimationClip_get_length(Il2CppObject* self) { return self_clip(self)->length; }
void muse_AnimationClip_set_wrapMode(Il2CppObject* self, int32_t value) { self_clip(self)->wrap = value; }
bool muse_Motion_get_isLooping(Il2CppObject* self) { const ClipData* c = self_clip(self); return c->legacy ? c->wrap == 2 : c->loop; }
int32_t muse_Animator_StringToHash(Il2CppString* name)
{
	char small[256];
	const uint32_t n = muse_string_utf8(name, small, sizeof(small));
	if (n < sizeof(small)) return (int32_t)anim_crc(0, small, n);
	char* text = muse_string_dup(name, MUSE_MEM_ANIMATION);
	const uint32_t hash = anim_hash(text);
	muse_free(text);
	return (int32_t)hash;
}
