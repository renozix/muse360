// Arranque del juego en su segunda escena (docs/ENGINE.md, "Arranque"): una pantalla de carga con el color de fondo que
// el juego tiene en sus ajustes y la escena por Addressables, como la pide la 0.
#include "player.h"
#include "../render/render.h"
#include "engine_render.h"
#include <stdio.h>

namespace
{
enum { SINGLE = 0, PRIORITY = 100, FAILED = 2 };         // las opciones con que el juego pide esta escena; estado de AsyncOperationHandle

void note_memory(const char* when)
{
	char line[420], memory[320];
	snprintf(line, sizeof(line), "memoria, %s: %s", when, muse_memory_line(memory, sizeof(memory)));
	muse_fault_note(line);
}

Il2CppClass* find(const char* image, const char* space, const char* name)
{
	const Il2CppAssembly* a = il2cpp_domain_assembly_open(il2cpp_domain_get(), image);
	Il2CppClass* k = a != NULL ? il2cpp_class_from_name(il2cpp_assembly_get_image(a), space, name) : NULL;
	if (k == NULL) MUSE_LOG("error: falta la clase %s", name);
	return k;
}

Il2CppObject* invoke(const MethodInfo* m, void* self, void** args)
{
	Il2CppException* thrown = NULL;
	Il2CppObject* r = m != NULL ? il2cpp_runtime_invoke(m, self, args, &thrown) : NULL;
	if (thrown != NULL) { muse_report_exception(il2cpp_method_get_name(m), thrown); return NULL; }
	return r;
}

bool loading_screen()
{
	const int32_t scene = muse_scene_new("carga", -1);
	Il2CppClass* klass = find("UnityEngine.CoreModule", "UnityEngine", "Camera");
	if (scene == 0 || klass == NULL) return false;
	muse_scene_set_active(scene);
	CameraData* camera = (CameraData*)muse_component_add(muse_game_object_new("carga", scene), klass);
	if (camera == NULL) return false;
	RCameraState& s = camera->state;
	s.orthographic = 1; s.clear_flags = RCLEAR_COLOR; s.culling_mask = 0;
	memcpy(s.background, muse_settings.splash_color, sizeof(s.background));
	return true;
}

// Addressables.LoadSceneAsync(object key, LoadSceneMode, bool activateOnLoad, int priority)
Il2CppObject* request(const char* key)
{
	Il2CppClass* addressables = find("Unity.Addressables", "UnityEngine.AddressableAssets", "Addressables");
	void* at = NULL;
	const MethodInfo* load = NULL;
	while (const MethodInfo* m = addressables != NULL ? il2cpp_class_get_methods(addressables, &at) : NULL)
		if (!strcmp(il2cpp_method_get_name(m), "LoadSceneAsync") && il2cpp_method_get_param_count(m) == 4 &&
			il2cpp_class_from_type(il2cpp_method_get_param(m, 0)) == il2cpp_defaults.object_class) load = m;
	int32_t mode = SINGLE, priority = PRIORITY;
	bool activate = true;
	void* args[] = { muse_string_new(key), &mode, &activate, &priority };
	return invoke(load, NULL, args);
}

template<class T> T ask(Il2CppObject* handle, const char* name, T none)
{
	Il2CppObject* r = invoke(il2cpp_class_get_method_from_name(il2cpp_object_get_class(handle), name, 0), il2cpp_object_unbox(handle), NULL);
	return r != NULL ? *(T*)il2cpp_object_unbox(r) : none;
}
}

bool start_game_scene(const char* key, bool ask_save)
{
	if (!loading_screen()) return false;
	muse_run_initializers(0);
	muse_step(4, "pantalla de carga");
	muse_settings.loading_priority = 1;                  // BelowNormal: lo único que la escena 0 deja puesto
	note_memory("motor abierto");
	// El perfil y el lugar se piden en la bienvenida, al pulsar Start (MuseGame::ask).
	if (&muse_game == NULL || muse_game.ask == NULL) ask_save = false;
	MUSE_GAME_DO(ask, ask_save);
	prefs_hold(ask_save);
	muse_step(5, "listo para pedir la escena");
	const int32_t loading = muse_scene_active()->handle;
	const int64_t begin = muse_time_us();
	Il2CppObject* handle = request(key);
	if (handle == NULL) { MUSE_LOG("error: no se pudo pedir la escena del juego"); return false; }
	const uint32_t root = muse_root_new(handle);
	muse_step(6, "escena del juego pedida");
	muse_fault_note("escena pedida");
	note_memory("escena pedida");
	bool ok = true;
	while (ok && muse_scene_active() != NULL && muse_scene_active()->handle == loading)
	{
		ok = muse_player_frame();
		if (ok && ask<bool>(muse_root_get(root), "IsValid", false) && ask<int32_t>(muse_root_get(root), "get_Status", 0) == FAILED)
		{
			MUSE_LOG("error: la escena del juego no se pudo cargar");
			ok = false;
		}
	}
	muse_root_free(root);
	if (ok) MUSE_LOG("escena del juego activa a los %d ms, fotograma %u", (int)((muse_time_us() - begin) / 1000), muse_clock.frame);
	if (ok) { muse_step(7, "escena del juego activa"); muse_fault_note("escena activa"); note_memory("escena activa"); }
	return ok;
}
