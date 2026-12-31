// Escenas: alta, carga, activación, descarga y sus llamadas.
#include "private.h"
#include "muse_game.h"
#include "muse_async.h"
#include "engine_render.h"

using namespace own;

namespace
{
struct Scene : MuseSceneInfo
{
	MuseArray<MuseId> settings;        // objetos de ajustes que salieron con ella
	MuseSeries* source;                // mientras se carga y, si viene de un bundle, para no leerla dos veces a la vez
	bool starting;                     // la que recoge lo creado antes de la primera escena
};
MuseArray<Scene*> scenes;
Scene* persistent;
int32_t last_handle, active;

Scene* scene_new(const char* path, int32_t build_index)
{
	Scene* s = (Scene*)muse_alloc(sizeof(Scene), MUSE_MEM_OBJECT);
	s->handle = ++last_handle;
	s->state = MUSE_SCENE_LOADED;
	s->build_index = build_index;
	const char *slash = strrchr(path, '/'), *name = slash ? slash + 1 : path, *dot = strrchr(name, '.');
	s->path = muse_strdup(path, MUSE_MEM_OBJECT);
	s->name = muse_strdup(name, MUSE_MEM_OBJECT);
	if (dot != NULL && strcmp(dot, ".unity") == 0) s->name[dot - name] = 0;
	return s;
}

void scene_free(Scene* s)
{
	for (uint32_t i = 0; i < scenes.count; i++) if (scenes[i] == s) { scenes.remove(i); break; }
	s->roots.clear(); s->settings.clear();
	muse_free(s->path); muse_free(s->name); muse_free(s);
}

MuseScene value(int32_t handle) { MuseScene s = { handle }; return s; }

void tell_active(int32_t before, int32_t handle)
{
	muse_guard("SceneManager.activeSceneChanged", [&] { muse_call_SceneManager_Internal_ActiveSceneChanged(value(before), value(handle)); });
}

void change_active(int32_t handle)
{
	const int32_t before = active;
	if (before == handle) return;
	active = handle;
	tell_active(before, handle);
}

void move_root(MuseTransform* t, Scene* to)
{
	orphan(t);
	set_scene(t, to->handle);
	adopt(NULL, t);
}

// Lo creado antes de que hubiera escena pasa a la primera que llegue.
void take_starting(Scene* to)
{
	Scene* from = NULL;
	for (uint32_t i = 0; i < scenes.count; i++) if (scenes[i]->starting) from = scenes[i];
	if (from == NULL || from == to) return;
	while (from->roots.count != 0) { const uint32_t n = from->roots.count; move_root(from->roots[0], to); if (from->roots.count == n) break; }
	if (active == from->handle) active = 0;
	scene_free(from);
}

// Destruye lo de una escena y avisa. El hueco de Scene se va antes del aviso: quien pregunte ya no la ve cargada.
void scene_close(int32_t handle)
{
	Scene* s = (Scene*)muse_scene_get(handle);
	if (s == NULL || s == persistent) return;
	s->state = MUSE_SCENE_UNLOADING;
	List<MuseId> set;
	// Un OnDestroy puede crear objetos en la escena que se va: se repite hasta que no quede ninguno.
	for (int pass = 0; pass < 4 && s->roots.count != 0; pass++)
	{
		set.count = 0;
		for (uint32_t i = 0; i < s->roots.count; i++) set.add(s->roots[i]->game_object->id);
		muse_object_destroy_set(set.data, set.count);
	}
	muse_object_destroy_set(s->settings.data, s->settings.count);
	scene_free(s);
	if (active == handle) active = 0;
	muse_guard("SceneManager.sceneUnloaded", [&] { muse_call_SceneManager_Internal_SceneUnloaded(value(handle)); });
	MUSE_GAME_DO(unloaded);
}
}

// ---- Consultas
MuseSceneInfo* muse_scene_get(int32_t handle)
{
	if (handle == 0) return NULL;
	for (uint32_t i = 0; i < scenes.count; i++) if (scenes[i]->handle == handle) return scenes[i];
	return persistent != NULL && persistent->handle == handle ? persistent : NULL;
}

uint32_t muse_scene_loads;
uint32_t muse_scene_count() { return scenes.count; }
MuseSceneInfo* muse_scene_at(uint32_t index) { return index < scenes.count ? scenes[index] : NULL; }

MuseSceneInfo* muse_scene_active()
{
	if (MuseSceneInfo* s = muse_scene_get(active)) return s;
	for (uint32_t i = 0; i < scenes.count; i++) if (scenes[i]->state == MUSE_SCENE_LOADED) { active = scenes[i]->handle; return scenes[i]; }
	Scene* s = scene_new("", -1);
	s->starting = true;
	scenes.push(s, MUSE_MEM_OBJECT);
	active = s->handle;
	return s;
}

bool muse_scene_set_active(int32_t handle)
{
	const MuseSceneInfo* s = muse_scene_get(handle);
	if (s == NULL || s == persistent || s->state != MUSE_SCENE_LOADED) return false;
	change_active(handle);
	return true;
}

int32_t muse_scene_new(const char* path, int32_t build_index)
{
	Scene* s = scene_new(path, build_index);
	scenes.push(s, MUSE_MEM_OBJECT);
	take_starting(s);
	return s->handle;
}

int32_t muse_scene_persistent()
{
	if (persistent == NULL) persistent = scene_new("DontDestroyOnLoad", -1);
	return persistent->handle;
}

void muse_scene_move(MuseGameObject* root, int32_t handle)
{
	Scene* to = (Scene*)muse_scene_get(handle);
	if (!alive(root) || to == NULL || root->scene == 0 || root->scene == handle) return;
	if (root->transform->parent != NULL) { muse_warn_once("solo se cambia de escena un objeto raiz", NULL); return; }
	move_root(root->transform, to);
}

// ---- Carga
namespace
{
struct Loading { MuseBatch* batch; MusePack* pack; int32_t handle, mode; };

MuseBatch* batch_of(MuseSeries* series)
{
	List<MuseId> ids;
	muse_series_objects(series, &ids);
	return muse_batch_new(ids.data, ids.count);
}

void load_free(MuseOperation* op)
{
	Loading* l = (Loading*)op->context;
	op->context = NULL;
	if (l == NULL) return;
	muse_batch_free(l->batch);
	// Al cerrar el archivo se olvidan sus identificadores: volver a cargar la escena da otros nuevos.
	muse_pack_close(l->pack);
	muse_free(l);
}

void load_read(MuseOperation* op)
{
	if (!muse_batch_read(((Loading*)op->context)->batch)) op->failed = true;
	op->work_progress = 1;
}

bool load_integrate(MuseOperation* op, int64_t until)
{
	Loading* l = (Loading*)op->context;
	Scene* s = (Scene*)muse_scene_get(l->handle);
	if (l->batch == NULL)
	{
		// La misma escena de un bundle sigue abierta: sus identificadores no pueden estar vivos dos veces, así que sale antes.
		for (uint32_t i = scenes.count; i-- > 0;) if (i < scenes.count && scenes[i] != s && scenes[i]->source == s->source) scene_close(scenes[i]->handle);
		l->batch = batch_of(s->source);
	}
	if (!muse_batch_integrate(l->batch, op->work ? until : INT64_MAX)) return false;
	uint32_t count;
	const MuseId* objects = muse_batch_objects(l->batch, &count);
	if (l->pack != NULL) s->source = NULL;
	muse_scene_activate(l->handle, objects, count, l->mode);
	load_free(op);
	return true;
}
}

MuseOperation* muse_scene_load(const char* name_or_path, int32_t build_index, int mode, bool next_frame)
{
	if (name_or_path != NULL && *name_or_path) build_index = muse_build_scene_index(name_or_path);
	const char* path = build_index >= 0 ? muse_build_scene_path(build_index) : name_or_path;
	MuseSeries* series = NULL;
	MusePack* pack = NULL;
	if (path != NULL && build_index >= 0)
	{
		char file[24] = "level";
		char* to = file + 5;
		char digits[12];
		int n = 0;
		for (int32_t v = build_index; n == 0 || v != 0; v /= 10) digits[n++] = (char)('0' + v % 10);
		while (n > 0) *to++ = digits[--n];
		*to = 0;
		pack = muse_pack_open(muse_file_hash_of_path(file));
		if (pack != NULL && pack->series_count != 0) series = &pack->series[0];
	}
	else if (path != NULL) muse_bundle_find_scene(path, &series);
	if (series == NULL) { muse_pack_close(pack); muse_warn_once("escena que no esta en la compilacion ni en un bundle abierto", NULL); return NULL; }

	bool open_already = false;
	for (uint32_t i = 0; i < scenes.count; i++) open_already |= scenes[i]->source == series;
	if (open_already && mode != 0) { muse_pack_close(pack); muse_warn_once("escena de bundle cargada dos veces a la vez", NULL); return NULL; }
	Scene* s = scene_new(path, build_index);
	s->state = MUSE_SCENE_LOADING;
	s->source = series;
	scenes.push(s, MUSE_MEM_OBJECT);
	Loading* l = (Loading*)muse_alloc(sizeof(Loading), MUSE_MEM_MISC);
	l->pack = pack; l->handle = s->handle; l->mode = mode;
	if (!open_already) l->batch = batch_of(series);
	MuseOperation* op = muse_operation_new(MUSE_OP_SCENE_LOAD, "AsyncOperation");
	op->context = l;
	op->work = next_frame || open_already ? NULL : load_read;      // sin trabajo aparte se lee al integrar, en el fotograma siguiente
	op->integrate = load_integrate;
	op->cancel = load_free;
	muse_operation_start(op);
	return op;
}

void muse_scene_activate(int32_t handle, const MuseId* objects, uint32_t count, int mode)
{
	Scene* s = (Scene*)muse_scene_get(handle);
	if (s == NULL) return;
	muse_hierarchy_link(objects, count);
	List<MuseId> own_objects;
	for (uint32_t i = 0; i < count; i++)
	{
		MuseObject* o = muse_object_find(objects[i]);
		if (o == NULL) continue;
		if (o->type->class_id == MUSE_CLASS_GameObject)
		{
			// Un prefab que vino por referencia trae la marca de asset; lo de la escena, no. Si su padre salió antes en la lista, ya
			// tiene puesta esta escena, y le falta igualmente despertar.
			MuseGameObject* go = (MuseGameObject*)o;
			if ((o->flags & MUSE_OBJECT_PERSISTENT) || go->transform == NULL || (go->scene != 0 && go->scene != handle)) continue;
			own_objects.add(o->id);
			if (go->transform->parent != NULL) continue;
			set_scene(go->transform, handle);
			adopt(NULL, go->transform);
		}
		else if (o->type->flags & MUSE_TYPE_SETTINGS)
		{
			s->settings.push(o->id, MUSE_MEM_OBJECT);
			if (o->type->class_id == MUSE_CLASS_RenderSettings) s->render_settings = o->id;
			if (o->type->class_id == MUSE_CLASS_LightmapSettings) s->lightmap_settings = o->id;
		}
	}
	take_starting(s);
	if (mode == 0)
	{
		List<int32_t> others;
		for (uint32_t i = 0; i < scenes.count; i++) if (scenes[i] != s && scenes[i]->state == MUSE_SCENE_LOADED) others.add(scenes[i]->handle);
		for (uint32_t i = 0; i < others.count; i++) scene_close(others[i]);
		take_starting(s);              // lo creado en sceneUnloaded, cuando no quedaba ninguna
	}
	s->state = MUSE_SCENE_LOADED;
	const int32_t before = active;
	if (mode == 0 || muse_scene_get(active) == NULL) active = handle;
	if (mode == 0) { muse_object_unload_unused(); render_memory_reclaim(); }

	// Los nativos despiertan todos, también los de objetos inactivos.
	for (uint32_t i = 0; i < own_objects.count; i++)
	{
		const MuseGameObject* go = find_game_object(own_objects[i]);
		for (uint32_t c = 0; go != NULL && c < go->components.count; c++)
		{
			MuseComponent* component = go->components[c];
			void (*f)(MuseObject*, int) = is_script(component) ? NULL : functions(component)->awake;
			if (f != NULL) f(component, MUSE_AWAKE_LOAD);
		}
	}
	List<MuseId> branch;
	for (uint32_t i = 0; i < own_objects.count; i++)
	{
		MuseGameObject* go = find_game_object(own_objects[i]);
		if (alive(go) && go->transform->parent == NULL && go->active_self && !go->active_in_hierarchy) collect(go, true, &branch);
	}
	for (uint32_t i = 0; i < branch.count; i++) find_game_object(branch[i])->active_in_hierarchy = true;
	muse_awake_batch(branch.data, branch.count);
	// Los dos avisos van después de los Awake: quien se apunta a ellos en el suyo los recibe. Si un guion ya cambió de escena, su aviso salió entonces.
	if (before != handle && active == handle) tell_active(before, handle);
	muse_scene_loads++;
	muse_guard("SceneManager.sceneLoaded", [&] { muse_call_SceneManager_Internal_SceneLoaded(value(handle), mode); });
}

MuseOperation* muse_scene_unload(int32_t handle, int)
{
	const MuseSceneInfo* s = muse_scene_get(handle);
	uint32_t loaded = 0;
	for (uint32_t i = 0; i < scenes.count; i++) loaded += scenes[i]->state == MUSE_SCENE_LOADED;
	if (s == NULL || s == persistent || s->state != MUSE_SCENE_LOADED || loaded < 2) { muse_warn_once("escena que no se puede descargar", NULL); return NULL; }
	MuseOperation* op = muse_operation_new(MUSE_OP_SCENE_UNLOAD, "AsyncOperation");
	op->context = (void*)(intptr_t)handle;
	op->integrate = [](MuseOperation* o, int64_t) -> bool
	{
		const int32_t h = (int32_t)(intptr_t)o->context;
		o->context = NULL;
		const bool was_active = active == h;
		if (was_active) for (uint32_t i = 0; i < scenes.count; i++) if (scenes[i]->handle != h && scenes[i]->state == MUSE_SCENE_LOADED) { change_active(scenes[i]->handle); break; }
		scene_close(h);
		return true;
	};
	muse_operation_start(op);
	return op;
}

// ---- Llamadas
Il2CppObject* muse_SceneManagerAPIInternal_LoadSceneAsyncNameIndexInternal_Injected(Il2CppString* sceneName, int32_t sceneBuildIndex, MuseLoadSceneParameters* parameters, bool mustCompleteNextFrame)
{
	char* name = sceneName ? muse_string_dup(sceneName, MUSE_MEM_MISC) : NULL;
	MuseOperation* op = muse_scene_load(name, sceneBuildIndex, parameters->m_LoadSceneMode, mustCompleteNextFrame);
	muse_free(name);
	return muse_operation_managed(op);
}
Il2CppObject* muse_SceneManagerAPIInternal_UnloadSceneNameIndexInternal(Il2CppString* sceneName, int32_t sceneBuildIndex, bool, int32_t options, bool* outSuccess)
{
	char* name = sceneName ? muse_string_dup(sceneName, MUSE_MEM_MISC) : NULL;
	const MuseSceneInfo* s = NULL;
	for (uint32_t i = 0; s == NULL && i < scenes.count; i++) if (name && name[0] ? strcmp(scenes[i]->name, name) == 0 || strcmp(scenes[i]->path, name) == 0 : scenes[i]->build_index == sceneBuildIndex) s = scenes[i];
	muse_free(name);
	MuseOperation* op = s ? muse_scene_unload(s->handle, options) : NULL;
	*outSuccess = op != NULL;
	return op ? muse_operation_managed(op) : NULL;
}
Il2CppObject* muse_SceneManager_UnloadSceneAsyncInternal_Injected(MuseScene* scene, int32_t options)
{
	if (muse_scene_get(scene->m_Handle) == NULL) muse_throw_argument("cannot unload a scene that is not loaded");
	return muse_operation_managed(muse_scene_unload(scene->m_Handle, options));
}
void muse_SceneManager_GetActiveScene_Injected(MuseScene* ret) { ret->m_Handle = muse_scene_active()->handle; }
void muse_SceneManager_GetSceneAt_Injected(int32_t index, MuseScene* ret)
{
	const MuseSceneInfo* s = index < 0 ? NULL : muse_scene_at((uint32_t)index);
	if (s == NULL) muse_throw_argument("Scene index is out of range.");
	ret->m_Handle = s->handle;
}
int32_t muse_SceneManager_get_sceneCount() { return (int32_t)muse_scene_count(); }
void muse_SceneManager_GetSceneByName_Injected(Il2CppString* name, MuseScene* ret)
{
	char text[256];
	muse_string_utf8(name, text, sizeof(text));
	ret->m_Handle = 0;
	for (uint32_t i = 0; i < scenes.count; i++) if (strcmp(scenes[i]->name, text) == 0) { ret->m_Handle = scenes[i]->handle; return; }
}
bool muse_Scene_IsValidInternal(int32_t sceneHandle) { return muse_scene_get(sceneHandle) != NULL; }
Il2CppString* muse_Scene_GetPathInternal(int32_t sceneHandle)
{
	const MuseSceneInfo* s = muse_scene_get(sceneHandle);
	return muse_string_new(s ? s->path : "");
}
bool muse_Scene_GetIsLoadedInternal(int32_t sceneHandle) { const MuseSceneInfo* s = muse_scene_get(sceneHandle); return s != NULL && s->state == MUSE_SCENE_LOADED; }
Il2CppString* muse_Scene_GetNameInternal(int32_t sceneHandle)
{
	const MuseSceneInfo* s = muse_scene_get(sceneHandle);
	return muse_string_new(s ? s->name : "");
}

void muse_Object_DontDestroyOnLoad(Il2CppObject* target)
{
	MuseObject* o = muse_self<MuseObject>(target);
	MuseGameObject* go = is_component(o) ? ((MuseComponent*)o)->game_object : o->type->class_id == MUSE_CLASS_GameObject ? (MuseGameObject*)o : NULL;
	if (go != NULL) muse_scene_move(go, muse_scene_persistent());      // un asset ya sobrevive al cambio de escena
}

// ---- Módulo
namespace
{
// Ajustes de la malla de navegación de una escena: aquí no hay navegación y C# no los ve. Se leen para poder contarlos.
const MuseTypeInfo nav_mesh_settings_type = { MUSE_CLASS_NavMeshSettings, "NavMeshSettings", &object_type, sizeof(MuseObject), MUSE_TYPE_SETTINGS, NULL, NULL, 0xc13834b3efbbc44aull,
	NULL, [](MuseObject*, MuseReader* r) -> bool { return muse_read_bytes(r, r->size) != NULL; }, NULL, NULL, NULL, NULL, NULL };

bool init()
{
	muse_type_register(&game_object_type);
	muse_type_register(&transform_type);
	muse_type_register(&rect_type);
	muse_type_register(&nav_mesh_settings_type);
	return true;
}
void report()
{
	for (uint32_t i = 0; i < scenes.count; i++) MUSE_LOG("escena %d: estado=%d indice=%d raices=%u", (int)scenes[i]->handle, (int)scenes[i]->state, (int)scenes[i]->build_index, scenes[i]->roots.count);
	if (persistent != NULL) MUSE_LOG("escena persistente: raices=%u", persistent->roots.count);
}
}
const MuseModule muse_module_scene = { "scene", init, NULL, NULL, report, NULL };
