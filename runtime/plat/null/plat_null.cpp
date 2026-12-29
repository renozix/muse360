// Backend de pruebas: sin ventana ni sonido, con el tiempo simulado.
//
// El reloj de pared avanza un fotograma en cada plat_gfx_present. El dispositivo
// de audio "reproduce" al ritmo de ese reloj y publica su contador a saltos de un
// bloque, como hace un dispositivo real. Todo es determinista.
#include "plat_null.h"

#include "../common/plat_dxt.h"

#include <stdio.h>

enum {
    MAX_TEXTURES = 8,
    MAX_SCRIPT = 1 << 20,
    MAX_PENDING = 256,
    AUDIO_BLOCK_MAX = 4096
};

struct NullTexture {
    u8* pixels;
    u32 width;
    u32 height;
};

static u64 g_now_us = 1000000;
static u32 g_frame_us = 16667;
static u32 g_audio_block = 256;

static PlatAudioFill g_fill = 0;
static void* g_fill_user = 0;
static u32 g_sample_rate = 48000;
static int g_audio_running = 0;
static u64 g_audio_start_us = 0;
static u64 g_frames_pulled = 0;
static s16 g_audio_scratch[AUDIO_BLOCK_MAX * 2];

static NullTexture g_textures[MAX_TEXTURES];

static const PlatScriptEvent* g_script = 0;
static u32 g_script_count = 0;
static u32 g_script_next = 0;

static PlatInputEvent g_pending[MAX_PENDING];
static u32 g_pending_count = 0;

static char g_capture_path[512];
static int g_capture = 0;
static u32 g_capture_failures = 0;

void plat_null_set_audio_block(u32 frames)
{
    g_audio_block = frames < 1 ? 1 : (frames > AUDIO_BLOCK_MAX ? AUDIO_BLOCK_MAX : frames);
}

void plat_null_set_frame_us(u32 frame_us)
{
    g_frame_us = frame_us;
}

void plat_null_reset(void)
{
    u32 i;
    g_now_us = 1000000;
    g_frame_us = 16667;
    g_audio_block = 256;
    g_fill = 0;
    g_fill_user = 0;
    g_audio_running = 0;
    g_audio_start_us = 0;
    g_frames_pulled = 0;
    for (i = 0; i < MAX_TEXTURES; ++i) {
        plat_mem_free(g_textures[i].pixels);
        g_textures[i].pixels = 0;
    }
    g_script = 0;
    g_script_count = 0;
    g_script_next = 0;
    g_pending_count = 0;
    g_capture = 0;
    g_capture_failures = 0;
}

u64 plat_time_us(void)
{
    return g_now_us;
}

// ---- audio -------------------------------------------------------------------

int plat_audio_open(u32 sample_rate, PlatAudioFill fill, void* user)
{
    g_sample_rate = sample_rate;
    g_fill = fill;
    g_fill_user = user;
    g_audio_running = 0;
    g_frames_pulled = 0;
    return 1;
}

void plat_audio_start(void)
{
    g_audio_running = 1;
    g_audio_start_us = g_now_us;
}

// Bloques completos que el dispositivo ha reproducido hasta ahora.
static u64 blocks_played(void)
{
    u64 elapsed = g_now_us - g_audio_start_us;
    return elapsed * g_sample_rate / 1000000u / g_audio_block;
}

u64 plat_audio_frames_played(void)
{
    if (!g_audio_running) {
        return 0;
    }
    return blocks_played() * g_audio_block;
}

// El dispositivo pide los bloques con dos de adelanto, como un búfer real.
static void pump_audio(void)
{
    u64 wanted;
    if (!g_audio_running || g_fill == 0) {
        return;
    }
    wanted = (blocks_played() + 2) * g_audio_block;
    while (g_frames_pulled < wanted) {
        g_fill(g_fill_user, g_audio_scratch, g_audio_block);
        g_frames_pulled += g_audio_block;
    }
}

void plat_audio_close(void)
{
    g_audio_running = 0;
    g_fill = 0;
}

// ---- entrada -----------------------------------------------------------------

void plat_null_push_input(u64 time_us, int button, int down)
{
    if (g_pending_count < MAX_PENDING) {
        g_pending[g_pending_count].time_us = time_us;
        g_pending[g_pending_count].button = (u8)button;
        g_pending[g_pending_count].down = (u8)down;
        g_pending_count += 1;
    }
}

const char* plat_input_label(int button)
{
    switch (button) {
    case PLAT_BUTTON_LANE0: return "BASE";
    case PLAT_BUTTON_LANE1: return "ALTO";
    case PLAT_BUTTON_CONFIRM: return "CONFIRMAR";
    case PLAT_BUTTON_BACK: return "ATRAS";
    }
    return "";
}

int plat_input_interactive(void)
{
    return 0;   // solo llegan el guion y lo que empujan las pruebas
}

int plat_input_script(const PlatScriptEvent* events, u32 count)
{
    if (count > MAX_SCRIPT) {
        return 0;
    }
    g_script = events;
    g_script_count = count;
    g_script_next = 0;
    return 1;
}

u32 plat_input_poll(PlatInputEvent* out, u32 max_events)
{
    u32 n = 0;
    u32 i;
    for (i = 0; i < g_pending_count && n < max_events; ++i) {
        out[n++] = g_pending[i];
    }
    g_pending_count = 0;
    // Cada evento del guion ocurre cuando el dispositivo reproduce su posición de
    // audio. La marca de pared es exacta, como la de un mando leído al instante.
    while (g_audio_running && g_script_next < g_script_count && n < max_events) {
        const PlatScriptEvent* event = &g_script[g_script_next];
        s64 when = (s64)g_audio_start_us + event->audio_us;
        if (when > (s64)g_now_us) {
            break;
        }
        out[n].time_us = (u64)(when < 0 ? 0 : when);
        out[n].button = event->button;
        out[n].down = event->down;
        n += 1;
        g_script_next += 1;
    }
    return n;
}

// ---- dibujo ------------------------------------------------------------------

void plat_gfx_placement(int display, int take_focus)
{
    (void)display;
    (void)take_focus;
}

int plat_gfx_open(const char* title)
{
    (void)title;
    return 1;
}

u32 plat_gfx_texture_create(const PlatTextureDesc* desc)
{
    u32 i;
    for (i = 0; i < MAX_TEXTURES; ++i) {
        if (g_textures[i].pixels == 0) {
            g_textures[i].pixels = plat_dxt_decode(desc);
            if (g_textures[i].pixels == 0) {
                return 0;
            }
            g_textures[i].width = desc->width;
            g_textures[i].height = desc->height;
            return i + 1;
        }
    }
    return 0;
}

void plat_gfx_texture_destroy(u32 texture)
{
    if (texture >= 1 && texture <= MAX_TEXTURES) {
        plat_mem_free(g_textures[texture - 1].pixels);
        g_textures[texture - 1].pixels = 0;
    }
}

int plat_gfx_capture(const char* path)
{
    u32 i = 0;
    while (path[i] != 0 && i + 1 < sizeof(g_capture_path)) {
        g_capture_path[i] = path[i];
        ++i;
    }
    g_capture_path[i] = 0;
    g_capture = 1;
    return 1;
}

static int round_px(float value)
{
    return (int)(value >= 0.0f ? value + 0.5f : value - 0.5f);
}

u32 plat_null_capture_failures(void)
{
    return g_capture_failures;
}

// Una captura que no se escribe no puede pasar en silencio: quien la pidió se
// quedaría sin archivo y sin saber por qué.
static void capture_failed(const char* reason)
{
    char line[640];
    u32 n = 0;
    u32 i;
    const char* parts[3];
    parts[0] = "aviso: no se pudo guardar la captura ";
    parts[1] = g_capture_path;
    parts[2] = reason;
    for (i = 0; i < 3; ++i) {
        const char* p = parts[i];
        while (*p != 0 && n + 1 < sizeof(line)) {
            line[n++] = *p++;
        }
    }
    line[n] = 0;
    plat_log(line);
    g_capture_failures += 1;
}

static void blend(u8* dst, u32 r, u32 g, u32 b, u32 a)
{
    dst[0] = (u8)((r * a + dst[0] * (255u - a)) / 255u);
    dst[1] = (u8)((g * a + dst[1] * (255u - a)) / 255u);
    dst[2] = (u8)((b * a + dst[2] * (255u - a)) / 255u);
}

// Pinta la lista en un búfer RGB y lo guarda como BMP de 24 bits.
static void write_capture(const PlatRect* rects, u32 count, u32 clear_rgba)
{
    const int width = PLAT_CANVAS_WIDTH;
    const int height = PLAT_CANVAS_HEIGHT;
    const u32 row_bytes = (u32)width * 3u;   // 1280 * 3 ya es múltiplo de 4
    u8* pixels = (u8*)plat_mem_alloc(row_bytes * (u32)height);
    u8 header[54];
    u32 file_size = 54u + row_bytes * (u32)height;
    FILE* out;
    u32 i;
    int x;
    int y;
    if (pixels == 0) {
        capture_failed(" (no hay memoria)");
        return;
    }
    for (i = 0; i < (u32)(width * height); ++i) {
        pixels[i * 3 + 0] = (u8)(clear_rgba >> 24);
        pixels[i * 3 + 1] = (u8)(clear_rgba >> 16);
        pixels[i * 3 + 2] = (u8)(clear_rgba >> 8);
    }
    for (i = 0; i < count; ++i) {
        const PlatRect* rect = &rects[i];
        const NullTexture* texture = 0;
        int x0 = round_px(rect->x);
        int y0 = round_px(rect->y);
        int x1 = round_px(rect->x + rect->w);
        int y1 = round_px(rect->y + rect->h);
        u32 r = (rect->rgba >> 24) & 255u;
        u32 g = (rect->rgba >> 16) & 255u;
        u32 b = (rect->rgba >> 8) & 255u;
        u32 a = rect->rgba & 255u;
        if (rect->texture >= 1 && rect->texture <= MAX_TEXTURES
            && g_textures[rect->texture - 1].pixels != 0) {
            texture = &g_textures[rect->texture - 1];
        }
        for (y = y0 < 0 ? 0 : y0; y < y1 && y < height; ++y) {
            for (x = x0 < 0 ? 0 : x0; x < x1 && x < width; ++x) {
                u8* dst = pixels + ((size_t)y * (size_t)width + (size_t)x) * 3u;
                if (texture != 0) {
                    u32 tx = (u32)(x - x0) * texture->width / (u32)(x1 - x0);
                    u32 ty = (u32)(y - y0) * texture->height / (u32)(y1 - y0);
                    const u8* texel = texture->pixels + ((size_t)ty * texture->width + tx) * 4u;
                    blend(dst, texel[0] * r / 255u, texel[1] * g / 255u, texel[2] * b / 255u,
                          texel[3] * a / 255u);
                } else {
                    blend(dst, r, g, b, a);
                }
            }
        }
    }
    for (i = 0; i < 54; ++i) {
        header[i] = 0;
    }
    header[0] = 'B';
    header[1] = 'M';
    header[2] = (u8)file_size;
    header[3] = (u8)(file_size >> 8);
    header[4] = (u8)(file_size >> 16);
    header[5] = (u8)(file_size >> 24);
    header[10] = 54;
    header[14] = 40;
    header[18] = (u8)(width & 0xFF);
    header[19] = (u8)((width >> 8) & 0xFF);
    header[22] = (u8)(height & 0xFF);
    header[23] = (u8)((height >> 8) & 0xFF);
    header[26] = 1;
    header[28] = 24;
    out = fopen(g_capture_path, "wb");
    if (out == 0) {
        capture_failed(" (no se puede crear el archivo)");
    } else {
        int ok = fwrite(header, 1, 54, out) == 54;
        // El BMP guarda las filas de abajo arriba y los colores como B, G, R.
        for (y = height - 1; y >= 0; --y) {
            u8* row = pixels + (size_t)y * row_bytes;
            for (x = 0; x < width; ++x) {
                u8 red = row[x * 3];
                row[x * 3] = row[x * 3 + 2];
                row[x * 3 + 2] = red;
            }
            ok = fwrite(row, 1, row_bytes, out) == row_bytes && ok;
        }
        if (fclose(out) != 0 || !ok) {
            capture_failed(" (la escritura quedó incompleta)");
        }
    }
    plat_mem_free(pixels);
}

void plat_gfx_present(const PlatRect* rects, u32 count, u32 clear_rgba)
{
    if (g_capture) {
        write_capture(rects, count, clear_rgba);
        g_capture = 0;
    }
    g_now_us += g_frame_us;
    pump_audio();
}

void plat_gfx_close(void)
{
    u32 i;
    for (i = 0; i < MAX_TEXTURES; ++i) {
        plat_mem_free(g_textures[i].pixels);
        g_textures[i].pixels = 0;
    }
}
