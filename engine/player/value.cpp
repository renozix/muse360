// Valores de C# con estado nativo: AnimationCurve, Gradient y RectOffset; y la lectura y copia de los campos de esos tipos.
#include "muse_value.h"
#include "muse_icalls.gen.h"
#include <math.h>

namespace
{
// Valor de m_PreInfinity y m_PostInfinity en los datos.
enum { WRAP_PING_PONG, WRAP_REPEAT, WRAP_CLAMP };
// WrapMode de C#.
enum { MODE_LOOP = 2, MODE_PING_PONG = 4, MODE_CLAMP_FOREVER = 8 };
inline int32_t wrap_from_mode(int32_t mode) { return mode == MODE_LOOP ? WRAP_REPEAT : mode == MODE_PING_PONG ? WRAP_PING_PONG : WRAP_CLAMP; }
inline int32_t mode_from_wrap(int32_t wrap) { return wrap == WRAP_REPEAT ? MODE_LOOP : wrap == WRAP_PING_PONG ? MODE_PING_PONG : MODE_CLAMP_FOREVER; }

MuseCurve* curve_new()
{
	MuseCurve* c = (MuseCurve*)muse_alloc(sizeof(MuseCurve), MUSE_MEM_MISC);
	c->pre_wrap = c->post_wrap = WRAP_CLAMP;
	c->rotation_order = 4;
	return c;
}
void curve_free(void* p) { MuseCurve* c = (MuseCurve*)p; c->keys.clear(); muse_free(c); }

// Primera clave posterior a time.
uint32_t curve_after(const MuseCurve* c, float time)
{
	uint32_t a = 0, b = c->keys.count;
	while (a < b) { const uint32_t m = (a + b) / 2; if (c->keys[m].time <= time) a = m + 1; else b = m; }
	return a;
}

void curve_set(MuseCurve* c, const MuseCurveKey* keys, uint32_t count)
{
	c->keys.count = 0;
	c->keys.reserve(count, MUSE_MEM_MISC);
	for (uint32_t i = 0; i < count; i++)
	{
		uint32_t at = c->keys.count++;
		for (; at > 0 && c->keys[at - 1].time > keys[i].time; at--) c->keys[at] = c->keys[at - 1];
		c->keys[at] = keys[i];
	}
}

int32_t curve_insert(MuseCurve* c, const MuseCurveKey& key)
{
	const uint32_t at = curve_after(c, key.time);
	if (at > 0 && c->keys[at - 1].time == key.time) return -1;
	c->keys.push(key, MUSE_MEM_MISC);
	for (uint32_t i = c->keys.count - 1; i > at; i--) c->keys[i] = c->keys[i - 1];
	c->keys[at] = key;
	return (int32_t)at;
}

inline float slope(const MuseCurveKey& a, const MuseCurveKey& b) { const float dx = b.time - a.time; return dx != 0 ? (b.value - a.value) / dx : 0; }
void curve_smooth(MuseCurve* c, uint32_t i, float weight)
{
	const uint32_t n = c->keys.count;
	if (n < 2 || i >= n) return;
	const float m = i == 0 ? slope(c->keys[0], c->keys[1]) : i == n - 1 ? slope(c->keys[n - 2], c->keys[n - 1])
		: (1 + weight) * 0.5f * slope(c->keys[i - 1], c->keys[i]) + (1 - weight) * 0.5f * slope(c->keys[i], c->keys[i + 1]);
	c->keys[i].in_slope = c->keys[i].out_slope = m;
}

float segment(const MuseCurveKey& a, const MuseCurveKey& b, float time)
{
	const float dx = b.time - a.time;
	if (!(dx > 0) || isinf(a.out_slope) || isinf(b.in_slope)) return a.value;      // tangente infinita: escalón
	float t = (time - a.time) / dx;
	if ((a.weighted & 2) || (b.weighted & 1))
	{
		// Con pesos es una Bézier: se busca el parámetro cuyo x es el tiempo. x crece siempre con pesos entre 0 y 1.
		const float w0 = a.weighted & 2 ? a.out_weight : 1 / 3.0f, w1 = 1 - (b.weighted & 1 ? b.in_weight : 1 / 3.0f);
		float lo = 0, hi = 1, u = t;
		for (int i = 0; i < 32; i++)
		{
			const float v = 1 - u, x = 3 * v * v * u * w0 + 3 * v * u * u * w1 + u * u * u, error = x - t;
			if (fabsf(error) < 1e-7f) break;
			if (error > 0) hi = u; else lo = u;
			const float slope = 3 * v * v * w0 + 6 * v * u * (w1 - w0) + 3 * u * u * (1 - w1);
			const float next = slope > 1e-6f ? u - error / slope : -1;
			u = next > lo && next < hi ? next : (lo + hi) / 2;
		}
		const float v = 1 - u, y0 = a.value + w0 * a.out_slope * dx, y1 = b.value - (1 - w1) * b.in_slope * dx;
		return v * v * v * a.value + 3 * v * v * u * y0 + 3 * v * u * u * y1 + u * u * u * b.value;
	}
	const float t2 = t * t, t3 = t2 * t;
	return (2 * t3 - 3 * t2 + 1) * a.value + (t3 - 2 * t2 + t) * a.out_slope * dx + (t3 - t2) * b.in_slope * dx + (3 * t2 - 2 * t3) * b.value;
}

inline float clamp01(float t) { return t > 0 ? (t < 1 ? t : 1) : 0; }
inline uint16_t to_word(float t) { return (uint16_t)(clamp01(t) * 65535 + 0.5f); }

MuseGradient* gradient_new()
{
	MuseGradient* g = (MuseGradient*)muse_alloc(sizeof(MuseGradient), MUSE_MEM_MISC);
	for (int i = 0; i < 8; i++) g->keys[i].r = g->keys[i].g = g->keys[i].b = g->keys[i].a = 1;
	g->color_times[1] = g->alpha_times[1] = 65535;
	g->color_count = g->alpha_count = 2;
	return g;
}

// Par de claves que rodea a t y peso de la segunda. En modo fijo manda la primera clave que no se ha pasado.
void gradient_pair(const uint16_t* times, uint32_t count, int32_t mode, uint32_t t, uint32_t* a, uint32_t* b, float* weight)
{
	uint32_t i = 0;
	while (i < count && times[i] < t) i++;
	*weight = 0;
	if (i >= count) { *a = *b = count ? count - 1 : 0; return; }
	*a = *b = i;
	if (mode == 1 || i == 0 || times[i] == t) return;
	*a = i - 1;
	*weight = (float)(t - times[i - 1]) / (float)(times[i] - times[i - 1]);
}

template<class Native, class Field> Native* native(Il2CppObject* self)
{
	Native* p = self ? (Native*)muse_get<Field>(self) : NULL;
	if (p == NULL) muse_throw_null(NULL);
	return p;
}
inline MuseCurve* curve_of(Il2CppObject* self) { return native<MuseCurve, muse_fields::AnimationCurve_m_Ptr>(self); }
inline MuseGradient* gradient_of(Il2CppObject* self) { return native<MuseGradient, muse_fields::Gradient_m_Ptr>(self); }
inline MuseRectOffset* offset_of(Il2CppObject* self) { return native<MuseRectOffset, muse_fields::RectOffset_m_Ptr>(self); }

MuseCurveKey* key_at(MuseCurve* c, int32_t index)
{
	if (index < 0 || (uint32_t)index >= c->keys.count) muse_throw("System", "IndexOutOfRangeException", "Index was outside the bounds of the array.");
	return &c->keys[index];
}

Il2CppClass* core_class(const char* name)
{
	return il2cpp_class_from_name(il2cpp_assembly_get_image(il2cpp_domain_assembly_open(il2cpp_domain_get(), "UnityEngine.CoreModule")), "UnityEngine", name);
}

static_assert(sizeof(MuseKeyframe) == sizeof(MuseCurveKey) && offsetof(MuseKeyframe, m_WeightedMode) == offsetof(MuseCurveKey, weighted) && offsetof(MuseKeyframe, m_OutWeight) == offsetof(MuseCurveKey, out_weight), "se copian en bloque");
}

float muse_curve_evaluate(const MuseCurve* c, float time)
{
	const uint32_t n = c->keys.count;
	if (n == 0) return 0;
	if (n == 1) return c->keys[0].value;
	const float first = c->keys[0].time, last = c->keys[n - 1].time, length = last - first;
	if (time < first || time > last)
	{
		const bool before = time < first;
		const int32_t wrap = before ? c->pre_wrap : c->post_wrap;
		if (wrap == WRAP_CLAMP || !(length > 0)) return c->keys[before ? 0 : n - 1].value;
		const float turns = (time - first) / length, whole = floorf(turns);
		const float rest = (turns - whole) * length;
		time = wrap == WRAP_PING_PONG && fmodf(fabsf(whole), 2) == 1 ? last - rest : first + rest;
	}
	else if (!(time >= first)) return c->keys[0].value;       // NaN
	const uint32_t i = curve_after(c, time);
	if (i == 0) return c->keys[0].value;
	return i >= n ? c->keys[n - 1].value : segment(c->keys[i - 1], c->keys[i], time);
}

MuseCurve* muse_curve_native(Il2CppObject* managed) { return managed ? (MuseCurve*)muse_get<muse_fields::AnimationCurve_m_Ptr>(managed) : NULL; }

void muse_gradient_evaluate(const MuseGradient* g, float time, MuseColor* color)
{
	uint32_t a, b;
	float w;
	gradient_pair(g->color_times, g->color_count, g->mode, to_word(time), &a, &b, &w);
	const MuseColor x = g->keys[a], y = g->keys[b];
	color->r = x.r + (y.r - x.r) * w; color->g = x.g + (y.g - x.g) * w; color->b = x.b + (y.b - x.b) * w;
	gradient_pair(g->alpha_times, g->alpha_count, g->mode, to_word(time), &a, &b, &w);
	color->a = g->keys[a].a + (g->keys[b].a - g->keys[a].a) * w;
}

// ---- Campos
static void style_skip(MuseReader* r)
{
	muse_free(muse_read_string(r, MUSE_MEM_MISC));
	muse_read_bytes(r, 8 * 28 + 4 * 16 + 12 + 3 * 4);      // estados, márgenes, fuente, tamaño, estilo y alineación
	muse_read_bytes(r, 2); muse_read_align(r);
	muse_read_bytes(r, 6 * 4);
	muse_read_bytes(r, 2); muse_read_align(r);
}

Il2CppObject* muse_value_read(Il2CppClass* klass, MuseReader* r)
{
	const char* name = il2cpp_class_get_name(klass);
	Il2CppObject* o = il2cpp_object_new(klass);
	if (!strcmp(name, "AnimationCurve"))
	{
		MuseCurve* c = curve_new();
		muse_set<muse_fields::AnimationCurve_m_Ptr>(o, (intptr_t)c);
		if (r == NULL) return o;
		const uint32_t n = muse_read_count(r, 28);
		c->keys.resize(n, MUSE_MEM_MISC);
		for (uint32_t i = 0; i < n; i++)
		{
			MuseCurveKey& k = c->keys[i];
			muse_read_floats(r, &k.time, 4);
			k.weighted = muse_read_i32(r);
			muse_read_floats(r, &k.in_weight, 2);
		}
		muse_read_align(r);
		c->pre_wrap = muse_read_i32(r); c->post_wrap = muse_read_i32(r); c->rotation_order = muse_read_i32(r);
	}
	else if (!strcmp(name, "Gradient"))
	{
		MuseGradient* g = gradient_new();
		muse_set<muse_fields::Gradient_m_Ptr>(o, (intptr_t)g);
		if (r == NULL) return o;
		muse_read_floats(r, &g->keys[0].r, 32);
		for (int i = 0; i < 8; i++) g->color_times[i] = muse_read_u16(r);
		for (int i = 0; i < 8; i++) g->alpha_times[i] = muse_read_u16(r);
		g->mode = muse_read_i32(r);
		g->color_count = muse_read_u8(r); g->alpha_count = muse_read_u8(r);
		if (g->color_count > 8) g->color_count = 8;
		if (g->alpha_count > 8) g->alpha_count = 8;
		muse_read_align(r);
	}
	else if (!strcmp(name, "RectOffset"))
	{
		MuseRectOffset* p = (MuseRectOffset*)muse_alloc(sizeof(MuseRectOffset), MUSE_MEM_MISC);
		muse_set<muse_fields::RectOffset_m_Ptr>(o, (intptr_t)p);
		if (r == NULL) return o;
		p->left = muse_read_i32(r); p->right = muse_read_i32(r); p->top = muse_read_i32(r); p->bottom = muse_read_i32(r);
	}
	else if (!strcmp(name, "GUIStyle"))
	{
		il2cpp_runtime_object_init(o);
		if (r == NULL) return o;
		const uint32_t at = r->at;
		if (!muse_gui_style_read(o, r)) { r->at = at; style_skip(r); }
	}
	else muse_warn_once("valor nativo desconocido", name);
	return o;
}

Il2CppObject* muse_value_clone(Il2CppObject* value)
{
	if (value == NULL) return NULL;
	Il2CppClass* klass = il2cpp_object_get_class(value);
	const char* name = il2cpp_class_get_name(klass);
	Il2CppObject* o = il2cpp_object_new(klass);
	if (!strcmp(name, "AnimationCurve"))
	{
		MuseCurve* c = curve_new();
		muse_set<muse_fields::AnimationCurve_m_Ptr>(o, (intptr_t)c);
		if (const MuseCurve* from = muse_curve_native(value))
		{
			c->pre_wrap = from->pre_wrap; c->post_wrap = from->post_wrap; c->rotation_order = from->rotation_order;
			curve_set(c, from->keys.data, from->keys.count);
		}
	}
	else if (!strcmp(name, "Gradient"))
	{
		MuseGradient* g = gradient_new();
		muse_set<muse_fields::Gradient_m_Ptr>(o, (intptr_t)g);
		if (const MuseGradient* from = (const MuseGradient*)muse_get<muse_fields::Gradient_m_Ptr>(value)) *g = *from;
	}
	else if (!strcmp(name, "RectOffset"))
	{
		MuseRectOffset* p = (MuseRectOffset*)muse_alloc(sizeof(MuseRectOffset), MUSE_MEM_MISC);
		muse_set<muse_fields::RectOffset_m_Ptr>(o, (intptr_t)p);
		if (const MuseRectOffset* from = (const MuseRectOffset*)muse_get<muse_fields::RectOffset_m_Ptr>(value)) *p = *from;
	}
	else if (!strcmp(name, "GUIStyle"))
	{
		// Como el constructor de copia de C#: el nativo nuevo ya lleva los valores y los objetos hijos se crean al pedirlos.
		muse_set<muse_fields::GUIStyle_m_Ptr>(o, muse_GUIStyle_Internal_Copy(o, value));
	}
	else muse_warn_once("valor nativo desconocido", name);
	return o;
}

// ---- AnimationCurve
intptr_t muse_AnimationCurve_Internal_Create(Il2CppArray* keys)
{
	MuseCurve* c = curve_new();
	if (keys != NULL) curve_set(c, muse_items<MuseCurveKey>(keys), il2cpp_array_length(keys));
	return (intptr_t)c;
}
void muse_AnimationCurve_Internal_Destroy(intptr_t ptr) { if (ptr) muse_defer(curve_free, (void*)ptr); }
bool muse_AnimationCurve_Internal_Equals(Il2CppObject* self, intptr_t other)
{
	const MuseCurve *a = curve_of(self), *b = (const MuseCurve*)other;
	return b != NULL && a->keys.count == b->keys.count && a->pre_wrap == b->pre_wrap && a->post_wrap == b->post_wrap && (a->keys.count == 0 || !memcmp(a->keys.data, b->keys.data, a->keys.count * sizeof(MuseCurveKey)));
}
float muse_AnimationCurve_Evaluate(Il2CppObject* self, float time) { return muse_curve_evaluate(curve_of(self), time); }
int32_t muse_AnimationCurve_get_length(Il2CppObject* self) { return (int32_t)curve_of(self)->keys.count; }
int32_t muse_AnimationCurve_get_preWrapMode(Il2CppObject* self) { return mode_from_wrap(curve_of(self)->pre_wrap); }
int32_t muse_AnimationCurve_get_postWrapMode(Il2CppObject* self) { return mode_from_wrap(curve_of(self)->post_wrap); }
void muse_AnimationCurve_set_preWrapMode(Il2CppObject* self, int32_t value) { curve_of(self)->pre_wrap = wrap_from_mode(value); }
void muse_AnimationCurve_set_postWrapMode(Il2CppObject* self, int32_t value) { curve_of(self)->post_wrap = wrap_from_mode(value); }
void muse_AnimationCurve_GetKey_Injected(Il2CppObject* self, int32_t index, MuseKeyframe* ret) { memcpy(ret, key_at(curve_of(self), index), sizeof(*ret)); }
Il2CppArray* muse_AnimationCurve_GetKeys(Il2CppObject* self)
{
	const MuseCurve* c = curve_of(self);
	Il2CppArray* a = il2cpp_array_new(core_class("Keyframe"), c->keys.count);
	if (c->keys.count) memcpy(muse_items<MuseKeyframe>(a), c->keys.data, c->keys.count * sizeof(MuseKeyframe));
	return a;
}
void muse_AnimationCurve_SetKeys(Il2CppObject* self, Il2CppArray* keys)
{
	MuseCurve* c = curve_of(self);
	if (keys == NULL) c->keys.count = 0; else curve_set(c, muse_items<MuseCurveKey>(keys), il2cpp_array_length(keys));
}
int32_t muse_AnimationCurve_AddKey(Il2CppObject* self, float time, float value)
{
	MuseCurve* c = curve_of(self);
	const MuseCurveKey key = { time, value, 0, 0, 0, 1 / 3.0f, 1 / 3.0f };
	const int32_t i = curve_insert(c, key);
	if (i >= 0) { if (i > 0) curve_smooth(c, i - 1, 0); curve_smooth(c, i, 0); curve_smooth(c, i + 1, 0); }
	return i;
}
int32_t muse_AnimationCurve_AddKey_Internal_Injected(Il2CppObject* self, MuseKeyframe* key)
{
	MuseCurveKey k;
	memcpy(&k, key, sizeof(k));
	return curve_insert(curve_of(self), k);
}
int32_t muse_AnimationCurve_MoveKey_Injected(Il2CppObject* self, int32_t index, MuseKeyframe* key)
{
	MuseCurve* c = curve_of(self);
	const float old = key_at(c, index)->time;
	MuseCurveKey k;
	memcpy(&k, key, sizeof(k));
	c->keys.remove(index);
	int32_t at = curve_insert(c, k);
	if (at < 0) { k.time = old; at = curve_insert(c, k); }     // el sitio está ocupado: conserva su tiempo
	return at;
}
void muse_AnimationCurve_RemoveKey(Il2CppObject* self, int32_t index) { MuseCurve* c = curve_of(self); key_at(c, index); c->keys.remove(index); }
void muse_AnimationCurve_SmoothTangents(Il2CppObject* self, int32_t index, float weight) { MuseCurve* c = curve_of(self); key_at(c, index); curve_smooth(c, index, weight); }

// ---- Gradient
intptr_t muse_Gradient_Init() { return (intptr_t)gradient_new(); }
void muse_Gradient_Cleanup(Il2CppObject* self) { if (void* p = (void*)muse_get<muse_fields::Gradient_m_Ptr>(self)) muse_defer(muse_free, p); }
void muse_Gradient_Evaluate_Injected(Il2CppObject* self, float time, MuseColor* ret) { muse_gradient_evaluate(gradient_of(self), time, ret); }
int32_t muse_Gradient_get_mode(Il2CppObject* self) { return gradient_of(self)->mode; }
void muse_Gradient_set_mode(Il2CppObject* self, int32_t value) { gradient_of(self)->mode = value; }
bool muse_Gradient_Internal_Equals(Il2CppObject* self, intptr_t other)
{
	const MuseGradient *a = gradient_of(self), *b = (const MuseGradient*)other;
	if (b == NULL || a->mode != b->mode || a->color_count != b->color_count || a->alpha_count != b->alpha_count) return false;
	for (int i = 0; i < a->color_count; i++) if (a->color_times[i] != b->color_times[i] || memcmp(&a->keys[i], &b->keys[i], 12)) return false;
	for (int i = 0; i < a->alpha_count; i++) if (a->alpha_times[i] != b->alpha_times[i] || a->keys[i].a != b->keys[i].a) return false;
	return true;
}
Il2CppArray* muse_Gradient_get_colorKeys(Il2CppObject* self)
{
	const MuseGradient* g = gradient_of(self);
	Il2CppArray* a = il2cpp_array_new(core_class("GradientColorKey"), g->color_count);
	MuseGradientColorKey* k = muse_items<MuseGradientColorKey>(a);
	for (int i = 0; i < g->color_count; i++) { k[i].color = g->keys[i]; k[i].color.a = 1; k[i].time = g->color_times[i] / 65535.0f; }
	return a;
}
Il2CppArray* muse_Gradient_get_alphaKeys(Il2CppObject* self)
{
	const MuseGradient* g = gradient_of(self);
	Il2CppArray* a = il2cpp_array_new(core_class("GradientAlphaKey"), g->alpha_count);
	MuseGradientAlphaKey* k = muse_items<MuseGradientAlphaKey>(a);
	for (int i = 0; i < g->alpha_count; i++) { k[i].alpha = g->keys[i].a; k[i].time = g->alpha_times[i] / 65535.0f; }
	return a;
}

// Como mucho ocho claves, ordenadas por tiempo.
template<class Key> static uint32_t sorted_keys(Il2CppArray* value, Key* out)
{
	uint32_t n = value ? il2cpp_array_length(value) : 0;
	if (n > 8) { muse_warn_once("Gradient", "mas de 8 claves"); n = 8; }
	for (uint32_t i = 0; i < n; i++)
	{
		const Key k = muse_items<Key>(value)[i];
		uint32_t at = i;
		for (; at > 0 && out[at - 1].time > k.time; at--) out[at] = out[at - 1];
		out[at] = k;
	}
	return n;
}
void muse_Gradient_set_colorKeys(Il2CppObject* self, Il2CppArray* value)
{
	MuseGradient* g = gradient_of(self);
	MuseGradientColorKey k[8];
	const uint32_t n = sorted_keys(value, k);
	for (uint32_t i = 0; i < n; i++) { g->keys[i].r = k[i].color.r; g->keys[i].g = k[i].color.g; g->keys[i].b = k[i].color.b; g->color_times[i] = to_word(k[i].time); }
	if (n == 0) for (int i = 0; i < 2; i++) { g->keys[i].r = g->keys[i].g = g->keys[i].b = 1; g->color_times[i] = i ? 65535 : 0; }
	g->color_count = (uint8_t)(n ? n : 2);
}
void muse_Gradient_set_alphaKeys(Il2CppObject* self, Il2CppArray* value)
{
	MuseGradient* g = gradient_of(self);
	MuseGradientAlphaKey k[8];
	const uint32_t n = sorted_keys(value, k);
	for (uint32_t i = 0; i < n; i++) { g->keys[i].a = k[i].alpha; g->alpha_times[i] = to_word(k[i].time); }
	if (n == 0) for (int i = 0; i < 2; i++) { g->keys[i].a = 1; g->alpha_times[i] = i ? 65535 : 0; }
	g->alpha_count = (uint8_t)(n ? n : 2);
}
void muse_Gradient_SetKeys(Il2CppObject* self, Il2CppArray* colorKeys, Il2CppArray* alphaKeys)
{
	muse_Gradient_set_colorKeys(self, colorKeys);
	muse_Gradient_set_alphaKeys(self, alphaKeys);
}

// ---- RectOffset. El de un GUIStyle apunta dentro del estilo y C# no lo destruye.
intptr_t muse_RectOffset_InternalCreate() { return (intptr_t)muse_alloc(sizeof(MuseRectOffset), MUSE_MEM_MISC); }
void muse_RectOffset_InternalDestroy(intptr_t ptr) { if (ptr) muse_defer(muse_free, (void*)ptr); }
int32_t muse_RectOffset_get_left(Il2CppObject* self) { return offset_of(self)->left; }
int32_t muse_RectOffset_get_right(Il2CppObject* self) { return offset_of(self)->right; }
int32_t muse_RectOffset_get_top(Il2CppObject* self) { return offset_of(self)->top; }
int32_t muse_RectOffset_get_bottom(Il2CppObject* self) { return offset_of(self)->bottom; }
int32_t muse_RectOffset_get_horizontal(Il2CppObject* self) { const MuseRectOffset* p = offset_of(self); return p->left + p->right; }
int32_t muse_RectOffset_get_vertical(Il2CppObject* self) { const MuseRectOffset* p = offset_of(self); return p->top + p->bottom; }
void muse_RectOffset_set_left(Il2CppObject* self, int32_t value) { offset_of(self)->left = value; }
void muse_RectOffset_set_right(Il2CppObject* self, int32_t value) { offset_of(self)->right = value; }
void muse_RectOffset_set_top(Il2CppObject* self, int32_t value) { offset_of(self)->top = value; }
void muse_RectOffset_set_bottom(Il2CppObject* self, int32_t value) { offset_of(self)->bottom = value; }
void muse_RectOffset_Remove_Injected(Il2CppObject* self, MuseRect* rect, MuseRect* ret)
{
	const MuseRectOffset* p = offset_of(self);
	const MuseRect r = { rect->m_XMin + p->left, rect->m_YMin + p->top, rect->m_Width - (p->left + p->right), rect->m_Height - (p->top + p->bottom) };
	*ret = r;
}
