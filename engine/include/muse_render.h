// Clases de dibujo del motor sobre engine_render.h. Dueño: dibujo.
// Las demás piezas no llaman a este módulo cuando algo se mueve: cada fotograma compara MuseTransform::version y las marcas
// dirty de lo suyo. RenderCallbacks.will_render_canvases queda NULL: los lienzos se preparan antes, en MUSE_PHASE_CANVAS.
#pragma once
#include "engine_render.h"
#include "muse_player.h"

// Los manejadores de engine_render.h no salen de aquí salvo por estas funciones. 0 si el objeto no existe.
RTexture muse_texture_handle(MuseId texture);
void muse_texture_stress(uint32_t every);                              // prueba: suelta todas las que se pueden volver a traer cada tantos fotogramas
void muse_texture_traffic(uint32_t* loaded, uint32_t* us, uint32_t* dropped);
void muse_texture_maintain();                                          // cada fotograma: con poca memoria suelta las que llevan más tiempo sin verse
RMaterial muse_material_handle(MuseId material);     // 0 = material por omisión del que dibuja
RMesh muse_mesh_handle(MuseId mesh);
RCamera muse_camera_handle(MuseId camera);
// Cambia cada vez que se crea o se destruye un recurso con manejador. Quien guarda manejadores ajenos los vuelve a mirar.
extern uint32_t resource_epoch;

struct MuseTexture : MuseObject
{
	RTexture handle;
	int32_t width, height, mips, dimension, format;  // format: TextureFormat de Unity que se declara a C#
	int32_t filter, wrap_u, wrap_v, wrap_w, anisotropy;
	bool readable, is_target;
	uint8_t* pixels;                                 // copia de CPU, solo si es legible o la escribe C#
	uint32_t update_count;
};
// Textura creada en marcha (atlas de fuente, Texture2D nueva). format es RFormat.
MuseTexture* muse_texture_new(int32_t width, int32_t height, int format, bool mips, const char* name);
void muse_texture_write(MuseTexture* texture, int32_t x, int32_t y, int32_t width, int32_t height, const uint8_t* pixels, uint32_t pitch);
MuseTexture* muse_texture_builtin(int which);        // 0 blanca, 1 negra, 2 gris, 3 normal

struct MuseMaterial : MuseObject { RMaterial handle; MuseId shader; int32_t queue; };
MuseMaterial* muse_material_builtin(int which);      // 0 sprites, 1 interfaz, 2 texto de interfaz
struct MuseShader : MuseObject { RShader handle; };

// Malla con sus datos de CPU: CanvasRenderer.SetMesh la copia en el momento, porque la interfaz reutiliza una sola.
struct MuseMesh : MuseObject
{
	RMesh handle;
	uint8_t* vertices; uint32_t stride, vertex_count;
	RVertexChannel channels[RCHANNEL_COUNT];
	uint16_t* indices; uint32_t index_count;
	MuseArray<RSubMesh> submeshes;
	MuseBounds bounds;
	bool dirty, readable;
};
// Lee un canal como floats (los que falten quedan con el valor por omisión). Devuelve si la malla lo trae.
bool muse_mesh_channel(const MuseMesh* mesh, int channel, float* to, uint32_t dimension, uint32_t stride_floats);

struct MuseSprite : MuseObject
{
	MuseRect rect, texture_rect;
	MuseVector2 pivot, texture_offset;
	MuseVector4 border, outer_uv, inner_uv;
	float pixels_per_unit;
	MuseId texture, alpha_texture;
	RMesh mesh;
	MuseArray<MuseVector2> vertices, uv;             // para Image de contorno ajustado
	MuseArray<uint16_t> triangles;
	MuseBounds bounds;
	bool packed;
};

struct MuseCamera : MuseBehaviour { RCamera handle; RCameraState state; MuseId target; int32_t target_display; bool dirty; };
MuseCamera* muse_camera_main();                      // la primera activa con la etiqueta MainCamera
void muse_camera_matrices(MuseCamera* camera, MuseMatrix4x4* world_to_camera, MuseMatrix4x4* projection);
void muse_camera_screen_ray(MuseCamera* camera, const MuseVector2* pixel, MuseRay* ray);

struct MuseRenderer : MuseComponent
{
	RRenderer handle;
	bool enabled, running, visible, dirty;
	uint32_t version;                                // de la transformación con la que se envió
	MuseArray<MuseId> materials;
	int32_t sorting_layer, sorting_order;
	MuseBounds bounds;
};
// Partículas y líneas: escriben su geometría en MUSE_PHASE_CANVAS, antes de muse_render_frame, con render_dynamic_begin sobre su handle.
// Una clase de otro paquete que derive de MuseRenderer registra su tipo con base MUSE_CLASS_Renderer. Si pone sus propias
// funciones, estas hacen la parte común: campos hasta m_SortingOrder, copia, lista de activos y suelta.
void muse_renderer_construct(MuseRenderer* renderer);
bool muse_renderer_read(MuseRenderer* renderer, MuseReader* reader);
void muse_renderer_clone(MuseRenderer* to, const MuseRenderer* from, const MuseRemap* remap);
void muse_renderer_activate(MuseRenderer* renderer, bool active);
void muse_renderer_visit(MuseRenderer* renderer, MuseVisitor* visitor);
void muse_renderer_destruct(MuseRenderer* renderer);
RRenderer muse_renderer_handle(MuseRenderer* renderer);                  // lo crea si falta; RRENDERER_DYNAMIC en las clases de otros

void muse_render_frame();                            // cámaras, renderers y lienzos; llama a render_frame
bool muse_render_open(int32_t width, int32_t height);
extern uint32_t muse_screen_buffers;                    // imágenes de la salida de vídeo: 2 o 3; antes de abrir
