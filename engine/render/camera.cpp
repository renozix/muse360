// Camera, Light, RenderSettings y los objetos de ajustes que solo se consumen.
#include "render.h"

MuseId camera_current;
static MuseArray<MuseId> active_cameras, active_lights;

static void list_set(MuseArray<MuseId>* list, MuseId id, bool in)
{
	for (uint32_t i = 0; i < list->count; i++) if ((*list)[i] == id) { if (!in) list->remove(i); return; }
	if (in) list->push(id, MUSE_MEM_OBJECT);
}
static CameraData* camera_at(uint32_t i) { return muse_ref<CameraData>(active_cameras[i]); }

// ---- Tamaño y matrices
static void target_size(const CameraData* c, float* w, float* h)
{
	const MuseTexture* t = muse_ref<MuseTexture>(c->target);
	*w = t ? t->width : muse_settings.width ? muse_settings.width : 1280;
	*h = t ? t->height : muse_settings.height ? muse_settings.height : 720;
}
static void pixel_rect(const CameraData* c, MuseRect* o)
{
	float w, h;
	target_size(c, &w, &h);
	const RRect& r = c->state.rect;
	const float x0 = r.x < 0 ? 0 : r.x, y0 = r.y < 0 ? 0 : r.y, x1 = r.x + r.w > 1 ? 1 : r.x + r.w, y1 = r.y + r.h > 1 ? 1 : r.y + r.h;
	o->m_XMin = __builtin_roundf(x0 * w);
	o->m_YMin = __builtin_roundf(y0 * h);
	o->m_Width = __builtin_roundf(x1 * w) - o->m_XMin;
	o->m_Height = __builtin_roundf(y1 * h) - o->m_YMin;
}
static float aspect_of(const CameraData* c)
{
	if (c->custom_aspect) return c->aspect;
	MuseRect r;
	pixel_rect(c, &r);
	return r.m_Height > 0 ? r.m_Width / r.m_Height : 1;
}
static void projection_of(const CameraData* c, MuseMatrix4x4* out)
{
	if (c->custom_projection) { *out = c->projection; return; }
	float* m = (float*)out;                          // por columnas
	memset(m, 0, sizeof(*out));
	const RCameraState& s = c->state;
	const float n = s.near_clip, f = s.far_clip, a = aspect_of(c);
	if (s.orthographic)
	{
		m[0] = 1 / (s.orthographic_size * a);
		m[5] = 1 / s.orthographic_size;
		m[10] = -2 / (f - n);
		m[14] = -(f + n) / (f - n);
		m[15] = 1;
		return;
	}
	const float k = 1 / __builtin_tanf(s.field_of_view * 0.00872664626f);
	m[0] = k / a;
	m[5] = k;
	m[10] = -(f + n) / (f - n);
	m[11] = -1;
	m[14] = -2 * f * n / (f - n);
}
// Vista: la inversa de la pose sin la escala, con la z cambiada de signo.
static void view_update(CameraData* c)
{
	MuseTransform* t = c->game_object ? c->game_object->transform : NULL;
	if (t == NULL || c->version == t->version) return;
	muse_transform_world(t);
	c->version = t->version;
	MuseVector3 p;
	MuseQuaternion q;
	muse_transform_world_pose(t, &p, &q);
	const MuseVector3 one = { 1, 1, 1 };
	MuseMatrix4x4 pose, view;
	muse_matrix_trs(&pose, &p, &q, &one);
	muse_matrix_affine_inverse(&view, &pose);
	const float* k = (const float*)&pose;
	memcpy(c->state.position, &p, 12);
	memcpy(c->state.forward, k + 8, 12);
	if (c->custom_view) return;
	float* v = (float*)&view;
	for (int i = 0; i < 4; i++) v[i * 4 + 2] = -v[i * 4 + 2];
	memcpy(&c->state.world_to_camera, v, sizeof(RMatrix));
}
void muse_camera_matrices(MuseCamera* camera, MuseMatrix4x4* world_to_camera, MuseMatrix4x4* projection)
{
	CameraData* c = (CameraData*)camera;
	view_update(c);
	if (world_to_camera) memcpy(world_to_camera, &c->state.world_to_camera, sizeof(RMatrix));
	if (projection) projection_of(c, projection);
}
static void multiply4(const MuseMatrix4x4* m, const float* v, float* o) { const float* k = (const float*)m; for (int i = 0; i < 4; i++) o[i] = k[i] * v[0] + k[4 + i] * v[1] + k[8 + i] * v[2] + k[12 + i] * v[3]; }
// Puntos del mundo en los planos cercano y lejano bajo un píxel, y su distancia a lo largo de la mirada.
static bool unproject(CameraData* c, float px, float py, MuseVector3* near_point, MuseVector3* far_point, float* near_depth, float* far_depth)
{
	MuseMatrix4x4 view, projection, both, inverse;
	muse_camera_matrices(c, &view, &projection);
	muse_matrix_multiply(&both, &projection, &view);
	if (!muse_matrix_inverse(&inverse, &both)) return false;
	MuseRect r;
	pixel_rect(c, &r);
	if (r.m_Width <= 0 || r.m_Height <= 0) return false;
	const float x = (px - r.m_XMin) / r.m_Width * 2 - 1, y = (py - r.m_YMin) / r.m_Height * 2 - 1;
	MuseVector3* out[2] = { near_point, far_point };
	float* depth[2] = { near_depth, far_depth };
	for (int i = 0; i < 2; i++)
	{
		const float in[4] = { x, y, i ? 1.0f : -1.0f, 1 };
		float o[4], v[4];
		multiply4(&inverse, in, o);
		if (o[3] == 0) return false;
		for (int k = 0; k < 3; k++) (&out[i]->x)[k] = o[k] / o[3];
		const float p[4] = { out[i]->x, out[i]->y, out[i]->z, 1 };
		multiply4(&view, p, v);
		*depth[i] = -v[2];
	}
	return true;
}
void muse_camera_screen_ray(MuseCamera* camera, const MuseVector2* pixel, MuseRay* ray)
{
	memset(ray, 0, sizeof(*ray));
	MuseVector3 a, b;
	float da, db;
	if (!unproject((CameraData*)camera, pixel->x, pixel->y, &a, &b, &da, &db)) { ray->m_Direction.z = 1; return; }
	const float x = b.x - a.x, y = b.y - a.y, z = b.z - a.z, l = __builtin_sqrtf(x * x + y * y + z * z);
	ray->m_Origin = a;
	ray->m_Direction.x = x / l;
	ray->m_Direction.y = y / l;
	ray->m_Direction.z = z / l;
}
MuseCamera* muse_camera_main()
{
	for (uint32_t i = 0; i < active_cameras.count; i++) if (CameraData* c = camera_at(i)) if (c->game_object && c->game_object->tag == 5) return c;
	return NULL;
}
RCamera muse_camera_handle(MuseId id)
{
	CameraData* c = muse_ref<CameraData>(id);
	if (c == NULL || c->type->class_id != MUSE_CLASS_Camera) return 0;
	if (c->handle == 0)
	{
		drawing_open();
		c->handle = render_camera_create();
		if (c->handle == 0) muse_warn_once("cámara: el dibujo no la pudo crear", NULL);
		memset(&c->sent, 0xFF, sizeof(c->sent));
	}
	return c->handle;
}

// ---- Cielo. El dibujo no tiene un material de cielo: se dibuja un cubo alrededor de la cámara, que por su cola va primero.
static bool sky_draw(CameraData* c, MuseId material)
{
	static RMesh cube;
	MaterialData* m = muse_ref<MaterialData>(material);
	const RMaterial handle = m ? muse_material_handle(material) : 0;
	if (handle == 0 || shader_handle(m->shader) == 0 || !render_shader_supported(shader_handle(m->shader))) return false;
	if (render_material_pass_count(handle) != 1) { muse_warn_once("cielo de varios pases sin soporte: queda el color de fondo", NULL); return false; }
	if (cube == 0)
	{
		float v[8][3];
		for (int i = 0; i < 8; i++) for (int k = 0; k < 3; k++) v[i][k] = i >> k & 1 ? 1.0f : -1.0f;
		static const uint16_t faces[36] = { 0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4, 2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5 };
		const RSubMesh part = { 0, 36, 0, 0 };
		RMeshData d;
		memset(&d, 0, sizeof(d));
		d.vertices = v;
		d.stride = 12;
		d.vertex_count = 8;
		const RVertexChannel position = { 0, RVERTEX_FLOAT, 3, 0 };
		d.channels[RCHANNEL_POSITION] = position;
		d.indices = faces;
		d.index_count = 36;
		d.submeshes = &part;
		d.submesh_count = 1;
		for (int k = 0; k < 3; k++) d.bounds.extents[k] = 1;
		cube = render_mesh_create(0);
		if (cube == 0 || !render_mesh_set(cube, &d)) return false;
	}
	const float size = (c->state.near_clip + c->state.far_clip) * 0.5f;
	RMatrix at;
	memset(&at, 0, sizeof(at));
	at.m[0] = at.m[5] = at.m[10] = size;
	memcpy(at.m + 12, c->state.position, 12);
	at.m[15] = 1;
	int layer = 0;
	while (layer < 31 && !(c->state.culling_mask >> layer & 1)) layer++;
	render_draw_mesh(cube, &at, handle, layer, c->handle, 0, 0);
	return true;
}

static bool camera_send(CameraData* c, bool enabled)
{
	const RenderSettingsData* settings = render_settings();
	if (muse_camera_handle(c->id) == 0) return false;
	view_update(c);
	RCameraState s = c->state;
	s.enabled = enabled;
	s.target = muse_texture_handle(c->target);
	s.owner = (const void*)(intptr_t)c->id;
	s.depth_texture = c->depth_mode != 0;
	if (c->custom_projection || c->custom_aspect)
	{
		MuseMatrix4x4 p;
		projection_of(c, &p);
		s.custom_projection = 1;
		memcpy(&s.projection, &p, sizeof(p));
	}
	if (s.enabled && s.clear_flags == RCLEAR_SKYBOX && !(settings && sky_draw(c, settings->skybox))) s.clear_flags = RCLEAR_COLOR;
	if (memcmp(&s, &c->sent, sizeof(s)) != 0) { render_camera_set(c->handle, &s); c->sent = s; }
	MuseId effects[CAMERA_EFFECTS];
	const bool effect = c->game_object && camera_effects(c->game_object, effects) != 0;
	if (effect != c->sent_effect) render_camera_image_effect(c->handle, c->sent_effect = effect);
	c->dirty = false;
	return true;
}
void cameras_sync()
{
	for (uint32_t i = active_cameras.count; i-- > 0; )
	{
		CameraData* c = camera_at(i);
		if (c == NULL) { active_cameras.remove(i); continue; }
		camera_send(c, c->target_display == 0);      // no hay segunda pantalla
	}
}
// Camera.Render: una cámara ahora, encendida o no, con las demás piezas al día. Los lienzos salen como quedaron en el último fotograma.
static void camera_render_now(CameraData* c)
{
	const MuseId id = c->id, before = camera_current;
	drawing_open();
	materials_refresh();
	lights_sync();
	sorting_groups_sync();
	renderers_sync();
	if (!camera_send(c, true)) return;
	render_camera_render(c->handle);
	camera_current = before;
	c = muse_ref<CameraData>(id);
	if (c && !(c->running && c->target_display == 0)) camera_send(c, false);
}

// ---- Tipo Camera
static void construct_camera(MuseObject* o)
{
	CameraData* c = (CameraData*)o;
	RCameraState& s = c->state;
	c->enabled = true;
	s.clear_flags = RCLEAR_SKYBOX;
	s.background[0] = 0.192156866f; s.background[1] = 0.3019608f; s.background[2] = 0.474509835f;
	s.rect.w = s.rect.h = 1;
	s.field_of_view = 60;
	s.near_clip = 0.3f;
	s.far_clip = 1000;
	s.orthographic_size = 5;
	s.culling_mask = 0xFFFFFFFFu;
	s.allow_hdr = s.allow_msaa = 1;
	s.sort_axis[2] = 1;
	c->occlusion = true;
	c->target_eye = 3;
	c->rendering_path = -1;
	c->version = 0xFFFFFFFFu;
	c->state.world_to_camera.m[0] = c->state.world_to_camera.m[5] = c->state.world_to_camera.m[15] = 1;
	c->state.world_to_camera.m[10] = -1;
}
static bool read_camera(MuseObject* o, MuseReader* r)
{
	CameraData* c = (CameraData*)o;
	RCameraState& s = c->state;
	muse_behaviour_read(c, r);
	s.clear_flags = muse_read_i32(r);
	muse_read_floats(r, s.background, 4);
	muse_read_i32(r);                                // modo de proyección: física o no; en los datos el campo de visión ya va resuelto
	muse_read_i32(r); muse_read_align(r);
	read_skip(r, 20);
	muse_read_floats(r, &s.rect.x, 4);
	s.near_clip = muse_read_f32(r);
	s.far_clip = muse_read_f32(r);
	s.field_of_view = muse_read_f32(r);
	s.orthographic = muse_read_bool(r); muse_read_align(r);
	s.orthographic_size = muse_read_f32(r);
	s.depth = muse_read_f32(r);
	s.culling_mask = muse_read_u32(r);
	c->rendering_path = muse_read_i32(r);
	c->target = muse_read_reference(r);
	c->target_display = muse_read_i32(r);
	c->target_eye = muse_read_i32(r);
	s.allow_hdr = muse_read_bool(r);
	s.allow_msaa = muse_read_bool(r);
	c->dynamic_resolution = muse_read_bool(r);
	muse_read_bool(r);
	c->occlusion = muse_read_bool(r); muse_read_align(r);
	read_skip(r, 8);
	return !r->failed;
}
static void clone_camera(MuseObject* to, const MuseObject* from, const MuseRemap* remap)
{
	CameraData* c = (CameraData*)to;
	const CameraData* s = (const CameraData*)from;
	memcpy((char*)c + sizeof(MuseBehaviour), (const char*)s + sizeof(MuseBehaviour), sizeof(*c) - sizeof(MuseBehaviour));
	c->enabled = s->enabled;
	c->handle = 0;
	c->sent_effect = false;
	c->version = 0xFFFFFFFFu;
	(void)remap;                                     // solo apunta a una textura, que es de fuera
}
static void activate_camera(MuseObject* o, bool active)
{
	CameraData* c = (CameraData*)o;
	list_set(&active_cameras, c->id, active);
	if (active || c->handle == 0) return;
	RCameraState s = c->sent;
	s.enabled = 0;
	render_camera_set(c->handle, &s);
	c->sent = s;
}
static void visit_camera(MuseObject* o, MuseVisitor* v) { muse_visit(v, ((CameraData*)o)->target); }
static void destruct_camera(MuseObject* o)
{
	CameraData* c = (CameraData*)o;
	list_set(&active_cameras, c->id, false);
	if (c->handle) render_camera_destroy(c->handle);
	c->handle = 0;
}

// ---- Luces
struct LightData : MuseBehaviour
{
	int32_t kind, shadows, render_mode, culling_mask;
	MuseColor color;
	float intensity, range, spot_angle, inner_angle, shadow_strength, shadow_bias, shadow_normal_bias, shadow_near, bounce;
	MuseLightBakingOutput baking;
};
static void construct_light(MuseObject* o)
{
	LightData* l = (LightData*)o;
	l->enabled = true;
	l->kind = 2;                                     // punto, como en Unity
	l->color.r = l->color.g = l->color.b = l->color.a = l->intensity = l->bounce = l->shadow_strength = 1;
	l->range = 10;
	l->spot_angle = 30;
	l->inner_angle = 21.80208f;
	l->shadow_bias = 0.05f;
	l->shadow_normal_bias = 0.4f;
	l->shadow_near = 0.2f;
	l->culling_mask = -1;
	l->baking.probeOcclusionLightIndex = l->baking.occlusionMaskChannel = -1;
	l->baking.lightmapBakeType = 4;
}
static bool read_light(MuseObject* o, MuseReader* r)
{
	LightData* l = (LightData*)o;
	muse_behaviour_read(l, r);
	l->kind = muse_read_i32(r);
	muse_read_i32(r);
	l->color = read_color(r);
	l->intensity = muse_read_f32(r);
	l->range = muse_read_f32(r);
	l->spot_angle = muse_read_f32(r);
	l->inner_angle = muse_read_f32(r);
	muse_read_f32(r);
	l->shadows = muse_read_i32(r);
	read_skip(r, 8);
	l->shadow_strength = muse_read_f32(r);
	l->shadow_bias = muse_read_f32(r);
	l->shadow_normal_bias = muse_read_f32(r);
	l->shadow_near = muse_read_f32(r);
	read_skip(r, 64); muse_read_bool(r); muse_read_align(r);
	muse_read_reference(r);
	muse_read_bool(r); muse_read_align(r);
	l->baking.probeOcclusionLightIndex = muse_read_i32(r);
	l->baking.occlusionMaskChannel = muse_read_i32(r);
	l->baking.lightmapBakeType = muse_read_i32(r);
	l->baking.mixedLightingMode = muse_read_i32(r);
	l->baking.isBaked = muse_read_bool(r); muse_read_align(r);
	muse_read_reference(r);
	l->render_mode = muse_read_i32(r);
	l->culling_mask = muse_read_i32(r);
	read_skip(r, 12 + 8);
	l->bounce = muse_read_f32(r);
	muse_read_f32(r);
	muse_read_bool(r); muse_read_align(r);
	read_skip(r, 16);
	muse_read_bool(r); muse_read_align(r);
	return !r->failed;
}
static void clone_light(MuseObject* to, const MuseObject* from, const MuseRemap*)
{
	memcpy((char*)to + sizeof(MuseBehaviour), (const char*)from + sizeof(MuseBehaviour), sizeof(LightData) - sizeof(MuseBehaviour));
	((LightData*)to)->enabled = ((const LightData*)from)->enabled;
}
static void activate_light(MuseObject* o, bool active) { list_set(&active_lights, o->id, active); }
static void destruct_light(MuseObject* o) { list_set(&active_lights, o->id, false); }

// ---- RenderSettings
RenderSettingsData* render_settings()
{
	const MuseSceneInfo* s = muse_scene_active();
	return s ? muse_ref<RenderSettingsData>(s->render_settings) : NULL;
}
static bool read_settings(MuseObject* o, MuseReader* r)
{
	RenderSettingsData* s = (RenderSettingsData*)o;
	s->fog = muse_read_bool(r); muse_read_align(r);
	s->fog_color = read_color(r);
	s->fog_mode = muse_read_i32(r);
	s->fog_density = muse_read_f32(r);
	s->fog_start = muse_read_f32(r);
	s->fog_end = muse_read_f32(r);
	s->ambient_sky = read_color(r);
	s->ambient_equator = read_color(r);
	s->ambient_ground = read_color(r);
	s->ambient_intensity = muse_read_f32(r);
	s->ambient_mode = muse_read_i32(r); muse_read_align(r);
	s->subtractive = read_color(r);
	s->skybox = muse_read_reference(r);
	read_skip(r, 12);
	muse_read_reference(r); muse_read_reference(r);
	read_skip(r, 12);
	s->reflection_intensity = muse_read_f32(r);
	muse_read_reference(r);
	muse_read_floats(r, &s->probe.shr0, 27);
	muse_read_reference(r);
	s->sun = muse_read_reference(r);
	read_skip(r, 16);
	muse_read_bool(r);                               // el objeto acaba aquí, sin relleno
	if (s->fog) muse_warn_once("niebla activada: el dibujo no la aplica", NULL);
	return !r->failed;
}
static void visit_settings(MuseObject* o, MuseVisitor* v) { RenderSettingsData* s = (RenderSettingsData*)o; muse_visit(v, s->skybox); muse_visit(v, s->sun); }

void lights_sync()
{
	static RLightState sent[8];
	static RVec4 sent_ambient[7];
	static uint32_t sent_count;
	static bool once;
	RLightState l[8];
	RVec4 ambient[7];
	memset(l, 0, sizeof(l));
	memset(ambient, 0, sizeof(ambient));
	uint32_t n = 0;
	for (uint32_t i = 0; i < active_lights.count && n < 8; i++)
	{
		LightData* d = muse_ref<LightData>(active_lights[i]);
		if (d == NULL || d->game_object == NULL || d->intensity <= 0 || d->baking.isBaked) continue;
		RLightState& o = l[n++];
		MuseVector3 p;
		MuseQuaternion q;
		muse_transform_world_pose(d->game_object->transform, &p, &q);
		const MuseVector3 z = { 0, 0, 1 };
		MuseVector3 f;
		muse_quaternion_rotate(&q, &z, &f);
		o.type = d->kind;
		for (int k = 0; k < 3; k++) o.color[k] = (&d->color.r)[k] * d->intensity;
		o.color[3] = d->intensity;
		memcpy(o.position, &p, 12);
		memcpy(o.forward, &f, 12);
		o.range = d->range;
		o.spot_angle = d->spot_angle;
		o.culling_mask = d->culling_mask;
		o.importance = d->render_mode;
	}
	if (const RenderSettingsData* s = render_settings())
	{
		// Armónicos de Unity a las siete constantes de los sombreadores (unity_SHAr a unity_SHC).
		const float* h = &s->probe.shr0;
		bool any = false;
		for (int i = 0; i < 27; i++) any = any || h[i] != 0;
		for (int c = 0; c < 3; c++, h += 9)
		{
			const RVec4 a = { h[3], h[1], h[2], h[0] - h[6] }, b = { h[4], h[5], 3 * h[6], h[7] };
			ambient[c] = a;
			ambient[c + 3] = b;
			(&ambient[6].x)[c] = h[8];
			if (!any) ambient[c].w = (&s->ambient_sky.r)[c];           // sin sonda horneada queda el color del cielo
		}
	}
	if (once && n == sent_count && memcmp(l, sent, sizeof(l)) == 0 && memcmp(ambient, sent_ambient, sizeof(ambient)) == 0) return;
	render_lights_set(l, n, ambient);
	memcpy(sent, l, sizeof(l));
	memcpy(sent_ambient, ambient, sizeof(ambient));
	sent_count = n;
	once = true;
}

// ---- Objetos que se leen enteros y no se usan: Avatar, ComputeShader, FlareLayer, LightmapSettings, LightProbes
struct PlainData : MuseBehaviour {};
static bool read_plain(MuseObject* o, MuseReader* r)
{
	const uint32_t root = schema_root(o->type->schema);
	if (root == 0xFFFFFFFFu) return false;
	schema_fields(r, root, [&](const char* field, uint32_t) -> bool
	{
		if (strcmp(field, "m_Name") != 0 || o->name) return false;
		o->name = muse_read_string(r, MUSE_MEM_MISC);
		return true;
	});
	return !r->failed;
}

enum { BEHAVIOUR = MUSE_TYPE_COMPONENT | MUSE_TYPE_ENABLED };
#define CORE "UnityEngine.CoreModule", "UnityEngine"
static MuseTypeInfo type_camera = { MUSE_CLASS_Camera, "Camera", NULL, sizeof(CameraData), BEHAVIOUR, CORE, 0x0dd474c2da5d82e7ull, construct_camera, read_camera, NULL, clone_camera, activate_camera, visit_camera, destruct_camera };
static MuseTypeInfo type_light = { MUSE_CLASS_Light, "Light", NULL, sizeof(LightData), BEHAVIOUR, CORE, 0x717d1da13d812ee0ull, construct_light, read_light, NULL, clone_light, activate_light, NULL, destruct_light };
static MuseTypeInfo type_settings = { MUSE_CLASS_RenderSettings, "RenderSettings", NULL, sizeof(RenderSettingsData), MUSE_TYPE_SETTINGS, CORE, 0xc0cb52d118fdcd1dull, NULL, read_settings, NULL, NULL, NULL, visit_settings, NULL };
static MuseTypeInfo type_lightmaps = { MUSE_CLASS_LightmapSettings, "LightmapSettings", NULL, sizeof(PlainData), MUSE_TYPE_SETTINGS, CORE, 0xf332be2f94970c41ull, NULL, read_plain, NULL, NULL, NULL, NULL, NULL };
static MuseTypeInfo type_probes = { MUSE_CLASS_LightProbes, "LightProbes", NULL, sizeof(PlainData), MUSE_TYPE_ASSET, CORE, 0x5eb793ae6e426f57ull, NULL, read_plain, NULL, NULL, NULL, NULL, NULL };
static MuseTypeInfo type_compute = { MUSE_CLASS_ComputeShader, "ComputeShader", NULL, sizeof(PlainData), MUSE_TYPE_ASSET, CORE, 0x5ee9e8a04c4fa20aull, NULL, read_plain, NULL, NULL, NULL, NULL, NULL };
static MuseTypeInfo type_avatar = { CLASS_Avatar, "Avatar", NULL, sizeof(PlainData), MUSE_TYPE_ASSET, "UnityEngine.AnimationModule", "UnityEngine", 0xe8e5a98a1929c31cull, NULL, read_plain, NULL, NULL, NULL, NULL, NULL };
static MuseTypeInfo type_flares = { MUSE_CLASS_FlareLayer, "FlareLayer", NULL, sizeof(PlainData), BEHAVIOUR, CORE, 0xc83b93910f490b73ull, NULL, read_plain, NULL, NULL, NULL, NULL, NULL };
void camera_types()
{
	type_add(&type_camera, MUSE_CLASS_Behaviour);
	type_add(&type_light, MUSE_CLASS_Behaviour);
	type_add(&type_flares, MUSE_CLASS_Behaviour);
	MuseTypeInfo* rest[] = { &type_settings, &type_lightmaps, &type_probes, &type_compute, &type_avatar };
	for (MuseTypeInfo* t : rest) type_add(t, MUSE_CLASS_Object);
}

// ---- Llamadas de Camera
static CameraData* self_camera(Il2CppObject* self) { return muse_self<CameraData>(self); }
#define CAMERA_FLOAT(name, field) float muse_Camera_get_##name(Il2CppObject* self) { return self_camera(self)->state.field; } void muse_Camera_set_##name(Il2CppObject* self, float value) { self_camera(self)->state.field = value; }
extern "C" {
CAMERA_FLOAT(farClipPlane, far_clip) CAMERA_FLOAT(nearClipPlane, near_clip) CAMERA_FLOAT(fieldOfView, field_of_view) CAMERA_FLOAT(orthographicSize, orthographic_size)
float muse_Camera_get_depth(Il2CppObject* self) { return self_camera(self)->state.depth; }
float muse_Camera_get_aspect(Il2CppObject* self) { return aspect_of(self_camera(self)); }
void muse_Camera_set_aspect(Il2CppObject* self, float value) { CameraData* c = self_camera(self); c->custom_aspect = true; c->aspect = value; }
bool muse_Camera_get_orthographic(Il2CppObject* self) { return self_camera(self)->state.orthographic; }
void muse_Camera_set_orthographic(Il2CppObject* self, bool value) { self_camera(self)->state.orthographic = value; }
void muse_Camera_set_allowHDR(Il2CppObject* self, bool value) { self_camera(self)->state.allow_hdr = value; }
void muse_Camera_Render(Il2CppObject* self) { camera_render_now(self_camera(self)); }
bool muse_Camera_get_allowHDR(Il2CppObject* self) { return self_camera(self)->state.allow_hdr; }
bool muse_Camera_get_allowMSAA(Il2CppObject* self) { return self_camera(self)->state.allow_msaa; }
bool muse_Camera_get_allowDynamicResolution(Il2CppObject* self) { return self_camera(self)->dynamic_resolution; }
int32_t muse_Camera_get_clearFlags(Il2CppObject* self) { return self_camera(self)->state.clear_flags; }
int32_t muse_Camera_get_cullingMask(Il2CppObject* self) { return self_camera(self)->state.culling_mask; }
int32_t muse_Camera_get_eventMask(Il2CppObject* self) { self_camera(self); return -1; }                     // no hay quien la cambie
int32_t muse_Camera_get_cameraType(Il2CppObject* self) { self_camera(self); return 1; }                      // CameraType.Game
int32_t muse_Camera_get_actualRenderingPath(Il2CppObject* self) { self_camera(self); return 1; }             // Forward: la única vía
bool muse_Camera_get_stereoEnabled(Il2CppObject* self) { self_camera(self); return false; }
int32_t muse_Camera_get_stereoTargetEye(Il2CppObject* self) { return self_camera(self)->target_eye; }
int32_t muse_Camera_get_targetDisplay(Il2CppObject* self) { return self_camera(self)->target_display; }
int32_t muse_Camera_get_opaqueSortMode(Il2CppObject* self) { self_camera(self); return 0; }
int32_t muse_Camera_get_transparencySortMode(Il2CppObject* self) { return self_camera(self)->state.sort_mode; }
int32_t muse_Camera_get_depthTextureMode(Il2CppObject* self) { return self_camera(self)->depth_mode; }
void muse_Camera_set_depthTextureMode(Il2CppObject* self, int32_t value) { self_camera(self)->depth_mode = value; }
void muse_Camera_get_backgroundColor_Injected(Il2CppObject* self, MuseColor* ret) { memcpy(ret, self_camera(self)->state.background, 16); }
void muse_Camera_set_backgroundColor_Injected(Il2CppObject* self, MuseColor* value) { memcpy(self_camera(self)->state.background, value, 16); }
void muse_Camera_get_rect_Injected(Il2CppObject* self, MuseRect* ret) { memcpy(ret, &self_camera(self)->state.rect, 16); }
void muse_Camera_set_rect_Injected(Il2CppObject* self, MuseRect* value) { memcpy(&self_camera(self)->state.rect, value, 16); }
void muse_Camera_get_pixelRect_Injected(Il2CppObject* self, MuseRect* ret) { pixel_rect(self_camera(self), ret); }
void muse_Camera_set_pixelRect_Injected(Il2CppObject* self, MuseRect* value)
{
	CameraData* c = self_camera(self);
	float w, h;
	target_size(c, &w, &h);
	const RRect r = { value->m_XMin / w, value->m_YMin / h, value->m_Width / w, value->m_Height / h };
	c->state.rect = r;
}
int32_t muse_Camera_get_pixelWidth(Il2CppObject* self) { MuseRect r; pixel_rect(self_camera(self), &r); return (int32_t)r.m_Width; }
int32_t muse_Camera_get_pixelHeight(Il2CppObject* self) { MuseRect r; pixel_rect(self_camera(self), &r); return (int32_t)r.m_Height; }
Il2CppObject* muse_Camera_get_targetTexture(Il2CppObject* self) { return muse_managed_id(self_camera(self)->target); }
void muse_Camera_set_targetTexture(Il2CppObject* self, Il2CppObject* value)
{
	CameraData* c = self_camera(self);
	c->target = muse_id(muse_argument<TextureData>(value));
	// Un guion puede cambiarlo en OnPreRender, con la cámara ya en marcha: vale para ese mismo dibujo.
	const RTexture now = muse_texture_handle(c->target);
	if (c->handle != 0 && now != c->sent.target) { c->sent.target = now; render_camera_set(c->handle, &c->sent); }
}
void muse_Camera_get_worldToCameraMatrix_Injected(Il2CppObject* self, MuseMatrix4x4* ret) { muse_camera_matrices(self_camera(self), ret, NULL); }
void muse_Camera_get_cameraToWorldMatrix_Injected(Il2CppObject* self, MuseMatrix4x4* ret) { MuseMatrix4x4 m; muse_camera_matrices(self_camera(self), &m, NULL); muse_matrix_inverse(ret, &m); }
void muse_Camera_set_worldToCameraMatrix_Injected(Il2CppObject* self, MuseMatrix4x4* value) { CameraData* c = self_camera(self); view_update(c); c->custom_view = true; memcpy(&c->state.world_to_camera, value, sizeof(RMatrix)); }
void muse_Camera_ResetWorldToCameraMatrix(Il2CppObject* self) { CameraData* c = self_camera(self); c->custom_view = false; c->version = 0xFFFFFFFFu; }
void muse_Camera_get_projectionMatrix_Injected(Il2CppObject* self, MuseMatrix4x4* ret) { projection_of(self_camera(self), ret); }
void muse_Camera_set_projectionMatrix_Injected(Il2CppObject* self, MuseMatrix4x4* value) { CameraData* c = self_camera(self); c->custom_projection = true; c->projection = *value; }
void muse_Camera_ResetProjectionMatrix(Il2CppObject* self) { CameraData* c = self_camera(self); c->custom_projection = c->custom_unjittered = false; }
void muse_Camera_get_nonJitteredProjectionMatrix_Injected(Il2CppObject* self, MuseMatrix4x4* ret) { CameraData* c = self_camera(self); if (c->custom_unjittered) *ret = c->unjittered; else projection_of(c, ret); }
void muse_Camera_set_nonJitteredProjectionMatrix_Injected(Il2CppObject* self, MuseMatrix4x4* value) { CameraData* c = self_camera(self); c->custom_unjittered = true; c->unjittered = *value; }
void muse_Camera_set_useJitteredProjectionMatrixForTransparentRendering(Il2CppObject* self, bool value) { self_camera(self); if (!value) muse_warn_once("Camera: los transparentes usan siempre la proyección de la cámara", NULL); }

void muse_Camera_ScreenPointToRay_Injected(Il2CppObject* self, MuseVector2* pos, int32_t eye, MuseRay* ret) { muse_camera_screen_ray(self_camera(self), pos, ret); }
void muse_Camera_ScreenToViewportPoint_Injected(Il2CppObject* self, MuseVector3* position, MuseVector3* ret)
{
	MuseRect r;
	pixel_rect(self_camera(self), &r);
	const MuseVector3 p = *position;
	ret->x = r.m_Width > 0 ? (p.x - r.m_XMin) / r.m_Width : 0;
	ret->y = r.m_Height > 0 ? (p.y - r.m_YMin) / r.m_Height : 0;
	ret->z = p.z;
}
void muse_Camera_ScreenToWorldPoint_Injected(Il2CppObject* self, MuseVector3* position, int32_t eye, MuseVector3* ret)
{
	CameraData* c = self_camera(self);
	const MuseVector3 p = *position;
	MuseVector3 a, b;
	float da, db;
	memcpy(ret, c->state.position, 12);
	if (!unproject(c, p.x, p.y, &a, &b, &da, &db) || da == db) return;
	const float t = (p.z - da) / (db - da);
	for (int i = 0; i < 3; i++) (&ret->x)[i] = (&a.x)[i] + ((&b.x)[i] - (&a.x)[i]) * t;
}
void muse_Camera_WorldToScreenPoint_Injected(Il2CppObject* self, MuseVector3* position, int32_t eye, MuseVector3* ret)
{
	CameraData* c = self_camera(self);
	MuseMatrix4x4 view, projection;
	muse_camera_matrices(c, &view, &projection);
	const float p[4] = { position->x, position->y, position->z, 1 };
	float v[4], o[4];
	multiply4(&view, p, v);
	multiply4(&projection, v, o);
	MuseRect r;
	pixel_rect(c, &r);
	const float w = o[3] != 0 ? 1 / o[3] : 0;
	ret->x = r.m_XMin + (o[0] * w + 1) * 0.5f * r.m_Width;
	ret->y = r.m_YMin + (o[1] * w + 1) * 0.5f * r.m_Height;
	ret->z = -v[2];
}
// Los de la ventana de la cámara, de 0 a 1, pasan por los de la pantalla.
void muse_Camera_ViewportToWorldPoint_Injected(Il2CppObject* self, MuseVector3* position, int32_t eye, MuseVector3* ret)
{
	MuseRect r;
	pixel_rect(self_camera(self), &r);
	MuseVector3 p = { r.m_XMin + position->x * r.m_Width, r.m_YMin + position->y * r.m_Height, position->z };
	muse_Camera_ScreenToWorldPoint_Injected(self, &p, eye, ret);
}
void muse_Camera_WorldToViewportPoint_Injected(Il2CppObject* self, MuseVector3* position, int32_t eye, MuseVector3* ret)
{
	MuseVector3 p;
	muse_Camera_WorldToScreenPoint_Injected(self, position, eye, &p);
	muse_Camera_ScreenToViewportPoint_Injected(self, &p, ret);
}
void muse_Camera_ViewportPointToRay_Injected(Il2CppObject* self, MuseVector2* pos, int32_t, MuseRay* ret)
{
	CameraData* c = self_camera(self);
	MuseRect r;
	pixel_rect(c, &r);
	const MuseVector2 p = { r.m_XMin + pos->x * r.m_Width, r.m_YMin + pos->y * r.m_Height };
	muse_camera_screen_ray(c, &p, ret);
}
int32_t muse_Camera_GetAllCamerasCount() { return active_cameras.count; }
int32_t muse_Camera_GetAllCamerasImpl(Il2CppArray* cam)
{
	const uint32_t room = cam ? il2cpp_array_length(cam) : 0;
	uint32_t n = 0;
	for (uint32_t i = 0; i < active_cameras.count && n < room; i++) if (CameraData* c = camera_at(i)) il2cpp_gc_wbarrier_set_field((Il2CppObject*)cam, (void**)&muse_items<Il2CppObject*>(cam)[n++], muse_managed(c));
	return n;
}
Il2CppObject* muse_Camera_get_main() { return muse_managed(muse_camera_main()); }
Il2CppObject* muse_Camera_get_current() { return muse_managed_id(camera_current); }

// ---- Llamadas de Light y RenderSettings
#define LIGHT(self) muse_self<LightData>(self)
void muse_Light_get_color_Injected(Il2CppObject* self, MuseColor* ret) { *ret = LIGHT(self)->color; }
void muse_Light_set_color_Injected(Il2CppObject* self, MuseColor* value) { LIGHT(self)->color = *value; }
float muse_Light_get_intensity(Il2CppObject* self) { return LIGHT(self)->intensity; }
void muse_Light_set_intensity(Il2CppObject* self, float value) { LIGHT(self)->intensity = value; }
void muse_Light_get_bakingOutput_Injected(Il2CppObject* self, MuseLightBakingOutput* ret) { *ret = LIGHT(self)->baking; }
float muse_Light_get_bounceIntensity(Il2CppObject* self) { return LIGHT(self)->bounce; }
float muse_Light_get_innerSpotAngle(Il2CppObject* self) { return LIGHT(self)->inner_angle; }
float muse_Light_get_range(Il2CppObject* self) { return LIGHT(self)->range; }
float muse_Light_get_shadowBias(Il2CppObject* self) { return LIGHT(self)->shadow_bias; }
float muse_Light_get_shadowNearPlane(Il2CppObject* self) { return LIGHT(self)->shadow_near; }
float muse_Light_get_shadowNormalBias(Il2CppObject* self) { return LIGHT(self)->shadow_normal_bias; }
float muse_Light_get_shadowStrength(Il2CppObject* self) { return LIGHT(self)->shadow_strength; }
int32_t muse_Light_get_shadows(Il2CppObject* self) { return LIGHT(self)->shadows; }
float muse_Light_get_spotAngle(Il2CppObject* self) { return LIGHT(self)->spot_angle; }
int32_t muse_Light_get_type(Il2CppObject* self) { return LIGHT(self)->kind; }
void muse_Light_set_range(Il2CppObject* self, float value) { LIGHT(self)->range = value; }
void muse_Light_set_shadowBias(Il2CppObject* self, float value) { LIGHT(self)->shadow_bias = value; }
void muse_Light_set_shadowStrength(Il2CppObject* self, float value) { LIGHT(self)->shadow_strength = value; }
void muse_Light_set_spotAngle(Il2CppObject* self, float value) { LIGHT(self)->spot_angle = value; }

void muse_RenderSettings_get_ambientProbe_Injected(MuseSphericalHarmonicsL2* ret) { const RenderSettingsData* s = render_settings(); if (s) *ret = s->probe; else memset(ret, 0, sizeof(*ret)); }
bool muse_RenderSettings_get_fog() { const RenderSettingsData* s = render_settings(); return s && s->fog; }
void muse_RenderSettings_get_fogColor_Injected(MuseColor* ret) { const RenderSettingsData* s = render_settings(); if (s) *ret = s->fog_color; else memset(ret, 0, sizeof(*ret)); }
float muse_RenderSettings_get_fogDensity() { const RenderSettingsData* s = render_settings(); return s ? s->fog_density : 0; }
float muse_RenderSettings_get_fogEndDistance() { const RenderSettingsData* s = render_settings(); return s ? s->fog_end : 0; }
int32_t muse_RenderSettings_get_fogMode() { const RenderSettingsData* s = render_settings(); return s ? s->fog_mode : 0; }
float muse_RenderSettings_get_fogStartDistance() { const RenderSettingsData* s = render_settings(); return s ? s->fog_start : 0; }
float muse_RenderSettings_get_reflectionIntensity() { const RenderSettingsData* s = render_settings(); return s ? s->reflection_intensity : 0; }
Il2CppObject* muse_RenderSettings_get_skybox() { const RenderSettingsData* s = render_settings(); return s ? muse_managed_id(s->skybox) : NULL; }
void muse_RenderSettings_get_subtractiveShadowColor_Injected(MuseColor* ret) { const RenderSettingsData* s = render_settings(); if (s) *ret = s->subtractive; else memset(ret, 0, sizeof(*ret)); }
Il2CppObject* muse_RenderSettings_get_sun()
{
	const RenderSettingsData* s = render_settings();
	if (s && muse_ref<MuseObject>(s->sun)) return muse_managed_id(s->sun);
	LightData* best = NULL;                          // sin una elegida, la direccional más intensa
	for (uint32_t i = 0; i < active_lights.count; i++) { LightData* l = muse_ref<LightData>(active_lights[i]); if (l && l->kind == 1 && (best == NULL || l->intensity > best->intensity)) best = l; }
	return muse_managed(best);
}
}
