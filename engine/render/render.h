// Privado de dibujo: datos que las clases guardan además de lo que declara muse_render.h y utilidades compartidas.
#pragma once
#include "muse_render.h"
#include "muse_bundle.h"
#include "muse_value.h"
#include "muse_ui.h"
#include "muse_icalls.gen.h"

// Clases que no salen en los datos de todos los juegos: su número va aquí para no depender de los encabezados generados.
enum { CLASS_RenderTexture = 84, CLASS_Avatar = 90, CLASS_TrailRenderer = 96, CLASS_Texture3D = 117, CLASS_LineRenderer = 120, CLASS_SkinnedMeshRenderer = 137, CLASS_SortingGroup = 210, CLASS_Texture2DArray = 187, CLASS_CubemapArray = 188, CLASS_ReflectionProbe = 215, CLASS_SpriteAtlas = 687078895 };

Il2CppClass* core_class(const char* space, const char* name);            // de UnityEngine.CoreModule
template<class T> inline Il2CppArray* new_array(Il2CppClass* element, uint32_t count, const T* from)
{
	Il2CppArray* a = (Il2CppArray*)il2cpp_array_new(element, count);
	if (from && count) memcpy(muse_items<T>(a), from, count * sizeof(T));
	return a;
}
inline RNameId name_of(Il2CppString* text) { char b[256]; muse_string_utf8(text, b, sizeof(b)); return render_name_id(b); }
inline const RMatrix* render_matrix(const MuseMatrix4x4* m) { return (const RMatrix*)m; }  // las dos van por columnas

// ---- Lectura guiada por el esquema, para los objetos con partes hondas que aquí no hacen falta.
uint32_t schema_root(uint64_t key);                  // primer nodo, 0xFFFFFFFF si falta
MubNode schema_node(uint32_t node);
void schema_skip(MuseReader* reader, uint32_t node);
// Recorre los hijos de una estructura. field devuelve true si consumió el campo; si no, se salta.
template<class F> void schema_fields(MuseReader* reader, uint32_t node, F field)
{
	const uint32_t end = node + schema_node(node).subtree;
	for (uint32_t i = node + 1; i < end && !reader->failed; i += schema_node(i).subtree)
		if (!field(schema_node(i).name, i)) schema_skip(reader, i);
}
inline MuseId read_component(MuseReader* r) { return muse_read_reference(r); }   // m_GameObject: lo une el dueño de la jerarquía
inline MuseRect read_rect(MuseReader* r) { MuseRect v; muse_read_floats(r, &v.m_XMin, 4); return v; }
inline MuseVector2 read_vector2(MuseReader* r) { MuseVector2 v; muse_read_floats(r, &v.x, 2); return v; }
inline MuseVector4 read_vector4(MuseReader* r) { MuseVector4 v; muse_read_floats(r, &v.x, 4); return v; }
inline MuseColor read_color(MuseReader* r) { MuseColor v; muse_read_floats(r, &v.r, 4); return v; }
inline void read_skip(MuseReader* r, uint32_t bytes) { if (bytes > r->size - r->at) r->failed = true; else r->at += bytes; }
inline void read_skip_bytes(MuseReader* r) { read_skip(r, muse_read_count(r, 1)); muse_read_align(r); }

// ---- Hoja de propiedades de un material o de un MaterialPropertyBlock, ordenada por nombre.
enum SheetKind { SHEET_FLOAT = 1, SHEET_VECTOR, SHEET_TEXTURE, SHEET_MATRIX };
struct SheetProperty
{
	RNameId name;
	uint8_t kind;
	RVec4 value;                                     // en una textura, escala y desplazamiento
	MuseId texture;
	RTexture sent;
	RMatrix* matrix;
};
struct Sheet { MuseArray<SheetProperty> list; };
SheetProperty* sheet_find(const Sheet* sheet, RNameId name);
SheetProperty* sheet_put(Sheet* sheet, RNameId name, int kind);          // conserva el valor si ya era de esa clase
void sheet_copy(Sheet* to, const Sheet* from);
void sheet_clear(Sheet* sheet);

// ---- Sombreador
struct ShaderProperty { RNameId name; int32_t type; uint32_t flags; float value[4]; };     // type: ShaderPropertyType
enum { PROPERTY_COLOR, PROPERTY_VECTOR, PROPERTY_FLOAT, PROPERTY_RANGE, PROPERTY_TEXTURE };
struct ShaderTag { RNameId name, value; };
struct ShaderPass { RNameId name; uint32_t first_tag, tag_count; };
struct ShaderSub { uint32_t first_tag, tag_count, first_pass, pass_count; };
struct ShaderData : MuseShader
{
	bool tried;                                      // ya se buscó su programa
	uint32_t program_bytes;                          // distingue dos sombreadores con el mismo nombre
	bool resolved;                                   // los nombres ya son RNameId y no texto
	MuseArray<ShaderProperty> properties;
	MuseArray<ShaderTag> tags;
	MuseArray<ShaderPass> passes;
	MuseArray<ShaderSub> subs;
	RNameId fallback;
};
RShader shader_handle(MuseId shader);
const ShaderProperty* shader_property(const ShaderData* shader, RNameId name);

struct MaterialData : MuseMaterial
{
	bool resolved, instancing;
	Sheet sheet;
	MuseArray<RNameId> keywords, disabled;
	MuseArray<ShaderTag> tags;
	MuseId owner;                                    // renderer que la clonó al pedir .material
};
MaterialData* material_new(MuseId shader, const char* name);
MaterialData* material_instance(MuseId source, MuseId owner);            // copia con " (Instance)"
void materials_refresh();                            // manda las texturas que cambiaron de manejador

struct BlockData { RBlock handle; Sheet sheet; };
BlockData* block_new();
void block_free(BlockData* block);
void block_copy(BlockData* to, const BlockData* from);
BlockData* block_of(Il2CppObject* managed);

// ---- Texturas
struct TextureData : MuseTexture
{
	int32_t storage;                                 // RFormat de los bytes que se suben
	int32_t slices;                                  // caras o capas
	uint32_t bytes;                                  // de pixels
	bool linear, srgb, loose;                        // loose: pixels solo dura hasta subirse
	bool sourced;                                    // source vale: se puede soltar de la GPU y volver a leer
	MuseResource source;
	// RenderTexture
	MuseRenderTextureDescriptor target;
	bool borrowed;                                   // el manejador es de otro (OnRenderImage)
	bool temporary, lent;
	uint32_t last_frame;
};
uint32_t texture_row(int storage, uint32_t width);   // bytes de una fila, o de una fila de bloques
uint32_t texture_level(int storage, uint32_t width, uint32_t height);
uint8_t* texture_pixels(TextureData* t, int slice, int mip, uint32_t* width, uint32_t* height);
void texel_get(const uint8_t* level, int storage, uint32_t width, uint32_t x, uint32_t y, float* rgba);
void texel_set(uint8_t* level, int storage, uint32_t width, uint32_t x, uint32_t y, const float* rgba);
void texture_traffic();                              // anota cuántas se trajeron a demanda
void texture_needed(const void* texture);            // aviso del dibujo: hace falta y no está en la GPU
void texture_upload(TextureData* t);                 // todo lo que haya en pixels
bool texture_setup(TextureData* t, int dimension, int32_t width, int32_t height, int32_t slices, int32_t mips, int32_t format, int storage);
void texture_mipmaps(TextureData* t);
int texture_storage(int32_t format);                 // TextureFormat a RFormat; 0 si no se puede escribir en marcha
extern const uint8_t target_depth_bits[4];           // el descriptor guarda el índice, no los bits
bool target_create(TextureData* t);
TextureData* target_active();
void target_activate(MuseId target);
TextureData* target_borrow(int which, RTexture handle);                  // objeto RenderTexture sobre un manejador ajeno

// Imágenes comprimidas a RGBA de 8 bits, con la fila de abajo primero. La memoria es de muse_alloc.
uint8_t* image_decode(const uint8_t* data, uint32_t size, int32_t* width, int32_t* height, bool* alpha);
uint8_t* image_encode_png(const uint8_t* rgba, int32_t width, int32_t height, uint32_t* size);

// ---- Mallas
uint32_t channel_bytes(const RVertexChannel& c);
void mesh_set_channel(MuseMesh* mesh, int channel, int format, int dimension, const void* from, uint32_t from_stride, uint32_t count);
// Junta los flujos serializados en uno solo. serial son los canales tal como vienen en los datos.
void mesh_interleave(MuseMesh* mesh, const RVertexChannel* serial, uint32_t channels, const uint8_t* data, uint32_t size, uint32_t vertices);
void mesh_flush(MuseMesh* mesh);
void mesh_bounds(MuseMesh* mesh);
// Huesos de una malla: cuatro pesos y cuatro índices por vértice y la matriz de reposo de cada hueso.
struct MeshSkin { uint32_t bones, vertices; MuseMatrix4x4* bind; float* weights; uint16_t* joints; };
const MeshSkin* mesh_skin(const MuseMesh* mesh);     // NULL si no tiene
MuseMesh* mesh_private(const MuseMesh* from);        // copia que no es un objeto: la lleva quien la deforma
void mesh_private_free(MuseMesh* mesh);

struct SpriteData : MuseSprite { MuseVector4 transform; int32_t packing_mode, packing_rotation, mesh_type; };     // transform: posición a texel
RMesh sprite_mesh(SpriteData* sprite);

// ---- Renderers
// Lo que no cabe en MuseRenderer. Las clases de aquí lo llevan dentro; las de otros paquetes (partículas), en una tabla aparte.
struct RendererExtra
{
	uint32_t epoch, slot;                            // slot: sitio en la lista de activos más uno
	BlockData* block;
	MuseArray<BlockData*> sub_blocks;
	bool block_dirty;
	uint8_t cast_shadows, receive_shadows, motion_vectors, light_probes, reflection_probes, layer;
	uint32_t group, group_epoch;                     // SortingGroup que lo ordena y cuándo se buscó
	MuseId probe_anchor;
	MuseBounds local;                                // caja propia con la que se calculó la de mundo
};
struct RendererData : MuseRenderer { RendererExtra extra; };
RendererExtra* renderer_extra(MuseRenderer* renderer);
struct SpriteRendererData : RendererData
{
	MuseId sprite;
	MuseColor color;
	bool flip_x, flip_y;
	int32_t draw_mode, tile_mode, mask_interaction, sort_point;
	MuseVector2 size;
	float adaptive;
};
struct SpriteMaskData : RendererData
{
	MuseId sprite;
	float cutoff;
	int32_t front_layer, back_layer, front_order, back_order, sort_point;
	bool custom_range;
};
struct MeshRendererData : RendererData { RMesh sent_mesh; };
struct MeshFilterData : MuseComponent { MuseId mesh; };
struct SkinnedData : MeshRendererData
{
	MuseId source, root;                             // la malla de los datos y el hueso raíz
	int32_t quality;
	bool offscreen, motion;
	MuseArray<MuseId> bones;
	MuseArray<float> shapes;
	MuseBounds box, now;                             // la caja de los datos, en el hueso raíz, y la de la malla ya deformada
	MuseMesh* posed;
	MuseId posed_of;
	uint32_t posed_at;                               // suma de las versiones de los huesos con la que se deformó
};
RMesh skinned_mesh(SkinnedData* data);               // deforma si se movió algún hueso
struct LinePoint { MuseVector3 at; float born; };
struct LineData : RendererData                       // LineRenderer y TrailRenderer
{
	float width;                                     // widthMultiplier
	MuseCurve curve;
	MuseGradient gradient;
	int32_t corners, caps, alignment, texture_mode;
	float shadow_bias, time, spacing;                // spacing: distancia mínima entre dos puntos de una estela
	bool lighting, autodestruct, emitting, world, loop, drawn;
	MuseArray<LinePoint> points;                     // una estela los lleva del más viejo al más nuevo
};
void lines_draw();                                   // en MUSE_PHASE_CANVAS: gasta y dibuja las que están a la vista

// ---- SortingGroup
struct SortingGroupData : MuseBehaviour { int32_t layer, order; uint32_t handle, slot; bool sent; uint32_t parent; int32_t sent_layer, sent_order; MuseVector3 sent_at; };
extern uint32_t sorting_epoch;                       // cambia cuando entra o sale un grupo: cada renderer busca el suyo otra vez
uint32_t sorting_group_of(const MuseGameObject* object);                 // el manejador del más cercano hacia arriba; 0 si no hay
void sorting_groups_sync();
bool sorting_layer_known(int32_t id);
bool sorting_layer_named(Il2CppString* name, int32_t* id);               // la cadena vacía es la predeterminada
void renderers_sync();
void renderers_visibility();                         // OnBecameVisible y OnBecameInvisible, después de dibujar
void renderer_visible(MuseId renderer, bool visible);

// ---- Cámaras y luces
struct CameraData : MuseCamera
{
	bool custom_aspect, custom_view, custom_projection, custom_unjittered, occlusion, dynamic_resolution;
	float aspect;
	MuseMatrix4x4 projection, unjittered;
	int32_t depth_mode, target_eye, rendering_path;
	uint32_t version;
	bool sent_effect;
	RCameraState sent;
};
extern MuseId camera_current;                        // la que se está dibujando
enum { CAMERA_EFFECTS = 8 };
uint32_t camera_effects(MuseGameObject* object, MuseId* effects);       // guiones activos con OnRenderImage, en su orden
void cameras_sync();
void lights_sync();

struct RenderSettingsData : MuseObject
{
	bool fog;
	MuseColor fog_color, ambient_sky, ambient_equator, ambient_ground, subtractive;
	int32_t fog_mode, ambient_mode;
	float fog_density, fog_start, fog_end, ambient_intensity, reflection_intensity;
	MuseId skybox, sun;
	MuseSphericalHarmonicsL2 probe;
};
RenderSettingsData* render_settings();               // los de la escena activa; NULL si no hay

// ---- Alta de tipos: una función por archivo
void texture_types();
void material_types();
void mesh_types();
void sprite_types();
void renderer_types();
void line_types();
void skinned_types();
void sorting_types();
void camera_types();
void type_add(MuseTypeInfo* type, int32_t base);     // busca la base por número y lo registra
void drawing_open();                                 // abre el módulo de dibujo si nadie lo ha hecho
