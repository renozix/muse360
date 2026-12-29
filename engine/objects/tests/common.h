// Lo que comparten las pruebas del paquete: arranque sin bucle, comprobaciones y acceso a C# por nombre.
#pragma once
#include "objects/private.h"
#include "muse_value.h"
#include <math.h>

using namespace own;

static unsigned checks, failures;
static inline bool check(bool ok, const char* what)
{
	checks++;
	if (!ok) { failures++; MUSE_LOG("FALLO: %s", what); }
	return ok;
}
#define CHECK(x) check((x), #x)
static inline bool near_to(float a, float b, float e = 1e-3f) { return fabsf(a - b) <= e; }

static inline bool begin()
{
	il2cpp_set_data_dir("Data");
	il2cpp_set_config_dir("Data/etc");
	if (!il2cpp_init("muse360")) return false;
	muse_icalls_register(true);
	static const MuseModule* const modules[] = {
#define X(name) &muse_module_##name,
		MUSE_MODULES(X)
#undef X
	};
	for (unsigned i = 0; i < sizeof(modules) / sizeof(modules[0]); i++) if (modules[i] != NULL && modules[i]->init != NULL && !modules[i]->init()) return false;
	muse_clock.frame = 1;
	muse_clock.time = 1;
	return true;
}

static inline int finish(const char* name)
{
	if (muse_module_object.report) muse_module_object.report();
	muse_warn_report();
	MUSE_LOG("comprobaciones=%u fallos=%u", checks, failures);
	MUSE_LOG("PRUEBA %s %s", name, failures == 0 ? "correcto" : "FALLO");
	return failures != 0;
}

static inline Il2CppClass* find_class(const char* image, const char* space, const char* name)
{
	const Il2CppAssembly* a = il2cpp_domain_assembly_open(il2cpp_domain_get(), image);
	Il2CppClass* k = a ? il2cpp_class_from_name(il2cpp_assembly_get_image(a), space, name) : NULL;
	if (k == NULL) muse_fatal("prueba: falta la clase %s", name);
	return k;
}
static inline Il2CppClass* ui(const char* name) { return find_class("UnityEngine.UI", "UnityEngine.UI", name); }
static inline Il2CppClass* core(const char* name) { return find_class("UnityEngine.CoreModule", "UnityEngine", name); }

static inline Il2CppObject* call(Il2CppClass* k, Il2CppObject* self, const char* name, void* first = NULL, void* second = NULL, int count = -1)
{
	void* args[2] = { first, second };
	if (count < 0) count = second ? 2 : first ? 1 : 0;
	const MethodInfo* m = NULL;
	for (Il2CppClass* c = k; c != NULL && m == NULL; c = il2cpp_class_get_parent(c)) m = il2cpp_class_get_method_from_name(c, name, count);
	if (m == NULL) muse_fatal("prueba: falta el metodo %s", name);
	Il2CppException* e = NULL;
	Il2CppObject* r = il2cpp_runtime_invoke(m, self, args, &e);
	if (e != NULL) { failures++; muse_report_exception(name, e); }
	return r;
}
static inline Il2CppObject* call(Il2CppObject* self, const char* name, void* first = NULL) { return call(il2cpp_object_get_class(self), self, name, first); }
static inline FieldInfo* field(Il2CppClass* k, const char* name)
{
	for (; k != NULL; k = il2cpp_class_get_parent(k)) if (FieldInfo* f = il2cpp_class_get_field_from_name(k, name)) return f;
	muse_fatal("prueba: falta el campo %s", name);
}

// Una sola vuelta de fotograma, sin las fases de otros.
static inline void frame(float seconds)
{
	muse_clock.frame++;
	muse_clock.time += seconds;
	muse_clock.delta = seconds;
	muse_defer_run();
	muse_object_destroy_pending(muse_clock.time);
	muse_tick(MUSE_TICK_FIXED);
	muse_coroutine_resume(MUSE_RESUME_FIXED);
	muse_tick(MUSE_TICK_UPDATE);
	muse_invoke_run(muse_clock.time);
	muse_coroutine_resume(MUSE_RESUME_UPDATE);
	muse_tick(MUSE_TICK_LATE);
	muse_object_destroy_pending(muse_clock.time);
	muse_rect_flush();
	muse_coroutine_resume(MUSE_RESUME_END_OF_FRAME);
}
