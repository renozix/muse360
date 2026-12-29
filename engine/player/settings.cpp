// Ajustes del programa: los lee de globalgamemanagers por nombre de campo, con el esquema que llevan los datos.
#include "player.h"

MuseSettings muse_settings = { NULL, NULL, NULL, NULL, false, false, -1, 0, 0, 1280, 720, 60, {}, 0, {}, {}, 0, 1, { 0, 0, 0, 1 } };

namespace
{
struct Field { uint32_t node, at; };                     // node 0: no está
struct Data
{
	const MubSchemas* schemas;
	MuseReader reader;
	uint32_t root;

	bool open(int32_t class_id)
	{
		static const struct { int32_t id; uint64_t key; } keys[] = {
#define X(id, name, key) { id, key },
			MUSE_NATIVE_CLASSES(X)
#undef X
		};
		uint32_t count;
		memset((void*)&reader, 0, sizeof(reader));
		schemas = muse_schemas();
		if (schemas == NULL || muse_settings_read(class_id, &reader) == NULL) return false;
		for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
			if (keys[i].id == class_id) return mub_schema(schemas, keys[i].key, &root, &count) == class_id;
		return false;
	}
	Field child(Field of, const char* name) const
	{
		const Field none = { 0, 0 };
		if (of.at == 0xFFFFFFFFu) return none;
		uint32_t at = of.at;
		const uint32_t end = of.node + mub_node(schemas, of.node).subtree;
		for (uint32_t i = of.node + 1; i < end; i += mub_node(schemas, i).subtree)
		{
			if (!strcmp(mub_node(schemas, i).name, name)) { const Field f = { i, at }; return f; }
			at = mub_skip(schemas, i, reader.data, at, reader.size);
			if (at == 0xFFFFFFFFu) break;
		}
		return none;
	}
	Field get(const char* name) const { const Field top = { root, 0 }; return child(top, name); }
	uint32_t u32(Field f) const { return f.node && f.at + 4 <= reader.size ? mub_u32(reader.data + f.at) : 0; }
	int32_t i32(Field f) const { return (int32_t)u32(f); }
	float f32(Field f) const { union { uint32_t u; float f; } v; v.u = u32(f); return v.f; }
	bool flag(Field f) const { return f.node && f.at < reader.size && reader.data[f.at] != 0; }
	char* text(Field f) const
	{
		uint32_t n = u32(f);
		if (n > reader.size || f.at + 4 + n > reader.size) n = 0;
		char* p = (char*)muse_alloc(n + 1, MUSE_MEM_MISC);
		memcpy(p, reader.data + f.at + 4, n);
		return p;
	}
	// Recorre una matriz: call(elemento, índice).
	template<class F> uint32_t each(Field array, F call) const
	{
		const uint32_t n = u32(array);
		Field item = { array.node + 1, array.at + 4 };
		for (uint32_t i = 0; i < n; i++)
		{
			const uint32_t next = mub_skip(schemas, item.node, reader.data, item.at, reader.size);
			if (next == 0xFFFFFFFFu) return i;
			call(item, i);
			item.at = next;
		}
		return n;
	}
};

struct Quality { int32_t vsync, antialiasing; };
MuseArray<Quality> qualities;
int32_t antialiasing;

void keep(char** to, char* value) { muse_free(*to); *to = value; }

const struct { const char* name; int32_t value; } unity_tags[] = { { "Untagged", 0 }, { "Respawn", 1 }, { "Finish", 2 }, { "EditorOnly", 3 }, { "MainCamera", 5 }, { "Player", 6 }, { "GameController", 7 } };
}

bool settings_read()
{
	MuseSettings& s = muse_settings;
	Data d;
	bool ok = true;
	if (d.open(129))                                      // PlayerSettings
	{
		keep(&s.company, d.text(d.get("companyName")));
		keep(&s.product, d.text(d.get("productName")));
		keep(&s.version, d.text(d.get("bundleVersion")));
		s.run_in_background = d.flag(d.get("runInBackground"));
		s.multithreaded_rendering = d.flag(d.get("m_MTRendering"));
		const Field color = d.get("m_SplashScreenBackgroundColor");
		static const char* const parts[] = { "r", "g", "b", "a" };
		for (int i = 0; i < 4; i++) s.splash_color[i] = d.f32(d.child(color, parts[i]));
	}
	else ok = false;
	if (d.open(141)) keep(&s.unity_version, d.text(d.get("m_Version"))); else ok = false;      // BuildSettings
	if (d.open(5))                                        // TimeManager
	{
		muse_clock.fixed_delta = d.f32(d.get("Fixed Timestep"));
		muse_clock.maximum_delta = d.f32(d.get("Maximum Allowed Timestep"));
		muse_clock.scale = d.f32(d.get("m_TimeScale"));
		muse_clock.maximum_particle_delta = d.f32(d.get("Maximum Particle Timestep"));
	}
	else ok = false;
	if (d.open(78))                                       // TagManager
	{
		s.tag_count = 0;
		d.each(d.get("tags"), [&](Field f, uint32_t) { if (s.tag_count < 64) keep(&s.tags[s.tag_count++], d.text(f)); else muse_warn_once("ajustes", "mas de 64 etiquetas"); });
		d.each(d.get("layers"), [&](Field f, uint32_t i) { if (i < 32) keep(&s.layers[i], d.text(f)); });
		s.sorting_layer_count = 0;
		d.each(d.get("m_SortingLayers"), [&](Field f, uint32_t)
		{
			if (s.sorting_layer_count >= 16) { muse_warn_once("ajustes", "mas de 16 capas de dibujo"); return; }
			MuseSettings::SortingLayer& layer = s.sorting_layers[s.sorting_layer_count++];
			keep(&layer.name, d.text(d.child(f, "name")));
			layer.id = d.i32(d.child(f, "uniqueID"));
		});
	}
	else ok = false;
	if (d.open(47))                                       // QualitySettings
	{
		qualities.count = 0;
		d.each(d.get("m_QualitySettings"), [&](Field f, uint32_t)
		{
			const Quality q = { d.i32(d.child(f, "vSyncCount")), d.i32(d.child(f, "antiAliasing")) };
			qualities.push(q, MUSE_MEM_MISC);
		});
		muse_quality_set(d.i32(d.get("m_CurrentQuality")));
	}
	else ok = false;
	return ok;
}

int32_t settings_antialiasing(int32_t set)
{
	if (set >= 0) antialiasing = set;
	return antialiasing;
}

void muse_quality_set(int32_t level)
{
	if (level < 0 || (uint32_t)level >= qualities.count) return;
	muse_settings.quality = level;
	muse_settings.vsync = qualities[level].vsync;
	antialiasing = qualities[level].antialiasing;
}

int32_t muse_tag_find(const char* name)
{
	if (name == NULL) return -1;
	for (size_t i = 0; i < sizeof(unity_tags) / sizeof(unity_tags[0]); i++) if (!strcmp(unity_tags[i].name, name)) return unity_tags[i].value;
	for (int32_t i = 0; i < muse_settings.tag_count; i++) if (!strcmp(muse_settings.tags[i], name)) return 20000 + i;
	return -1;
}

int32_t muse_sorting_layer_value(int32_t id)
{
	int32_t at = -1, base = 0;
	for (int32_t i = 0; i < muse_settings.sorting_layer_count; i++)
	{
		if (muse_settings.sorting_layers[i].id == id) at = i;
		if (muse_settings.sorting_layers[i].id == 0) base = i;
	}
	return at < 0 ? 0 : at - base;
}

// ---- Métodos con [RuntimeInitializeOnLoadMethod], en las listas que dejó la compilación: primero las de Unity de cada fase.
void muse_run_initializers(int load_type)
{
	static const char* const lists[5][2] = {
		{ "m_AfterUnityMethodExecutionOrders", "m_AfterMethodExecutionOrders" },
		{ "m_BeforeUnityMethodExecutionOrders", "m_BeforeMethodExecutionOrders" },
		{ "m_AfterAssembliesLoadedUnityMethodExecutionOrders", "m_AfterAssembliesLoadedMethodExecutionOrders" },
		{ "m_BeforeSplashScreenUnityMethodExecutionOrders", "m_BeforeSplashScreenMethodExecutionOrders" },
		{ "m_SubsystemRegistrationUnityMethodExecutionOrders", "m_SubsystemRegistrationMethodExecutionOrders" } };
	Data d;
	if (load_type < 0 || load_type > 4 || !d.open(300)) return;
	for (int k = 0; k < 2; k++)
	{
		// Los índices se copian: lo que se ejecuta puede cargar datos y soltar los de los ajustes.
		MuseArray<uint32_t> order = { NULL, 0, 0 };
		d.each(d.get(lists[load_type][k]), [&](Field f, uint32_t) { order.push(d.u32(f), MUSE_MEM_MISC); });
		for (uint32_t i = 0; i < order.count; i++)
		{
			if (!d.open(300)) break;
			char *method = NULL, *name = NULL, *space = NULL, *assembly = NULL;
			uint32_t owner = 0xFFFFFFFFu, assembly_at = 0xFFFFFFFFu, space_at = 0xFFFFFFFFu;
			d.each(d.get("m_ClassMethodInfos"), [&](Field f, uint32_t at) { if (at == order[i]) { owner = d.u32(d.child(f, "m_ClassIndex")); method = d.text(d.child(f, "m_MethodName")); } });
			d.each(d.get("m_ClassInfos"), [&](Field f, uint32_t at)
			{
				if (at != owner) return;
				assembly_at = d.u32(d.child(f, "m_AssemblyNameIndex"));
				space_at = d.u32(d.child(f, "m_NamespaceIndex"));
				name = d.text(d.child(f, "m_ClassName"));
			});
			d.each(d.get("m_AssemblyNames"), [&](Field f, uint32_t at) { if (at == assembly_at) assembly = d.text(f); });
			d.each(d.get("m_NamespaceNames"), [&](Field f, uint32_t at) { if (at == space_at) space = d.text(f); });
			const Il2CppAssembly* a = assembly ? il2cpp_domain_assembly_open(il2cpp_domain_get(), assembly) : NULL;
			Il2CppClass* klass = a && name ? il2cpp_class_from_name(il2cpp_assembly_get_image(a), space ? space : "", name) : NULL;
			if (klass == NULL || method == NULL) { muse_warn_once("inicializador sin clase", assembly ? assembly : "?"); }
			else muse_invoke_named(NULL, klass, method, "RuntimeInitializeOnLoadMethod");
			muse_free(method); muse_free(name); muse_free(space); muse_free(assembly);
		}
		order.clear();
	}
}

// ---- Llamadas internas
int32_t muse_SortingLayer_GetLayerValueFromID(int32_t id) { return muse_sorting_layer_value(id); }
Il2CppArray* muse_SortingLayer_GetSortingLayerIDsInternal()
{
	const MuseSettings& s = muse_settings;
	Il2CppArray* a = il2cpp_array_new(il2cpp_class_from_name(il2cpp_get_corlib(), "System", "Int32"), s.sorting_layer_count);
	for (int32_t i = 0; i < s.sorting_layer_count; i++) muse_items<int32_t>(a)[i] = s.sorting_layers[i].id;
	return a;
}
Il2CppString* muse_SortingLayer_IDToName(int32_t id)
{
	for (int32_t i = 0; i < muse_settings.sorting_layer_count; i++) if (muse_settings.sorting_layers[i].id == id) return muse_string_new(muse_settings.sorting_layers[i].name);
	return muse_string_new("");
}
int32_t muse_QualitySettings_get_activeColorSpace() { return 0; }      // m_ActiveColorSpace de los datos: gamma
void muse_QualitySettings_set_vSyncCount(int32_t value) { ONLY_MAIN(); muse_settings.vsync = value < 0 ? 0 : value > 4 ? 4 : value; }
int32_t muse_QualitySettings_get_antiAliasing() { return antialiasing; }
void muse_QualitySettings_set_antiAliasing(int32_t value) { ONLY_MAIN(); antialiasing = value >= 8 ? 8 : value >= 4 ? 4 : value >= 2 ? 2 : 0; }
