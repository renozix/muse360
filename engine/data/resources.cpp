// Archivos del programa: ajustes, Resources, escenas de la compilación y TextAsset.
#include "data.h"
#include "muse_player.h"
#include "muse_icalls.gen.h"
#include <strings.h>

namespace
{
MusePack* managers;
uint8_t* schemas;
struct Setting { int32_t class_id; uint8_t* data; uint32_t size; uint64_t schema; };
MuseArray<Setting> settings;
MuseArray<char*> scenes;
struct Ids : MuseArray<MuseId> { Ids() { data = NULL; count = capacity = 0; } ~Ids() { clear(); } };
struct Text
{
	char* data;
	explicit Text(Il2CppString* s) : data(muse_string_dup(s, MUSE_MEM_MISC)) { }
	~Text() { muse_free(data); }
};

const Setting* setting(int32_t class_id)
{
	for (uint32_t i = 0; i < settings.count; i++) if (settings[i].class_id == class_id) return &settings[i];
	if (managers == NULL) return NULL;
	MuseSeries* s = &managers->series[0];
	for (uint32_t i = 0; i < series_extra(s)->object_count; i++)
	{
		const ObjectRow row = object_row(s, i);
		ObjectBytes bytes;
		if (row.class_id != class_id || !object_bytes_open(s, i, &bytes)) continue;
		Setting n = { class_id, (uint8_t*)muse_alloc(bytes.size + 16, MUSE_MEM_SERIAL), bytes.size, row.schema };
		memcpy(n.data, bytes.data, bytes.size);
		object_bytes_close(&bytes);
		return settings.push(n, MUSE_MEM_SERIAL);
	}
	return NULL;
}

void scenes_read()
{
	const Setting* s = setting(MUSE_CLASS_BuildSettings);
	uint32_t root, count;
	if (s == NULL || mub_schema(muse_schemas(), s->schema, &root, &count) < 0) return;
	uint32_t at = 0;
	for (uint32_t i = root + 1; i < root + count && at != 0xFFFFFFFFu; i += mub_node(muse_schemas(), i).subtree)
	{
		if (strcmp(mub_node(muse_schemas(), i).name, "scenes") == 0)
		{
			MuseReader r;
			memset((void*)&r, 0, sizeof(r));
			r.data = s->data; r.size = s->size; r.at = at;
			for (uint32_t n = muse_read_count(&r, 4); n != 0; n--) scenes.push(muse_read_string(&r, MUSE_MEM_SERIAL), MUSE_MEM_SERIAL);
			return;
		}
		at = mub_skip(muse_schemas(), i, s->data, at, s->size);
	}
}

// ---- TextAsset
bool text_read(MuseObject* o, MuseReader* r)
{
	MuseTextAsset* t = (MuseTextAsset*)o;
	t->name = muse_read_string(r, MUSE_MEM_OBJECT);
	t->size = muse_read_count(r, 1);
	const uint8_t* bytes = muse_read_bytes(r, t->size);
	if (r->failed) return false;
	t->bytes = (uint8_t*)muse_alloc(t->size + 1, MUSE_MEM_SERIAL);
	memcpy(t->bytes, bytes, t->size);
	muse_read_align(r);
	return muse_read_done(r);
}
void text_destruct(MuseObject* o) { MuseTextAsset* t = (MuseTextAsset*)o; muse_free(t->bytes); if (t->text != 0) il2cpp_gchandle_free(t->text); }
void text_clone(MuseObject* to, const MuseObject* from, const MuseRemap*)
{
	const MuseTextAsset* f = (const MuseTextAsset*)from;
	MuseTextAsset* t = (MuseTextAsset*)to;
	t->size = f->size;
	t->bytes = (uint8_t*)muse_alloc(f->size + 1, MUSE_MEM_SERIAL);
	memcpy(t->bytes, f->bytes, f->size);
}

Il2CppClass* managed_class(const MuseObject* o)
{
	if (o->type->class_id != MUSE_CLASS_MonoBehaviour) return native_class(o->type->class_id);
	const MuseScript* s = ((const MuseMonoBehaviour*)o)->script;
	return s ? s->klass : NULL;
}
}

bool resources_init()
{
	static const MuseTypeInfo type = { MUSE_CLASS_TextAsset, "TextAsset", muse_type_by_id(MUSE_CLASS_Object), sizeof(MuseTextAsset), MUSE_TYPE_ASSET,
		"UnityEngine.CoreModule", "UnityEngine", 0xf47b30320642488cull, NULL, text_read, NULL, text_clone, NULL, NULL, text_destruct };
	muse_type_register(&type);
	return true;
}

bool muse_player_data_open()
{
	if (managers != NULL) return true;
	const uint32_t file = muse_file_open(muse_hash64("tipos.mue", 9, true));
	if (file == MUSE_FILE_NONE) return false;
	const uint32_t size = muse_file_size(file);
	schemas = (uint8_t*)muse_alloc(size, MUSE_MEM_SERIAL);
	const bool ok = muse_file_read(file, 0, schemas, size) && muse_schemas_open(schemas, size);
	muse_file_close(file);
	if (!ok) return false;
	managers = muse_pack_open(muse_file_hash_of_path("globalgamemanagers"));
	if (managers == NULL) return false;
	scenes_read();
	return true;
}

const uint8_t* muse_settings_read(int32_t class_id, MuseReader* r)
{
	const Setting* s = setting(class_id);
	if (s == NULL) return NULL;
	memset((void*)r, 0, sizeof(*r));
	r->data = s->data; r->size = s->size; r->series = &managers->series[0]; r->resource = -1;
	return s->data;
}

void muse_resources_find(const char* path, Il2CppClass* klass, bool all, MuseArray<MuseId>* found)
{
	if (managers == NULL) return;
	uint32_t n = path ? (uint32_t)strlen(path) : 0;
	while (n != 0 && path[n - 1] == '/') n--;
	container_find(managers, path ? path : "", n, all ? MATCH_FOLDER : MATCH_EXACT, klass, klass != NULL && plan_is(klass, "Component"), found);
	if (!all && found->count > 1) found->count = 1;
}

const char* muse_build_scene_path(int32_t i) { return i >= 0 && (uint32_t)i < scenes.count ? scenes[(uint32_t)i] : NULL; }

int32_t muse_build_scene_index(const char* name)
{
	const size_t n = strlen(name);
	for (uint32_t i = 0; i < scenes.count; i++)
	{
		const char *path = scenes[i], *slash = strrchr(path, '/'), *file = slash ? slash + 1 : path, *dot = strrchr(file, '.');
		const size_t whole = dot ? (size_t)(dot - path) : strlen(path), last = dot ? (size_t)(dot - file) : strlen(file);
		if (strcasecmp(path, name) == 0 || (n == whole && strncasecmp(path, name, n) == 0) || (n == last && strncasecmp(file, name, n) == 0)) return (int32_t)i;
	}
	return -1;
}

// ---- Llamadas internas
Il2CppObject* muse_Resources_Load(Il2CppString* path, Il2CppReflectionType* type)
{
	Text text(path);
	Ids found;
	muse_resources_find(text.data, muse_class_of(type), false, &found);
	if (found.count == 0) return NULL;
	muse_load_now(found.data, 1);
	return muse_managed_id(found[0]);
}

Il2CppArray* muse_Resources_LoadAll(Il2CppString* path, Il2CppReflectionType* type)
{
	Text text(path);
	Ids found, alive;
	muse_resources_find(text.data, muse_class_of(type), true, &found);
	muse_load_now(found.data, found.count);
	for (uint32_t i = 0; i < found.count; i++) if (muse_object_find(found[i]) != NULL) alive.push(found[i], MUSE_MEM_MISC);
	return muse_managed_array(plan_object_class(), alive.data, alive.count);
}

Il2CppObject* muse_Resources_LoadAsyncInternal(Il2CppString* path, Il2CppReflectionType* type)
{
	Text text(path);
	Ids found;
	muse_resources_find(text.data, muse_class_of(type), false, &found);
	return muse_operation_managed(load_operation(MUSE_OP_RESOURCE, "ResourceRequest", found.data, found.count));
}

Il2CppArray* muse_Resources_FindObjectsOfTypeAll(Il2CppReflectionType* type)
{
	struct Search { Il2CppClass* klass; Ids found; } search;
	search.klass = muse_class_of(type);
	if (search.klass == NULL) muse_throw_argument("type");
	const MuseTypeInfo* native = muse_type_by_class(search.klass);
	muse_object_each(native ? native->class_id : (int32_t)MUSE_CLASS_Object, [](MuseObject* o, void* user) -> bool
	{
		Search* s = (Search*)user;
		Il2CppClass* k = managed_class(o);
		if (k != NULL && il2cpp_class_is_assignable_from(s->klass, k)) s->found.push(o->id, MUSE_MEM_MISC);
		return true;
	}, &search);
	return muse_managed_array(search.klass, search.found.data, search.found.count);
}

// "Carpeta/Nombre.ext" de los archivos que trae Unity: allí el objeto solo guarda su nombre, que es siempre el primer campo.
Il2CppObject* muse_Resources_GetBuiltinResource(Il2CppReflectionType* type, Il2CppString* path)
{
	Text text(path);
	Il2CppClass* klass = muse_class_of(type);
	const char *slash = strrchr(text.data, '/'), *file = slash ? slash + 1 : text.data, *dot = strrchr(file, '.');
	const uint32_t n = dot ? (uint32_t)(dot - file) : (uint32_t)strlen(file);
	static const char* const names[] = { "resources/unity default resources", "resources/unity_builtin_extra" };
	for (int k = 0; k < 2 && klass != NULL; k++)
	{
		// Un uso más por llamada no hace daño: estos dos archivos no se cierran nunca.
		static MusePack* packs[2];
		if (packs[k] == NULL) packs[k] = muse_pack_open(muse_file_hash_of_path(names[k]));
		if (packs[k] == NULL) continue;
		MuseSeries* s = &packs[k]->series[0];
		for (uint32_t i = 0; i < series_extra(s)->object_count; i++)
		{
			Il2CppClass* own = object_class(s, i);
			ObjectBytes bytes;
			if (own == NULL || !il2cpp_class_is_assignable_from(klass, own) || object_row(s, i).class_id == MUSE_CLASS_MonoBehaviour || !object_bytes_open(s, i, &bytes)) continue;
			const bool found = bytes.size >= 4 + n && mub_u32(bytes.data) == n && strncasecmp((const char*)bytes.data + 4, file, n) == 0;
			object_bytes_close(&bytes);
			if (!found) continue;
			const MuseId id = series_id(s, i);
			muse_load_now(&id, 1);
			return muse_managed_id(id);
		}
	}
	muse_warn_once("GetBuiltinResource sin resultado", NULL);
	return NULL;
}

void muse_Resources_UnloadAsset(Il2CppObject* asset)
{
	MuseObject* o = muse_argument<MuseObject>(asset);
	if (o == NULL) return;
	// Unity lo rechaza para lo que no es un asset suelto.
	if (o->type->class_id == MUSE_CLASS_GameObject || o->type->class_id == MUSE_CLASS_AssetBundle || muse_type_is(o->type, MUSE_CLASS_Component)) { if (!(o->type->class_id == MUSE_CLASS_MonoBehaviour && ((MuseComponent*)o)->game_object == NULL)) { muse_warn_once("UnloadAsset de algo que no es un asset suelto", o->type->name); return; } }
	if (!(o->flags & MUSE_OBJECT_PERSISTENT)) return;
	const MuseId id = o->id;
	muse_object_destroy_now(o, true);
	object_forget(id);
}

Il2CppObject* muse_Resources_UnloadUnusedAssets()
{
	MuseOperation* op = muse_operation_new(MUSE_OP_UNLOAD_UNUSED, "AsyncOperation");
	op->integrate = [](MuseOperation*, int64_t) -> bool
	{
		muse_object_unload_unused();
		batch_sweep(NULL);
		series_cache_trim(0);
		return true;
	};
	muse_operation_start(op);
	return muse_operation_managed(op);
}

Il2CppArray* muse_TextAsset_get_bytes(Il2CppObject* self)
{
	const MuseTextAsset* t = muse_self<MuseTextAsset>(self);
	Il2CppArray* a = il2cpp_array_new(il2cpp_defaults.byte_class, t->size);
	if (t->size) memcpy(muse_items<uint8_t>(a), t->bytes, t->size);
	return a;
}

static Il2CppString* text_decode(const MuseTextAsset* t)
{
	const uint8_t* p = t->bytes;
	uint32_t n = t->size;
	if (n >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) { p += 3; n -= 3; }
	else if (n >= 2 && ((p[0] == 0xFF && p[1] == 0xFE) || (p[0] == 0xFE && p[1] == 0xFF)))
	{
		const bool little = p[0] == 0xFF;
		Il2CppString* s = il2cpp_string_new_utf16(NULL, 0);
		MuseArray<Il2CppChar> wide;
		memset((void*)&wide, 0, sizeof(wide));
		for (uint32_t i = 2; i + 1 < n; i += 2) wide.push((Il2CppChar)(little ? p[i] | p[i + 1] << 8 : p[i] << 8 | p[i + 1]), MUSE_MEM_MISC);
		if (wide.count) s = il2cpp_string_new_utf16(wide.data, (int32_t)wide.count);
		wide.clear();
		return s;
	}
	return il2cpp_string_new_len((const char*)p, n);
}

// Un juego puede pedir muchas veces el texto del mismo recurso, y convertir de nuevo cientos de KB cuesta unos 13 ms. El texto de un recurso no cambia y una cadena de C# tampoco: mientras alguien la tenga, se devuelve la misma.
Il2CppString* muse_TextAsset_get_text(Il2CppObject* self)
{
	MuseTextAsset* t = muse_self<MuseTextAsset>(self);
	const bool ours = muse_is_main_thread();
	if (ours && t->text != 0)
	{
		Il2CppObject* kept = il2cpp_gchandle_get_target(t->text);
		if (kept != NULL) return (Il2CppString*)kept;
		il2cpp_gchandle_free(t->text); t->text = 0;
	}
	Il2CppString* s = text_decode(t);
	if (ours && t->size >= 1024) t->text = il2cpp_gchandle_new_weakref((Il2CppObject*)s, false);
	return s;
}
