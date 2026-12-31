// AssetBundle: contenedor de un .mub, pedidos síncronos y asíncronos. Y la caché de descargas, que aquí no existe.
#include "data.h"
#include "muse_player.h"
#include "muse_icalls.gen.h"
#include <stdio.h>
#include <strings.h>

namespace
{
const MuseTypeInfo* bundle_type;

// El nombre está en el objeto AssetBundle, que no se instancia: es su primer campo.
char* bundle_name(MusePack* p)
{
	for (uint32_t i = 0; i < p->series_count; i++)
	{
		const int32_t object = (int32_t)mub_u32(p->series[i].record + 48);
		ObjectBytes bytes;
		if (object < 0 || !object_bytes_open(&p->series[i], (uint32_t)object, &bytes)) continue;
		MuseReader r;
		memset((void*)&r, 0, sizeof(r));
		r.data = bytes.data; r.size = bytes.size;
		char* name = muse_read_string(&r, MUSE_MEM_OBJECT);
		object_bytes_close(&bytes);
		return name;
	}
	return NULL;
}

// Con el archivo ya abierto. Se queda con su uso, o lo devuelve si no puede ser.
MuseAssetBundle* bundle_make(MusePack* p)
{
	if (p == NULL) { muse_warn_once("AssetBundle ausente", NULL); return NULL; }
	if (p->bundle != 0 && muse_object_find(p->bundle) != NULL) { muse_warn_once("AssetBundle ya abierto", NULL); muse_pack_close(p); return NULL; }
	MuseAssetBundle* b = (MuseAssetBundle*)muse_object_new(bundle_type, 0);
	b->pack = p;
	b->is_scenes = (mub_head(&p->mub, 20) & 2) != 0;
	b->name = bundle_name(p);
	p->bundle = b->id;
	muse_object_publish(b);
	return b;
}

bool same(const char* a, const char* b, uint32_t n) { return strncasecmp(a, b, n) == 0 && a[n] == 0; }

// Una entrada responde a su ruta, a su nombre de archivo y a cualquiera de los dos sin extensión.
bool entry_named(const char* entry, const char* name, uint32_t n)
{
	const char *slash = strrchr(entry, '/'), *file = slash ? slash + 1 : entry, *dot = strrchr(file, '.');
	if (same(entry, name, n) || same(file, name, n)) return true;
	if (dot == NULL) return false;
	return (n == (uint32_t)(dot - entry) && strncasecmp(entry, name, n) == 0) || (n == (uint32_t)(dot - file) && strncasecmp(file, name, n) == 0);
}

inline uint32_t entry_count(const MusePack* p) { return mub_head(&p->mub, 68); }
inline const uint8_t* entry_at(const MusePack* p, uint32_t i) { return p->mub.meta + mub_head(&p->mub, 64) + i * MUB_CONTAINER; }

void entry_take(MusePack* p, const uint8_t* e, Il2CppClass* klass, bool components, MuseArray<MuseId>* found)
{
	MuseId id = muse_series_reference(&p->series[mub_u32(e + 12)], (int32_t)mub_u32(e + 8), (int64_t)mub_u64(e + 16));
	MuseSeries* s;
	uint32_t object;
	if (id == 0 || !muse_series_locate(id, &s, &object)) return;
	if (klass != NULL && klass != plan_object_class())
	{
		Il2CppClass* own = object_class(s, object);
		if (own == NULL || !il2cpp_class_is_assignable_from(klass, own))
		{
			// Un componente se pide por el prefab que lo lleva; solo Resources lo admite.
			if (!components || object_row(s, object).class_id != MUSE_CLASS_GameObject || (id = object_component(s, object, klass)) == 0) return;
		}
	}
	for (uint32_t i = 0; i < found->count; i++) if ((*found)[i] == id) return;
	found->push(id, MUSE_MEM_MISC);
}
}

// Primer componente de esa clase de un GameObject sin cargar. m_Component es su primer campo.
MuseId object_component(MuseSeries* s, uint32_t object, Il2CppClass* klass)
{
	ObjectBytes bytes;
	if (!object_bytes_open(s, object, &bytes)) return 0;
	MuseReader r;
	memset((void*)&r, 0, sizeof(r));
	r.data = bytes.data; r.size = bytes.size; r.series = s;
	MuseId id = 0;
	for (uint32_t n = muse_read_count(&r, 12); n != 0 && id == 0; n--)
	{
		MuseSeries* t;
		uint32_t k;
		const MuseId candidate = muse_read_reference(&r);
		if (!muse_series_locate(candidate, &t, &k)) continue;
		Il2CppClass* own = object_class(t, k);
		if (own != NULL && il2cpp_class_is_assignable_from(klass, own)) id = candidate;
	}
	object_bytes_close(&bytes);
	return id;
}

void container_find(MusePack* p, const char* name, uint32_t length, int match, Il2CppClass* klass, bool components, MuseArray<MuseId>* found)
{
	const uint32_t n = entry_count(p);
	if (match == MATCH_EXACT || match == MATCH_NAMED)
	{
		const uint32_t hash = muse_hash32(name, length, true), before = found->count;
		uint32_t a = 0, b = n;
		while (a < b) { const uint32_t m = (a + b) / 2; if (mub_u32(entry_at(p, m) + 4) < hash) a = m + 1; else b = m; }
		for (; a < n && mub_u32(entry_at(p, a) + 4) == hash; a++)
			if (same(mub_string(&p->mub, mub_u32(entry_at(p, a))), name, length)) entry_take(p, entry_at(p, a), klass, components, found);
		if (match == MATCH_EXACT || found->count != before) return;
	}
	for (uint32_t i = 0; i < n; i++)
	{
		const uint8_t* e = entry_at(p, i);
		const char* own = mub_string(&p->mub, mub_u32(e));
		if (match == MATCH_NAMED && !entry_named(own, name, length)) continue;
		if (match == MATCH_FOLDER && length != 0 && (strncasecmp(own, name, length) != 0 || (own[length] != '/' && own[length] != 0))) continue;
		entry_take(p, e, klass, components, found);
	}
}

MuseAssetBundle* muse_bundle_open(const char* path, uint32_t) { return bundle_make(muse_pack_open(muse_file_hash_of_path(path))); }

void muse_bundle_unload(MuseAssetBundle* b, bool destroy_loaded)
{
	MusePack* p = b->pack;
	const MuseId id = b->id;
	if (muse_heap_watch) MUSE_LOG("paquete: suelto %s%s", muse_object_name(b), destroy_loaded ? "" : ", sin lo cargado");
	if (destroy_loaded)
	{
		MuseArray<MuseId> loaded;
		memset((void*)&loaded, 0, sizeof(loaded));
		for (uint32_t i = 0; i < p->series_count; i++)
		{
			// Lo que es de una escena se va con ella.
			MuseSeries* s = &p->series[i];
			const SeriesExtra* e = series_extra(s);
			if (s->is_scene) continue;
			for (uint32_t k = 0; k < e->object_count; k++) if (e->state[k] == STATE_LOADED && muse_object_find(e->base + (MuseId)k) != NULL) loaded.push(e->base + (MuseId)k, MUSE_MEM_MISC);
		}
		if (loaded.count != 0) batch_destroy(&loaded);
		loaded.clear();
	}
	if ((b = (MuseAssetBundle*)muse_object_find(id)) == NULL) return;
	p->bundle = 0;
	muse_object_destroy_now(b, true);
	muse_pack_close(p);
}

void muse_bundle_find(MuseAssetBundle* b, const char* name, Il2CppClass* klass, bool sub_assets, MuseArray<MuseId>* found)
{
	if (b->is_scenes) { muse_warn_once("se pide un asset a un AssetBundle de escenas", NULL); return; }
	const bool all = name == NULL || *name == 0;
	container_find(b->pack, all ? "" : name, all ? 0 : (uint32_t)strlen(name), all ? MATCH_ALL : MATCH_NAMED, klass, false, found);
	if (!all && !sub_assets && found->count > 1) found->count = 1;
}

bool muse_bundle_find_scene(const char* name, MuseSeries** scene)
{
	struct Search { const char* name; uint32_t length; MuseSeries* found; } search = { name, (uint32_t)strlen(name), NULL };
	muse_object_each(MUSE_CLASS_AssetBundle, [](MuseObject* o, void* user) -> bool
	{
		Search* s = (Search*)user;
		MuseAssetBundle* b = (MuseAssetBundle*)o;
		if (!b->is_scenes) return true;
		for (uint32_t i = 0; i < entry_count(b->pack) && s->found == NULL; i++)
		{
			const uint8_t* e = entry_at(b->pack, i);
			if (entry_named(mub_string(&b->pack->mub, mub_u32(e)), s->name, s->length)) s->found = &b->pack->series[mub_u32(e + 12)];
		}
		return s->found == NULL;
	}, &search);
	if (search.found == NULL) return false;
	*scene = search.found;
	return true;
}

// ---- Operaciones
namespace
{
struct Opening { uint64_t hash; MusePack* pack; };
MuseAssetBundle* self_bundle(Il2CppObject* self) { return muse_self<MuseAssetBundle>(self); }

// Texto de C# que se libera aunque una excepción gestionada cruce la función.
struct Text
{
	char* data;
	explicit Text(Il2CppString* s) : data(muse_string_dup(s, MUSE_MEM_MISC)) { }
	~Text() { muse_free(data); }
};
struct Ids : MuseArray<MuseId> { Ids() { data = NULL; count = capacity = 0; } ~Ids() { clear(); } };

Il2CppArray* managed_all(const MuseArray<MuseId>& ids)
{
	Ids alive;
	for (uint32_t i = 0; i < ids.count; i++) if (muse_object_find(ids[i]) != NULL) alive.push(ids[i], MUSE_MEM_MISC);
	return muse_managed_array(plan_object_class(), alive.data, alive.count);
}

Il2CppObject* load_async(MuseAssetBundle* b, Il2CppString* name, Il2CppReflectionType* type, bool sub_assets)
{
	Text text(name);
	Ids found;
	muse_bundle_find(b, text.data, muse_class_of(type), sub_assets, &found);
	return muse_operation_managed(load_operation(MUSE_OP_ASSET, "AssetBundleRequest", found.data, found.count));
}
}

MuseOperation* load_operation(int kind, const char* managed_class, const MuseId* ids, uint32_t count)
{
	MuseOperation* op = muse_operation_new(kind, managed_class);
	for (uint32_t i = 0; i < count; i++) op->results.push(ids[i], MUSE_MEM_MISC);
	op->context = muse_batch_new(ids, count);
	op->work = [](MuseOperation* o) { if (!muse_batch_read((MuseBatch*)o->context)) o->failed = true; o->work_progress = 0.8f; };
	op->integrate = [](MuseOperation* o, int64_t until) -> bool
	{
		MuseBatch* b = (MuseBatch*)o->context;
		const bool done = muse_batch_integrate(b, until);
		o->work_progress = muse_batch_progress(b);
		if (!done) return false;
		o->context = NULL;
		muse_batch_free(b);
		return true;
	};
	op->cancel = [](MuseOperation* o) { muse_batch_free((MuseBatch*)o->context); o->context = NULL; };
	muse_operation_start(op);
	return op;
}

Il2CppObject* muse_AssetBundle_LoadFromFile_Internal(Il2CppString* path, uint32_t crc, uint64_t offset)
{
	if (offset != 0) { muse_warn_once("AssetBundle con desplazamiento", NULL); return NULL; }
	Text text(path);
	return muse_managed(muse_bundle_open(text.data, crc));
}

Il2CppObject* muse_AssetBundle_LoadFromFileAsync_Internal(Il2CppString* path, uint32_t, uint64_t offset)
{
	Text text(path);
	MuseOperation* op = muse_operation_new(MUSE_OP_BUNDLE, "AssetBundleCreateRequest");
	Opening* o = (Opening*)muse_alloc(sizeof(Opening), MUSE_MEM_MISC);
	o->hash = offset != 0 ? 0 : muse_file_hash_of_path(text.data);
	op->context = o;
	op->work = [](MuseOperation* p) { Opening* c = (Opening*)p->context; c->pack = muse_pack_open(c->hash); p->failed = c->pack == NULL; p->work_progress = 1; };
	op->integrate = [](MuseOperation* p, int64_t) -> bool
	{
		Opening* c = (Opening*)p->context;
		p->context = NULL;
		const MuseAssetBundle* b = bundle_make(c->pack);
		muse_free(c);
		p->failed = b == NULL;
		if (b != NULL) p->results.push(b->id, MUSE_MEM_MISC);
		return true;
	};
	op->cancel = [](MuseOperation* p) { muse_pack_close(((Opening*)p->context)->pack); muse_free(p->context); p->context = NULL; };
	muse_operation_start(op);
	return muse_operation_managed(op);
}

// Un bundle dentro de una matriz de bytes solo lo podría haber hecho Unity para PC: los de aquí están horneados en archivos.
Il2CppObject* muse_AssetBundle_LoadFromMemory_Internal(Il2CppArray*, uint32_t) { muse_warn_once("AssetBundle.LoadFromMemory no se admite", NULL); return NULL; }

Il2CppObject* muse_AssetBundleCreateRequest_get_assetBundle(Il2CppObject* self)
{
	MuseOperation* op = muse_operation_of(self);
	return muse_operation_force(op) && op->results.count != 0 ? muse_managed_id(op->results[0]) : NULL;
}
Il2CppObject* muse_AssetBundleRequest_get_asset(Il2CppObject* self)
{
	MuseOperation* op = muse_operation_of(self);
	return muse_operation_force(op) && op->results.count != 0 ? muse_managed_id(op->results[0]) : NULL;
}
Il2CppArray* muse_AssetBundleRequest_get_allAssets(Il2CppObject* self)
{
	MuseOperation* op = muse_operation_of(self);
	const MuseArray<MuseId> none = { NULL, 0, 0 };
	return managed_all(muse_operation_force(op) ? op->results : none);
}

Il2CppObject* muse_AssetBundle_LoadAsset_Internal(Il2CppObject* self, Il2CppString* name, Il2CppReflectionType* type)
{
	MuseAssetBundle* b = self_bundle(self);
	Text text(name);
	Ids found;
	muse_bundle_find(b, text.data, muse_class_of(type), false, &found);
	if (found.count == 0) return NULL;
	muse_load_now(found.data, 1);
	return muse_managed_id(found[0]);
}
Il2CppArray* muse_AssetBundle_LoadAssetWithSubAssets_Internal(Il2CppObject* self, Il2CppString* name, Il2CppReflectionType* type)
{
	MuseAssetBundle* b = self_bundle(self);
	Text text(name);
	Ids found;
	muse_bundle_find(b, text.data, muse_class_of(type), true, &found);
	muse_load_now(found.data, found.count);
	return managed_all(found);
}
Il2CppObject* muse_AssetBundle_LoadAssetAsync_Internal(Il2CppObject* self, Il2CppString* name, Il2CppReflectionType* type) { return load_async(self_bundle(self), name, type, false); }
Il2CppObject* muse_AssetBundle_LoadAssetWithSubAssetsAsync_Internal(Il2CppObject* self, Il2CppString* name, Il2CppReflectionType* type) { return load_async(self_bundle(self), name, type, true); }
void muse_AssetBundle_Unload(Il2CppObject* self, bool unloadAllLoadedObjects) { muse_bundle_unload(self_bundle(self), unloadAllLoadedObjects); }

Il2CppArray* muse_AssetBundle_GetAllAssetNames(Il2CppObject* self)
{
	const MuseAssetBundle* b = self_bundle(self);
	const uint32_t n = b->is_scenes ? 0 : entry_count(b->pack);
	if (muse_heap_watch) MUSE_LOG("paquete: el juego va a soltar %s, con %u entradas; la primera, %s", muse_object_name(b), (unsigned)n, n ? mub_string(&b->pack->mub, mub_u32(entry_at(b->pack, 0))) : "-");
	// El contenedor va por huella y luego por nombre: los repetidos quedan juntos.
	uint32_t count = 0;
	for (uint32_t i = 0; i < n; i++) count += i == 0 || mub_u32(entry_at(b->pack, i)) != mub_u32(entry_at(b->pack, i - 1));
	Il2CppArray* a = il2cpp_array_new(il2cpp_defaults.string_class, count);
	for (uint32_t i = 0, k = 0; i < n; i++)
		if (i == 0 || mub_u32(entry_at(b->pack, i)) != mub_u32(entry_at(b->pack, i - 1)))
			il2cpp_gc_wbarrier_set_field((Il2CppObject*)a, (void**)&muse_items<Il2CppString*>(a)[k++], muse_string_new(mub_string(&b->pack->mub, mub_u32(entry_at(b->pack, i)))));
	return a;
}

Il2CppArray* muse_AssetBundle_GetAllLoadedAssetBundles_Native()
{
	Ids ids;
	muse_object_each(MUSE_CLASS_AssetBundle, [](MuseObject* o, void* user) -> bool { ((Ids*)user)->push(o->id, MUSE_MEM_MISC); return true; }, &ids);
	return muse_managed_array(muse_type_class(bundle_type), ids.data, ids.count);
}

// ---- Caching: guarda lo que se baja de la red, y la consola no baja nada. No hay ninguna caché, y así se dice.
bool muse_Caching_get_ready() { return true; }
void muse_Caching_set_compressionEnabled(bool) { }
bool muse_Caching_ClearCache() { return true; }
bool muse_Caching_ClearCachedVersionInternal_Injected(Il2CppString*, MuseHash128*) { return false; }
bool muse_Caching_ClearCachedVersions_Injected(Il2CppString*, MuseHash128*, bool) { return false; }
bool muse_Caching_IsVersionCached_Injected(Il2CppString*, Il2CppString*, MuseHash128*) { return false; }
void muse_Caching_AddCache_Injected(Il2CppString*, bool, MuseCache* ret) { ret->m_Handle = 0; }
void muse_Caching_GetCacheByPath_Injected(Il2CppString*, MuseCache* ret) { ret->m_Handle = 0; }
void muse_Caching_get_currentCacheForWriting_Injected(MuseCache* ret) { ret->m_Handle = 0; }
void muse_Caching_get_defaultCache_Injected(MuseCache* ret) { ret->m_Handle = 0; }
void muse_Caching_set_currentCacheForWriting_Injected(MuseCache*) { muse_warn_once("Caching sin cache", NULL); }
Il2CppString* muse_Cache_Cache_GetPath(int32_t) { return muse_string_new(""); }
bool muse_Cache_Cache_IsValid(int32_t) { return false; }
void muse_Cache_Cache_SetExpirationDelay(int32_t, int32_t) { muse_warn_once("Caching sin cache", NULL); }
void muse_Cache_Cache_SetMaximumDiskSpaceAvailable(int32_t, int64_t) { muse_warn_once("Caching sin cache", NULL); }

namespace
{
bool init()
{
	static const MuseTypeInfo type = { MUSE_CLASS_AssetBundle, "AssetBundle", muse_type_by_id(MUSE_CLASS_Object), sizeof(MuseAssetBundle), 0,
		"UnityEngine.AssetBundleModule", "UnityEngine", 0, NULL, NULL, NULL, NULL, NULL, NULL, NULL };
	bundle_type = &type;
	muse_type_register(&type);
	return datos_init() && resources_init();
}
void report()
{
	DatosCounts c;
	datos_counts(&c);
	MUSE_LOG("datos: archivos abiertos=%u series=%u bloques sueltos=%u KiB, bundles=%u, campos sin casar=%u, metadatos=%u KiB tablas=%u KiB",
		c.packs, c.series, c.loose_bytes >> 10, muse_object_count(MUSE_CLASS_AssetBundle), plan_unmatched(), c.metadata_bytes >> 10, c.table_bytes >> 10);
}
}
const MuseModule muse_module_bundle = { "bundle", init, NULL, NULL, report, NULL };
