// Interior del dibujo sobre la GPU de la consola: lo que declara engine_render.h, hecho con xsdk. Solo lo incluyen los .cpp de esta carpeta.
#pragma once
#include "engine_render.h"
#include "xsdk/gpu.h"
#include "xsdk/texture.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

extern "C" void xsdk_log_write(const char* format, ...);
#define XLOG xsdk_log_write
// Avisa una sola vez por sitio: un aviso por fotograma llenaría el registro.
#define XLOG_ONCE(...) do { static bool told; if (!told) { told = true; xsdk_log_write(__VA_ARGS__); } } while (0)

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64; typedef int32_t s32;
struct s8_pair { signed char x, y; };

// ---- Memoria y colecciones. Todo lo que se guarda en ellas se copia con memcpy y vale a cero.
void* xen_alloc(size_t bytes);

template<class T> struct Vec
{
	T* data; u32 count, room;
	T& operator[](u32 i) { return data[i]; }
	const T& operator[](u32 i) const { return data[i]; }
	bool reserve(u32 n) {
		if (n <= room) return true;
		const u32 want = n > room * 2 ? n : room * 2; T* p = (T*)realloc((void*)data, want * sizeof(T));
		if (!p) { XLOG("xenos: sin memoria para %u bytes", (unsigned)(want * sizeof(T))); return false; }
		data = p; room = want; return true;
	}
	bool resize(u32 n) { if (!reserve(n)) return false; if (n > count) memset((void*)(data + count), 0, (n - count) * sizeof(T)); count = n; return true; }
	T* push(const T& v) { const T copy = v; if (count == room && !reserve(count + 8)) return NULL; data[count] = copy; return &data[count++]; }
	bool assign(const T* from, u32 n) { count = 0; if (!reserve(n)) return false; if (n) memcpy((void*)data, (const void*)from, n * sizeof(T)); count = n; return true; }
	void remove(u32 i) { memmove((void*)(data + i), (void*)(data + i + 1), (--count - i) * sizeof(T)); }
	void drop() { free((void*)data); data = NULL; count = room = 0; }
};

// Objetos por manejador: 16 bits de índice y 14 de generación, para que uno ya destruido no acierte con otro. Los objetos
// no se mueven: crecen por bloques.
template<class T> struct Pool
{
	enum { BITS = 7, PER = 1 << BITS, CHUNKS = 512 };
	struct Slot { T item; u32 next; u16 generation; bool live; };
	Slot* chunks[CHUNKS]; u32 top, free_head, live;
	u32 create() {
		u32 i;
		if (free_head) { i = free_head - 1; free_head = slot(i)->next; }
		else {
			if (top == PER * CHUNKS - 1) return 0;
			if (!chunks[top >> BITS] && !(chunks[top >> BITS] = (Slot*)xen_alloc(sizeof(Slot) * PER))) return 0;
			i = top++;
		}
		Slot* s = slot(i); memset((void*)&s->item, 0, sizeof s->item); s->live = true; live++;
		s->generation = (u16)((s->generation + 1) & 0x3FFF); if (!s->generation) s->generation = 1;
		return (u32)s->generation << 16 | (i + 1);
	}
	Slot* slot(u32 i) { return &chunks[i >> BITS][i & (PER - 1)]; }
	T* get(u32 h) { const u32 i = (h & 0xFFFF) - 1; if (i >= top) return NULL; Slot* s = slot(i); return s->live && s->generation == h >> 16 ? &s->item : NULL; }
	T* at(u32 i) { Slot* s = slot(i); return s->live ? &s->item : NULL; }
	u32 handle(u32 i) { return (u32)slot(i)->generation << 16 | (i + 1); }
	void destroy(u32 h) { if (!get(h)) return; const u32 i = (h & 0xFFFF) - 1; Slot* s = slot(i); s->live = false; s->next = free_head; free_head = i + 1; live--; }
};

// ---- Memoria de la GPU: xsdk la da por páginas de 64 KiB; aquí se reparte. Lo liberado espera a que la GPU pase la marca.
struct GpuBlock { volatile u32* p; u32 size; s32 chunk; };
bool gpu_block_alloc(GpuBlock* block, u32 bytes, u32 align);
void gpu_block_free(GpuBlock* block);
void gpu_block_release(GpuBlock* block);                // en el acto: solo si ningún fotograma en cola lo lee
void gpu_memory_collect(u32 slot);                     // libera lo que se soltó durante el fotograma de ese hueco
void gpu_memory_close();
u32 gpu_memory_used();
// Anillo del fotograma. NULL si no cabe (con aviso). Los trozos no comparten línea de caché de la GPU.
volatile u32* ring_alloc(u32 bytes, u32* address);
void gpu_copy(volatile u32* to, const void* from, u32 bytes);

// ---- Hojas de propiedades (material, bloque, globales)
struct TextureValue { RNameId name; RTexture texture; };
struct Sheet
{
	struct Entry { RNameId name; u32 at, count; };
	Vec<Entry> entries; Vec<RVec4> data; Vec<TextureValue> textures;
	const RVec4* find(RNameId name, u32* count) const;
	RVec4* put(RNameId name, u32 count);
	const TextureValue* find_texture(RNameId name) const;
	void put_texture(RNameId name, RTexture texture);
	void copy(const Sheet& from);
	void clear() { entries.count = data.count = textures.count = 0; }
	void drop() { entries.drop(); data.drop(); textures.drop(); }
	bool empty() const { return !entries.count && !textures.count; }
};

// ---- Vértices
enum { LAYOUT_SPRITE, LAYOUT_UI2, LAYOUT_UI, LAYOUT_DYNAMIC, LAYOUT_FIXED };
struct Layout { u32 stride; RVertexChannel channels[RCHANNEL_COUNT]; };
u32 layout_find(u32 stride, const RVertexChannel* channels);
const Layout* layout_get(u32 layout);

// ---- Sombreadores
// Valores que cambian de un dibujo a otro: no se buscan en las hojas si el dibujo los da.
enum DrawValue { DRAW_OBJECT_TO_WORLD, DRAW_WORLD_TO_OBJECT, DRAW_RENDERER_COLOR, DRAW_FLIP, DRAW_CLIP_RECT, DRAW_SOFTNESS_X, DRAW_SOFTNESS_Y, DRAW_SAMPLE_ADD, DRAW_EXTERNAL_ALPHA, DRAW_TRANSFORM_PARAMS, DRAW_VALUES };
enum { CONST_SHEET, CONST_DRAW, CONST_TEXEL, CONST_IDENTITY_ST };
struct Const { RNameId name, base; u16 reg, offset; u8 comp, width, kind, draw; };
struct VertexProgram { VertexProgram* next; u32 layout; XsdkShader shader; bool ok; };
struct FileProgram;
struct Program
{
	const u8* file; const FileProgram* f; Const* consts; u32 const_count; u32 inputs;     // inputs: un bit por RChannel
	bool pixel, loaded, failed, draw_consts; XsdkShader shader; VertexProgram* layouts;
	u32 draw_mask;                                      // un bit por DrawValue que lee; el DRAW_VALUES es la textura principal
};
struct TextureUse { RNameId name; u8 slot, dim; };
struct Variant { Program* program; const RNameId* keywords; u32 keyword_count; const TextureUse* textures; u32 texture_count; };
struct StateValue { float value; RNameId name; };
enum { STATE_SRC, STATE_DST, STATE_SRC_A, STATE_DST_A, STATE_OP, STATE_OP_A, STATE_MASK, STATE_ZCLIP, STATE_ZTEST, STATE_ZWRITE, STATE_CULL, STATE_FACTOR, STATE_UNITS, STATE_A2C, STATE_READ, STATE_WRITE, STATE_REF, STATE_STENCIL, STATE_FRONT = STATE_STENCIL + 4, STATE_BACK = STATE_FRONT + 4, STATE_VALUES = STATE_BACK + 4 };
enum PassMode { PASS_ALWAYS, PASS_FORWARD_BASE, PASS_FORWARD_ADD, PASS_SHADOW, PASS_VERTEX, PASS_OTHER, PASS_GRAB };
struct Pass { RNameId name, light_mode, grab; u8 mode; StateValue state[STATE_VALUES]; Variant* vertex; u32 vertex_count; Variant* pixel; u32 pixel_count; };
struct ShaderProperty { RNameId name; int type; };
struct Shader
{
	RNameId name; u32 hash, bytes; int queue; bool supported; ShaderProperty* properties; u32 property_count; Sheet defaults;
	Pass* passes; u32 pass_count; u32 inputs; bool forward, grabs;
	const u8* file; const void* record;
};
bool shaders_open();
void shaders_close();
Shader* shader_get(RShader shader);
const char* name_text(RNameId id);
u32 name_count();
bool program_load(Program* program);
u32 program_registers(const Program* program);
u32 program_loops(const Program* program, const u32** loops);      // parejas (registro, vueltas)
const XsdkShader* program_vertex(Program* program, u32 layout);   // NULL si la malla no le vale

// ---- Materiales
extern Sheet global_sheet;
enum { KEYWORD_UI_CLIP = 1, KEYWORD_EXTERNAL_ALPHA = 2, KEYWORD_LIGHT = 4 };                  // palabras que pone el dibujo
enum { STATE_MASK_INSIDE = 1, STATE_MASK_OUTSIDE = 2, STATE_UI_OVERLAY = 4, STATE_MASK_OPEN = 8, STATE_MASK_CLOSE = 16 };                 // lo que el dibujo cambia del estado
// Un pase de un material con sus variantes, sus constantes ya montadas y sus estados: se rehace cuando cambia algo de lo que sale.
struct PassUse
{
	PassUse* next; u32 key; RShader shader; const Variant* vertex; const Variant* pixel; float* image[2];
	RTexture textures[2][8]; u32 material_version, material_keywords, global_version, global_keywords; bool uses_globals, ready; u32 stamp[2], patched[2];
	XsdkBlendState blend; XsdkDepthStencilState depth; XsdkRasterState raster[2];
};
struct Material { RShader shader; Sheet values; Vec<RNameId> keywords; Vec<RNameId> disabled; int queue; u32 version, keyword_version; PassUse* uses; };
Material* material_get(RMaterial material);
RMaterial material_default(bool ui);
PassUse* material_pass(Material* material, u32 pass, u32 keywords, u32 state);
// Monta las constantes de una etapa: bloque, material (con los valores que declara su sombreador), globales y cero.
void constants_build(const Program* program, const Material* material, const Shader* shader, const Sheet* block, float* image, bool* globals);
void constants_patch(const Program* program, const Material* material, const Shader* shader, float* image);
RTexture texture_value(RNameId name, const Material* material, const Shader* shader, const Sheet* block, bool* globals);
const Sheet* block_get(RBlock block);
bool pass_enabled(const Material* material, const Pass* pass);
void globals_set(RNameId name, const float* values, u32 vectors);
void materials_close();

// ---- Texturas
struct Texture
{
	RTextureDesc desc; XsdkTexture x; XsdkSamplerState sampler; GpuBlock memory; bool target, temporary, busy, written, seen; u8 target_format, samples; bool depth; u32 used_frame; u32 touched, retry;      // último uso o subida, y cuándo volver a pedirla
};
Texture* texture_get(RTexture texture);
bool target_memory(Texture* texture);
const XsdkTexture* screen_pixels(RTexture* handle);      // la imagen del último fotograma
RTexture screen_texture();
RTexture texture_builtin(RNameId name, int dim);        // white, black, grey, bump; gris si no se conoce el nombre
bool textures_open();
void textures_close();
void textures_age();                                    // suelta las temporales que nadie pide desde hace unos fotogramas

// ---- Mallas
struct Mesh
{
	bool dynamic; u32 layout, stride, vertex_count, index_count; u8* vertices; u16* indices; GpuBlock gpu; u32 vertex_address, index_address, ring_frame, used_frame; Vec<RSubMesh> parts; RBounds bounds;
};
Mesh* mesh_get(RMesh mesh);
bool mesh_upload(Mesh* mesh);                           // deja vertex_address e index_address listas
bool mesh_cpu(Mesh* mesh);                              // deja vertices e indices listos
void meshes_idle();                                     // suelta la copia de las dinámicas que ya nadie pide
void meshes_close();

// ---- Destinos y dibujo
struct Geometry { u32 layout, address, bytes, indices, count, primitive; };                   // indices 0: dibujo sin índices
struct DrawState
{
	float values[DRAW_VALUES][16]; RTexture main_texture, alpha_texture; const Sheet* block; bool mirrored; u32 version;
	u32 changed[DRAW_VALUES + 1];                       // version en que cambió cada valor y, al final, la textura principal
};
extern DrawState draw_state; extern u32 image_stamp;
void draw_value(DrawValue which, const float* value, u32 floats);
void draw_values_reset();                               // color blanco, sin recorte, sin volteo, texturas del material
void draw_textures(RTexture main, RTexture alpha);
void draw_values_canvas(const RMatrix* object, RTexture main, RTexture alpha, const float* clip, const RVec2& softness, bool letters);
void draw_object(const RMatrix* matrix);                // identidad si es NULL
void draw_geometry(RMaterial material, u32 pass, u32 keywords, u32 state, const Geometry& geometry);
// Todos los pases que tocan en la vía directa, con las copias de pantalla que pidan.
// every: también los pases con un LightMode que ninguna cámara dibuja, que es lo que hace una lista de órdenes si no se le dice el pase.
void draw_material(RMaterial material, u32 keywords, u32 state, const Geometry* geometry, u32 count, bool every = false);
// st: escala (xy) y desplazamiento (zw) de la uv. raw: si el origen es la pantalla, se copia como está en la memoria, con la fila de arriba en v = 0.
void blit_draw(RTexture source, RTexture target, RMaterial material, int pass, const RVec4& st, bool raw);

struct View { RMatrix view, projection; float position[3]; float near_clip, far_clip; bool orthographic; float size; };
void view_set(const View& view, bool matrices_only = false);      // según el destino puesto: llamarla después de target_set. matrices_only: un Blit conserva los demás datos de la última cámara
extern View view_current;                               // la última puesta; cambiar de destino obliga a repetirla
extern RTexture target_wanted;                          // 0 = pantalla
void target_set(RTexture target);                       // también vuelve a la ventana entera y quita el recorte
void target_size(u32* width, u32* height);
bool target_flipped();
void target_viewport(const RRect* pixels);              // origen abajo a la izquierda, como Unity; NULL = entera
void target_scissor(const RRect* pixels);
void target_clear(const RRect* pixels, const float* rgba, bool depth, float depth_value);
void target_flush();                                    // pasa a su textura lo dibujado
void target_grab(RNameId name);
void target_depth_grab();                               // copia la profundidad del destino a _CameraDepthTexture
bool draw_open(const RenderConfig* config);
void draw_close();
void draw_state_reset();

struct Frame { u32 number, slot; RenderConfig config; RenderStats stats, last; bool open, display; u32 width, height; };
extern Frame frame;
extern RenderCallbacks callbacks;
void canvases_trace();
extern int tracing;                                    // 2: este fotograma se anota

// ---- Escena
void scene_open();
void scene_close();
void scene_overlays();                                  // lienzos superpuestos, sobre la pantalla
void scene_visibility();                                // avisa de los renderers que han aparecido o desaparecido
void scene_queued_clear();
void cameras_draw();
void lights_apply();
void commands_run(RCommands commands, RTexture camera_target);
struct SpriteVertex { float position[3]; u32 color; float uv[2]; };
struct Canvas; struct Camera;
bool canvas_visible(u32 index, RCamera camera, u32 mask, int* layer_value, int* order, float position[3]);      // lienzos de cámara y de mundo que tocan
u32 canvas_count();
void canvas_draw(u32 index, u32 state);
bool renderer_draw(RRenderer renderer, RMaterial material, int submesh, int pass);      // CommandBuffer.DrawRenderer
bool mesh_geometry(Mesh* mesh, int submesh, Geometry* geometry);
void camera_view(const RCameraState* state, u32 width, u32 height, View* view);
u32 pack_color(float r, float g, float b, float a);

// ---- Cuentas
void matrix_mul(RMatrix* out, const RMatrix* a, const RMatrix* b);
void matrix_identity(RMatrix* out);
bool matrix_inverse(RMatrix* out, const RMatrix* m);
float matrix_determinant3(const RMatrix* m);
static inline void matrix_point(const float* m, const float* p, float* o) {
	const float x = p[0], y = p[1], z = p[2];
	o[0] = m[0] * x + m[4] * y + m[8] * z + m[12]; o[1] = m[1] * x + m[5] * y + m[9] * z + m[13]; o[2] = m[2] * x + m[6] * y + m[10] * z + m[14];
}
static inline u32 float_word(float v) { union { float f; u32 u; } b; b.f = v; return b.u; }
u64 time_us();
