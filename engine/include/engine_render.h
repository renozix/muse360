// Módulo de dibujo del motor: interfaz propuesta.
//
// Quién la llama: las implementaciones nativas de las llamadas internas de Camera, Renderer, Material, Mesh, Texture,
// CanvasRenderer, Graphics y CommandBuffer. Quién la implementa: render/x360 sobre xsdk y render/null para pruebas.
//
// Reglas:
// - Todo se referencia con manejadores de 32 bits. 0 es "ninguno" (material por omisión, textura blanca, etc.).
// - Un solo hilo llama al módulo: xsdk usa la GPU desde un hilo.
// - Matrices por columnas, como Matrix4x4. La proyección que entra es la de Camera.projectionMatrix (z de -1 a 1); el
//   módulo la convierte a la de D3D11 que esperan los sombreadores (z de 0 a 1 invertida, y hacia arriba o hacia abajo
//   según el destino). Es el equivalente de GL.GetGPUProjectionMatrix.
// - El módulo no reserva memoria durante un fotograma: los topes se dan al abrir.
// - Las funciones que pueden fallar devuelven 0 y dejan el motivo en el registro.
#ifndef ENGINE_RENDER_H
#define ENGINE_RENDER_H

#include <stddef.h>
#include <stdint.h>

typedef uint32_t RShader;      // sombreador traducido
typedef uint32_t RMaterial;
typedef uint32_t RBlock;       // MaterialPropertyBlock
typedef uint32_t RTexture;     // Texture2D, Texture2DArray, Cubemap o RenderTexture
typedef uint32_t RMesh;
typedef uint32_t RRenderer;    // SpriteRenderer, MeshRenderer o geometría de partículas
typedef uint32_t RCanvas;
typedef uint32_t RCanvasItem;  // CanvasRenderer
typedef uint32_t RCamera;
typedef uint32_t RCommands;    // CommandBuffer
typedef int32_t RNameId;       // identificador de Shader.PropertyToID

struct RVec2 { float x, y; };
struct RVec4 { float x, y, z, w; };
struct RRect { float x, y, w, h; };
struct RBounds { float center[3]; float extents[3]; };
struct RMatrix { float m[16]; };   // m[columna * 4 + fila]
struct RColor32 { uint8_t r, g, b, a; };

// ---- Apertura --------------------------------------------------------------------------------------------------

struct RenderConfig {
    uint32_t width;                // 1280
    uint32_t height;               // 720
    uint32_t swap_interval;        // 1 = 60 por segundo; Application.targetFrameRate y vSyncCount acaban aquí
    uint32_t dynamic_bytes;        // anillo de vértices e índices de un fotograma (por bloque; hay dos)
    uint32_t max_renderers;
    uint32_t max_canvas_items;
    uint32_t max_materials;
    uint32_t max_textures;
    uint32_t max_draws;            // entradas de la lista ordenada de una cámara
    uint32_t buffers;              // imágenes de la salida de vídeo: 3, o dos con cualquier otro valor
};

struct RenderStats {
    uint32_t draws, batches, triangles, resolves, program_changes, texture_changes, constant_vec4;
    uint32_t dynamic_bytes_used;
    uint32_t cpu_us, gpu_wait_us;
};

int render_open(const RenderConfig* config);
int render_has_display(void);      // 0 en Xenia, que no imita la salida de vídeo
void render_close(void);
const RenderStats* render_stats(void);

// Nombres de propiedades y palabras clave (Shader.PropertyToID, tabla única para todo el motor).
RNameId render_name_id(const char* name);
const char* render_name_text(RNameId id);

// ---- Shader ----------------------------------------------------------------------------------------------------

// `data` es el archivo que escribe el conversor: propiedades con valor por omisión, subshaders, pases, estados,
// etiquetas y, por variante, el microcódigo de Xenos con sus tablas. El bloque debe vivir tanto como el sombreador.
RShader render_shader_load(const void* data, uint32_t size);
RShader render_shader_find(const char* name);
RShader render_shader_find_sized(const char* name, uint32_t program_bytes);   // si dos comparten nombre, el de ese decompressedLengths[0]
int render_shader_supported(RShader shader);
int render_shader_queue(RShader shader);
int render_shader_property_count(RShader shader);
RNameId render_shader_property(RShader shader, int index, int* type);

// Valores globales (Shader.SetGlobal*). Tienen la prioridad más baja: bloque, material, global, valor por omisión.
void render_global_set_vectors(RNameId name, const RVec4* values, uint32_t count);
void render_global_set_matrix(RNameId name, const RMatrix* value);
void render_global_set_texture(RNameId name, RTexture texture);
void render_global_keyword(RNameId keyword, int enabled);
void render_time_set(float since_level_load, float delta_time, float smooth_delta_time);   // _Time, _SinTime, _CosTime y unity_DeltaTime

// ---- Material y MaterialPropertyBlock --------------------------------------------------------------------------

RMaterial render_material_create(RShader shader);
RMaterial render_material_clone(RMaterial source);
void render_material_destroy(RMaterial material);
void render_material_set_shader(RMaterial material, RShader shader);
RShader render_material_shader(RMaterial material);
void render_material_copy_properties(RMaterial target, RMaterial source);

int render_material_has(RMaterial material, RNameId name);
void render_material_set_float(RMaterial material, RNameId name, float value);   // SetInt también: se guarda como float
void render_material_set_vectors(RMaterial material, RNameId name, const RVec4* values, uint32_t count);
void render_material_set_matrix(RMaterial material, RNameId name, const RMatrix* value);
void render_material_set_texture(RMaterial material, RNameId name, RTexture texture);
void render_material_set_texture_st(RMaterial material, RNameId name, RVec2 scale, RVec2 offset);
int render_material_get(RMaterial material, RNameId name, RVec4* value);
RTexture render_material_get_texture(RMaterial material, RNameId name);
void render_material_keyword(RMaterial material, RNameId keyword, int enabled);
int render_material_has_keyword(RMaterial material, RNameId keyword);
void render_material_set_queue(RMaterial material, int queue);    // -1 = la del sombreador
int render_material_queue(RMaterial material);
int render_material_opaque(RMaterial material);                  // sin mezcla y con profundidad: el orden de dibujo no cambia la imagen
int render_material_pass_count(RMaterial material);
int render_material_find_pass(RMaterial material, const char* name);
void render_material_pass_enabled(RMaterial material, RNameId light_mode, int enabled);

RBlock render_block_create(void);
void render_block_destroy(RBlock block);
void render_block_clear(RBlock block);
void render_block_set_vectors(RBlock block, RNameId name, const RVec4* values, uint32_t count);
void render_block_set_float(RBlock block, RNameId name, float value);
void render_block_set_matrix(RBlock block, RNameId name, const RMatrix* value);
void render_block_set_texture(RBlock block, RNameId name, RTexture texture);

// ---- Texturas y RenderTexture ----------------------------------------------------------------------------------

// Formatos que la consola lee tal cual. El conversor pasa a uno de ellos BC7, RGB24 y las texturas comprimidas con
// crunch; en ejecución solo llegan estos.
enum RFormat {
    RFORMAT_RGBA8 = 1,
    RFORMAT_BGRA8,
    RFORMAT_ARGB4,
    RFORMAT_RGB565,
    RFORMAT_A8,          // se lee (0, 0, 0, a), con el orden de canales de la textura
    RFORMAT_R8,
    RFORMAT_DXT1,
    RFORMAT_DXT5,
    RFORMAT_RGBA16F,     // como destino no mezcla
    RFORMAT_R32F,        // como destino no mezcla
    RFORMAT_RGB10A2F,    // 7e3: destino HDR que sí mezcla, con alfa de 2 bits
    RFORMAT_D24S8
};

enum { RFORMAT_ARGB8 = 13 };   // palabras 0xAARRGGBB de la consola, como las deja el horneado (TEX2 formato 6)

enum RFilter { RFILTER_POINT = 0, RFILTER_BILINEAR = 1, RFILTER_TRILINEAR = 2 };
enum RWrap { RWRAP_REPEAT = 0, RWRAP_CLAMP = 1, RWRAP_MIRROR = 2, RWRAP_MIRROR_ONCE = 3 };
enum RTextureKind { RTEXTURE_2D = 2, RTEXTURE_3D = 3, RTEXTURE_CUBE = 4, RTEXTURE_ARRAY = 5 };   // TextureDimension

struct RTextureDesc {
    int kind;            // RTextureKind
    int format;          // RFormat
    uint32_t width, height, depth, mips;
    int filter;          // RFilter
    int wrap_u, wrap_v;  // RWrap
    int anisotropy;
    int linear_layout;   // 1 si la CPU la reescribe a menudo (atlas de texto): sin mosaico y sin mips
    int on_demand;       // 1: no ocupa memoria hasta que se sube; si se dibuja sin tenerla, se pide con texture_needed
    const void* owner;   // viaja a texture_needed
};

RTexture render_texture_create(const RTextureDesc* desc);
int render_texture_upload(RTexture texture, uint32_t slice, uint32_t mip, const void* data, uint32_t pitch);
int render_texture_update(RTexture texture, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const void* data, uint32_t pitch);
void render_texture_sampler(RTexture texture, int filter, int wrap_u, int wrap_v, int anisotropy);
int render_texture_seen(RTexture texture);         // se dibujó desde que está en memoria
uint32_t render_local_sprites(void);              // prueba: sprites dibujados en su propio espacio desde el arranque
void render_health(uint32_t* missing, uint32_t* ring);   // texturas dibujadas en gris por falta de memoria y máximo del anillo de vértices
uint32_t render_texture_age(RTexture texture);     // fotogramas desde que se dibujó o se subió
void render_textures_forget_age(void);            // solo para pruebas: espera a la GPU y da por viejas todas las texturas
int render_texture_drop(RTexture texture);         // devuelve ya la memoria de una on_demand; 0 si no tiene o es reciente
void render_texture_destroy(RTexture texture);     // se libera cuando la GPU pasa la marca del último uso
int render_texture_desc(RTexture texture, RTextureDesc* desc);

struct RTargetDesc {
    uint32_t width, height;
    int format;          // RFormat del color
    int depth_bits;      // 0, 16 o 24; con 24 hay plantilla
    int samples;         // 1, 2 o 4
    int filter, wrap;
};

// Un RenderTexture es una textura; mientras es destino vive en la eDRAM y se resuelve al cambiar de destino.
RTexture render_target_create(const RTargetDesc* desc);
RTexture render_target_temporary(const RTargetDesc* desc);   // RenderTexture.GetTemporary
void render_target_release_temporary(RTexture target);
int render_target_read(RTexture target, uint32_t x, uint32_t y, uint32_t w, uint32_t h, RColor32* pixels);   // ReadPixels; espera a la GPU

// ---- Mesh ------------------------------------------------------------------------------------------------------

// Canales con el índice que usan los archivos serializados de Unity 2019.
enum RChannel {
    RCHANNEL_POSITION = 0, RCHANNEL_NORMAL, RCHANNEL_TANGENT, RCHANNEL_COLOR,
    RCHANNEL_UV0, RCHANNEL_UV1, RCHANNEL_UV2, RCHANNEL_UV3, RCHANNEL_COUNT = 12
};
enum RVertexFormat { RVERTEX_NONE = 0, RVERTEX_FLOAT, RVERTEX_HALF, RVERTEX_UNORM8, RVERTEX_SNORM8, RVERTEX_UNORM16, RVERTEX_SNORM16 };

struct RVertexChannel { uint8_t offset, format, dimension, stream; };
struct RSubMesh { uint32_t first_index, index_count, base_vertex; int topology; };   // MeshTopology

struct RMeshData {
    const void* vertices;          // un solo flujo entrelazado, ya en big-endian
    uint32_t stride, vertex_count;
    RVertexChannel channels[RCHANNEL_COUNT];
    const uint16_t* indices;       // 16 bits; un dibujo admite 65535 índices y el módulo trocea lo que pase
    uint32_t index_count;
    const RSubMesh* submeshes;
    uint32_t submesh_count;
    RBounds bounds;
};

RMesh render_mesh_create(int dynamic);             // dinámica: se copia al anillo del fotograma cada vez que cambia
int render_mesh_set(RMesh mesh, const RMeshData* data);
int render_mesh_touch(RMesh mesh);                 // sigue en uso; 0 si se soltó su copia por no dibujarse y hay que mandarla otra vez
void render_mesh_destroy(RMesh mesh);

// ---- Camera ----------------------------------------------------------------------------------------------------

enum RClear { RCLEAR_SKYBOX = 1, RCLEAR_COLOR = 2, RCLEAR_DEPTH = 3, RCLEAR_NOTHING = 4 };   // CameraClearFlags

struct RCameraState {
    int enabled;
    float depth;                   // orden entre cámaras
    uint32_t culling_mask;
    int clear_flags;               // RClear
    float background[4];
    RRect rect;                    // 0..1, origen abajo a la izquierda
    int orthographic;
    float orthographic_size, field_of_view, near_clip, far_clip;
    int custom_projection;         // 1: usar `projection` en vez de calcularla
    RMatrix projection;
    RMatrix world_to_camera;       // con la z negada de Unity (la cámara mira hacia -z)
    float position[3];
    float forward[3];
    RTexture target;               // 0 = pantalla
    int allow_hdr, allow_msaa;
    int sort_mode;                 // TransparencySortMode
    float sort_axis[3];
    int depth_texture;             // deja en _CameraDepthTexture la profundidad de lo opaco
    const void* owner;             // objeto gestionado; viaja a los avisos
};

RCamera render_camera_create(void);
void render_camera_destroy(RCamera camera);
void render_camera_set(RCamera camera, const RCameraState* state);
void render_camera_projection(const RCameraState* state, uint32_t width, uint32_t height, RMatrix* out);
void render_camera_add_commands(RCamera camera, int camera_event, RCommands commands);   // CameraEvent
void render_camera_remove_commands(RCamera camera, int camera_event, RCommands commands);

// Avisos hacia el código gestionado durante render_frame. El de imagen devuelve 1 si el guion hizo su propio Blit.
struct RenderCallbacks {
    void (*pre_cull)(const void* camera_owner);
    void (*pre_render)(const void* camera_owner);
    void (*post_render)(const void* camera_owner);
    int (*render_image)(const void* camera_owner, RTexture source, RTexture target);
    void (*became_visible)(const void* renderer_owner, int visible);
    void (*will_render_canvases)(void);
    void (*texture_needed)(const void* owner);           // subirla ahora mismo; si no se puede, esta vez sale gris
};
void render_set_callbacks(const RenderCallbacks* callbacks);
void render_camera_image_effect(RCamera camera, int active);   // tiene OnRenderImage: se dibuja a una textura y se avisa con render_image

// ---- Renderer: lo común ----------------------------------------------------------------------------------------

enum RRendererKind { RRENDERER_SPRITE = 1, RRENDERER_MESH, RRENDERER_SPRITE_MASK, RRENDERER_DYNAMIC };

RRenderer render_renderer_create(int kind, const void* owner);
void render_renderer_destroy(RRenderer renderer);
void render_renderer_enable(RRenderer renderer, int visible);              // enabled y activeInHierarchy ya combinados
void render_renderer_layer(RRenderer renderer, int game_object_layer);
void render_renderer_transform(RRenderer renderer, const RMatrix* local_to_world);
void render_renderer_bounds(RRenderer renderer, const RBounds* world_bounds);
void render_renderer_materials(RRenderer renderer, const RMaterial* materials, uint32_t count);
void render_renderer_block(RRenderer renderer, RBlock block, int submesh);  // -1 = todas; se copia el contenido
// `layer_value` es la posición de la capa respecto a la predeterminada (muse_sorting_layer_value), no su identificador.
void render_renderer_sorting(RRenderer renderer, int layer_value, int order_in_layer);
// SortingGroup: el grupo entero se ordena con los valores de su raíz y por dentro con los de cada miembro. 0 = ninguno.
void render_renderer_group(RRenderer renderer, uint32_t group);
void render_group_set(uint32_t group, uint32_t parent_group, int layer_value, int order_in_layer, const float position[3]);

// ---- SpriteRenderer y SpriteMask -------------------------------------------------------------------------------

enum RSpriteMode { RSPRITE_SIMPLE = 0, RSPRITE_SLICED = 1, RSPRITE_TILED = 2 };
enum RMaskInteraction { RMASK_NONE = 0, RMASK_INSIDE = 1, RMASK_OUTSIDE = 2 };

struct RSpriteState {
    RMesh mesh;                    // geometría del Sprite en unidades locales
    RTexture texture, alpha_texture;
    float color[4];
    int flip_x, flip_y;
    int draw_mode;                 // RSpriteMode
    RVec2 size;                    // en los modos partido y repetido
    RVec4 border, outer_uv, inner_uv;
    RVec2 pivot;
    int tile_mode;                 // SpriteTileMode
    int mask_interaction;          // RMaskInteraction
    int sort_by_pivot;             // SpriteSortPoint
};
void render_sprite_set(RRenderer renderer, const RSpriteState* state);

struct RSpriteMaskState { RMesh mesh; RTexture texture; float alpha_cutoff; int custom_range; int front_layer, front_order, back_layer, back_order; };
void render_sprite_mask_set(RRenderer renderer, const RSpriteMaskState* state);

// ---- MeshRenderer y geometría de cada fotograma ----------------------------------------------------------------

void render_mesh_renderer_set(RRenderer renderer, RMesh mesh);
// Partículas, estelas y líneas: el módulo de partículas escribe aquí los vértices del fotograma, ya en mundo. La
// memoria es del anillo, de solo escritura para la CPU, y vale hasta el siguiente render_frame.
struct RDynamicVertex { float position[3]; RColor32 color; RVec4 uv; };
RDynamicVertex* render_dynamic_begin(RRenderer renderer, uint32_t max_vertices, uint32_t max_indices, uint16_t** indices);
void render_dynamic_end(RRenderer renderer, uint32_t vertices, uint32_t indices);
void render_dynamic_mask(RRenderer renderer, int interaction);     // RMaskInteraction; se conserva de un fotograma a otro

// ---- Canvas y CanvasRenderer -----------------------------------------------------------------------------------

enum RCanvasMode { RCANVAS_OVERLAY = 0, RCANVAS_CAMERA = 1, RCANVAS_WORLD = 2 };   // RenderMode

struct RCanvasState {
    int enabled;
    int mode;                      // RCanvasMode
    RCamera camera;
    float plane_distance;
    int layer;                     // capa del GameObject, para la máscara de la cámara
    int layer_value, order;        // capa y orden de ordenación
    RCanvas parent;                // 0 = raíz
    int override_sorting;
    int pixel_perfect;
    float scale_factor;
    uint32_t additional_channels;  // AdditionalCanvasShaderChannels
    RMatrix local_to_world;
};
RCanvas render_canvas_create(void);
void render_canvas_destroy(RCanvas canvas);
void render_canvas_set(RCanvas canvas, const RCanvasState* state);

// Vértice de la interfaz como lo entrega UnityEngine.UI (UIVertex, 2019.4).
struct RUiVertex { float position[3]; float normal[3]; float tangent[4]; RColor32 color; RVec2 uv0, uv1, uv2, uv3; };

RCanvasItem render_canvas_item_create(const void* owner);
void render_canvas_item_destroy(RCanvasItem item);
// `depth` es la posición en el recorrido en profundidad de la jerarquía del lienzo: decide el orden de dibujo.
void render_canvas_item_place(RCanvasItem item, RCanvas canvas, int depth, const RMatrix* local_to_world);
void render_canvas_item_mesh(RCanvasItem item, const RUiVertex* vertices, uint32_t vertex_count, const uint16_t* indices, uint32_t index_count);
const RUiVertex* render_canvas_item_vertices(RCanvasItem item, uint32_t* count);      // la copia del dibujo, para volcados y pruebas
void render_canvas_item_materials(RCanvasItem item, const RMaterial* materials, uint32_t count);
void render_canvas_item_pop_material(RCanvasItem item, RMaterial material);     // cierra una máscara de plantilla
void render_canvas_item_textures(RCanvasItem item, RTexture main_texture, RTexture alpha_texture);
void render_canvas_item_color(RCanvasItem item, const float color[4], float inherited_alpha);
void render_canvas_item_clip(RCanvasItem item, int enabled, const RRect* rect, RVec2 softness);
void render_canvas_item_flags(RCanvasItem item, int cull, int cull_transparent_mesh);
void render_canvas_item_clear(RCanvasItem item);

// ---- Luces -----------------------------------------------------------------------------------------------------

struct RLightState { int type; float color[4]; float position[3]; float forward[3]; float range, spot_angle; uint32_t culling_mask; int importance; };
void render_lights_set(const RLightState* lights, uint32_t count, const RVec4 ambient_probe[7]);

// ---- Graphics y CommandBuffer ----------------------------------------------------------------------------------

enum { RTARGET_CAMERA = 0xFFFFFFFFu, RTARGET_CURRENT = 0xFFFFFFFEu };   // BuiltinRenderTextureType

RCommands render_commands_create(void);
void render_commands_destroy(RCommands commands);
void render_commands_clear(RCommands commands);
void render_commands_target(RCommands commands, RTexture color, RTexture depth);
void render_commands_temporary(RCommands commands, RNameId name, const RTargetDesc* desc);
static inline RTexture render_temporary_id(RNameId name) { return 0x80000000u | (uint32_t)name; }   // en una lista de órdenes, la temporal de ese nombre
void render_commands_release_temporary(RCommands commands, RNameId name);
void render_commands_clear_target(RCommands commands, int color, int depth, const float rgba[4], float depth_value);
void render_commands_viewport(RCommands commands, const RRect* pixels);
void render_commands_scissor(RCommands commands, int enabled, const RRect* pixels);
void render_commands_view_projection(RCommands commands, const RMatrix* view, const RMatrix* projection);
void render_commands_draw_mesh(RCommands commands, RMesh mesh, const RMatrix* matrix, RMaterial material, int submesh, int pass, RBlock block);
void render_commands_draw_renderer(RCommands commands, RRenderer renderer, RMaterial material, int submesh, int pass);
// scale_offset: la uv se multiplica por xy y se le suma zw; NULL la deja igual. Con la pantalla de origen, la copia queda con la fila de arriba en v = 0,
// como en Direct3D: quien graba la orden ya le da la vuelta por su cuenta. render_blit, en cambio, la entrega derecha.
void render_commands_blit(RCommands commands, RTexture source, RTexture target, RMaterial material, int pass, const RVec4* scale_offset);
void render_commands_global_vector(RCommands commands, RNameId name, const RVec4* value);
void render_commands_global_texture(RCommands commands, RNameId name, RTexture texture);
void render_commands_execute(RCommands commands);   // Graphics.ExecuteCommandBuffer

// Las formas inmediatas de Graphics. Con `material` a 0 y mismos tamaño y formato, Blit solo resuelve.
void render_blit(RTexture source, RTexture target, RMaterial material, int pass);
void render_draw_mesh(RMesh mesh, const RMatrix* matrix, RMaterial material, int layer, RCamera camera, int submesh, RBlock block);

// ---- Fotograma -------------------------------------------------------------------------------------------------

// Un fotograma:
//   1. will_render_canvases y mezcla de las mallas de los lienzos que cambiaron.
//   2. Cámaras activas por `depth` creciente; a igualdad, por orden de creación. Por cada una: pre_cull, descarte por
//      máscara de capas y por volumen, pre_render, borrado, cielo si toca, lista ordenada, post_render, render_image.
//   3. Lienzos superpuestos (RCANVAS_OVERLAY) por orden.
//   4. Presentación, con espera al refresco vertical.
void render_frame(void);
void render_wait_system_ui(void);                    // sigue presentando mientras haya una ventana de la consola: terminar con ella abierta cuelga la consola
void render_screen_size(int* width, int* height);
extern int render_hiz;                                 // 0: sin descarte jerárquico de lo tapado
void render_trace(void);                               // el próximo fotograma anota cámaras, lienzos y lo que se descarta
void render_memory_reclaim(void);                      // espera a la GPU y devuelve ya lo que se ha soltado
uint32_t render_memory_used(void);                     // memoria pedida al sistema para la GPU, con los huecos de los bloques
uint32_t render_texture_bytes(RTexture texture);       // lo que ocupa una; 0 si aún no tiene memoria    // lo que dio la salida de vídeo, que puede no ser lo pedido
void render_camera_render(RCamera camera);          // Camera.Render
int render_capture(const char* path);               // último fotograma a un archivo, para las pruebas

// Orden de la lista de una cámara. Cola hasta 2500: opacos, antes que los transparentes. Dentro de cada mitad manda la
// capa de ordenación, luego el orden en la capa, luego la cola y luego la distancia: de cerca a lejos en los opacos y
// de lejos a cerca en los transparentes. A igualdad, primero los sprites con el sombreador de serie, y después material y
// orden de llegada, para que no parpadee.
// El número de material es el hueco que le tocó en una tabla que reutiliza los libres: vale para agrupar, no para decidir
// qué tapa a qué. Un fondo de un solo color y un esqueleto en el mismo plano, capa y orden salían bien o mal según el hueco.
struct RSortKey {
    uint32_t major;     // bit 31: transparente; bits 30..16: capa de ordenación + 0x4000; bits 15..0: orden + 0x8000
    uint32_t minor;     // bits 31..16: cola; bits 15..0: reservado al orden dentro de un SortingGroup
    uint32_t distance;  // bits del float, ya vueltos crecientes y, en los transparentes, invertidos
    uint32_t plain;     // 0: sprite con el sombreador de serie, o un lienzo; 1: lo demás. Solo decide a igual distancia
    uint32_t tie;       // bits 31..20: material; bits 19..0: orden de llegada
};

static inline uint32_t render_float_order(float value) {
    union { float f; uint32_t u; } bits;
    bits.f = value;
    return (bits.u & 0x80000000u) ? ~bits.u : (bits.u | 0x80000000u);
}

static inline RSortKey render_sort_key(int queue, int layer_value, int order_in_layer, int group_order, float distance, uint32_t material, uint32_t arrival) {
    RSortKey key;
    const uint32_t transparent = queue > 2500 ? 1u : 0u;
    const uint32_t near_first = render_float_order(distance);
    key.major = (transparent << 31) | ((uint32_t)((layer_value + 0x4000) & 0x7FFF) << 16) | (uint32_t)((order_in_layer + 0x8000) & 0xFFFF);
    key.minor = ((uint32_t)(queue & 0xFFFF) << 16) | (uint32_t)((group_order + 0x8000) & 0xFFFF);
    key.distance = transparent ? ~near_first : near_first;
    key.plain = material ? 1u : 0u;
    key.tie = ((material & 0xFFFu) << 20) | (arrival & 0xFFFFFu);
    return key;
}

static inline int render_sort_less(const RSortKey& a, const RSortKey& b) {
    if (a.major != b.major) return a.major < b.major;
    if (a.minor != b.minor) return a.minor < b.minor;
    if (a.distance != b.distance) return a.distance < b.distance;
    if (a.plain != b.plain) return a.plain < b.plain;
    return a.tie < b.tie;
}

#endif
