// Sprite y SpriteAtlas.
#include "render.h"

static void sprite_uvs(SpriteData* s)
{
	const MuseTexture* t = muse_ref<MuseTexture>(s->texture);
	if (t == NULL || t->width == 0 || t->height == 0) return;
	const float w = 1.0f / t->width, h = 1.0f / t->height;
	const MuseRect& r = s->texture_rect;
	const MuseVector4 outer = { r.m_XMin * w, r.m_YMin * h, (r.m_XMin + r.m_Width) * w, (r.m_YMin + r.m_Height) * h };
	// El borde se mide sobre el rectángulo entero, que empieza donde diga el recorte.
	const float x = r.m_XMin - s->texture_offset.x, y = r.m_YMin - s->texture_offset.y;
	const MuseVector4 inner = { (x + s->border.x) * w, (y + s->border.y) * h, (x + s->rect.m_Width - s->border.z) * w, (y + s->rect.m_Height - s->border.w) * h };
	// En los datos las coordenadas de textura van a cero: se sacan de la posición con esta transformación.
	const MuseVector4& k = s->transform;
	for (uint32_t i = 0; i < s->vertices.count; i++) { s->uv[i].x = (s->vertices[i].x * k.x + k.y) * w; s->uv[i].y = (s->vertices[i].y * k.z + k.w) * h; }
	s->outer_uv = outer;
	s->inner_uv = inner;
}
static void sprite_bounds(SpriteData* s)
{
	const float k = s->pixels_per_unit > 0 ? 1 / s->pixels_per_unit : 0, w = s->rect.m_Width * k, h = s->rect.m_Height * k;
	const MuseBounds b = { { w * 0.5f - s->pivot.x * k, h * 0.5f - s->pivot.y * k, 0 }, { w * 0.5f, h * 0.5f, 0.1f } };
	s->bounds = b;
}

RMesh sprite_mesh(SpriteData* s)
{
	if (s->mesh || s->vertices.count == 0) return s->mesh;
	if (s->texture && muse_ref<MuseTexture>(s->texture) == NULL) return 0;       // aún sin cargar: sin su tamaño no hay coordenadas
	sprite_uvs(s);
	drawing_open();
	struct Vertex { float x, y, z, u, v; };
	Vertex* v = (Vertex*)muse_alloc(s->vertices.count * sizeof(Vertex), MUSE_MEM_MESH);
	for (uint32_t i = 0; i < s->vertices.count; i++) { v[i].x = s->vertices[i].x; v[i].y = s->vertices[i].y; v[i].u = s->uv[i].x; v[i].v = s->uv[i].y; }
	const RSubMesh part = { 0, s->triangles.count, 0, 0 };
	RMeshData d;
	memset(&d, 0, sizeof(d));
	d.vertices = v;
	d.stride = sizeof(Vertex);
	d.vertex_count = s->vertices.count;
	const RVertexChannel position = { 0, RVERTEX_FLOAT, 3, 0 }, uv = { 12, RVERTEX_FLOAT, 2, 0 };
	d.channels[RCHANNEL_POSITION] = position;
	d.channels[RCHANNEL_UV0] = uv;
	d.indices = s->triangles.data;
	d.index_count = s->triangles.count;
	d.submeshes = &part;
	d.submesh_count = 1;
	memcpy(&d.bounds, &s->bounds, sizeof(d.bounds));
	s->mesh = render_mesh_create(0);
	if (s->mesh == 0 || !render_mesh_set(s->mesh, &d)) muse_warn_once("sprite: el dibujo rechazó su malla", NULL);
	resource_epoch++;
	muse_free(v);
	return s->mesh;
}

static bool read_sprite(MuseObject* o, MuseReader* r)
{
	SpriteData* s = (SpriteData*)o;
	s->name = muse_read_string(r, MUSE_MEM_MESH);
	s->rect = read_rect(r);
	read_skip(r, 8);                                 // m_Offset: se deduce del pivote
	s->border = read_vector4(r);
	s->pixels_per_unit = muse_read_f32(r);
	const MuseVector2 pivot = read_vector2(r);       // de 0 a 1; C# lo pide en píxeles
	s->pivot.x = pivot.x * s->rect.m_Width;
	s->pivot.y = pivot.y * s->rect.m_Height;
	muse_read_u32(r);
	muse_read_bool(r); muse_read_align(r);
	read_skip(r, 24);                                // clave dentro del atlas
	for (uint32_t n = muse_read_count(r, 4); n--; ) read_skip_bytes(r);
	muse_read_align(r);
	muse_read_reference(r);
	muse_read_align(r);

	s->texture = muse_read_reference(r);
	s->alpha_texture = muse_read_reference(r);
	for (uint32_t n = muse_read_count(r, 16); n--; ) { muse_read_reference(r); read_skip_bytes(r); }
	const uint32_t parts = muse_read_count(r, 48);
	read_skip(r, parts * 48);
	const uint32_t index_bytes = muse_read_count(r, 1);
	const uint8_t* indices = r->data + r->at;
	read_skip(r, index_bytes); muse_read_align(r);
	const uint32_t vertices = muse_read_u32(r);
	RVertexChannel serial[16];
	uint32_t channels = 0;
	for (uint32_t n = muse_read_count(r, 4); n--; )
	{
		RVertexChannel c;
		c.stream = muse_read_u8(r); c.offset = muse_read_u8(r); c.format = muse_read_u8(r); c.dimension = muse_read_u8(r);
		if (channels < 16) serial[channels++] = c;
	}
	muse_read_align(r);
	const uint32_t vertex_bytes = muse_read_count(r, 1);
	const uint8_t* data = r->data + r->at;
	read_skip(r, vertex_bytes); muse_read_align(r);
	read_skip(r, muse_read_count(r, 64) * 64);
	s->texture_rect = read_rect(r);
	s->texture_offset = read_vector2(r);
	read_skip(r, 8);
	const uint32_t settings = muse_read_u32(r);
	s->transform = read_vector4(r);
	muse_read_f32(r);
	muse_read_align(r);
	for (uint32_t n = muse_read_count(r, 4); n--; ) read_skip(r, muse_read_count(r, 8) * 8);
	muse_read_align(r);
	for (uint32_t n = muse_read_count(r, 36); n--; ) { read_skip_bytes(r); read_skip(r, 36); }
	muse_read_align(r);
	if (r->failed) return false;

	// settingsRaw: bit 0 empaquetado, bit 1 modo, bits 2 a 5 giro, bit 6 tipo de malla.
	s->packed = settings & 1;
	s->packing_mode = settings >> 1 & 1;
	s->packing_rotation = settings >> 2 & 15;
	s->mesh_type = settings >> 6 & 1;
	MuseMesh shape;                                  // solo para juntar los flujos
	memset((void*)&shape, 0, sizeof(shape));
	mesh_interleave(&shape, serial, channels, data, vertex_bytes, vertices);
	if (shape.vertices)
	{
		s->vertices.resize(vertices, MUSE_MEM_MESH);
		s->uv.resize(vertices, MUSE_MEM_MESH);
		muse_mesh_channel(&shape, RCHANNEL_POSITION, &s->vertices[0].x, 2, 2);
		muse_free(shape.vertices);
		s->triangles.resize(index_bytes / 2, MUSE_MEM_MESH);
		if (index_bytes) memcpy(s->triangles.data, indices, index_bytes / 2 * 2);
	}
	sprite_bounds(s);
	return true;
}
static void awake_sprite(MuseObject* o, int) { sprite_uvs((SpriteData*)o); }
static void clone_sprite(MuseObject* to, const MuseObject* from, const MuseRemap*)
{
	SpriteData* s = (SpriteData*)to;
	const SpriteData* a = (const SpriteData*)from;
	memcpy((char*)s + sizeof(MuseObject), (const char*)a + sizeof(MuseObject), sizeof(SpriteData) - sizeof(MuseObject));
	s->mesh = 0;
	memset(&s->vertices, 0, sizeof(s->vertices)); memset(&s->uv, 0, sizeof(s->uv)); memset(&s->triangles, 0, sizeof(s->triangles));
	for (uint32_t i = 0; i < a->vertices.count; i++) { s->vertices.push(a->vertices[i], MUSE_MEM_MESH); s->uv.push(a->uv[i], MUSE_MEM_MESH); }
	for (uint32_t i = 0; i < a->triangles.count; i++) s->triangles.push(a->triangles[i], MUSE_MEM_MESH);
}
static void visit_sprite(MuseObject* o, MuseVisitor* v) { SpriteData* s = (SpriteData*)o; muse_visit(v, s->texture); muse_visit(v, s->alpha_texture); }
static void destruct_sprite(MuseObject* o)
{
	SpriteData* s = (SpriteData*)o;
	if (s->mesh) { render_mesh_destroy(s->mesh); resource_epoch++; s->mesh = 0; }
	s->vertices.clear(); s->uv.clear(); s->triangles.clear();
}

// En los datos no hay ningún SpriteAtlas: la clase existe para que C# la conozca y para uno futuro.
struct AtlasData : MuseObject { MuseArray<MuseId> sprites; };
static void visit_atlas(MuseObject* o, MuseVisitor* v) { AtlasData* a = (AtlasData*)o; for (uint32_t i = 0; i < a->sprites.count; i++) muse_visit(v, a->sprites[i]); }
static void destruct_atlas(MuseObject* o) { ((AtlasData*)o)->sprites.clear(); }

static MuseTypeInfo type_sprite = { MUSE_CLASS_Sprite, "Sprite", NULL, sizeof(SpriteData), MUSE_TYPE_ASSET, "UnityEngine.CoreModule", "UnityEngine", 0x12e543369c5ac109ull, NULL, read_sprite, awake_sprite, clone_sprite, NULL, visit_sprite, destruct_sprite };
static MuseTypeInfo type_atlas = { CLASS_SpriteAtlas, "SpriteAtlas", NULL, sizeof(AtlasData), MUSE_TYPE_ASSET, "UnityEngine.CoreModule", "UnityEngine.U2D", 0, NULL, NULL, NULL, NULL, NULL, visit_atlas, destruct_atlas };
void sprite_types()
{
	type_add(&type_sprite, MUSE_CLASS_Object);
	type_add(&type_atlas, MUSE_CLASS_Object);
}

static SpriteData* atlas_copy(MuseId id)
{
	SpriteData* from = muse_ref<SpriteData>(id);
	if (from == NULL) return NULL;
	SpriteData* s = (SpriteData*)muse_object_new(&type_sprite, 0);
	clone_sprite(s, from, NULL);
	muse_object_publish(s);
	char name[256];
	__builtin_snprintf(name, sizeof(name), "%s(Clone)", from->name ? from->name : "");
	muse_object_set_name(s, name);
	return s;
}

extern "C" {
Il2CppObject* muse_Sprite_CreateSprite_Injected(Il2CppObject* texture, MuseRect* rect, MuseVector2* pivot, float pixelsPerUnit, uint32_t extrude, int32_t meshType, MuseVector4* border, bool generateFallbackPhysicsShape)
{
	MuseTexture* t = muse_argument<MuseTexture>(texture);
	if (t == NULL) return NULL;
	if (rect->m_XMin < 0 || rect->m_YMin < 0 || rect->m_XMin + rect->m_Width > t->width + 0.01f || rect->m_YMin + rect->m_Height > t->height + 0.01f || pixelsPerUnit <= 0) muse_throw_argument("Sprite.Create: rect");
	SpriteData* s = (SpriteData*)muse_object_new(&type_sprite, 0);
	s->texture = t->id;
	s->rect = s->texture_rect = *rect;
	s->pivot.x = pivot->x * rect->m_Width;
	s->pivot.y = pivot->y * rect->m_Height;
	s->pixels_per_unit = pixelsPerUnit;
	s->border = *border;
	s->mesh_type = meshType;
	const float k = 1 / pixelsPerUnit;
	const MuseVector4 transform = { pixelsPerUnit, rect->m_XMin + s->pivot.x, pixelsPerUnit, rect->m_YMin + s->pivot.y };
	s->transform = transform;
	// El contorno ajustado solo recorta zonas transparentes; con un rectángulo la imagen es la misma.
	static const uint16_t order[6] = { 0, 1, 2, 2, 1, 3 };
	for (int i = 0; i < 4; i++)
	{
		const float x = i & 2 ? rect->m_Width : 0, y = i & 1 ? rect->m_Height : 0;
		const MuseVector2 v = { (x - s->pivot.x) * k, (y - s->pivot.y) * k }, uv = { 0, 0 };
		s->vertices.push(v, MUSE_MEM_MESH);
		s->uv.push(uv, MUSE_MEM_MESH);
	}
	for (int i = 0; i < 6; i++) s->triangles.push(order[i], MUSE_MEM_MESH);
	sprite_bounds(s);
	sprite_uvs(s);
	muse_object_publish(s);
	return muse_managed(s);
}
static SpriteData* uvs_of(Il2CppObject* self)        // la textura puede cambiar de tamaño (LoadImage) después de crear el sprite
{
	SpriteData* s = muse_self<SpriteData>(self);
	sprite_uvs(s);
	return s;
}
void muse_Sprite_GetInnerUVs_Injected(Il2CppObject* self, MuseVector4* ret) { *ret = uvs_of(self)->inner_uv; }
void muse_Sprite_GetOuterUVs_Injected(Il2CppObject* self, MuseVector4* ret) { *ret = uvs_of(self)->outer_uv; }
void muse_Sprite_GetPadding_Injected(Il2CppObject* self, MuseVector4* ret)
{
	SpriteData* s = muse_self<SpriteData>(self);
	const MuseVector4 v = { s->texture_offset.x, s->texture_offset.y, s->rect.m_Width - s->texture_rect.m_Width - s->texture_offset.x, s->rect.m_Height - s->texture_rect.m_Height - s->texture_offset.y };
	*ret = v;
}
int32_t muse_Sprite_GetPacked(Il2CppObject* self) { return muse_self<SpriteData>(self)->packed; }
int32_t muse_Sprite_GetPackingMode(Il2CppObject* self) { return muse_self<SpriteData>(self)->packing_mode; }
int32_t muse_Sprite_GetPackingRotation(Il2CppObject* self) { return muse_self<SpriteData>(self)->packing_rotation; }
void muse_Sprite_GetTextureRect_Injected(Il2CppObject* self, MuseRect* ret) { *ret = muse_self<SpriteData>(self)->texture_rect; }
Il2CppObject* muse_Sprite_get_associatedAlphaSplitTexture(Il2CppObject* self) { return muse_managed_id(muse_self<SpriteData>(self)->alpha_texture); }
void muse_Sprite_get_border_Injected(Il2CppObject* self, MuseVector4* ret) { *ret = muse_self<SpriteData>(self)->border; }
void muse_Sprite_get_bounds_Injected(Il2CppObject* self, MuseBounds* ret) { *ret = muse_self<SpriteData>(self)->bounds; }
void muse_Sprite_get_pivot_Injected(Il2CppObject* self, MuseVector2* ret) { *ret = muse_self<SpriteData>(self)->pivot; }
float muse_Sprite_get_pixelsPerUnit(Il2CppObject* self) { return muse_self<SpriteData>(self)->pixels_per_unit; }
void muse_Sprite_get_rect_Injected(Il2CppObject* self, MuseRect* ret) { *ret = muse_self<SpriteData>(self)->rect; }
Il2CppObject* muse_Sprite_get_texture(Il2CppObject* self) { return muse_managed_id(muse_self<SpriteData>(self)->texture); }
Il2CppArray* muse_Sprite_get_triangles(Il2CppObject* self) { SpriteData* s = muse_self<SpriteData>(self); return new_array<uint16_t>(il2cpp_class_from_name(il2cpp_get_corlib(), "System", "UInt16"), s->triangles.count, s->triangles.data); }
Il2CppArray* muse_Sprite_get_uv(Il2CppObject* self) { SpriteData* s = muse_self<SpriteData>(self); return new_array<MuseVector2>(core_class("UnityEngine", "Vector2"), s->uv.count, s->uv.data); }
Il2CppArray* muse_Sprite_get_vertices(Il2CppObject* self) { SpriteData* s = muse_self<SpriteData>(self); return new_array<MuseVector2>(core_class("UnityEngine", "Vector2"), s->vertices.count, s->vertices.data); }

// ---- SpriteAtlas
bool muse_SpriteAtlas_CanBindTo(Il2CppObject* self, Il2CppObject* sprite)
{
	AtlasData* a = muse_self<AtlasData>(self);
	const MuseId id = muse_id(muse_argument<MuseObject>(sprite));
	for (uint32_t i = 0; i < a->sprites.count; i++) if (a->sprites[i] == id) return id != 0;
	return false;
}
Il2CppObject* muse_SpriteAtlas_GetSprite(Il2CppObject* self, Il2CppString* name)
{
	AtlasData* a = muse_self<AtlasData>(self);
	char text[256];
	muse_string_utf8(name, text, sizeof(text));
	for (uint32_t i = 0; i < a->sprites.count; i++)
	{
		MuseObject* s = muse_ref<MuseObject>(a->sprites[i]);
		if (s && s->name && strcmp(s->name, text) == 0) return muse_managed(atlas_copy(s->id));
	}
	return NULL;
}
int32_t muse_SpriteAtlas_get_spriteCount(Il2CppObject* self) { return muse_self<AtlasData>(self)->sprites.count; }
int32_t muse_SpriteAtlas_GetSpritesScripting(Il2CppObject* self, Il2CppArray* sprites)
{
	AtlasData* a = muse_self<AtlasData>(self);
	const uint32_t room = sprites ? il2cpp_array_length(sprites) : 0;
	uint32_t n = 0;
	for (uint32_t i = 0; i < a->sprites.count && n < room; i++)
		if (SpriteData* s = atlas_copy(a->sprites[i])) il2cpp_gc_wbarrier_set_field((Il2CppObject*)sprites, (void**)&muse_items<Il2CppObject*>(sprites)[n++], muse_managed(s));
	return n;
}
void muse_SpriteAtlasManager_Register(Il2CppObject* spriteAtlas)
{
	if (muse_argument<AtlasData>(spriteAtlas)) muse_guard("SpriteAtlasManager.atlasRegistered", [&] { muse_call_SpriteAtlasManager_PostRegisteredAtlas(spriteAtlas); });
}
}
