// Audio: un hilo propio llena los bloques que el sistema va pidiendo.
//
// El sistema recoge un bloque de 256 muestras (5,33 ms a 48 kHz) cada vez. Lo que
// cuenta para sincronizar es cuántos ha recogido: ese contador es el reloj del
// juego (plat_audio_frames_played en plat.h).
#include "probe.h"

#include <atomic>
#include <math.h>
#include <stdio.h>

#include "xsdk/audio.h"
#include "xsdk/kernel.h"
#include "xsdk/thread.h"

enum {
    FEED_WAIT_MS = 100,
    THREAD_STACK_BYTES = 64 * 1024,
    // Núcleo 1, primer hilo: el sistema llama al audio desde el hilo 4.
    HARDWARE_THREAD = 2,
    CLICK_SAMPLES = 480,       // 10 ms
    TONE_SAMPLES = 256,        // un periodo por bloque: 187,5 Hz
    QUEUE_TIMES = 64,          // más que la cola más larga (16)
    MEASURE_MS = 4000,
    EDGES_MAX = 2048
};

static HANDLE g_feeder;
static int g_open;
// Un hilo de audio que no terminó: abrir otra vez pondría dos hilos sobre la misma cola.
static int g_feeder_stuck;
static u32 g_frames_ahead;
static float g_click_wave[CLICK_SAMPLES];
static float g_tone_wave[TONE_SAMPLES];
static int g_waves_ready;

// Los valores compartidos son de 32 bits: en este procesador un atómico de 64 no
// es una sola instrucción. 2^32 muestras son más de 24 horas.
static std::atomic<u32> g_click_first;
static std::atomic<u32> g_click_period;
static std::atomic<int> g_tone_on;
static std::atomic<u32> g_samples_queued;
// Instante (los 32 bits bajos, en microsegundos) en que el hilo dejó en la cola
// el bloque número n, en n % QUEUE_TIMES.
static std::atomic<u32> g_queue_time[QUEUE_TIMES];

static void make_waves(void)
{
    if (g_waves_ready) {
        return;
    }
    // Clic: 1 kHz que se apaga en unos 3 ms. Arranca de golpe para que se oiga seco.
    for (u32 i = 0; i < CLICK_SAMPLES; i++) {
        const float t = (float)i / (float)XSDK_AUDIO_RATE_HZ;
        g_click_wave[i] = 0.6f * sinf(2.0f * (float)M_PI * 1000.0f * t) * expf(-t * 900.0f);
    }
    for (u32 i = 0; i < TONE_SAMPLES; i++) {
        g_tone_wave[i] = 0.06f * sinf(2.0f * (float)M_PI * (float)i / (float)TONE_SAMPLES);
    }
    g_waves_ready = 1;
}

// Llena un bloque: la señal en los dos canales delanteros y silencio en el resto.
static void fill(float* frame, u64 position)
{
    volatile float* const out = frame;
    const u64 first = g_click_first.load(std::memory_order_relaxed);
    const u32 period = g_click_period.load(std::memory_order_relaxed);
    const int tone = g_tone_on.load(std::memory_order_relaxed);
    for (u32 sample = 0; sample < XSDK_AUDIO_FRAME_SAMPLES; sample++) {
        const u64 at = position + sample;
        float value = tone ? g_tone_wave[sample % TONE_SAMPLES] : 0.0f;
        if (period != 0 && at >= first) {
            const u64 into = (at - first) % period;
            if (into < CLICK_SAMPLES) {
                value += g_click_wave[into];
            }
        }
        for (u32 channel = 0; channel < XSDK_AUDIO_CHANNELS; channel++) {
            const bool front = channel == XSDK_AUDIO_FRONT_LEFT || channel == XSDK_AUDIO_FRONT_RIGHT;
            out[channel * XSDK_AUDIO_FRAME_SAMPLES + sample] = front ? value : 0.0f;
        }
    }
}

static uint32_t feed_thread(void* context)
{
    u64 position = 0;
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
        fill(frame, position);
        g_queue_time[(position / XSDK_AUDIO_FRAME_SAMPLES) % QUEUE_TIMES].store((u32)probe_time_us(),
            std::memory_order_relaxed);
        xsdk_audio_queue_frame();
        position += XSDK_AUDIO_FRAME_SAMPLES;
        g_samples_queued.store((u32)position, std::memory_order_release);
    }
}

int probe_audio_open(u32 frames_ahead)
{
    if (g_open || g_feeder_stuck) {
        return 0;
    }
    make_waves();
    g_samples_queued.store(0);
    g_click_period.store(0);
    g_tone_on.store(0);
    NTSTATUS status = xsdk_audio_open(frames_ahead);
    if (!NT_SUCCESS(status)) {
        probe_log("audio: xsdk_audio_open failed: 0x%08X", (unsigned)status);
        return 0;
    }
    g_frames_ahead = frames_ahead;
    status = xsdk_thread_create_on(&g_feeder, THREAD_STACK_BYTES, feed_thread, 0, HARDWARE_THREAD);
    if (!NT_SUCCESS(status)) {
        probe_log("audio: xsdk_thread_create_on failed: 0x%08X", (unsigned)status);
        g_feeder = 0;
        (void)xsdk_audio_close();
        return 0;
    }
    g_open = 1;
    return 1;
}

void probe_audio_close(void)
{
    if (!g_open) {
        return;
    }
    const NTSTATUS status = xsdk_audio_close();
    if (!NT_SUCCESS(status)) {
        probe_log("audio: xsdk_audio_close failed: 0x%08X", (unsigned)status);
    }
    if (!probe_join(g_feeder, "audio")) {
        g_feeder_stuck = 1;
        probe_check("audio: el hilo de audio termina al cerrar", 0);
    }
    g_feeder = 0;
    g_open = 0;
}

u64 probe_audio_samples_played(void)
{
    XsdkAudioStats stats;
    if (!g_open) {
        return 0;
    }
    xsdk_audio_stats(&stats);
    return (u64)stats.played * XSDK_AUDIO_FRAME_SAMPLES;
}

u64 probe_audio_samples_queued(void)
{
    return g_samples_queued.load(std::memory_order_acquire);
}

void probe_audio_clicks(u64 first_sample, u32 period_samples)
{
    g_click_first.store((u32)first_sample, std::memory_order_relaxed);
    g_click_period.store(period_samples, std::memory_order_relaxed);
}

void probe_audio_tone(int on)
{
    g_tone_on.store(on, std::memory_order_relaxed);
}

// ---- medición -------------------------------------------------------------------

// Mira el contador sin parar durante `ms` y fecha cada avance.
static void measure_queue(u32 frames_ahead, u32 ms)
{
    static u64 edge_us[EDGES_MAX];
    static u32 edge_played[EDGES_MAX];
    static u32 intervals[EDGES_MAX];
    static u32 queue_delay[EDGES_MAX];
    ProbeSummary summary;
    XsdkAudioStats stats;
    char name[96];
    u32 edges = 0;
    u32 delays = 0;
    u32 jumps = 0;
    snprintf(name, sizeof name, "audio: con %u bloques en cola suena a 48 kHz sin cortes", (unsigned)frames_ahead);
    if (!probe_audio_open(frames_ahead)) {
        probe_log("audio: cola=%u omitido=no_abre", (unsigned)frames_ahead);
        probe_check(name, 0);
        return;
    }
    probe_audio_tone(1);
    // Que la cola se llene y el ritmo se asiente antes de medir.
    probe_sleep_ms(300);
    xsdk_audio_stats(&stats);
    const u32 silent_before = stats.silent;
    u32 last_played = stats.played;
    const u32 first_played = last_played;
    const u64 start = probe_time_us();
    const u64 end = start + (u64)ms * 1000;
    u64 now = start;
    while (now < end) {
        xsdk_audio_stats(&stats);
        now = probe_time_us();
        if (stats.played != last_played) {
            // El bloque n pasa al sistema cuando el contador llega a n + 1.
            const u32 block = stats.played - 1;
            const u32 queued_at = g_queue_time[block % QUEUE_TIMES].load(std::memory_order_relaxed);
            // La resta en 32 bits aguanta la vuelta del contador.
            const u32 waited = (u32)now - queued_at;
            if (edges < EDGES_MAX) {
                edge_us[edges] = now;
                edge_played[edges] = stats.played;
                edges++;
            }
            if (stats.played == last_played + 1 && waited < 1000000 && delays < EDGES_MAX) {
                queue_delay[delays++] = waited;
            }
            if (stats.played != last_played + 1) {
                jumps++;
            }
            last_played = stats.played;
        }
    }
    xsdk_audio_stats(&stats);
    const u32 played = stats.played - first_played;
    const u32 silent = stats.silent - silent_before;
    probe_audio_tone(0);
    probe_audio_close();

    probe_log("audio: cola=%u bloques=%u silencios=%u minimo_en_cola=%u espera_maxima_us=%u", (unsigned)frames_ahead,
        (unsigned)played, (unsigned)silent, (unsigned)stats.fewest_queued, (unsigned)stats.longest_wait_us);
    for (u32 i = 1; i < edges; i++) {
        intervals[i - 1] = (u32)(edge_us[i] - edge_us[i - 1]);
    }
    if (edges >= 16) {
        // Recta de mínimos cuadrados del instante de cada avance frente al número
        // de bloque. Cada instante lleva el vaivén del hilo de audio del sistema
        // (milisegundos); la pendiente de la recta lo promedia.
        double sum_x = 0.0;
        double sum_y = 0.0;
        double sum_xx = 0.0;
        double sum_xy = 0.0;
        for (u32 i = 0; i < edges; i++) {
            const double x = (double)(edge_played[i] - edge_played[0]);
            const double y = (double)(edge_us[i] - edge_us[0]);
            sum_x += x;
            sum_y += y;
            sum_xx += x * x;
            sum_xy += x * y;
        }
        const double n = (double)edges;
        const double divisor = n * sum_xx - sum_x * sum_x;
        const double slope = divisor != 0.0 ? (n * sum_xy - sum_x * sum_y) / divisor : 0.0;
        const double origin = (sum_y - slope * sum_x) / n;
        double worst = 0.0;
        double squares = 0.0;
        for (u32 i = 0; i < edges; i++) {
            const double x = (double)(edge_played[i] - edge_played[0]);
            const double y = (double)(edge_us[i] - edge_us[0]);
            double error = y - (origin + slope * x);
            if (error < 0.0) {
                error = -error;
            }
            if (error > worst) {
                worst = error;
            }
            squares += error * error;
        }
        // `slope` son microsegundos por bloque de 256 muestras.
        const double hz = slope > 0.0 ? (double)XSDK_AUDIO_FRAME_SAMPLES * 1000000.0 / slope : 0.0;
        const double ppm = (hz - (double)XSDK_AUDIO_RATE_HZ) * 1000000.0 / (double)XSDK_AUDIO_RATE_HZ;
        probe_log("audio: cola=%u ritmo_hz_x1000=%u deriva_ppm=%d avances=%u saltos=%u residuo_max_us=%u "
            "residuo_rms_us=%u",
            (unsigned)frames_ahead, (unsigned)(hz * 1000.0 + 0.5), (int)(ppm < 0.0 ? ppm - 0.5 : ppm + 0.5),
            (unsigned)edges, (unsigned)jumps, (unsigned)worst, (unsigned)sqrt(squares / n));
        probe_summarize(intervals, edges - 1, &summary);
        probe_log_summary("audio: intervalo_entre_avances", &summary, "us");
    }
    if (delays != 0) {
        probe_summarize(queue_delay, delays, &summary);
        probe_log_summary("audio: de_la_cola_al_sistema", &summary, "us");
    }
    const u32 expected = ms * (XSDK_AUDIO_RATE_HZ / 1000) / XSDK_AUDIO_FRAME_SAMPLES;
    probe_check(name, silent == 0 && played >= expected * 9 / 10 && played <= expected * 11 / 10);
}

void probe_audio_measure(void)
{
    static const u32 queues[] = { 8, 4, 2 };
    XsdkAudioSpeakers speakers = XSDK_AUDIO_SPEAKERS_STEREO;
    probe_log("fase: audio");
    const NTSTATUS status = xsdk_audio_speakers(&speakers);
    if (NT_SUCCESS(status)) {
        probe_log("audio: salida=%s", speakers == XSDK_AUDIO_SPEAKERS_SURROUND ? "5.1" : "estereo");
    } else {
        probe_log("audio: xsdk_audio_speakers failed: 0x%08X", (unsigned)status);
    }
    // Mientras se mide no se dibuja: el mensaje se deja en todos los buffers antes.
    for (u32 i = 0; probe_gfx_has_display() && i < 3; i++) {
        (void)probe_gfx_frame(0x101828FF, 0, 0,
            "AUDIO\n\nSuena un tono grave durante unos 15 s.\nSi se corta o chasquea, anotalo.");
    }
    for (u32 i = 0; i < sizeof queues / sizeof queues[0]; i++) {
        measure_queue(queues[i], MEASURE_MS);
    }
}
