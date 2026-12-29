// Arranque, comprobaciones y llamadas a C# por nombre, para las pruebas de dibujo.
#pragma once
#include "render/render.h"
#include <math.h>
#include <string>

static bool (*const modules[])() = { muse_module_object.init, muse_module_script.init, muse_module_scene.init, muse_module_file.init, muse_module_serial.init, muse_module_bundle.init, muse_module_render.init, muse_module_texture.init, muse_module_sprite.init };
static uint32_t checks, failures;
#define CHECK(what, ok) do { checks++; if (!(ok)) { failures++; MUSE_LOG("  falla: %s (linea %d)", what, __LINE__); } } while (0)
#define NEAR(what, a, b) do { const float va = (a), vb = (b); checks++; if (!(fabsf(va - vb) < 0.002f)) { failures++; MUSE_LOG("  falla: %s da %f y toca %f (linea %d)", what, va, vb, __LINE__); } } while (0)

// Llama a un método de C# por nombre y tipos de parámetros. Los valores van por puntero.
static const MethodInfo* method(Il2CppClass* k, const char* name, const char* types)
{
	for (; k; k = il2cpp_class_get_parent(k))
	{
		void* it = NULL;
		while (const MethodInfo* m = il2cpp_class_get_methods(k, &it))
		{
			if (strcmp(il2cpp_method_get_name(m), name) != 0) continue;
			std::string s;
			for (uint32_t i = 0; i < il2cpp_method_get_param_count(m); i++)
			{
				char* t = il2cpp_type_get_name(il2cpp_method_get_param(m, i));
				const char* last = strrchr(t, '.');
				s += (i ? "," : "") + std::string(last ? last + 1 : t);
				il2cpp_free(t);
			}
			if (s == types) return m;
		}
	}
	return NULL;
}
static Il2CppObject* invoke_on(Il2CppClass* k, Il2CppObject* self, const char* name, const char* types, void** args)
{
	const MethodInfo* m = method(k, name, types);
	if (m == NULL)
	{
		MUSE_LOG("  falta el metodo %s(%s)", name, types); failures++;
		for (Il2CppClass* c = k; c; c = il2cpp_class_get_parent(c)) { void* it = NULL; while (const MethodInfo* x = il2cpp_class_get_methods(c, &it)) if (strstr(il2cpp_method_get_name(x), name)) { std::string s; for (uint32_t i = 0; i < il2cpp_method_get_param_count(x); i++) { char* t = il2cpp_type_get_name(il2cpp_method_get_param(x, i)); s += t; s += ' '; il2cpp_free(t); } MUSE_LOG("    hay %s(%s)", il2cpp_method_get_name(x), s.c_str()); } }
		return NULL;
	}
	Il2CppException* e = NULL;
	Il2CppObject* r = il2cpp_runtime_invoke(m, self, args, &e);
	if (e) { MUSE_LOG("  excepcion en %s(%s): %s", name, types, il2cpp_class_get_name(il2cpp_object_get_class((Il2CppObject*)e))); failures++; }
	return r;
}
static Il2CppObject* call(Il2CppObject* self, const char* name, const char* types = "", void* a = NULL, void* b = NULL, void* c = NULL, void* d = NULL) { void* args[] = { a, b, c, d }; return invoke_on(il2cpp_object_get_class(self), self, name, types, args); }
static inline Il2CppObject* call_static(const char* klass, const char* name, const char* types = "", void* a = NULL, void* b = NULL, void* c = NULL, void* d = NULL, void* e = NULL, void* f = NULL) { void* args[] = { a, b, c, d, e, f }; return invoke_on(core_class("UnityEngine", klass), NULL, name, types, args); }
static Il2CppObject* make(const char* space, const char* klass, const char* types = "", void* a = NULL, void* b = NULL, void* c = NULL, void* d = NULL) { Il2CppClass* k = core_class(space, klass); Il2CppObject* o = il2cpp_object_new(k); void* args[] = { a, b, c, d }; invoke_on(k, o, ".ctor", types, args); return o; }
template<class T> static T value(Il2CppObject* boxed) { return boxed ? *(T*)il2cpp_object_unbox(boxed) : T(); }
static Il2CppString* text(const char* s) { return il2cpp_string_new(s); }
template<class T> static Il2CppArray* array(const char* klass, const T* from, uint32_t n) { return new_array<T>(strcmp(klass, "Int32") == 0 || strcmp(klass, "Byte") == 0 ? il2cpp_class_from_name(il2cpp_get_corlib(), "System", klass) : core_class("UnityEngine", klass), n, from); }
// La clase gestionada de SpriteMask no quedó en la compilación, así que AddComponent no la crea: los datos sí traen una.
static inline MuseComponent* attach(MuseGameObject* g, int32_t class_id)
{
	MuseComponent* c = (MuseComponent*)muse_object_new(muse_type_by_id(class_id), 0);
	c->game_object = g;
	g->components.push(c, MUSE_MEM_OBJECT);
	muse_object_publish(c);
	muse_renderer_activate((MuseRenderer*)c, true);
	return c;
}
// Arranca el runtime y los módulos que hagan falta; false si algo no está.
static bool start_engine()
{
	il2cpp_set_data_dir("Data");
	il2cpp_set_config_dir("Data/etc");
	if (!il2cpp_init("muse360")) return false;
	muse_icalls_register(true);
	for (bool (*init)() : modules) if (init && !init()) return false;
	return true;
}
