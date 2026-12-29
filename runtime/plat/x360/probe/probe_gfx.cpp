// Dibujo: rectángulos de color y con textura, texto y lectura de píxeles.
//
// Es el mismo modelo que plat_gfx en plat.h (una lista de rectángulos sobre un
// lienzo de 1280x720), para saber en M2 si xsdk sirve de base al backend de M3.
#include "probe.h"

#include <stdio.h>
#include <string.h>

#include "muse360_probe_shaders.h"
#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/present.h"
#include "xsdk/shader.h"
#include "xsdk/text.h"
#include "xsdk/texture.h"

enum {
    BUFFERS = 2,
    SWAP_INTERVAL = 1,
    // La primera apertura de la guía de la consola retiene un fotograma casi 3 s.
    BEGIN_TIMEOUT_MS = 5000,
    FENCE_TIMEOUT_MS = 2000,
    // x, y, luego rojo, verde, azul y alfa, luego u, v.
    VERTEX_FLOATS = 8,
    STRIDE_BYTES = VERTEX_FLOATS * 4,
    RECT_VERTICES = 6,
    RECT_BYTES = RECT_VERTICES * STRIDE_BYTES,
    // Un rectángulo más para el fondo.
    BLOCK_RECTS = PROBE_MAX_RECTS + 1,
    BLOCK_BYTES = BLOCK_RECTS * RECT_BYTES,
    BLOCKS = 2,
    // Destino de las comprobaciones: el ancho de una copia es múltiplo de 32.
    TEST_WIDTH = 512,
    TEST_HEIGHT = 448,
    // Tamaño de portada de la instalación medida: no es potencia de 2.
    NPOT_SIDE = 440,
    NPOT_BLOCKS = NPOT_SIDE / 4,
    COLOR_TOLERANCE = 6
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

static int g_gpu_open;
static int g_display_open;
static int g_text_open;
static u32 g_width;
static u32 g_height;
static u32 g_frame_index;
static u64 g_previous_flip_us;
static u32 g_last_draw_us;
static u32 g_last_wait_us;

static XsdkShader g_rect_vs;
static XsdkShader g_rect_ps;
static XsdkShader g_tex_vs;
static XsdkShader g_tex_ps;
static XsdkBlendState g_blend;
static XsdkSamplerState g_sampler_point;
static XsdkSamplerState g_sampler_linear;

static volatile uint32_t* g_vertices;
static u32 g_block_fence[BLOCKS];
static int g_block_used[BLOCKS];
static float g_cpu_vertices[BLOCK_RECTS * RECT_VERTICES * VERTEX_FLOATS];

static XsdkTexture g_test_target;
static int g_test_target_ready;
static u32 g_test_row[TEST_WIDTH];

static XsdkTexture g_cover;
static int g_cover_ready;
static u32 g_cover_width;
static u32 g_cover_height;

// ---- vértices -------------------------------------------------------------------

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

static void put_vertex(float* v, float x, float y, const float* color, float u, float t)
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

// Convierte rectángulos de un lienzo `canvas_w` x `canvas_h` en triángulos para un
// destino de `target_w` x `target_h` píxeles.
static void build_vertices(const ProbeRect* rects, u32 count, float canvas_w, float canvas_h, float target_w,
    float target_h)
{
    const float scale_x = target_w / canvas_w;
    const float scale_y = target_h / canvas_h;
    for (u32 i = 0; i < count; i++) {
        const ProbeRect* r = &rects[i];
        float* v = &g_cpu_vertices[i * RECT_VERTICES * VERTEX_FLOATS];
        const float left = clip_x(r->x * scale_x, target_w);
        const float right = clip_x((r->x + r->w) * scale_x, target_w);
        const float top = clip_y(r->y * scale_y, target_h);
        const float bottom = clip_y((r->y + r->h) * scale_y, target_h);
        const float color[4] = { (float)(r->rgba >> 24 & 0xFF) / 255.0f, (float)(r->rgba >> 16 & 0xFF) / 255.0f,
            (float)(r->rgba >> 8 & 0xFF) / 255.0f, (float)(r->rgba & 0xFF) / 255.0f };
        put_vertex(v + 0 * VERTEX_FLOATS, left, top, color, 0.0f, 0.0f);
        put_vertex(v + 1 * VERTEX_FLOATS, right, top, color, 1.0f, 0.0f);
        put_vertex(v + 2 * VERTEX_FLOATS, left, bottom, color, 0.0f, 1.0f);
        put_vertex(v + 3 * VERTEX_FLOATS, left, bottom, color, 0.0f, 1.0f);
        put_vertex(v + 4 * VERTEX_FLOATS, right, top, color, 1.0f, 0.0f);
        put_vertex(v + 5 * VERTEX_FLOATS, right, bottom, color, 1.0f, 1.0f);
    }
}

// Copia los vértices al bloque de memoria de la GPU. Esa memoria solo admite
// escrituras volátiles de 32 bits, y la GPU puede seguir leyendo lo anterior.
static u32 upload_vertices(u32 block, u32 count)
{
    volatile uint32_t* const dst = g_vertices + block * (BLOCK_BYTES / 4);
    const u32 words = count * RECT_VERTICES * VERTEX_FLOATS;
    if (g_block_used[block]) {
        const NTSTATUS status = xsdk_gpu_wait(g_block_fence[block], FENCE_TIMEOUT_MS);
        if (!NT_SUCCESS(status)) {
            probe_log("gfx: xsdk_gpu_wait failed: 0x%08X", (unsigned)status);
        }
    }
    for (u32 i = 0; i < words; i++) {
        uint32_t word;
        memcpy(&word, &g_cpu_vertices[i], sizeof word);
        dst[i] = word;
    }
    const u32 address = xsdk_gpu_address(g_vertices) + block * BLOCK_BYTES;
    if (words != 0) {
        xsdk_gpu_invalidate(address, words * 4);
    }
    return address;
}

// Dibuja la lista ya subida: los rectángulos lisos seguidos van en un solo dibujo.
static void draw_rects(u32 address, const ProbeRect* rects, u32 count, const XsdkSamplerState* sampler)
{
    u32 i = 0;
    xsdk_gpu_set_blend(&g_blend);
    while (i < count) {
        const int textured = rects[i].texture != 0 && g_cover_ready;
        u32 run = 1;
        if (!textured) {
            while (i + run < count && !(rects[i + run].texture != 0 && g_cover_ready)) {
                run++;
            }
            xsdk_gpu_set_shaders(&g_rect_vs, &g_rect_ps);
            xsdk_built_shader_set_literals(&rect_vert);
            xsdk_built_shader_set_literals(&rect_frag);
        } else {
            xsdk_gpu_set_shaders(&g_tex_vs, &g_tex_ps);
            xsdk_built_shader_set_literals(&tex_vert);
            xsdk_built_shader_set_literals(&tex_frag);
            xsdk_gpu_set_texture(TEX_FRAG_SAMPLER_0_0, &g_cover, sampler);
        }
        xsdk_gpu_set_vertices(0, address + i * RECT_BYTES, run * RECT_BYTES);
        xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_LIST, run * RECT_VERTICES);
        i += run;
    }
}

// ---- apertura y cierre ------------------------------------------------------------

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
        probe_log("gfx: cargar los shaders failed: 0x%08X", (unsigned)status);
        return 0;
    }
    return 1;
}

int probe_gfx_open(void)
{
    NTSTATUS status = xsdk_gpu_open();
    if (!NT_SUCCESS(status)) {
        probe_log("gfx: xsdk_gpu_open failed: 0x%08X", (unsigned)status);
        return 0;
    }
    g_gpu_open = 1;
    if (!load_shaders()) {
        return 0;
    }
    g_vertices = xsdk_gpu_alloc(BLOCKS * BLOCK_BYTES);
    if (!g_vertices) {
        probe_log("gfx: xsdk_gpu_alloc failed");
        return 0;
    }
    status = xsdk_texture_create(&g_test_target, XSDK_FORMAT_A8R8G8B8, TEST_WIDTH, TEST_HEIGHT, 1, true);
    if (!NT_SUCCESS(status)) {
        probe_log("gfx: xsdk_texture_create (destino de pruebas) failed: 0x%08X", (unsigned)status);
    } else {
        g_test_target_ready = 1;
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
    sampler.mag_filter = sampler.min_filter = sampler.mip_filter = XSDK_FILTER_POINT;
    sampler.address_u = sampler.address_v = sampler.address_w = XSDK_ADDRESS_CLAMP;
    xsdk_texture_sampler_state(&g_sampler_point, &sampler);
    sampler.mag_filter = sampler.min_filter = XSDK_FILTER_LINEAR;
    xsdk_texture_sampler_state(&g_sampler_linear, &sampler);
    status = xsdk_text_open();
    if (!NT_SUCCESS(status)) {
        probe_log("gfx: xsdk_text_open failed: 0x%08X", (unsigned)status);
    } else {
        g_text_open = 1;
    }
    return 1;
}

int probe_gfx_display_open(void)
{
    if (!g_gpu_open || g_display_open) {
        return g_display_open;
    }
    uint32_t width = 0;
    uint32_t height = 0;
    const NTSTATUS status = xsdk_present_open(XSDK_DISPLAY_720P, BUFFERS, SWAP_INTERVAL, &width, &height);
    if (!NT_SUCCESS(status)) {
        probe_log("gfx: xsdk_present_open failed: 0x%08X", (unsigned)status);
        return 0;
    }
    g_width = width;
    g_height = height;
    g_display_open = 1;
    probe_log("gfx: pantalla=%ux%u buffers=%u intervalo=%u", (unsigned)width, (unsigned)height, (unsigned)BUFFERS,
        (unsigned)SWAP_INTERVAL);
    return 1;
}

int probe_gfx_has_display(void)
{
    return g_display_open;
}

void probe_gfx_close(void)
{
    if (!g_gpu_open) {
        return;
    }
    // Nada de lo que se libera puede estar aún en uso por la GPU.
    (void)xsdk_gpu_wait(xsdk_gpu_fence(), FENCE_TIMEOUT_MS);
    if (g_text_open) {
        xsdk_text_close();
        g_text_open = 0;
    }
    if (g_display_open) {
        xsdk_present_close();
        g_display_open = 0;
    }
    if (g_cover_ready) {
        xsdk_texture_free(&g_cover);
        g_cover_ready = 0;
    }
    if (g_test_target_ready) {
        xsdk_texture_free(&g_test_target);
        g_test_target_ready = 0;
    }
    if (g_vertices) {
        xsdk_gpu_free(g_vertices);
        g_vertices = 0;
    }
    xsdk_shader_free(&g_tex_ps);
    xsdk_shader_free(&g_tex_vs);
    xsdk_shader_free(&g_rect_ps);
    xsdk_shader_free(&g_rect_vs);
    const NTSTATUS status = xsdk_gpu_close();
    if (!NT_SUCCESS(status)) {
        probe_log("gfx: xsdk_gpu_close failed: 0x%08X", (unsigned)status);
    }
    g_gpu_open = 0;
}

// ---- fotograma en pantalla ----------------------------------------------------------

int probe_gfx_frame(u32 clear_rgba, const ProbeRect* rects, u32 count, const char* text)
{
    static ProbeRect list[BLOCK_RECTS];
    if (!g_display_open) {
        return 0;
    }
    if (count > PROBE_MAX_RECTS) {
        count = PROBE_MAX_RECTS;
    }
    uint32_t address = 0;
    const u64 wait_start = probe_time_us();
    const NTSTATUS status = xsdk_present_begin(&address, BEGIN_TIMEOUT_MS);
    if (!NT_SUCCESS(status)) {
        probe_log("gfx: xsdk_present_begin failed: 0x%08X", (unsigned)status);
        return 0;
    }
    // La espera acaba cuando el buffer de hace dos fotogramas deja la pantalla, es
    // decir, cuando el fotograma anterior a este acaba de mostrarse. xsdk lo mira
    // con pausas de 1 ms (unos 2 ms reales), así que el instante llega con entre 0
    // y 2 ms de retraso.
    g_previous_flip_us = probe_time_us();
    g_last_wait_us = (u32)(g_previous_flip_us - wait_start);
    // El fondo es un rectángulo más: lo que deja una copia es el borrado anterior.
    list[0].x = 0.0f;
    list[0].y = 0.0f;
    list[0].w = (float)PROBE_CANVAS_WIDTH;
    list[0].h = (float)PROBE_CANVAS_HEIGHT;
    list[0].rgba = clear_rgba | 0xFF;
    list[0].texture = 0;
    for (u32 i = 0; i < count; i++) {
        list[i + 1] = rects[i];
    }
    const u32 block = g_frame_index % BLOCKS;
    build_vertices(list, count + 1, (float)PROBE_CANVAS_WIDTH, (float)PROBE_CANVAS_HEIGHT, (float)g_width,
        (float)g_height);
    const u32 vertices = upload_vertices(block, count + 1);
    xsdk_gpu_set_target(g_width, g_height);
    draw_rects(vertices, list, count + 1, &g_sampler_linear);
    if (text != 0 && g_text_open) {
        xsdk_text_draw(48, 36, g_width >= 1280 ? 2 : 1, 0xFFFFFFFF, text);
    }
    xsdk_gpu_resolve(address, g_width, g_height, 0xFF000000);
    g_block_fence[block] = xsdk_gpu_fence();
    g_block_used[block] = 1;
    xsdk_present_end();
    g_last_draw_us = (u32)(probe_time_us() - g_previous_flip_us);
    g_frame_index++;
    return 1;
}

u64 probe_gfx_previous_flip_us(void)
{
    return g_previous_flip_us;
}

u32 probe_gfx_last_draw_us(void)
{
    return g_last_draw_us;
}

u32 probe_gfx_last_wait_us(void)
{
    return g_last_wait_us;
}

u32 probe_gfx_system_frames(void)
{
    XsdkPresentStats stats;
    if (!g_display_open) {
        return 0;
    }
    xsdk_present_stats(&stats);
    return stats.system_frames;
}

// ---- comprobaciones con lectura de píxeles -----------------------------------------------

// Deja el destino de pruebas borrado a `clear_argb` y listo para dibujar.
static void test_begin(u32 clear_argb)
{
    xsdk_gpu_set_target(TEST_WIDTH, TEST_HEIGHT);
    xsdk_gpu_resolve_texture(&g_test_target, clear_argb);
    xsdk_gpu_set_target(TEST_WIDTH, TEST_HEIGHT);
}

// Copia lo dibujado a la textura y espera a que la GPU termine.
static int test_end(void)
{
    xsdk_gpu_resolve_texture(&g_test_target, 0xFF000000);
    const u32 fence = xsdk_gpu_fence();
    g_block_fence[0] = fence;
    g_block_used[0] = 1;
    const NTSTATUS status = xsdk_gpu_wait(fence, FENCE_TIMEOUT_MS);
    if (!NT_SUCCESS(status)) {
        probe_log("gfx: xsdk_gpu_wait (prueba) failed: 0x%08X", (unsigned)status);
        return 0;
    }
    return 1;
}

// Píxel (x, y) del destino de pruebas como 0xAARRGGBB.
static u32 test_pixel(u32 x, u32 y)
{
    xsdk_texture_download_rows(&g_test_target, 0, y, 1, g_test_row, sizeof g_test_row);
    return g_test_row[x];
}

static int channel_close(u32 a, u32 b, u32 shift, u32 tolerance)
{
    const u32 x = a >> shift & 0xFF;
    const u32 y = b >> shift & 0xFF;
    return (x > y ? x - y : y - x) <= tolerance;
}

// Compara rojo, verde y azul; el alfa del destino no se usa.
static int color_close(u32 held, u32 want, u32 tolerance)
{
    return channel_close(held, want, 16, tolerance) && channel_close(held, want, 8, tolerance)
        && channel_close(held, want, 0, tolerance);
}

static int expect_pixel(const char* what, u32 x, u32 y, u32 want, u32 tolerance)
{
    const u32 held = test_pixel(x, y);
    if (color_close(held, want, tolerance)) {
        return 1;
    }
    probe_log("gfx: %s: el pixel (%u, %u) tiene %08X y se esperaba %08X", what, (unsigned)x, (unsigned)y,
        (unsigned)held, (unsigned)want);
    return 0;
}

static void draw_test_rects(const ProbeRect* rects, u32 count, const XsdkSamplerState* sampler)
{
    build_vertices(rects, count, (float)TEST_WIDTH, (float)TEST_HEIGHT, (float)TEST_WIDTH, (float)TEST_HEIGHT);
    const u32 vertices = upload_vertices(0, count);
    draw_rects(vertices, rects, count, sampler);
}

static void test_clear(void)
{
    test_begin(0xFF112233);
    int ok = test_end();
    const u32 held = ok ? test_pixel(7, 5) : 0;
    probe_log("gfx: borrado=FF112233 leido=%08X", (unsigned)held);
    ok = ok && held == 0xFF112233 && test_pixel(TEST_WIDTH - 1, TEST_HEIGHT - 1) == 0xFF112233;
    probe_check("gfx: un destino borrado se lee con el color del borrado", ok);
}

static void test_coverage(void)
{
    const ProbeRect rect = { 10.0f, 10.0f, 10.0f, 10.0f, 0xFF0000FF, 0 };
    test_begin(0xFF000000);
    draw_test_rects(&rect, 1, &g_sampler_point);
    int ok = test_end();
    ok = ok && expect_pixel("cobertura", 10, 10, 0xFFFF0000, 0);
    ok = ok && expect_pixel("cobertura", 19, 19, 0xFFFF0000, 0);
    ok = ok && expect_pixel("cobertura", 9, 10, 0xFF000000, 0);
    ok = ok && expect_pixel("cobertura", 10, 9, 0xFF000000, 0);
    ok = ok && expect_pixel("cobertura", 20, 19, 0xFF000000, 0);
    ok = ok && expect_pixel("cobertura", 19, 20, 0xFF000000, 0);
    probe_check("gfx: un rectangulo cubre exactamente sus pixeles", ok);
}

static void test_blend(void)
{
    // Blanco al 50 % sobre un fondo conocido: cada canal queda a medio camino.
    const ProbeRect rects[2] = { { 32.0f, 32.0f, 64.0f, 64.0f, 0xFFFFFF80, 0 },
        { 200.0f, 32.0f, 64.0f, 64.0f, 0x00FF0000, 0 } };
    test_begin(0xFF204060);
    draw_test_rects(rects, 2, &g_sampler_point);
    int ok = test_end();
    // 0x20 + (0xFF - 0x20) * 128 / 255, y lo mismo en verde y azul.
    ok = ok && expect_pixel("mezcla", 64, 64, 0xFF90A0B0, 3);
    ok = ok && expect_pixel("mezcla", 8, 8, 0xFF204060, 0);
    // Alfa 0: no cambia el fondo.
    ok = ok && expect_pixel("mezcla", 232, 64, 0xFF204060, 0);
    probe_check("gfx: la mezcla por alfa da el color esperado", ok);
}

// Color de un bloque de la textura sintética, en 5:6:5.
static u32 block_565(u32 bx, u32 by)
{
    return (bx % 32) << 11 | (by % 64) << 5 | ((bx + by) % 32);
}

// El mismo color como lo expande la GPU a 8 bits por canal.
static u32 block_argb(u32 bx, u32 by)
{
    const u32 c = block_565(bx, by);
    const u32 r5 = c >> 11 & 0x1F;
    const u32 g6 = c >> 5 & 0x3F;
    const u32 b5 = c & 0x1F;
    return 0xFF000000 | (r5 << 3 | r5 >> 2) << 16 | (g6 << 2 | g6 >> 4) << 8 | (b5 << 3 | b5 >> 2);
}

static int block_transparent(u32 bx, u32 by)
{
    return (bx + by) % 7 == 3;
}

// Una textura de 440x440 en la que cada bloque de 4x4 tiene un solo color. Las
// palabras de 16 bits van en el orden de la máquina, que es como llegan los
// datos de un pack marcado con «palabras invertidas».
static int make_npot(XsdkTexture* texture, int dxt5, int tiled)
{
    static u16 words[NPOT_BLOCKS * NPOT_BLOCKS * 8];
    const u32 block_words = dxt5 ? 8 : 4;
    const NTSTATUS status = xsdk_texture_create(texture, dxt5 ? XSDK_FORMAT_DXT5 : XSDK_FORMAT_DXT1, NPOT_SIDE,
        NPOT_SIDE, 1, tiled != 0);
    if (!NT_SUCCESS(status)) {
        probe_log("gfx: xsdk_texture_create %s %s failed: 0x%08X", dxt5 ? "DXT5" : "DXT1",
            tiled ? "mosaico" : "lineal", (unsigned)status);
        return 0;
    }
    for (u32 by = 0; by < NPOT_BLOCKS; by++) {
        for (u32 bx = 0; bx < NPOT_BLOCKS; bx++) {
            u16* w = &words[(by * NPOT_BLOCKS + bx) * block_words];
            const u16 color = (u16)block_565(bx, by);
            if (dxt5) {
                // Dos alfas iguales y todos los índices a 0: alfa constante.
                const u16 alpha = block_transparent(bx, by) ? 0x00 : 0xFF;
                w[0] = (u16)(alpha | alpha << 8);
                w[1] = w[2] = w[3] = 0;
                w += 4;
            }
            // Dos colores iguales y todos los índices a 0: color constante.
            w[0] = color;
            w[1] = color;
            w[2] = w[3] = 0;
        }
    }
    xsdk_texture_upload(texture, 0, words, NPOT_BLOCKS * block_words * 2);
    xsdk_gpu_invalidate(texture->address, texture->size_bytes);
    return 1;
}

static void test_npot(int dxt5, int tiled)
{
    static const u32 sample_blocks[] = { 0, 1, 2, 31, 55, 108, 109 };
    char name[96];
    const ProbeRect rect = { 0.0f, 0.0f, (float)NPOT_SIDE, (float)NPOT_SIDE, 0xFFFFFFFF, 1 };
    XsdkTexture previous = g_cover;
    const int previous_ready = g_cover_ready;
    int ok = make_npot(&g_cover, dxt5, tiled);
    u32 wrong = 0;
    if (ok) {
        g_cover_ready = 1;
        test_begin(0xFF000000);
        draw_test_rects(&rect, 1, &g_sampler_point);
        ok = test_end();
        for (u32 j = 0; ok && j < sizeof sample_blocks / sizeof sample_blocks[0]; j++) {
            const u32 by = sample_blocks[j];
            xsdk_texture_download_rows(&g_test_target, 0, by * 4 + 2, 1, g_test_row, sizeof g_test_row);
            for (u32 bx = 0; bx < NPOT_BLOCKS; bx++) {
                const u32 want = dxt5 && block_transparent(bx, by) ? 0xFF000000 : block_argb(bx, by);
                const u32 held = g_test_row[bx * 4 + 1];
                if (!color_close(held, want, COLOR_TOLERANCE)) {
                    if (wrong < 4) {
                        probe_log("gfx: %s %s: bloque (%u, %u) tiene %08X y se esperaba %08X", dxt5 ? "DXT5" : "DXT1",
                            tiled ? "mosaico" : "lineal", (unsigned)bx, (unsigned)by, (unsigned)held, (unsigned)want);
                    }
                    wrong++;
                }
            }
        }
        // Fuera de la textura no se dibuja nada.
        ok = ok && expect_pixel("textura", NPOT_SIDE + 2, 8, 0xFF000000, 0);
        xsdk_texture_free(&g_cover);
    }
    g_cover = previous;
    g_cover_ready = previous_ready;
    probe_log("gfx: textura=%s disposicion=%s lado=%u bloques_mal=%u", dxt5 ? "DXT5" : "DXT1",
        tiled ? "mosaico" : "lineal", (unsigned)NPOT_SIDE, (unsigned)wrong);
    snprintf(name, sizeof name, "gfx: textura %s de 440x440 en %s se dibuja bien", dxt5 ? "DXT5" : "DXT1",
        tiled ? "mosaico" : "lineal");
    probe_check(name, ok && wrong == 0);
}

void probe_gfx_selftest(void)
{
    if (!g_gpu_open || !g_test_target_ready || !g_vertices) {
        probe_check("gfx: la GPU quedo lista para las comprobaciones", 0);
        return;
    }
    test_clear();
    test_coverage();
    test_blend();
    test_npot(0, 1);
    test_npot(0, 0);
    test_npot(1, 1);
    test_npot(1, 0);
}

// ---- portada del pack ------------------------------------------------------------------

int probe_gfx_cover_create(u32 width, u32 height, int dxt5, const u8* data, u32 size)
{
    const u32 block_bytes = dxt5 ? 16 : 8;
    const u32 blocks_w = width / 4;
    const u32 blocks_h = height / 4;
    if (!g_gpu_open || g_cover_ready || width == 0 || height == 0 || width % 4 != 0 || height % 4 != 0
        || size != blocks_w * blocks_h * block_bytes) {
        return 0;
    }
    const NTSTATUS status = xsdk_texture_create(&g_cover, dxt5 ? XSDK_FORMAT_DXT5 : XSDK_FORMAT_DXT1, width, height,
        1, true);
    if (!NT_SUCCESS(status)) {
        probe_log("gfx: xsdk_texture_create (portada) failed: 0x%08X", (unsigned)status);
        return 0;
    }
    xsdk_texture_upload(&g_cover, 0, data, blocks_w * block_bytes);
    xsdk_gpu_invalidate(g_cover.address, g_cover.size_bytes);
    g_cover_ready = 1;
    g_cover_width = width;
    g_cover_height = height;
    return 1;
}

int probe_gfx_cover_compare(u32 width, u32 height, const u8* rgba)
{
    enum { GRID = 16 };
    const ProbeRect rect = { 0.0f, 0.0f, (float)width, (float)height, 0xFFFFFFFF, 1 };
    int wrong = 0;
    if (!g_cover_ready || !g_test_target_ready || width != g_cover_width || height != g_cover_height
        || width > TEST_WIDTH || height > TEST_HEIGHT) {
        return -1;
    }
    // Fondo negro: donde la portada es transparente se ve el color premultiplicado.
    test_begin(0xFF000000);
    draw_test_rects(&rect, 1, &g_sampler_point);
    if (!test_end()) {
        return -1;
    }
    for (u32 j = 0; j < GRID; j++) {
        const u32 y = (2 * j + 1) * height / (2 * GRID);
        xsdk_texture_download_rows(&g_test_target, 0, y, 1, g_test_row, sizeof g_test_row);
        for (u32 i = 0; i < GRID; i++) {
            const u32 x = (2 * i + 1) * width / (2 * GRID);
            const u8* p = &rgba[(y * width + x) * 4];
            const u32 a = p[3];
            const u32 want = 0xFF000000 | (p[0] * a / 255) << 16 | (p[1] * a / 255) << 8 | (p[2] * a / 255);
            if (!color_close(g_test_row[x], want, COLOR_TOLERANCE)) {
                if (wrong < 4) {
                    probe_log("gfx: portada: el pixel (%u, %u) tiene %08X y se esperaba %08X", (unsigned)x,
                        (unsigned)y, (unsigned)g_test_row[x], (unsigned)want);
                }
                wrong++;
            }
        }
    }
    return wrong;
}
