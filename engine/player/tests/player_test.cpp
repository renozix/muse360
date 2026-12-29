// Prueba del paquete sin los demás: cálculo, valores, reloj, 600 fotogramas con las fases en orden, ajustes de los datos,
// preferencias y llamadas de equipo. Los demás módulos se sustituyen por apuntadores.
#include "player/player.h"
#include "muse_ui.h"
#include "muse_media.h"
#include "math_cases.gen.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include "xsdk/thread.h"
#include "player/save.h"

static int bad;
#define CHECK(x) do { if (!(x)) { if (bad++ < 40) MUSE_LOG("FALLO linea %d: %s", __LINE__, #x); } } while (0)
static float worst;
static bool near(float a, float b, float limit = 1e-5f) { const float d = fabsf(a - b); if (d > worst) worst = d; return d < limit; }

// ---- Módulos sustituidos
enum { TRACE = 60000 };
static uint8_t trace[TRACE];
static uint32_t traced, ticks[MUSE_TICK_COUNT], resumes[3], starts, broadcasts, rendered;
static bool order_bad;
static int phase_now = -1;
static void note_phase(int phase) { phase_now = -1; if (traced < TRACE) trace[traced++] = (uint8_t)phase; }
extern const MuseModule muse_module_audio = { "prueba", NULL, NULL, note_phase, NULL, NULL };
static void expect(int phase, const char* what)
{
	// El módulo de prueba apunta cada fase al acabarla: la anterior es siempre la última apuntada.
	const int before = traced ? trace[traced - 1] : MUSE_PHASE_COUNT - 1;
	const bool ok = phase == before + 1 || (phase == 0 && before == MUSE_PHASE_COUNT - 1) || (phase == MUSE_PHASE_FIXED_UPDATE && before == MUSE_PHASE_FIXED_COROUTINES) || (phase == MUSE_PHASE_MOUSE && before == MUSE_PHASE_START_EARLY);
	if (!ok && !order_bad) { order_bad = true; MUSE_LOG("orden: %s tras la fase %d", what, before); }
}
void muse_tick(int tick)
{
	ticks[tick]++;
	expect(tick == MUSE_TICK_FIXED ? MUSE_PHASE_FIXED_UPDATE : tick == MUSE_TICK_UPDATE ? MUSE_PHASE_UPDATE : MUSE_PHASE_LATE_UPDATE, "muse_tick");
	CHECK(muse_clock.in_fixed_step == (tick == MUSE_TICK_FIXED));
}
void muse_start_pending() { starts++; }
void muse_coroutine_resume(int when) { resumes[when]++; expect(when == MUSE_RESUME_FIXED ? MUSE_PHASE_FIXED_COROUTINES : when == MUSE_RESUME_UPDATE ? MUSE_PHASE_COROUTINES : MUSE_PHASE_END_OF_FRAME, "corrutinas"); }
void muse_invoke_run(double) { expect(MUSE_PHASE_COROUTINES, "Invoke"); }
void muse_object_destroy_pending(double) {}
void muse_async_update(int64_t) { expect(MUSE_PHASE_PRELOADING, "muse_async_update"); }
void muse_rect_flush() { expect(MUSE_PHASE_RECT, "muse_rect_flush"); }
void muse_canvas_update() { expect(MUSE_PHASE_CANVAS, "muse_canvas_update"); }
void muse_canvas_submit() { expect(MUSE_PHASE_RENDER, "muse_canvas_submit"); }
void muse_render_frame() { rendered++; expect(MUSE_PHASE_RENDER, "muse_render_frame"); }
void muse_animator_update(float, bool fixed) { expect(fixed ? MUSE_PHASE_FIXED_ANIMATION : MUSE_PHASE_ANIMATION, "muse_animator_update"); }
void muse_broadcast(int, void*) { broadcasts++; }

// Los ajustes de verdad, leídos aquí con mub.h: del .mub de globalgamemanagers, sin el módulo de datos.
static MubSchemas schemas;
static uint8_t* load(const char* path, uint32_t* size)
{
	FILE* f = fopen(path, "rb");
	if (f == NULL) return NULL;
	fseek(f, 0, SEEK_END); *size = (uint32_t)ftell(f); fseek(f, 0, SEEK_SET);
	uint8_t* p = (uint8_t*)muse_alloc(*size, MUSE_MEM_FILE);
	if (fread(p, 1, *size, f) != *size) { muse_free(p); p = NULL; }
	fclose(f);
	return p;
}
const MubSchemas* muse_schemas()
{
	if (schemas.data == NULL) schemas.data = load("datos/tipos.mue", &schemas.size);
	return schemas.data ? &schemas : NULL;
}
const uint8_t* muse_settings_read(int32_t class_id, MuseReader* reader)
{
	static uint8_t *file, *loose;
	static MubFile mub;
	if (file == NULL)
	{
		const char name[] = "globalgamemanagers";
		const uint64_t hash = muse_hash64(name, sizeof(name) - 1, true);
		char path[64];
		uint32_t size;
		snprintf(path, sizeof(path), "datos/d/%x/%08x%08x.mub", (unsigned)(hash >> 60), (unsigned)(hash >> 32), (unsigned)hash);
		file = load(path, &size);
		if (file == NULL || !mub_open(&mub, file, size)) { file = NULL; return NULL; }
		const uint8_t* series = mub_series(&mub, 0);
		loose = (uint8_t*)muse_alloc(mub_u32(series + 44) + MUB_BLOCK_SIZE, MUSE_MEM_FILE);
		for (uint32_t i = 0; i < mub_u32(series + 40); i++)
		{
			uint32_t at, packed, out; bool lz4;
			mub_block(&mub, series, i, &at, &packed, &lz4, &out);
			if (lz4) CHECK(mub_lz4(file + at, packed, loose + i * MUB_BLOCK_SIZE, out)); else memcpy(loose + i * MUB_BLOCK_SIZE, file + at, out);
		}
	}
	const uint8_t* series = mub_series(&mub, 0);
	for (uint32_t i = 0; i < mub_u32(series + 16); i++)
	{
		const MubObject o = mub_object(&mub, series, i);
		if ((int32_t)mub_u32(mub_type(&mub, series, o.type)) != class_id) continue;
		reader->data = loose + o.offset; reader->size = o.size;
		return reader->data;
	}
	return NULL;
}

char* muse_read_string(MuseReader* r, int use)
{
	const uint32_t n = muse_read_count(r, 1);
	char* p = (char*)muse_alloc(n + 1, use);
	if (const uint8_t* from = muse_read_bytes(r, n)) memcpy(p, from, n);
	muse_read_align(r);
	return p;
}

// ---- Partes
static void check_matrix(const MuseMatrix4x4& m, const float* e, uint32_t n)
{
	for (uint32_t c = 0; c < n; c++) for (uint32_t r = 0; r < n; r++) CHECK(near((&m.m00)[c * 4 + r], e[c * n + r]));
}
static void check_rotation(const MuseQuaternion& q, const float* e)
{
	const MuseVector3 zero = { 0, 0, 0 }, one = { 1, 1, 1 };
	MuseMatrix4x4 m;
	muse_matrix_trs(&m, &zero, &q, &one);
	check_matrix(m, e, 3);
}

static void test_math()
{
	MuseMatrix4x4 m, a, b, ab, inv;
	for (size_t i = 0; i < sizeof(calculo) / sizeof(calculo[0]); i++)
	{
		const float* c = calculo[i];
		MuseVector3 e, p, s, axis, v, w, out;
		MuseQuaternion q, r, q0, q1;
		memcpy(&e, c, 12); memcpy(&p, c + 3, 12); memcpy(&s, c + 6, 12); memcpy(&axis, c + 9, 12);
		const float angle = c[12];
		memcpy(&v, c + 13, 12); memcpy(&q0, c + 16, 16); memcpy(&q1, c + 20, 16);
		const float t = c[24], *k = c + 25, at = c[33], *x = c + 34;
		muse_quaternion_from_euler(&q, &e);
		check_rotation(q, x);
		muse_quaternion_to_euler(&q, &w);
		CHECK(near(w.x, e.x) && near(w.y, e.y) && near(w.z, e.z));
		muse_matrix_trs(&a, &p, &q, &s); check_matrix(a, x + 9, 4);
		muse_Quaternion_AngleAxis_Injected(angle * (float)(180 / M_PI), &axis, &r); check_rotation(r, x + 79);
		w.x = s.z; w.y = s.y; w.z = s.x;
		muse_matrix_trs(&b, &v, &r, &w);
		muse_matrix_multiply(&ab, &a, &b); check_matrix(ab, x + 25, 4);
		m = a; muse_matrix_multiply(&m, &m, &b); CHECK(!memcmp(&m, &ab, sizeof(m)));
		// La inversa crece con 1/escala: el error se mira relativo a su mayor elemento.
		for (int which = 0; which < 2; which++)
		{
			const float* want = x + (which ? 57 : 41);
			float big = 1;
			for (int j = 0; j < 16; j++) if (fabsf(want[j]) > big) big = fabsf(want[j]);
			CHECK(muse_matrix_inverse(&inv, which ? &ab : &a));
			for (int j = 0; j < 16; j++) CHECK(near((&inv.m00)[j] / big, want[j] / big));
			CHECK(muse_matrix_affine_inverse(&inv, which ? &ab : &a));
			for (int j = 0; j < 16; j++) CHECK(near((&inv.m00)[j] / big, want[j] / big));
		}
		muse_matrix_point(&a, &v, &out); CHECK(near(out.x, x[73]) && near(out.y, x[74]) && near(out.z, x[75]));
		muse_quaternion_rotate(&q, &v, &out); CHECK(near(out.x, x[76]) && near(out.y, x[77]) && near(out.z, x[78]));
		// De vuelta: la rotación de la matriz y su escala.
		muse_quaternion_from_matrix(&r, &a); check_rotation(r, x);
		muse_Matrix4x4_GetLossyScale_Injected(&a, &w); CHECK(near(w.x, s.x) && near(w.y, s.y) && near(w.z, s.z));
		muse_quaternion_multiply(&r, &q0, &q1); check_rotation(r, x + 88);
		muse_quaternion_slerp(&r, &q0, &q1, t); check_rotation(r, x + 97);
		muse_Quaternion_LookRotation_Injected(&v, &axis, &r); check_rotation(r, x + 106);
		muse_Quaternion_FromToRotation_Injected(&v, &axis, &r); muse_quaternion_rotate(&r, &v, &out);
		const float ratio = sqrtf((v.x * v.x + v.y * v.y + v.z * v.z) / (axis.x * axis.x + axis.y * axis.y + axis.z * axis.z)), length = sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
		CHECK(near(out.x / length, axis.x * ratio / length) && near(out.y / length, axis.y * ratio / length) && near(out.z / length, axis.z * ratio / length));
		MuseCurve curve;
		memset((void*)&curve, 0, sizeof(curve));
		MuseCurveKey first = { k[0], k[1], 0, k[2], 0, 0, k[3] }, second = { k[4], k[5], k[6], 0, 0, k[7], 0 };
		curve.pre_wrap = curve.post_wrap = 2;
		curve.keys.push(first, MUSE_MEM_MISC); curve.keys.push(second, MUSE_MEM_MISC);
		CHECK(near(muse_curve_evaluate(&curve, at), x[115]));
		curve.keys[0].weighted = curve.keys[1].weighted = 3;
		CHECK(near(muse_curve_evaluate(&curve, at), x[116], 3e-5f));
		CHECK(muse_curve_evaluate(&curve, -1) == k[1] && muse_curve_evaluate(&curve, 9) == k[5]);
		curve.pre_wrap = curve.post_wrap = 1;
		CHECK(near(muse_curve_evaluate(&curve, at + 3), muse_curve_evaluate(&curve, at), 1e-4f));
		curve.post_wrap = 0;
		CHECK(near(muse_curve_evaluate(&curve, 3 - at), muse_curve_evaluate(&curve, at), 1e-4f));
		curve.keys.clear();
	}
	// Los dos polos: la rotación tiene que ser la misma aunque los ángulos se repartan de otro modo.
	for (int i = 0; i < 2; i++)
	{
		const MuseVector3 e = { (float)(i ? -M_PI_2 : M_PI_2), 0.7f, 0.4f }, zero = { 0, 0, 0 }, one = { 1, 1, 1 };
		MuseVector3 w;
		MuseQuaternion q, r;
		muse_quaternion_from_euler(&q, &e); muse_quaternion_to_euler(&q, &w); muse_quaternion_from_euler(&r, &w);
		muse_matrix_trs(&a, &zero, &q, &one); muse_matrix_trs(&b, &zero, &r, &one);
		for (int j = 0; j < 16; j++) CHECK(near((&a.m00)[j], (&b.m00)[j], 1e-3f));
	}
	memset(&a, 0, sizeof(a));
	CHECK(!muse_matrix_inverse(&inv, &a) && inv.m00 == 0);
	MUSE_LOG("calculo: casos=%u error maximo=%.3e", (unsigned)(sizeof(calculo) / sizeof(calculo[0])), (double)worst);
	uint64_t h1 = 0, h2 = 0;
	uint8_t bytes[200];
	for (int i = 0; i < 200; i++) bytes[i] = (uint8_t)(i + 128);
	hash_spooky(bytes, 0, &h1, &h2); CHECK((uint32_t)h1 == 0x6bf50919);
	h1 = h2 = 0; hash_spooky(bytes, 1, &h1, &h2); CHECK((uint32_t)h1 == 0x70de1d26);
	h1 = h2 = 0; hash_spooky(bytes, 2, &h1, &h2); CHECK((uint32_t)h1 == 0xa2b37298);
	MuseHash128 h;
	muse_Hash128_Parse_Injected(muse_string_new("0123456789abcdef0011223344556677"), &h);
	char text[40];
	muse_string_utf8(muse_Hash128_Internal_Hash128ToString_Injected(&h), text, sizeof(text));
	CHECK(!strcmp(text, "0123456789abcdef0011223344556677") && h.m_u32_0 == 0x67452301);
	MuseColor32 color;
	CHECK(muse_ColorUtility_DoTryParseHtmlColor(muse_string_new("#1a2B3c"), &color) && color.r == 0x1a && color.g == 0x2b && color.b == 0x3c && color.a == 255);
	CHECK(muse_ColorUtility_DoTryParseHtmlColor(muse_string_new("#f08a"), &color) && color.r == 255 && color.b == 0x88 && color.a == 0xAA);
	CHECK(!muse_ColorUtility_DoTryParseHtmlColor(muse_string_new("#12"), &color) && muse_ColorUtility_DoTryParseHtmlColor(muse_string_new("Teal"), &color) && color.g == 0x80);
	for (int i = 0; i < 1000; i++) { const int32_t n = muse_Random_RandomRangeInt(-3, 4); const float f = muse_Random_Range(2, 5); CHECK(n >= -3 && n < 4 && f >= 2 && f <= 5); }
}

static Il2CppClass* core_class(const char* name) { return il2cpp_class_from_name(il2cpp_assembly_get_image(il2cpp_domain_assembly_open(il2cpp_domain_get(), "UnityEngine.CoreModule")), "UnityEngine", name); }

static void test_values()
{
	// Objetos construidos por C#: pasa por el registro de llamadas internas.
	const uint32_t before = muse_memory_used(MUSE_MEM_MISC);
	Il2CppObject* curve = muse_value_read(core_class("AnimationCurve"), NULL);
	CHECK(muse_AnimationCurve_AddKey(curve, 0, 1) == 0 && muse_AnimationCurve_AddKey(curve, 2, 3) == 1 && muse_AnimationCurve_AddKey(curve, 1, 2) == 1 && muse_AnimationCurve_AddKey(curve, 1, 9) == -1);
	CHECK(near(muse_AnimationCurve_Evaluate(curve, 0.5f), 1.5f) && muse_AnimationCurve_get_length(curve) == 3);
	Il2CppObject* copy = muse_value_clone(curve);
	CHECK(muse_AnimationCurve_Internal_Equals(copy, (intptr_t)muse_curve_native(curve)) && muse_curve_native(copy) != muse_curve_native(curve));
	muse_AnimationCurve_RemoveKey(copy, 0);
	CHECK(muse_AnimationCurve_get_length(copy) == 2 && !muse_AnimationCurve_Internal_Equals(copy, (intptr_t)muse_curve_native(curve)));
	CHECK(!muse_guard("indice", [&] { muse_AnimationCurve_RemoveKey(copy, 7); }));
	Il2CppArray* keys = muse_AnimationCurve_GetKeys(curve);
	CHECK(il2cpp_array_length(keys) == 3 && muse_items<MuseKeyframe>(keys)[1].m_Value == 2);
	muse_AnimationCurve_set_postWrapMode(curve, 2);
	CHECK(muse_AnimationCurve_get_postWrapMode(curve) == 2 && near(muse_AnimationCurve_Evaluate(curve, 2.5f), 1.5f));

	Il2CppObject* gradient = muse_value_read(core_class("Gradient"), NULL);
	Il2CppArray* colors = il2cpp_array_new(core_class("GradientColorKey"), 2);
	const MuseGradientColorKey ck[2] = { { { 0, 1, 0, 1 }, 1 }, { { 1, 0, 0, 1 }, 0 } };
	memcpy(muse_items<MuseGradientColorKey>(colors), ck, sizeof(ck));
	muse_Gradient_set_colorKeys(gradient, colors);
	MuseColor color;
	muse_Gradient_Evaluate_Injected(gradient, 0.25f, &color);
	CHECK(near(color.r, 0.75f, 1e-4f) && near(color.g, 0.25f, 1e-4f) && color.a == 1);
	muse_Gradient_set_mode(gradient, 1);
	muse_Gradient_Evaluate_Injected(gradient, 0.25f, &color);
	CHECK(color.r == 0 && color.g == 1 && muse_Gradient_Internal_Equals(muse_value_clone(gradient), muse_get<muse_fields::Gradient_m_Ptr>(gradient)));

	Il2CppObject* offset = muse_value_read(core_class("RectOffset"), NULL);
	muse_RectOffset_set_left(offset, 3); muse_RectOffset_set_right(offset, 4);
	CHECK(muse_RectOffset_get_horizontal(muse_value_clone(offset)) == 7 && muse_RectOffset_get_vertical(offset) == 0);
	const uint8_t data[16] = { 0, 0, 0, 1, 0xFF, 0xFF, 0xFF, 0xFE, 0, 0, 0, 3, 0, 0, 0, 4 };
	MuseReader r;
	memset((void*)&r, 0, sizeof(r));
	r.data = data; r.size = 16;
	Il2CppObject* read = muse_value_read(core_class("RectOffset"), &r);
	CHECK(r.at == 16 && !r.failed && muse_RectOffset_get_right(read) == -2 && muse_RectOffset_get_vertical(read) == 7);
	CHECK(muse_memory_used(MUSE_MEM_MISC) > before);
	CHECK(sizeof(int) == 4 && !muse_guard("nulo", [] { muse_RectOffset_get_left(NULL); }));
}

static void test_settings()
{
	const MuseSettings& s = muse_settings;
	// Los textos salen como huella: ajustes.py calcula lo mismo desde los datos y compara.
	#define TEXT(name, t) MUSE_LOG("AJUSTE %s %08x", name, (unsigned)muse_hash32(t, (uint32_t)strlen(t), false))
	TEXT("companyName", s.company); TEXT("productName", s.product); TEXT("bundleVersion", s.version); TEXT("m_Version", s.unity_version);
	MUSE_LOG("AJUSTE runInBackground %d", s.run_in_background);
	MUSE_LOG("AJUSTE calidad %d", s.quality);
	MUSE_LOG("AJUSTE vSyncCount %d", s.vsync);
	MUSE_LOG("AJUSTE antiAliasing %d", muse_QualitySettings_get_antiAliasing());
	MUSE_LOG("AJUSTE tiempos %.6f %.6f %.6f %.6f", muse_clock.fixed_delta, muse_clock.maximum_delta, muse_clock.scale, muse_clock.maximum_particle_delta);
	uint32_t tags = 0, layers = 0;
	for (int32_t i = 0; i < s.tag_count; i++) { tags = tags * 31 + muse_hash32(s.tags[i], (uint32_t)strlen(s.tags[i]), false); CHECK(muse_tag_find(s.tags[i]) == 20000 + i); }
	for (int i = 0; i < 32; i++) layers = layers * 31 + (s.layers[i] ? muse_hash32(s.layers[i], (uint32_t)strlen(s.layers[i]), false) : 0);
	MUSE_LOG("AJUSTE etiquetas %d %08x", s.tag_count, (unsigned)tags);
	MUSE_LOG("AJUSTE capas %08x", (unsigned)layers);
	for (int32_t i = 0; i < s.sorting_layer_count; i++) MUSE_LOG("AJUSTE dibujo%d %u %d", i, (unsigned)s.sorting_layers[i].id, muse_sorting_layer_value(s.sorting_layers[i].id));
	CHECK(muse_tag_find("MainCamera") == 5 && muse_tag_find("Untagged") == 0 && muse_tag_find("no existe") == -1);
}

static void test_time()
{
	MuseClock& c = muse_clock;
	uint32_t fixed = 0;
	// Reloj fijo: los pasos y las sumas tienen que salir exactos.
	const float scales[3] = { 1, 2, 0 };
	c.capture_rate = 50;
	CHECK(muse_player_frame() && c.frame == 1 && c.time == 0 && ticks[MUSE_TICK_FIXED] == 1);     // el primero está en el instante 0
	for (int k = 0; k < 3; k++)
	{
		muse_Time_set_timeScale(scales[k]);
		const double time = c.time, real = c.unscaled_time;
		const uint32_t before = ticks[MUSE_TICK_FIXED], frame = c.frame;
		for (int i = 0; i < 100; i++) CHECK(muse_player_frame());
		fixed = ticks[MUSE_TICK_FIXED] - before;
		const int expected = (int)(2 * scales[k] / c.fixed_delta + 0.5f);
		MUSE_LOG("tiempo a escala %.0f: juego=%.6f real=%.6f pasos fijos=%u esperados=%d", (double)scales[k], c.time - time, c.unscaled_time - real, fixed, expected);
		CHECK(fabs(c.time - time - 2 * scales[k]) < 1e-5 && fabs(c.unscaled_time - real - 2) < 1e-9 && c.frame == frame + 100);
		CHECK(abs((int)fixed - expected) <= 1 && near(muse_Time_get_deltaTime(), 0.02f * scales[k]) && near(muse_Time_get_unscaledDeltaTime(), 0.02f));
		CHECK(c.fixed_time <= c.time + 1e-9 && c.time - c.fixed_time < c.fixed_delta + 1e-6);
	}
	// Reloj de verdad.
	c.capture_rate = 0;
	for (int k = 0; k < 3; k++)
	{
		muse_Time_set_timeScale(scales[k]);
		CHECK(muse_player_frame());
		const double time = c.time, real = c.unscaled_time;
		const int64_t from = muse_time_us();
		for (int i = 0; i < 20; i++) { xsdk_thread_sleep(3); CHECK(muse_player_frame()); }
		const double passed = (muse_time_us() - from) * 1e-6;
		MUSE_LOG("reloj real a escala %.0f: juego=%.4f real=%.4f medido=%.4f", (double)scales[k], c.time - time, c.unscaled_time - real, passed);
		CHECK(fabs(c.unscaled_time - real - passed) < 0.02 && c.time - time <= (c.unscaled_time - real) * scales[k] + 1e-6);
		if (scales[k] == 0) CHECK(c.time == time); else CHECK(c.time > time);
	}
	muse_Time_set_timeScale(-1); CHECK(c.scale == 0);
	muse_Time_set_timeScale(1);
	// Un parón largo se recorta a Maximum Allowed Timestep.
	const double time = c.time;
	xsdk_thread_sleep(300);
	CHECK(muse_player_frame() && fabs(c.time - time - c.maximum_delta) < 1e-6 && c.unscaled_delta >= 0.29f);
}

static void test_frames()
{
	const uint32_t first = traced, frame = muse_clock.frame;
	const int64_t from = muse_time_us();
	muse_clock.capture_rate = 60;
	for (int i = 0; i < 600; i++) CHECK(muse_player_frame());
	muse_clock.capture_rate = 0;
	uint32_t at = first, repeats = 0;
	bool ok = traced < TRACE;
	for (int i = 0; i < 600 && ok; i++)
	{
		for (int p = 0; p < MUSE_PHASE_COUNT && ok; p++)
		{
			if (p == MUSE_PHASE_FIXED_UPDATE)
			{
				while (trace[at] == MUSE_PHASE_FIXED_UPDATE) { repeats++; for (int q = 0; q < 4; q++) ok &= trace[at++] == MUSE_PHASE_FIXED_UPDATE + q; }
				p = MUSE_PHASE_FIXED_COROUTINES;
				continue;
			}
			ok &= trace[at++] == p;
		}
	}
	CHECK(ok && at == traced && !order_bad && muse_clock.frame == frame + 600);
	MUSE_LOG("fotogramas: 600 en %u ms; fases apuntadas=%u; pasos fijos=%u; orden %s", (unsigned)((muse_time_us() - from) / 1000), traced - first, repeats, ok && !order_bad ? "correcto" : "malo");
}

static void test_prefs()
{
	Il2CppString* round = muse_string_new("vuelta");
	const int32_t n = muse_PlayerPrefs_GetInt(round, 0);
	char text[64];
	Il2CppString *words = muse_string_new("texto"), *number = muse_string_new("numero");
	if (n > 0)
	{
		muse_string_utf8(muse_PlayerPrefs_GetString(words, NULL), text, sizeof(text));
		CHECK(!strcmp(text, "a\xC3\xB1o = \"\xE4\xB8\xAD\"\n") && muse_PlayerPrefs_GetFloat(number, 0) == 0.1f && !muse_PlayerPrefs_HasKey(muse_string_new("borrada")));
		CHECK(muse_PlayerPrefs_GetInt(number, 77) == 77);
	}
	MUSE_LOG("preferencias: vuelta anterior=%d", (int)n);
	muse_PlayerPrefs_TrySetInt(round, n + 1);
	muse_PlayerPrefs_TrySetSetString(words, muse_string_new("a\xC3\xB1o = \"\xE4\xB8\xAD\"\n"));
	muse_PlayerPrefs_TrySetFloat(number, 0.1f);
	muse_PlayerPrefs_TrySetInt(muse_string_new("borrada"), 5);
	muse_PlayerPrefs_Save();
	muse_PlayerPrefs_DeleteKey(muse_string_new("borrada"));
	CHECK(muse_PlayerPrefs_GetInt(round, 0) == n + 1 && muse_PlayerPrefs_GetInt(muse_string_new("borrada"), 9) == 9);
	// Muchas seguidas: solo la última tiene que quedar.
	for (int i = 0; i < 50; i++) { muse_PlayerPrefs_TrySetInt(muse_string_new("rafaga"), i); muse_PlayerPrefs_Save(); }
	char big[3000];
	memset(big, 'x', sizeof(big)); big[sizeof(big) - 1] = 0;
	muse_PlayerPrefs_TrySetSetString(muse_string_new("largo"), muse_string_new(big));
	CHECK(il2cpp_string_length(muse_PlayerPrefs_GetString(muse_string_new("largo"), NULL)) == 2999);
}

static void test_input()
{
	Il2CppArray* names = muse_Input_GetJoystickNames();
	MUSE_LOG("entrada: mandos=%u foco=%d", (unsigned)il2cpp_array_length(names), muse_Application_get_isFocused());
	CHECK(!muse_guard("eje", [] { muse_Input_GetAxis(muse_string_new("no existe")); }));
	CHECK(!muse_Input_GetKeyInt(-5) && !muse_Input_GetKeyInt(100000));
	Il2CppObject* list = NULL;
	CHECK(!muse_guard("lista", [&] { muse_NoAllocHelpers_ExtractArrayFromList(list); }));
	void* p = muse_UnsafeUtility_Malloc(100, 128, 4);
	CHECK(((uintptr_t)p & 127) == 0);
	muse_UnsafeUtility_MemSet(p, 7, 100);
	CHECK(muse_UnsafeUtility_MemCmp(p, (uint8_t*)p + 50, 50) == 0);
	muse_UnsafeUtility_Free(p, 4);
}

static void* off_main(void* out)
{
	// Un hilo registrado, como los del juego: la llamada tiene que lanzar y no tocar nada.
	Il2CppThread* t = il2cpp_thread_attach(il2cpp_domain_get());
	*(bool*)out = !muse_guard("fuera del principal", [] { muse_PlayerPrefs_DeleteAll(); });
	il2cpp_thread_detach(t);
	return NULL;
}

// La partida de verdad no se toca.
static const bool test_package = (muse_save_package = "muse360_prueba", true);

int main()
{
	MuseStart start = { NULL, "vacia", 0, false, NULL, false };
	if (!muse_player_start(&start)) { MUSE_LOG("PRUEBA jugador FALLO"); return 2; }
	test_math();
	test_values();
	CHECK(settings_read());
	test_settings();
	CHECK(muse_module_input.settings());
	test_time();
	test_frames();
	test_input();
	test_prefs();
	bool thrown = false;
	pthread_t t;
	pthread_create(&t, NULL, off_main, &thrown);
	pthread_join(t, NULL);
	CHECK(thrown && muse_prefs_has("vuelta"));
	CHECK(starts > 0 && resumes[0] == ticks[MUSE_TICK_FIXED] && resumes[1] == ticks[MUSE_TICK_UPDATE] && resumes[2] == rendered);
	muse_Application_Quit(4);
	CHECK(!muse_player_frame());
	CHECK(muse_player_stop() == 4 && broadcasts >= 2);
	MUSE_LOG("PRUEBA jugador %s", bad ? "FALLO" : "correcto");
	return bad != 0;
}
