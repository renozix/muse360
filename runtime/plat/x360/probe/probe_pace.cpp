// Estabilidad del refresco vertical: ¿llega cada fotograma a su hora?
//
// Se mide con poca carga y con una carga parecida a la peor del juego (mil
// rectángulos mezclados, texto y la portada), y con el audio sonando, porque
// lo que importa es que dibujar no deje al audio sin datos.
#include "probe.h"

#include <stdio.h>

#include "xsdk/audio.h"
#include "xsdk/gpu.h"
#include "xsdk/present.h"

enum {
    FRAMES = 600,
    WARM_UP = 4,           // los primeros fotogramas no esperan a ninguno anterior
    HEAVY_RECTS = 1000,
    AUDIO_QUEUE = 4
};

static u32 g_intervals[FRAMES];
static u32 g_draw_us[FRAMES];
static ProbeRect g_rects[HEAVY_RECTS + 1];

static u32 build_heavy(u32 frame)
{
    // Columnas de bloques que caen, como las notas, más la portada en una esquina.
    for (u32 i = 0; i < HEAVY_RECTS; i++) {
        const u32 column = i % 40;
        const u32 row = i / 40;
        ProbeRect* r = &g_rects[i];
        r->x = 40.0f + (float)column * 30.0f;
        r->y = (float)((row * 29 + frame * 6 + column * 7) % 720);
        r->w = 26.0f;
        r->h = 18.0f;
        r->rgba = (0x30 + column * 5) << 24 | (0xC0 - row * 6) << 16 | 0x8000 | 0xB0;
        r->texture = 0;
    }
    g_rects[HEAVY_RECTS].x = 1000.0f;
    g_rects[HEAVY_RECTS].y = 40.0f;
    g_rects[HEAVY_RECTS].w = 240.0f;
    g_rects[HEAVY_RECTS].h = 240.0f;
    g_rects[HEAVY_RECTS].rgba = 0xFFFFFFFF;
    g_rects[HEAVY_RECTS].texture = 1;
    return HEAVY_RECTS + 1;
}

static void run_pass(const char* label, int heavy, int audio)
{
    XsdkPresentStats at_start;
    XsdkPresentStats before;
    XsdkPresentStats after;
    XsdkAudioStats audio_before;
    XsdkAudioStats audio_after;
    XsdkGpuStats gpu_before;
    XsdkGpuStats gpu_after;
    ProbeSummary summary;
    char text[256];
    u32 intervals = 0;
    u32 draws = 0;
    u32 longest_wait = 0;
    u64 last_flip = 0;
    u64 first_flip = 0;
    xsdk_present_stats(&at_start);
    before = at_start;
    xsdk_audio_stats(&audio_before);
    xsdk_gpu_stats(&gpu_before);
    for (u32 frame = 0; frame < FRAMES; frame++) {
        const u32 count = heavy ? build_heavy(frame) : 0;
        snprintf(text, sizeof text, "RITMO: %s\n\nFotograma %u de %u", label, (unsigned)(frame + 1), (unsigned)FRAMES);
        if (!probe_gfx_frame(0x101828FF, g_rects, count, text)) {
            probe_log("ritmo: %s interrumpido en el fotograma %u", label, (unsigned)frame);
            break;
        }
        const u64 flip = probe_gfx_previous_flip_us();
        if (frame >= WARM_UP) {
            g_intervals[intervals++] = (u32)(flip - last_flip);
            g_draw_us[draws++] = probe_gfx_last_draw_us();
            if (probe_gfx_last_wait_us() > longest_wait) {
                longest_wait = probe_gfx_last_wait_us();
            }
        }
        if (frame == WARM_UP - 1) {
            // Los contadores se toman con el ritmo ya en marcha: antes del primer
            // fotograma de la pasada no hay nada en cola y cada refresco cuenta
            // como perdido sin serlo.
            xsdk_present_stats(&before);
            xsdk_audio_stats(&audio_before);
            xsdk_gpu_stats(&gpu_before);
            first_flip = flip;
        }
        last_flip = flip;
    }
    xsdk_present_stats(&after);
    xsdk_audio_stats(&audio_after);
    xsdk_gpu_stats(&gpu_after);
    const u64 span_us = last_flip - first_flip;
    const u32 missed = after.missed - before.missed;
    // Con un fotograma por refresco, la media entre el primer instante y el último
    // da el periodo del refresco; los instantes sueltos van a saltos de unos 2 ms.
    const u32 refresh_us = intervals != 0 ? (u32)(span_us / intervals) : 0;
    if (span_us != 0) {
        probe_log("ritmo: %s refresco_hz_x100=%u periodo_medio_us=%u vale_si_perdidos_es_0=%u", label,
            (unsigned)((u64)intervals * 100000000u / span_us), (unsigned)refresh_us, (unsigned)(missed == 0));
    }
    u32 late = 0;
    for (u32 i = 0; i < intervals; i++) {
        // Los que duraron más de refresco y medio.
        if (refresh_us != 0 && g_intervals[i] > refresh_us + refresh_us / 2) {
            late++;
        }
    }
    probe_summarize(g_intervals, intervals, &summary);
    snprintf(text, sizeof text, "ritmo: %s intervalo_entre_fotogramas (a saltos de unos 2 ms)", label);
    probe_log_summary(text, &summary, "us");
    probe_summarize(g_draw_us, draws, &summary);
    snprintf(text, sizeof text, "ritmo: %s preparar_y_encolar", label);
    probe_log_summary(text, &summary, "us");
    probe_log("ritmo: %s fotogramas=%u largos=%u refrescos=%u cambios=%u perdidos=%u perdidos_arranque=%u tardios=%u "
        "espera_maxima_us=%u fotogramas_del_sistema=%u",
        label, (unsigned)intervals, (unsigned)late, (unsigned)(after.vblanks - before.vblanks),
        (unsigned)(after.flips - before.flips), (unsigned)missed, (unsigned)(before.missed - at_start.missed),
        (unsigned)(after.late - before.late), (unsigned)longest_wait,
        (unsigned)(after.system_frames - at_start.system_frames));
    const u32 blocks = audio_after.played - audio_before.played;
    const u32 silent = audio_after.silent - audio_before.silent;
    const u32 blocks_expected = (u32)(span_us * XSDK_AUDIO_RATE_HZ / XSDK_AUDIO_FRAME_SAMPLES / 1000000);
    probe_log("ritmo: %s gpu_esperas=%u gpu_espera_us=%u audio_abierto=%d audio_bloques=%u audio_esperados=%u "
        "audio_silencios=%u", label,
        (unsigned)(gpu_after.waits - gpu_before.waits), (unsigned)(gpu_after.waited_us - gpu_before.waited_us), audio,
        (unsigned)blocks, (unsigned)blocks_expected, (unsigned)silent);
    snprintf(text, sizeof text, "ritmo: %s: ningun refresco perdido ni fotograma largo", label);
    probe_check(text, intervals >= FRAMES - WARM_UP && missed == 0 && late == 0);
    snprintf(text, sizeof text, "ritmo: %s: el audio sigue a su ritmo y sin cortes", label);
    probe_check(text, audio && silent == 0 && blocks >= blocks_expected * 9 / 10
        && blocks <= blocks_expected * 11 / 10 + 1);
}

void probe_pace_run(void)
{
    probe_log("fase: ritmo");
    if (!probe_gfx_has_display()) {
        probe_log("ritmo: omitido=sin_pantalla");
        return;
    }
    const int audio = probe_audio_open(AUDIO_QUEUE);
    probe_audio_tone(audio);
    run_pass("sin_carga", 0, audio);
    run_pass("con_carga", 1, audio);
    if (audio) {
        probe_audio_tone(0);
        probe_audio_close();
    }
}
