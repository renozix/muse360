// Alta de los módulos de dibujo, lectura guiada por el esquema y fotograma.
#include "render.h"
#include "muse_player.h"

uint32_t resource_epoch = 1;

Il2CppClass* core_class(const char* space, const char* name)
{
	static const Il2CppImage* image;
	if (image == NULL)
	{
		const Il2CppAssembly* a = il2cpp_domain_assembly_open(il2cpp_domain_get(), "UnityEngine.CoreModule");
		image = a ? il2cpp_assembly_get_image(a) : NULL;
	}
	Il2CppClass* k = image ? il2cpp_class_from_name(image, space, name) : NULL;
	if (k == NULL) muse_warn_once("dibujo: falta la clase", name);
	return k;
}

void type_add(MuseTypeInfo* type, int32_t base)
{
	type->base = muse_type_by_id(base);
	muse_type_register(type);
}

// ---- Esquema
uint32_t schema_root(uint64_t key)
{
	const MubSchemas* s = muse_schemas();
	uint32_t first, count;
	return s && mub_schema(s, key, &first, &count) >= 0 ? first : 0xFFFFFFFFu;
}
MubNode schema_node(uint32_t node) { return mub_node(muse_schemas(), node); }
void schema_skip(MuseReader* r, uint32_t node)
{
	if (r->failed) return;
	const uint32_t to = mub_skip(muse_schemas(), node, r->data, r->at, r->size);
	if (to == 0xFFFFFFFFu) r->failed = true; else r->at = to;
}

// ---- Fotograma
uint32_t camera_effects(MuseGameObject* g, MuseId* effects)
{
	uint32_t n = 0;
	for (uint32_t i = 0; i < g->components.count && n < CAMERA_EFFECTS; i++)
	{
		MuseComponent* k = g->components[i];
		if (k == NULL || !muse_type_is(k->type, MUSE_CLASS_MonoBehaviour)) continue;
		MuseMonoBehaviour* b = (MuseMonoBehaviour*)k;
		if (b->script && b->script->messages[MUSE_MSG_OnRenderImage] && muse_behaviour_active(b)) effects[n++] = b->id;
	}
	return n;
}
namespace
{
bool opened;

inline MuseCamera* camera_of(const void* owner) { return muse_ref<MuseCamera>((MuseId)(intptr_t)owner); }

void send_camera(const void* owner, int message, void (*fire)(Il2CppObject*), const char* what)
{
	MuseCamera* c = camera_of(owner);
	if (c == NULL || c->game_object == NULL) return;
	const MuseId id = c->id;
	muse_message_object(c->game_object, message, false);
	c = muse_ref<MuseCamera>(id);
	if (c) { Il2CppObject* managed = muse_managed(c); muse_guard(what, [&] { fire(managed); }); }
}
void pre_cull(const void* owner) { camera_current = (MuseId)(intptr_t)owner; send_camera(owner, MUSE_MSG_OnPreCull, muse_call_Camera_FireOnPreCull, "Camera.onPreCull"); }
void pre_render(const void* owner) { send_camera(owner, MUSE_MSG_OnPreRender, muse_call_Camera_FireOnPreRender, "Camera.onPreRender"); }
void post_render(const void* owner) { send_camera(owner, MUSE_MSG_OnPostRender, muse_call_Camera_FireOnPostRender, "Camera.onPostRender"); }

// Los guiones con OnRenderImage se encadenan: cada uno lee lo que dejó el anterior y el último escribe en el destino.
int render_image(const void* owner, RTexture source, RTexture target)
{
	MuseCamera* c = camera_of(owner);
	if (c == NULL || c->game_object == NULL) return 0;
	MuseId effects[CAMERA_EFFECTS];
	const uint32_t n = camera_effects(c->game_object, effects);
	if (n == 0) return 0;
	RTextureDesc desc;
	const bool known = render_texture_desc(source, &desc) != 0;
	RTexture middle[2] = { 0, 0 };
	if (n > 1 && known)
	{
		RTargetDesc t = { desc.width, desc.height, desc.format, 0, 1, RFILTER_BILINEAR, RWRAP_CLAMP };
		for (uint32_t i = 0; i < 2 && i + 1 < n; i++) middle[i] = render_target_temporary(&t);
	}
	RTexture from = source;
	bool drawn = false;
	for (uint32_t i = 0; i < n; i++)
	{
		MuseMonoBehaviour* b = muse_ref<MuseMonoBehaviour>(effects[i]);
		const RTexture to = i + 1 == n ? target : middle[i & 1];
		if (b == NULL || (i + 1 < n && to == 0)) continue;
		TextureData* in = target_borrow(0, from);
		TextureData* out = to ? target_borrow(1, to) : NULL;
		Il2CppObject* first = muse_managed(in);
		Il2CppObject* second = out ? muse_managed(out) : NULL;
		drawn = muse_message(b, MUSE_MSG_OnRenderImage, first, second) || drawn;
		from = to;
	}
	for (int i = 0; i < 2; i++) if (middle[i]) render_target_release_temporary(middle[i]);
	return drawn;
}
void became_visible(const void* owner, int visible) { renderer_visible((MuseId)(intptr_t)owner, visible != 0); }
}

uint32_t muse_screen_buffers = 2;
extern "C" volatile int xenon_gc_grace __attribute__((weak));      // las pruebas sin C# no enlazan el recolector
bool muse_render_open(int32_t width, int32_t height)
{
	if (opened) return true;
	RenderConfig c;
	memset(&c, 0, sizeof(c));
	c.width = width;
	c.height = height;
	c.swap_interval = 1;
	c.dynamic_bytes = 3u << 20;      // la pantalla más cargada que se ha medido usa 1,8 MB; lo que no quepa va en bloques sueltos
	c.buffers = muse_screen_buffers;
	c.max_renderers = 16384;
	c.max_canvas_items = 8192;
	c.max_materials = 4096;
	c.max_textures = 4096;
	c.max_draws = 8192;
	if (!render_open(&c)) { MUSE_LOG("dibujo: no se pudo abrir a %dx%d", width, height); return false; }
	if (render_has_display() && &xenon_gc_grace != NULL) xenon_gc_grace = 0;
	int w = 0, h = 0;
	render_screen_size(&w, &h);
	if (w > 0 && h > 0) { muse_settings.width = w; muse_settings.height = h; }
	static const RenderCallbacks callbacks = { pre_cull, pre_render, post_render, render_image, became_visible, NULL, texture_needed };
	render_set_callbacks(&callbacks);
	return opened = true;
}

void drawing_open()
{
	if (!opened) muse_render_open(muse_settings.width ? muse_settings.width : 1280, muse_settings.height ? muse_settings.height : 720);
}

void muse_render_frame()
{
	drawing_open();
	if (!opened) return;
	render_time_set((float)muse_clock.level_time, muse_clock.delta, muse_clock.smooth_delta);
	materials_refresh();
	cameras_sync();
	lights_sync();
	sorting_groups_sync();
	renderers_sync();
	render_frame();
	camera_current = 0;
	renderers_visibility();
}

// ---- Módulos
static bool init_render() { renderer_types(); line_types(); skinned_types(); sorting_types(); camera_types(); return true; }
static void phase_render(int phase) { if (phase == MUSE_PHASE_CANVAS) lines_draw(); }
static bool init_texture() { texture_types(); material_types(); return true; }
static bool init_sprite() { mesh_types(); sprite_types(); return true; }
static bool settings_render() { return muse_render_open(muse_settings.width ? muse_settings.width : 1280, muse_settings.height ? muse_settings.height : 720); }
// Las texturas que más ocupan y cuánto suma cada formato.
static void report_textures()
{
	struct Big { uint32_t bytes; const TextureData* t; };
	static struct { Big top[24]; uint32_t bytes[16], count[16], small, small_bytes; } r;
	memset(&r, 0, sizeof(r));
	muse_object_each(MUSE_CLASS_Texture, [](MuseObject* o, void*) {
		const TextureData* t = (const TextureData*)o;
		const uint32_t bytes = render_texture_bytes(t->handle), kind = t->is_target ? 15 : (uint32_t)t->storage & 15;
		r.bytes[kind] += bytes; r.count[kind]++;
		if (t->width <= 64 && t->height <= 64) { r.small++; r.small_bytes += bytes; }
		for (int i = 0; i < 24; i++)
			if (bytes > r.top[i].bytes) { memmove(&r.top[i + 1], &r.top[i], sizeof(Big) * (23 - i)); r.top[i].bytes = bytes; r.top[i].t = t; break; }
		return true;
	}, NULL);
	MUSE_LOG("texturas: gpu=%u KiB; pequeñas (hasta 64x64)=%u con %u KiB", (unsigned)(render_memory_used() >> 10), (unsigned)r.small, (unsigned)(r.small_bytes >> 10));
	for (int i = 0; i < 16; i++) if (r.count[i]) MUSE_LOG("  formato %d%s: %u con %u KiB", i, i == 15 ? " (destinos)" : "", (unsigned)r.count[i], (unsigned)(r.bytes[i] >> 10));
	for (int i = 0; i < 24 && r.top[i].t; i++) MUSE_LOG("  %u KiB %s %dx%d niveles=%d formato=%d", (unsigned)(r.top[i].bytes >> 10), muse_object_name(r.top[i].t), r.top[i].t->width, r.top[i].t->height, r.top[i].t->mips, r.top[i].t->storage);
}
static void report_render()
{
	report_textures();
	texture_traffic();
	const RenderStats* s = opened ? render_stats() : NULL;
	if (s) MUSE_LOG("dibujo: dibujos=%u lotes=%u triangulos=%u resoluciones=%u cambios de programa=%u de textura=%u", s->draws, s->batches, s->triangles, s->resolves, s->program_changes, s->texture_changes);
	MUSE_LOG("dibujo: texturas=%u materiales=%u mallas=%u sprites=%u", muse_object_count(MUSE_CLASS_Texture), muse_object_count(MUSE_CLASS_Material), muse_object_count(MUSE_CLASS_Mesh), muse_object_count(MUSE_CLASS_Sprite));
}
static void close_render() { if (opened) render_close(); opened = false; }

extern const MuseModule muse_module_render, muse_module_texture, muse_module_sprite;
const MuseModule muse_module_render = { "render", init_render, settings_render, phase_render, report_render, close_render };
const MuseModule muse_module_texture = { "texture", init_texture, NULL, NULL, NULL, NULL };
const MuseModule muse_module_sprite = { "sprite", init_sprite, NULL, NULL, NULL, NULL };
