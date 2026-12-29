// Backend de Xbox 360 sobre xsdk: GPU, salida de vídeo, audio, mando y archivos.
//
// Las piezas salen del programa de mediciones de M2 (runtime/plat/x360/probe),
// que es donde se comprobó cada llamada. Lo que aquí cambia es la forma: las
// funciones de plat.h en vez de fases de medida.
//
// Hilos: el principal dibuja (xsdk solo admite la GPU desde un hilo), uno llena
// el audio y otro lee los mandos. Los valores que comparten son atómicos de 32
// bits; en este procesador uno de 64 no es una sola instrucción.
#include "../plat.h"

#include <atomic>
#include <fcntl.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "muse360_shaders.h"
#include "xsdk/audio.h"
#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/present.h"
#include "xsdk/shader.h"
#include "xsdk/texture.h"
#include "xsdk/thread.h"
#include "xsdk/xam.h"

// ---- plat_time, plat_log, plat_mem -------------------------------------------------

u64 plat_time_us(void)
{
    struct timespec now;
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    return (u64)now.tv_sec * 1000000u + (u64)now.tv_nsec / 1000u;
}

// xsdk escribe el registro junto al programa (o donde pueda: ver docs/X360.md).
void plat_log(const char* text)
{
    xsdk_log_write("%s", text);
}

void* plat_mem_alloc(u32 size)
{
    return memalign(16, size != 0 ? size : 1u);
}

void plat_mem_free(void* block)
{
    free(block);
}

// Espera hasta 2 s a que termine un hilo y cierra su identificador. Sondea en vez
// de bloquearse: un hilo esperando a otro detiene el audio del sistema.
static int join_thread(HANDLE thread, const char* who)
{
    const int64_t now = 0;
    const u64 start = plat_time_us();
    NTSTATUS status;
    if (thread == 0) {
        return 1;
    }
    for (;;) {
        status = NtWaitForSingleObjectEx(thread, USER_MODE, 0, &now);
        if (status != STATUS_TIMEOUT || plat_time_us() - start > 2000000) {
            break;
        }
        (void)xsdk_thread_sleep(1);
    }
    (void)NtClose(thread);
    if (status != STATUS_SUCCESS) {
        xsdk_log_write("%s: el hilo no terminó: 0x%08X", who, (unsigned)status);
        return 0;
    }
    return 1;
}

// ---- plat_fs -----------------------------------------------------------------------

// Lectura directa, sin el búfer de stdio: cada petición es una lectura del sistema.
// Las rutas relativas parten de la carpeta del programa.
struct PlatFile {
    int fd;
    u64 size;
};

PlatFile* plat_fs_open(const char* path)
{
    struct stat info;
    const int fd = open(path, O_RDONLY);
    if (fd < 0) {
        return 0;
    }
    if (fstat(fd, &info) != 0 || info.st_size < 0) {
        (void)close(fd);
        return 0;
    }
    PlatFile* const file = (PlatFile*)malloc(sizeof(PlatFile));
    if (file == 0) {
        (void)close(fd);
        return 0;
    }
    file->fd = fd;
    file->size = (u64)info.st_size;
    return file;
}

u64 plat_fs_size(PlatFile* file)
{
    return file->size;
}

int plat_fs_read(PlatFile* file, u64 offset, void* dst, u32 size)
{
    u32 done = 0;
    if (offset > file->size || size > file->size - offset) {
        return 0;
    }
    while (done < size) {
        const ssize_t got = pread(file->fd, (u8*)dst + done, size - done, (off_t)(offset + done));
        if (got <= 0) {
            return 0;
        }
        done += (u32)got;
    }
    return 1;
}

void plat_fs_close(PlatFile* file)
{
    if (file != 0) {
        (void)close(file->fd);
        free(file);
    }
}

static int write_fully(int fd, const void* data, u32 size)
{
    u32 done = 0;
    while (done < size) {
        const ssize_t put = write(fd, (const u8*)data + done, size - done);
        if (put <= 0) {
            return 0;
        }
        done += (u32)put;
    }
    return 1;
}

int plat_fs_write_all(const char* path, const void* data, u32 size)
{
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        return 0;
    }
    const int ok = write_fully(fd, data, size);
    return close(fd) == 0 && ok;
}

// ---- argumentos --------------------------------------------------------------------

enum {
    ARGS_BYTES = 1024,
    ARGS_MAX = 32
};

static const char ARGS_FILE[] = "muse360.args";
static char g_args_text[ARGS_BYTES];
static char g_arg_empty[] = "";
static char g_arg_demo[] = "demo.mpk";
static char* g_args[ARGS_MAX + 2];

extern "C" int __real_main(int argc, char** argv);
extern "C" int __wrap_main(int argc, char** argv);

// La consola lanza el programa sin argumentos. Se leen de muse360.args, un
// archivo de texto junto al programa con lo mismo que iría en la línea de
// órdenes; las comillas dobles guardan los espacios. Sin archivo se juega
// demo.mpk.
//
// El programa se enlaza con --wrap=main: xsdk llama a esta función y ella al
// main de runtime/app, que así no sabe nada de la consola.
int __wrap_main(int argc, char** argv)
{
    int count = 1;
    if (argc > 1) {
        return __real_main(argc, argv);
    }
    g_args[0] = g_arg_empty;
    PlatFile* const file = plat_fs_open(ARGS_FILE);
    if (file != 0) {
        const u64 size = plat_fs_size(file);
        if (size < ARGS_BYTES && plat_fs_read(file, 0, g_args_text, (u32)size)) {
            char* p = g_args_text;
            g_args_text[size] = 0;
            const u8* const head = (const u8*)g_args_text;
            if (size >= 3 && head[0] == 0xEF && head[1] == 0xBB && head[2] == 0xBF) {
                // Marca de UTF-8 que dejan algunos editores de Windows.
                p += 3;
            }
            if (memchr(g_args_text, 0, (size_t)size) != 0) {
                // UTF-16, con marca o sin ella: mejor parar que jugar otra canción.
                xsdk_log_write("error: %s está en UTF-16 o trae bytes nulos; guárdalo como UTF-8 o ANSI", ARGS_FILE);
                plat_fs_close(file);
                return 1;
            }
            while (count <= ARGS_MAX) {
                while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
                    p++;
                }
                if (*p == 0) {
                    break;
                }
                const int quoted = *p == '"';
                p += quoted;
                g_args[count++] = p;
                while (*p != 0 && (quoted ? *p != '"' : (*p != ' ' && *p != '\t' && *p != '\r' && *p != '\n'))) {
                    p++;
                }
                if (*p != 0) {
                    *p++ = 0;
                }
            }
        } else {
            xsdk_log_write("aviso: %s no se pudo leer o pasa de %d bytes; se ignora", ARGS_FILE, ARGS_BYTES - 1);
        }
        plat_fs_close(file);
    }
    if (count == 1) {
        g_args[count++] = g_arg_demo;
    }
    g_args[count] = 0;
    return __real_main(count, g_args);
}

// ---- plat_gfx ----------------------------------------------------------------------

enum {
    BUFFERS = 2,
    SWAP_INTERVAL = 1,
    // La primera apertura de la Guía de la consola retiene un fotograma casi 3 s.
    BEGIN_TIMEOUT_MS = 5000,
    FENCE_TIMEOUT_MS = 2000,
    // x, y, luego rojo, verde, azul y alfa, luego u, v.
    VERTEX_WORDS = 8,
    STRIDE_BYTES = VERTEX_WORDS * 4,
    RECT_VERTICES = 6,
    RECT_WORDS = RECT_VERTICES * VERTEX_WORDS,
    RECT_BYTES = RECT_WORDS * 4,
    // Los que admite un fotograma, más uno para el fondo.
    FRAME_RECTS = 8192,
    BLOCK_RECTS = FRAME_RECTS + 1,
    BLOCK_BYTES = BLOCK_RECTS * RECT_BYTES,
    BLOCKS = 2,
    // Un dibujo lleva el número de vértices en 16 bits.
    DRAW_RECTS = 65535 / RECT_VERTICES,
    TEXTURES = 8,
    // Sin salida de vídeo (un emulador): el fotograma dura lo que un refresco de 60 Hz.
    BLIND_FRAME_US = 16667,
    CAPTURE_PATH_BYTES = 260
};

static const u32 STRIDE = STRIDE_BYTES;

static const XsdkVertexElement RECT_LAYOUT[] = {
    { XSDK_USAGE_POSITION, 0, XSDK_VERTEX_FLOAT2, 0, 0, {}, false },
    { XSDK_USAGE_COLOR, 0, XSDK_VERTEX_FLOAT4, 0, 8, {}, false },
};

static const XsdkVertexElement TEX_LAYOUT[] = {
    { XSDK_USAGE_POSITION, 0, XSDK_VERTEX_FLOAT2, 0, 0, {}, false },
    { XSDK_USAGE_COLOR, 0, XSDK_VERTEX_FLOAT4, 0, 8, {}, false },
    { XSDK_USAGE_TEXCOORD, 0, XSDK_VERTEX_FLOAT2, 0, 24, {}, false },
};

struct Texture {
    XsdkTexture texture;
    int used;
};

static int g_gpu_open;
static int g_shaders_loaded;
static int g_display_open;
static u32 g_width = PLAT_CANVAS_WIDTH;
static u32 g_height = PLAT_CANVAS_HEIGHT;
static u32 g_frame_index;
static u64 g_blind_next_us;
static int g_display_failed; // la salida de vídeo dejó de responder
static int g_quit_sent;      // el juego ya recibió el aviso de salir
static int g_warned_rects;

static XsdkShader g_rect_vs;
static XsdkShader g_rect_ps;
static XsdkShader g_tex_vs;
static XsdkShader g_tex_ps;
static XsdkBlendState g_blend;
static XsdkSamplerState g_sampler;

static volatile uint32_t* g_vertices;
static u32 g_block_fence[BLOCKS];
static int g_block_used[BLOCKS];

static Texture g_textures[TEXTURES];

// Destino fuera de pantalla: para guardar fotogramas y para dibujar sin salida de vídeo.
static XsdkTexture g_target;
static int g_target_ready;
static char g_capture_path[CAPTURE_PATH_BYTES];
static int g_capture_pending;
static u32 g_capture_row[PLAT_CANVAS_WIDTH];

static u32 float_word(float value)
{
    u32 word;
    memcpy(&word, &value, sizeof word);
    return word;
}

// Los centros de los píxeles están donde los pone Direct3D 9: el borde de un
// rectángulo va medio píxel antes del primer píxel que cubre.
static float clip_x(float pixel, float width)
{
    return (pixel - 0.5f) / (width * 0.5f) - 1.0f;
}

static float clip_y(float pixel, float height)
{
    return 1.0f - (pixel - 0.5f) / (height * 0.5f);
}

static void put_vertex(volatile uint32_t* v, u32 x, u32 y, const u32* color, u32 u, u32 t)
{
    v[0] = x;
    v[1] = y;
    v[2] = color[0];
    v[3] = color[1];
    v[4] = color[2];
    v[5] = color[3];
    v[6] = u;
    v[7] = t;
}

// Escribe los dos triángulos de un rectángulo del lienzo en la memoria de la GPU.
// Esa memoria solo admite escrituras volátiles de 32 bits, y en orden.
static void put_rect(volatile uint32_t* v, float x, float y, float w, float h, u32 rgba)
{
    const float scale_x = (float)g_width / (float)PLAT_CANVAS_WIDTH;
    const float scale_y = (float)g_height / (float)PLAT_CANVAS_HEIGHT;
    const u32 left = float_word(clip_x(x * scale_x, (float)g_width));
    const u32 right = float_word(clip_x((x + w) * scale_x, (float)g_width));
    const u32 top = float_word(clip_y(y * scale_y, (float)g_height));
    const u32 bottom = float_word(clip_y((y + h) * scale_y, (float)g_height));
    const u32 color[4] = { float_word((float)(rgba >> 24 & 0xFF) / 255.0f),
        float_word((float)(rgba >> 16 & 0xFF) / 255.0f), float_word((float)(rgba >> 8 & 0xFF) / 255.0f),
        float_word((float)(rgba & 0xFF) / 255.0f) };
    const u32 zero = float_word(0.0f);
    const u32 one = float_word(1.0f);
    put_vertex(v + 0 * VERTEX_WORDS, left, top, color, zero, zero);
    put_vertex(v + 1 * VERTEX_WORDS, right, top, color, one, zero);
    put_vertex(v + 2 * VERTEX_WORDS, left, bottom, color, zero, one);
    put_vertex(v + 3 * VERTEX_WORDS, left, bottom, color, zero, one);
    put_vertex(v + 4 * VERTEX_WORDS, right, top, color, one, zero);
    put_vertex(v + 5 * VERTEX_WORDS, right, bottom, color, one, one);
}

// Textura de un rectángulo, o 0 si es de color liso o su textura ya no existe.
static const XsdkTexture* rect_texture(const PlatRect* rect)
{
    if (rect->texture == 0 || rect->texture > TEXTURES || !g_textures[rect->texture - 1].used) {
        return 0;
    }
    return &g_textures[rect->texture - 1].texture;
}

// Dibuja el fondo y la lista ya subidos a `address`. Los rectángulos seguidos con
// la misma textura, o todos lisos, van en un solo dibujo.
static void draw_frame(u32 address, const PlatRect* rects, u32 count)
{
    u32 i = 0;
    xsdk_gpu_set_blend(&g_blend);
    // El fondo, que ocupa el primer hueco del bloque, es liso.
    const XsdkTexture* texture = 0;
    u32 first = 0;
    u32 run = 1;
    for (;;) {
        while (i < count && rect_texture(&rects[i]) == texture && run < DRAW_RECTS) {
            run++;
            i++;
        }
        if (texture == 0) {
            xsdk_gpu_set_shaders(&g_rect_vs, &g_rect_ps);
            xsdk_built_shader_set_literals(&rect_vert);
            xsdk_built_shader_set_literals(&rect_frag);
        } else {
            xsdk_gpu_set_shaders(&g_tex_vs, &g_tex_ps);
            xsdk_built_shader_set_literals(&tex_vert);
            xsdk_built_shader_set_literals(&tex_frag);
            xsdk_gpu_set_texture(TEX_FRAG_SAMPLER_0_0, texture, &g_sampler);
        }
        xsdk_gpu_set_vertices(0, address + first * RECT_BYTES, run * RECT_BYTES);
        xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_LIST, run * RECT_VERTICES);
        if (i >= count) {
            break;
        }
        // El rectángulo i va en el hueco i + 1 del bloque.
        texture = rect_texture(&rects[i]);
        first = i + 1;
        run = 1;
        i++;
    }
}

static int load_shaders(void)
{
    NTSTATUS status = xsdk_shader_load(&g_rect_vs, rect_vert.container, rect_vert.container_bytes);
    if (NT_SUCCESS(status)) {
        status = xsdk_shader_load(&g_rect_ps, rect_frag.container, rect_frag.container_bytes);
    }
    if (NT_SUCCESS(status)) {
        status = xsdk_shader_load(&g_tex_vs, tex_vert.container, tex_vert.container_bytes);
    }
    if (NT_SUCCESS(status)) {
        status = xsdk_shader_load(&g_tex_ps, tex_frag.container, tex_frag.container_bytes);
    }
    if (NT_SUCCESS(status)) {
        status = xsdk_shader_set_vertex_layout(&g_rect_vs, RECT_LAYOUT, sizeof RECT_LAYOUT / sizeof RECT_LAYOUT[0],
            &STRIDE);
    }
    if (NT_SUCCESS(status)) {
        status = xsdk_shader_set_vertex_layout(&g_tex_vs, TEX_LAYOUT, sizeof TEX_LAYOUT / sizeof TEX_LAYOUT[0],
            &STRIDE);
    }
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("gfx: no se pudieron cargar los shaders: 0x%08X", (unsigned)status);
        return 0;
    }
    return 1;
}

// La consola no tiene ventanas ni varias pantallas.
void plat_gfx_placement(int display, int take_focus)
{
    (void)display;
    (void)take_focus;
}

int plat_gfx_open(const char* title)
{
    (void)title;
    if (g_gpu_open) {
        return 1;
    }
    NTSTATUS status = xsdk_gpu_open();
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("gfx: xsdk_gpu_open failed: 0x%08X", (unsigned)status);
        return 0;
    }
    g_gpu_open = 1;
    if (!load_shaders()) {
        plat_gfx_close();
        return 0;
    }
    g_shaders_loaded = 1;
    g_vertices = xsdk_gpu_alloc(BLOCKS * BLOCK_BYTES);
    if (!g_vertices) {
        xsdk_log_write("gfx: no hay memoria de GPU para los vértices");
        plat_gfx_close();
        return 0;
    }
    XsdkBlend blend{};
    blend.color_source = XSDK_BLEND_SRC_ALPHA;
    blend.color_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA;
    blend.color_op = XSDK_BLEND_OP_ADD;
    blend.alpha_source = XSDK_BLEND_ONE;
    blend.alpha_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA;
    blend.alpha_op = XSDK_BLEND_OP_ADD;
    blend.write_mask = XSDK_WRITE_ALL;
    xsdk_gpu_blend_state(&g_blend, &blend);
    XsdkSampler sampler{};
    sampler.mag_filter = sampler.min_filter = XSDK_FILTER_LINEAR;
    sampler.mip_filter = XSDK_FILTER_POINT;
    sampler.address_u = sampler.address_v = sampler.address_w = XSDK_ADDRESS_CLAMP;
    xsdk_texture_sampler_state(&g_sampler, &sampler);

    uint32_t width = 0;
    uint32_t height = 0;
    status = xsdk_present_open(XSDK_DISPLAY_720P, BUFFERS, SWAP_INTERVAL, &width, &height);
    if (NT_SUCCESS(status)) {
        g_display_open = 1;
        g_width = width;
        g_height = height;
        xsdk_log_write("gfx: pantalla=%ux%u", (unsigned)width, (unsigned)height);
    } else {
        // Pasa en los emuladores que no imitan la salida de vídeo. La partida sigue
        // y se dibuja fuera de pantalla, para que las pruebas por lotes corran.
        xsdk_log_write("gfx: sin salida de vídeo (xsdk_present_open: 0x%08X); se dibuja fuera de pantalla",
            (unsigned)status);
        g_width = PLAT_CANVAS_WIDTH;
        g_height = PLAT_CANVAS_HEIGHT;
    }
    if (g_width == PLAT_CANVAS_WIDTH && g_height == PLAT_CANVAS_HEIGHT) {
        status = xsdk_texture_create(&g_target, XSDK_FORMAT_A8R8G8B8, PLAT_CANVAS_WIDTH, PLAT_CANVAS_HEIGHT, 1, true);
        if (NT_SUCCESS(status)) {
            g_target_ready = 1;
        } else {
            xsdk_log_write("gfx: no se pudo crear el destino fuera de pantalla: 0x%08X", (unsigned)status);
        }
    }
    g_frame_index = 0;
    g_blind_next_us = 0;
    return 1;
}

u32 plat_gfx_texture_create(const PlatTextureDesc* desc)
{
    const int dxt5 = desc->format == PLAT_TEXTURE_DXT5;
    const u32 block_bytes = dxt5 ? 16 : 8;
    const u32 blocks_w = desc->width / 4u;
    const u32 blocks_h = desc->height / 4u;
    u32 slot = 0;
    if (!g_gpu_open || (desc->format != PLAT_TEXTURE_DXT1 && !dxt5) || desc->width == 0 || desc->height == 0
        || desc->width % 4 != 0 || desc->height % 4 != 0 || desc->size != blocks_w * blocks_h * block_bytes) {
        xsdk_log_write("gfx: textura no admitida: %ux%u formato=%u bytes=%u", (unsigned)desc->width,
            (unsigned)desc->height, (unsigned)desc->format, (unsigned)desc->size);
        return 0;
    }
    while (slot < TEXTURES && g_textures[slot].used) {
        slot++;
    }
    if (slot == TEXTURES) {
        xsdk_log_write("gfx: no caben más de %d texturas", TEXTURES);
        return 0;
    }
    // La GPU lee cada palabra de 16 bits en el orden de la máquina, que es el de
    // un pack marcado con «palabras invertidas». Los demás se invierten aquí.
    const u8* data = desc->data;
    u8* swapped = 0;
    if ((desc->flags & PLAT_TEXTURE_SWAP16) == 0) {
        swapped = (u8*)malloc(desc->size);
        if (swapped == 0) {
            return 0;
        }
        for (u32 i = 0; i + 1 < desc->size; i += 2) {
            swapped[i] = desc->data[i + 1];
            swapped[i + 1] = desc->data[i];
        }
        data = swapped;
    }
    XsdkTexture* const texture = &g_textures[slot].texture;
    const NTSTATUS status = xsdk_texture_create(texture, dxt5 ? XSDK_FORMAT_DXT5 : XSDK_FORMAT_DXT1, desc->width,
        desc->height, 1, true);
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("gfx: xsdk_texture_create failed: 0x%08X", (unsigned)status);
        free(swapped);
        return 0;
    }
    xsdk_texture_upload(texture, 0, data, blocks_w * block_bytes);
    xsdk_gpu_invalidate(texture->address, texture->size_bytes);
    free(swapped);
    g_textures[slot].used = 1;
    return slot + 1;
}

void plat_gfx_texture_destroy(u32 texture)
{
    if (texture == 0 || texture > TEXTURES || !g_textures[texture - 1].used) {
        return;
    }
    // Lo que se libera no puede estar aún en uso por la GPU.
    (void)xsdk_gpu_wait(xsdk_gpu_fence(), FENCE_TIMEOUT_MS);
    xsdk_texture_free(&g_textures[texture - 1].texture);
    g_textures[texture - 1].used = 0;
}

static void put_le16(u8* p, u32 value)
{
    p[0] = (u8)value;
    p[1] = (u8)(value >> 8);
}

static void put_le32(u8* p, u32 value)
{
    put_le16(p, value);
    put_le16(p + 2, value >> 16);
}

// Escribe el destino fuera de pantalla como BMP de 24 bits. La lectura de esa
// memoria es lenta: solo se hace cuando se pide un fotograma.
static int write_capture(const char* path)
{
    static u8 row[PLAT_CANVAS_WIDTH * 3];
    u8 header[54];
    const u32 pixels = PLAT_CANVAS_WIDTH * PLAT_CANVAS_HEIGHT * 3;
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        return 0;
    }
    memset(header, 0, sizeof header);
    header[0] = 'B';
    header[1] = 'M';
    put_le32(header + 2, (u32)sizeof header + pixels);
    put_le32(header + 10, (u32)sizeof header);
    put_le32(header + 14, 40);
    put_le32(header + 18, PLAT_CANVAS_WIDTH);
    put_le32(header + 22, PLAT_CANVAS_HEIGHT);
    put_le16(header + 26, 1);
    put_le16(header + 28, 24);
    put_le32(header + 34, pixels);
    int ok = write_fully(fd, header, sizeof header);
    // Un BMP guarda las filas de abajo arriba, y cada píxel como azul, verde y rojo.
    for (u32 y = PLAT_CANVAS_HEIGHT; ok && y-- > 0;) {
        xsdk_texture_download_rows(&g_target, 0, y, 1, g_capture_row, sizeof g_capture_row);
        for (u32 x = 0; x < PLAT_CANVAS_WIDTH; x++) {
            const u32 argb = g_capture_row[x];
            row[x * 3 + 0] = (u8)argb;
            row[x * 3 + 1] = (u8)(argb >> 8);
            row[x * 3 + 2] = (u8)(argb >> 16);
        }
        ok = write_fully(fd, row, sizeof row);
    }
    return close(fd) == 0 && ok;
}

// Dibuja el fotograma en el destino fuera de pantalla y, si se pidió, lo guarda.
static void draw_offscreen(u32 address, const PlatRect* rects, u32 count, u32 block)
{
    xsdk_gpu_set_target(g_width, g_height);
    draw_frame(address, rects, count);
    xsdk_gpu_resolve_texture(&g_target, 0xFF000000);
    const u32 fence = xsdk_gpu_fence();
    g_block_fence[block] = fence;
    g_block_used[block] = 1;
    if (g_capture_pending) {
        g_capture_pending = 0;
        const NTSTATUS status = xsdk_gpu_wait(fence, FENCE_TIMEOUT_MS);
        if (!NT_SUCCESS(status) || !write_capture(g_capture_path)) {
            xsdk_log_write("aviso: no se pudo guardar el fotograma en %s", g_capture_path);
        }
    }
}

static int g_system_ui; // la Guía o un diálogo del sistema está abierto

void plat_gfx_present(const PlatRect* rects, u32 count, u32 clear_rgba)
{
    uint32_t front = 0;
    if (!g_gpu_open || !g_vertices) {
        return;
    }
    if (count > FRAME_RECTS) {
        if (!g_warned_rects) {
            g_warned_rects = 1;
            xsdk_log_write("aviso: un fotograma trae %u rectángulos y solo se dibujan %d", (unsigned)count,
                FRAME_RECTS);
        }
        count = FRAME_RECTS;
    }
    if (g_display_failed) {
        // No se envía nada más a la GPU: con ella colgada, xsdk esperaría sin plazo.
        (void)xsdk_thread_sleep(16);
        return;
    }
    if (g_display_open) {
        // xsdk pide una llamada por fotograma para seguir los avisos del sistema.
        g_system_ui = xsdk_system_ui_open() ? 1 : 0;
        const NTSTATUS status = xsdk_present_begin(&front, BEGIN_TIMEOUT_MS);
        if (!NT_SUCCESS(status)) {
            // El plazo cubre de sobra lo que retiene la Guía al abrirse: si se agota, la
            // GPU está colgada y reintentar no la recupera. Se pide salir, como en PC,
            // para no dejar la canción sonando con la pantalla congelada.
            g_display_failed = 1;
            xsdk_log_write("error: la salida de vídeo ha dejado de funcionar (xsdk_present_begin: 0x%08X); se cierra",
                (unsigned)status);
            if (g_capture_pending) {
                g_capture_pending = 0;
                xsdk_log_write("aviso: no se pudo guardar el fotograma en %s", g_capture_path);
            }
            return;
        }
    } else {
        // Sin refresco al que esperar, el ritmo lo pone el reloj.
        u64 now = plat_time_us();
        while (now < g_blind_next_us) {
            (void)xsdk_thread_sleep(1);
            now = plat_time_us();
        }
        g_blind_next_us = (now - g_blind_next_us > BLIND_FRAME_US ? now : g_blind_next_us) + BLIND_FRAME_US;
    }
    // Dos bloques de vértices que se alternan: la GPU puede estar leyendo todavía
    // el del fotograma anterior.
    const u32 block = g_frame_index % BLOCKS;
    volatile uint32_t* const vertices = g_vertices + block * (BLOCK_BYTES / 4);
    if (g_block_used[block]) {
        (void)xsdk_gpu_wait(g_block_fence[block], FENCE_TIMEOUT_MS);
    }
    // El fondo es un rectángulo más: lo que deja una copia es el borrado anterior.
    put_rect(vertices, 0.0f, 0.0f, (float)PLAT_CANVAS_WIDTH, (float)PLAT_CANVAS_HEIGHT, clear_rgba | 0xFF);
    for (u32 i = 0; i < count; i++) {
        put_rect(vertices + (i + 1) * RECT_WORDS, rects[i].x, rects[i].y, rects[i].w, rects[i].h, rects[i].rgba);
    }
    const u32 address = xsdk_gpu_address(g_vertices) + block * BLOCK_BYTES;
    xsdk_gpu_invalidate(address, (count + 1) * RECT_BYTES);
    if (g_target_ready && (g_capture_pending || !g_display_open)) {
        draw_offscreen(address, rects, count, block);
    } else if (g_capture_pending) {
        g_capture_pending = 0;
        xsdk_log_write("aviso: no se pudo guardar el fotograma en %s", g_capture_path);
    }
    if (g_display_open) {
        xsdk_gpu_set_target(g_width, g_height);
        draw_frame(address, rects, count);
        xsdk_gpu_resolve(front, g_width, g_height, 0xFF000000);
        g_block_fence[block] = xsdk_gpu_fence();
        g_block_used[block] = 1;
        xsdk_present_end();
    }
    g_frame_index++;
}

int plat_gfx_capture(const char* path)
{
    if (!g_target_ready || strlen(path) >= sizeof g_capture_path) {
        return 0;
    }
    strcpy(g_capture_path, path);
    g_capture_pending = 1;
    return 1;
}

void plat_gfx_close(void)
{
    if (!g_gpu_open) {
        return;
    }
    // Terminar el programa con la Guía abierta cuelga la consola (documentado por
    // xsdk): se sigue presentando hasta que se cierre.
    while (g_display_open && g_system_ui && !g_display_failed) {
        plat_gfx_present(0, 0, 0x000000FF);
    }
    // Nada de lo que se libera puede estar aún en uso por la GPU.
    (void)xsdk_gpu_wait(xsdk_gpu_fence(), FENCE_TIMEOUT_MS);
    if (g_display_open) {
        xsdk_present_close();
        g_display_open = 0;
    }
    for (u32 i = 0; i < TEXTURES; i++) {
        if (g_textures[i].used) {
            xsdk_texture_free(&g_textures[i].texture);
            g_textures[i].used = 0;
        }
    }
    if (g_target_ready) {
        xsdk_texture_free(&g_target);
        g_target_ready = 0;
    }
    if (g_vertices) {
        xsdk_gpu_free(g_vertices);
        g_vertices = 0;
    }
    if (g_shaders_loaded) {
        xsdk_shader_free(&g_tex_ps);
        xsdk_shader_free(&g_tex_vs);
        xsdk_shader_free(&g_rect_ps);
        xsdk_shader_free(&g_rect_vs);
        g_shaders_loaded = 0;
    }
    g_block_used[0] = g_block_used[1] = 0;
    g_capture_pending = 0;
    const NTSTATUS status = xsdk_gpu_close();
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("gfx: xsdk_gpu_close failed: 0x%08X", (unsigned)status);
    }
    g_gpu_open = 0;
}

// ---- plat_audio --------------------------------------------------------------------

enum {
    // Bloques de 256 muestras que el hilo mantiene en cola: 8 son 43 ms. No retrasa
    // el reloj de la canción, que cuenta lo que el sistema ya recogió.
    AUDIO_FRAMES_AHEAD = 8,
    FEED_WAIT_MS = 100,
    THREAD_STACK_BYTES = 64 * 1024,
    // Núcleo 1, primer hilo: el sistema llama al audio desde el hilo 4.
    AUDIO_HARDWARE_THREAD = 2,
    // Núcleo 1, segundo hilo: lejos del hilo principal (0) y del de audio del sistema (4).
    INPUT_HARDWARE_THREAD = 3
};

static const u32 NO_BLOCK = 0xFFFFFFFFu;

static HANDLE g_feeder;
static int g_audio_open;
// Un hilo de audio que no terminó: abrir otra vez pondría dos sobre la misma cola.
static int g_feeder_stuck;
static PlatAudioFill g_fill;
static void* g_fill_user;
static std::atomic<int> g_audio_started;
// Número, contado desde la apertura, del primer bloque con sonido de la partida.
static std::atomic<u32> g_first_block;

static uint32_t feed_thread(void* context)
{
    static s16 pcm[XSDK_AUDIO_FRAME_SAMPLES * 2];
    u32 queued = 0;
    (void)context;
    for (;;) {
        float* frame = 0;
        const NTSTATUS status = xsdk_audio_next_frame(FEED_WAIT_MS, &frame);
        if (status == STATUS_IO_TIMEOUT) {
            continue;
        }
        if (status != STATUS_SUCCESS) {
            return 0;
        }
        volatile float* const out = frame;
        int playing = g_first_block.load(std::memory_order_relaxed) != NO_BLOCK;
        if (!playing && g_audio_started.load(std::memory_order_acquire)) {
            g_first_block.store(queued, std::memory_order_release);
            playing = 1;
        }
        if (playing) {
            g_fill(g_fill_user, pcm, XSDK_AUDIO_FRAME_SAMPLES);
        } else {
            memset(pcm, 0, sizeof pcm);
        }
        // Un bloque son seis canales seguidos; la canción va en los dos delanteros.
        for (u32 channel = 0; channel < XSDK_AUDIO_CHANNELS; channel++) {
            volatile float* const dst = out + channel * XSDK_AUDIO_FRAME_SAMPLES;
            if (channel == XSDK_AUDIO_FRONT_LEFT || channel == XSDK_AUDIO_FRONT_RIGHT) {
                const s16* const src = pcm + (channel == XSDK_AUDIO_FRONT_RIGHT ? 1 : 0);
                for (u32 i = 0; i < XSDK_AUDIO_FRAME_SAMPLES; i++) {
                    dst[i] = (float)src[i * 2] * (1.0f / 32768.0f);
                }
            } else {
                for (u32 i = 0; i < XSDK_AUDIO_FRAME_SAMPLES; i++) {
                    dst[i] = 0.0f;
                }
            }
        }
        xsdk_audio_queue_frame();
        queued++;
    }
}

int plat_audio_open(u32 sample_rate, PlatAudioFill fill, void* user)
{
    if (g_audio_open || g_feeder_stuck) {
        return 0;
    }
    if (sample_rate != XSDK_AUDIO_RATE_HZ) {
        xsdk_log_write("audio: la consola solo reproduce a %d Hz y el pack viene a %u", XSDK_AUDIO_RATE_HZ,
            (unsigned)sample_rate);
        return 0;
    }
    g_fill = fill;
    g_fill_user = user;
    g_audio_started.store(0);
    g_first_block.store(NO_BLOCK);
    NTSTATUS status = xsdk_audio_open(AUDIO_FRAMES_AHEAD);
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("audio: xsdk_audio_open failed: 0x%08X", (unsigned)status);
        return 0;
    }
    status = xsdk_thread_create_on(&g_feeder, THREAD_STACK_BYTES, feed_thread, 0, AUDIO_HARDWARE_THREAD);
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("audio: no se pudo crear el hilo: 0x%08X", (unsigned)status);
        g_feeder = 0;
        (void)xsdk_audio_close();
        return 0;
    }
    g_audio_open = 1;
    return 1;
}

void plat_audio_start(void)
{
    g_audio_started.store(1, std::memory_order_release);
}

u64 plat_audio_frames_played(void)
{
    XsdkAudioStats stats;
    if (!g_audio_open) {
        return 0;
    }
    const u32 first = g_first_block.load(std::memory_order_acquire);
    if (first == NO_BLOCK) {
        return 0;
    }
    // El bloque n deja la cola cuando el contador del sistema llega a n + 1.
    xsdk_audio_stats(&stats);
    return stats.played > first ? (u64)(stats.played - first) * XSDK_AUDIO_FRAME_SAMPLES : 0;
}

void plat_audio_close(void)
{
    XsdkAudioStats stats;
    if (!g_audio_open) {
        return;
    }
    xsdk_audio_stats(&stats);
    const NTSTATUS status = xsdk_audio_close();
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("audio: xsdk_audio_close failed: 0x%08X", (unsigned)status);
    }
    if (!join_thread(g_feeder, "audio")) {
        g_feeder_stuck = 1;
    }
    g_feeder = 0;
    g_audio_open = 0;
    xsdk_log_write("audio: bloques=%u silencios=%u minimo_en_cola=%u espera_maxima_us=%u", (unsigned)stats.played,
        (unsigned)stats.silent, (unsigned)stats.fewest_queued, (unsigned)stats.longest_wait_us);
}

// ---- plat_input --------------------------------------------------------------------

enum {
    QUEUE_SIZE = 256,   // potencia de 2
    PADS = 4,
    POLL_SLEEP_MS = 1
};

struct PadMap {
    u16 mask;
    u8 button;
};

// Los mismos botones que el backend de PC da a un mando. Varios botones físicos
// llevan al mismo botón lógico: ver poll_thread.
static const PadMap PAD_MAP[] = {
    { INPUT_GAMEPAD_A, PLAT_BUTTON_LANE0 },
    { INPUT_GAMEPAD_X, PLAT_BUTTON_LANE0 },
    { INPUT_GAMEPAD_LEFT_SHOULDER, PLAT_BUTTON_LANE0 },
    { INPUT_GAMEPAD_B, PLAT_BUTTON_LANE1 },
    { INPUT_GAMEPAD_Y, PLAT_BUTTON_LANE1 },
    { INPUT_GAMEPAD_RIGHT_SHOULDER, PLAT_BUTTON_LANE1 },
    { INPUT_GAMEPAD_START, PLAT_BUTTON_CONFIRM },
    { INPUT_GAMEPAD_BACK, PLAT_BUTTON_BACK },
    { INPUT_GAMEPAD_DPAD_LEFT, PLAT_BUTTON_LEFT },
    { INPUT_GAMEPAD_DPAD_RIGHT, PLAT_BUTTON_RIGHT },
    { INPUT_GAMEPAD_DPAD_UP, PLAT_BUTTON_UP },
    { INPUT_GAMEPAD_DPAD_DOWN, PLAT_BUTTON_DOWN },
};

static HANDLE g_poller;
static int g_poller_started;
static std::atomic<int> g_poll_stop;
static PlatInputEvent g_queue[QUEUE_SIZE];
static std::atomic<u32> g_queue_head;   // lo avanza el hilo de lectura
static std::atomic<u32> g_queue_tail;   // lo avanza el hilo principal

static void push_event(u64 time_us, u8 button, u8 down)
{
    const u32 head = g_queue_head.load(std::memory_order_relaxed);
    if (head - g_queue_tail.load(std::memory_order_acquire) >= QUEUE_SIZE) {
        return;   // nadie los recoge: se pierden los más nuevos
    }
    g_queue[head % QUEUE_SIZE].time_us = time_us;
    g_queue[head % QUEUE_SIZE].button = button;
    g_queue[head % QUEUE_SIZE].down = down;
    g_queue_head.store(head + 1, std::memory_order_release);
}

// Lee los cuatro puertos sin parar y fecha cada cambio: el juego necesita el
// instante de una pulsación con más precisión que un fotograma.
static uint32_t poll_thread(void* context)
{
    u16 held[PADS];
    (void)context;
    memset(held, 0, sizeof held);
    while (!g_poll_stop.load(std::memory_order_acquire)) {
        for (u32 pad = 0; pad < PADS; pad++) {
            INPUT_STATE state;
            u16 buttons = 0;
            memset(&state, 0, sizeof state);
            if (XamInputGetState(pad, 0, &state) == ERROR_SUCCESS) {
                buttons = state.gamepad.buttons;
            }
            // Un mando que se apaga suelta todo lo que tenía pulsado.
            const u16 changed = (u16)(buttons ^ held[pad]);
            if (changed == 0) {
                continue;
            }
            const u64 now = plat_time_us();
            held[pad] = buttons;
            // Primero las pulsaciones y después las sueltas: soltar X y pulsar A en la
            // misma vuelta no puede dejar el carril como soltado.
            for (u32 i = 0; i < sizeof PAD_MAP / sizeof PAD_MAP[0]; i++) {
                if ((changed & buttons & PAD_MAP[i].mask) != 0) {
                    push_event(now, PAD_MAP[i].button, 1);
                }
            }
            // Un botón lógico se suelta cuando ya no lo sostiene ningún botón físico de
            // ningún mando, como en PC: quien aguanta una nota larga con A puede tocar
            // X en el mismo carril sin perderla. Se emite una sola suelta por vuelta.
            u32 released = 0;
            for (u32 i = 0; i < sizeof PAD_MAP / sizeof PAD_MAP[0]; i++) {
                const u32 bit = 1u << PAD_MAP[i].button;
                if ((changed & PAD_MAP[i].mask) == 0 || (buttons & PAD_MAP[i].mask) != 0 || (released & bit) != 0) {
                    continue;
                }
                int still_held = 0;
                for (u32 other = 0; other < PADS; other++) {
                    for (u32 k = 0; k < sizeof PAD_MAP / sizeof PAD_MAP[0]; k++) {
                        if (PAD_MAP[k].button == PAD_MAP[i].button && (held[other] & PAD_MAP[k].mask) != 0) {
                            still_held = 1;
                        }
                    }
                }
                if (!still_held) {
                    released |= bit;
                    push_event(now, PAD_MAP[i].button, 0);
                }
            }
        }
        (void)xsdk_thread_sleep(POLL_SLEEP_MS);
    }
    return 0;
}

static void stop_poller(void)
{
    g_poll_stop.store(1, std::memory_order_release);
    (void)join_thread(g_poller, "mando");
    g_poller = 0;
}

// El hilo arranca con la primera consulta: plat.h no tiene una apertura de la entrada.
static void start_poller(void)
{
    if (g_poller_started) {
        return;
    }
    g_poller_started = 1;
    g_poll_stop.store(0);
    const NTSTATUS status = xsdk_thread_create_on(&g_poller, THREAD_STACK_BYTES, poll_thread, 0,
        INPUT_HARDWARE_THREAD);
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("mando: no se pudo crear el hilo de lectura: 0x%08X", (unsigned)status);
        g_poller = 0;
        return;
    }
    (void)atexit(stop_poller);
}

u32 plat_input_poll(PlatInputEvent* out, u32 max_events)
{
    u32 count = 0;
    start_poller();
    u32 tail = g_queue_tail.load(std::memory_order_relaxed);
    const u32 head = g_queue_head.load(std::memory_order_acquire);
    while (tail != head && count < max_events) {
        out[count++] = g_queue[tail % QUEUE_SIZE];
        tail++;
    }
    g_queue_tail.store(tail, std::memory_order_release);
    // La cola es de un solo productor, el hilo de mandos: este aviso, que nace en el
    // hilo principal, se escribe directamente en la salida.
    if (g_display_failed && !g_quit_sent && count < max_events) {
        g_quit_sent = 1;
        out[count].time_us = plat_time_us();
        out[count].button = PLAT_BUTTON_QUIT;
        out[count].down = 1;
        count++;
    }
    return count;
}

int plat_input_interactive(void)
{
    return 1;
}

const char* plat_input_label(int button)
{
    switch (button) {
    case PLAT_BUTTON_LANE0: return "A X LB";
    case PLAT_BUTTON_LANE1: return "B Y RB";
    case PLAT_BUTTON_CONFIRM: return "START";
    case PLAT_BUTTON_BACK: return "BACK";
    }
    return "";
}

// La entrada guionizada es del backend de pruebas.
int plat_input_script(const PlatScriptEvent* events, u32 count)
{
    (void)events;
    (void)count;
    return 0;
}
