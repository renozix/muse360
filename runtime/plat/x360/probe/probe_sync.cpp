// Sincronía con una persona delante: pulsar al oír un clic y al ver un destello.
//
// El programa sabe cuándo entregó cada clic al sistema y cuándo cambió cada
// fotograma, pero no cuándo suenan los altavoces ni cuándo se ilumina la
// pantalla. Esa parte solo la puede medir quien escucha y mira. Cada medida
// incluye el adelanto o retraso propio de la persona; la diferencia entre las
// dos no, y es la que el juego necesita para alinear imagen y sonido.
#include "probe.h"

#include <stdio.h>

#include "../../../core/muse_clock.h"

enum {
    SAMPLE_RATE = 48000,
    CLICK_PERIOD_SAMPLES = 28800,      // 600 ms
    CLICKS = 24,
    FLASH_PERIOD_FRAMES = 36,
    FLASH_FRAMES = 2,
    FLASHES = 24,
    SKIP_FIRST = 4,                    // las primeras pulsaciones son de tanteo
    TAPS_MAX = 64,
    NEAR_US = 300000,                  // una pulsación más lejos no cuenta
    AUDIO_QUEUE = 4,
    MIN_TAPS = 8
};

static const u64 TIMEOUT_US = 30000000;

static s32 g_audio_taps[TAPS_MAX];
static s32 g_video_taps[TAPS_MAX];

static void log_taps(const char* key, const s32* taps, u32 count)
{
    char line[512];
    int used = snprintf(line, sizeof line, "%s desvios_us=", key);
    for (u32 i = 0; i < count && used > 0 && used < (int)sizeof line - 12; i++) {
        used += snprintf(line + used, sizeof line - (size_t)used, i == 0 ? "%d" : ",%d", (int)taps[i]);
    }
    probe_log("%s", line);
}

// Devuelve cuántas pulsaciones válidas hubo y deja la mediana en `median_us`.
static u32 finish(const char* key, s32* taps, u32 count, s32* median_us)
{
    static s32 sorted[TAPS_MAX];
    static u32 spread[TAPS_MAX];
    ProbeSummary summary;
    char text[96];
    *median_us = 0;
    log_taps(key, taps, count);
    if (count <= SKIP_FIRST) {
        probe_log("%s validas=0", key);
        return 0;
    }
    const u32 kept = count - SKIP_FIRST;
    for (u32 i = 0; i < kept; i++) {
        sorted[i] = taps[i + SKIP_FIRST];
    }
    *median_us = probe_median(sorted, kept);
    for (u32 i = 0; i < kept; i++) {
        const s32 delta = sorted[i] - *median_us;
        spread[i] = (u32)(delta < 0 ? -delta : delta);
    }
    probe_summarize(spread, kept, &summary);
    probe_log("%s validas=%u mediana_us=%d", key, (unsigned)kept, (int)*median_us);
    snprintf(text, sizeof text, "%s distancia_a_la_mediana", key);
    probe_log_summary(text, &summary, "us");
    return kept;
}

// Pulsaciones al oído. Devuelve 1 si la persona saltó la prueba con B.
static int run_audio(u32* kept, s32* median_us)
{
    MuseClock clock;
    char text[256];
    u32 taps = 0;
    int skipped = 0;
    *kept = 0;
    if (!probe_audio_open(AUDIO_QUEUE)) {
        probe_log("sincronia: audio omitido=no_abre");
        return 0;
    }
    muse_clock_reset(&clock, SAMPLE_RATE);
    // El primer clic, un segundo después de lo ya entregado.
    const u64 first = probe_audio_samples_queued() + SAMPLE_RATE;
    probe_audio_clicks(first, CLICK_PERIOD_SAMPLES);
    probe_input_flush();
    // El último de los CLICKS clics; medio segundo después se corta, antes del siguiente.
    const u64 last = first + (u64)CLICK_PERIOD_SAMPLES * (CLICKS - 1);
    const u64 started = probe_time_us();
    for (;;) {
        ProbePadEvent event;
        const u64 now = probe_time_us();
        const u64 played = probe_audio_samples_played();
        muse_clock_observe(&clock, now, played);
        while (probe_input_next(&event)) {
            if (!event.down) {
                continue;
            }
            if (event.button == PROBE_PAD_B || event.button == PROBE_PAD_BACK) {
                skipped = 1;
            }
            if (event.button != PROBE_PAD_A || taps >= TAPS_MAX) {
                continue;
            }
            // Posición del audio cuando se pulsó, y distancia al clic más cercano.
            const s64 position_us = muse_clock_audio_us_at(&clock, event.time_us);
            const s64 first_us = (s64)(first * 1000000 / SAMPLE_RATE);
            const s64 period_us = (s64)CLICK_PERIOD_SAMPLES * 1000000 / SAMPLE_RATE;
            if (position_us < first_us - NEAR_US) {
                continue;
            }
            const s64 index = (position_us - first_us + period_us / 2) / period_us;
            const s64 offset = position_us - (first_us + index * period_us);
            if (index >= 0 && index < CLICKS && offset > -NEAR_US && offset < NEAR_US) {
                g_audio_taps[taps++] = (s32)offset;
            }
        }
        // El tope de tiempo cubre un audio que no avance.
        if (skipped || played >= last + SAMPLE_RATE / 2 || now - started > TIMEOUT_US) {
            break;
        }
        const u32 heard = played > first ? (u32)((played - first) / CLICK_PERIOD_SAMPLES) + 1 : 0;
        snprintf(text, sizeof text,
            "SINCRONIA 1 de 2: SONIDO\n\nPulsa A justo cuando OIGAS cada clic.\nNo mires la pantalla.\n\n"
            "Clic %u de %u    Pulsaciones %u\n\nB: saltar",
            (unsigned)(heard < (u32)CLICKS ? heard : (u32)CLICKS), (unsigned)CLICKS, (unsigned)taps);
        if (!probe_gfx_frame(0x101828FF, 0, 0, text)) {
            break;
        }
    }
    probe_audio_clicks(0, 0);
    probe_audio_close();
    *kept = finish("sincronia: sonido", g_audio_taps, taps, median_us);
    return skipped;
}

// Pulsaciones a la vista. Devuelve 1 si la persona saltó la prueba con B.
static int run_video(u32* kept, s32* median_us)
{
    static u64 flash_us[FLASHES];
    static u64 tap_us[TAPS_MAX];
    char text[256];
    u32 flashes = 0;
    u32 presses = 0;
    u32 taps = 0;
    int skipped = 0;
    int pending = 0;
    *kept = 0;
    probe_input_flush();
    for (u32 frame = 0;; frame++) {
        ProbePadEvent event;
        // El ciclo 0 no destella: da tiempo a leer el texto.
        const u32 cycle = frame / FLASH_PERIOD_FRAMES;
        const u32 phase = frame % FLASH_PERIOD_FRAMES;
        const int flash = cycle >= 1 && cycle <= FLASHES && phase < FLASH_FRAMES;
        snprintf(text, sizeof text,
            "SINCRONIA 2 de 2: IMAGEN\n\nPulsa A justo cuando la pantalla DESTELLE.\n\n"
            "Destello %u de %u    Pulsaciones %u\n\nB: saltar",
            (unsigned)flashes, (unsigned)FLASHES, (unsigned)presses);
        if (!probe_gfx_frame(flash ? 0xF0F0F0FF : 0x101828FF, 0, 0, flash ? 0 : text)) {
            break;
        }
        // Al volver, el fotograma anterior acaba de llegar a la pantalla.
        if (pending && flashes < FLASHES) {
            flash_us[flashes++] = probe_gfx_previous_flip_us();
        }
        pending = flash && phase == 0;
        while (probe_input_next(&event)) {
            if (!event.down) {
                continue;
            }
            if (event.button == PROBE_PAD_B || event.button == PROBE_PAD_BACK) {
                skipped = 1;
            }
            if (event.button == PROBE_PAD_A && presses < TAPS_MAX) {
                tap_us[presses++] = event.time_us;
            }
        }
        if (skipped || (cycle > FLASHES && phase >= FLASH_PERIOD_FRAMES / 2)) {
            break;
        }
    }
    // Cada pulsación se compara con el destello más cercano, también si se adelantó.
    for (u32 i = 0; i < presses; i++) {
        s64 best = 0;
        int found = 0;
        for (u32 k = 0; k < flashes; k++) {
            const s64 offset = (s64)tap_us[i] - (s64)flash_us[k];
            const s64 distance = offset < 0 ? -offset : offset;
            if (!found || distance < (best < 0 ? -best : best)) {
                best = offset;
                found = 1;
            }
        }
        if (found && best > -NEAR_US && best < NEAR_US) {
            g_video_taps[taps++] = (s32)best;
        }
    }
    probe_log("sincronia: imagen destellos=%u pulsaciones=%u", (unsigned)flashes, (unsigned)presses);
    *kept = finish("sincronia: imagen", g_video_taps, taps, median_us);
    return skipped;
}

int probe_sync_run(void)
{
    u32 audio_kept = 0;
    u32 video_kept = 0;
    s32 audio_median = 0;
    s32 video_median = 0;
    probe_log("fase: sincronia");
    if (!probe_gfx_has_display() || !probe_input_connected()) {
        probe_log("sincronia: omitido=%s", probe_gfx_has_display() ? "sin_mando" : "sin_pantalla");
        return 0;
    }
    const int audio_skipped = run_audio(&audio_kept, &audio_median);
    const int video_skipped = run_video(&video_kept, &video_median);
    probe_log("sincronia: sonido_saltado=%d imagen_saltada=%d", audio_skipped, video_skipped);
    if (audio_kept >= MIN_TAPS && video_kept >= MIN_TAPS) {
        // El instante de cada destello se toma con entre 0 y 2 ms de retraso (ver
        // probe_gfx_frame), así que la medida de imagen sale 1 ms corta de media.
        probe_log("sincronia: sonido_menos_imagen_us=%d imagen_con_retraso_de_lectura_us=0..2000",
            (int)(audio_median - video_median));
        return 1;
    }
    probe_log("sincronia: sonido_menos_imagen omitido=pocas_pulsaciones");
    return 0;
}
