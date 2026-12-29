// Mando: un hilo lo lee sin parar y fecha cada cambio de botón.
//
// El juego necesita saber cuándo se pulsó un botón con más precisión que un
// fotograma (16,7 ms), así que la lectura no puede ir en el bucle de dibujo.
#include "probe.h"

#include <atomic>
#include <stdio.h>
#include <string.h>

#include "xsdk/kernel.h"
#include "xsdk/thread.h"

enum {
    QUEUE_SIZE = 256,          // potencia de 2
    CAPTURE_MAX = 16384,
    USERS = 4,
    THREAD_STACK_BYTES = 64 * 1024,
    // Núcleo 1, segundo hilo: lejos del hilo principal (0) y del de audio del sistema (4).
    HARDWARE_THREAD = 3,
    IDLE_SLEEP_MS = 1,
    REST_MS = 2000,
    MOVE_MS = 6000
};

static HANDLE g_thread;
static std::atomic<int> g_stop;
static std::atomic<int> g_busy;
static std::atomic<u32> g_buttons;
static std::atomic<int> g_connected;
static std::atomic<u32> g_ports;         // un bit por puerto con mando

static ProbePadEvent g_queue[QUEUE_SIZE];
static std::atomic<u32> g_queue_head;   // lo avanza el hilo de lectura
static std::atomic<u32> g_queue_tail;   // lo avanza el hilo principal

// Captura para la fase de medición: instante de cada cambio de estado.
static std::atomic<int> g_capture;
static u64 g_change_us[CAPTURE_MAX];
static std::atomic<u32> g_change_count;
static std::atomic<u32> g_read_count;
static std::atomic<u32> g_packet_changes;
static std::atomic<u32> g_state_changes;    // cambió algún botón, gatillo o palanca

static void push_event(u64 time_us, u16 button, u16 down)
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

// Lee los cuatro puertos en cada vuelta: así vale cualquier mando encendido, y
// uno olvidado en otro puerto no deja mudo al que se usa.
static uint32_t poll_thread(void* context)
{
    u32 last_buttons = 0;
    u32 last_packet[USERS];
    INPUT_GAMEPAD last_pad[USERS];
    int have_last[USERS];
    (void)context;
    memset(last_packet, 0, sizeof last_packet);
    memset(last_pad, 0, sizeof last_pad);
    memset(have_last, 0, sizeof have_last);
    while (!g_stop.load(std::memory_order_acquire)) {
        const int capture = g_capture.load(std::memory_order_acquire);
        u32 buttons = 0;
        u32 ports = 0;
        int packet_changed = 0;
        int state_changed = 0;
        for (u32 user = 0; user < USERS; user++) {
            INPUT_STATE state;
            memset(&state, 0, sizeof state);
            if (XamInputGetState(user, 0, &state) != ERROR_SUCCESS) {
                have_last[user] = 0;
                continue;
            }
            ports |= 1u << user;
            buttons |= state.gamepad.buttons;
            if (have_last[user]) {
                const int packet = state.packet_number != last_packet[user];
                const int pad = memcmp(&state.gamepad, &last_pad[user], sizeof last_pad[user]) != 0;
                packet_changed |= packet;
                state_changed |= pad;
            }
            last_packet[user] = state.packet_number;
            last_pad[user] = state.gamepad;
            have_last[user] = 1;
        }
        const u64 now = probe_time_us();
        g_ports.store(ports, std::memory_order_relaxed);
        g_connected.store(ports != 0, std::memory_order_relaxed);
        if (capture && ports != 0) {
            g_read_count.fetch_add(1, std::memory_order_relaxed);
            if (packet_changed) {
                g_packet_changes.fetch_add(1, std::memory_order_relaxed);
            }
            // En la consola el número de paquete cambia en cada lectura (medido el
            // 2026-12-24): no dice nada. Lo que se fecha es el cambio de estado.
            if (state_changed) {
                g_state_changes.fetch_add(1, std::memory_order_relaxed);
                const u32 n = g_change_count.load(std::memory_order_relaxed);
                if (n < CAPTURE_MAX) {
                    g_change_us[n] = now;
                    g_change_count.store(n + 1, std::memory_order_release);
                }
            }
        }
        g_buttons.store(buttons, std::memory_order_relaxed);
        const u32 changed = buttons ^ last_buttons;
        for (u32 bit = 0; changed != 0 && bit < 16; bit++) {
            const u32 mask = 1u << bit;
            if (changed & mask) {
                push_event(now, (u16)mask, (u16)((buttons & mask) != 0));
            }
        }
        last_buttons = buttons;
        if (!g_busy.load(std::memory_order_relaxed) || ports == 0) {
            (void)xsdk_thread_sleep(IDLE_SLEEP_MS);
        }
    }
    return 0;
}

int probe_input_open(void)
{
    g_stop.store(0);
    const NTSTATUS status = xsdk_thread_create_on(&g_thread, THREAD_STACK_BYTES, poll_thread, 0, HARDWARE_THREAD);
    if (!NT_SUCCESS(status)) {
        probe_log("mando: xsdk_thread_create_on failed: 0x%08X", (unsigned)status);
        g_thread = 0;
        return 0;
    }
    return 1;
}

void probe_input_close(void)
{
    if (!g_thread) {
        return;
    }
    g_stop.store(1, std::memory_order_release);
    (void)probe_join(g_thread, "mando");
    g_thread = 0;
}

u32 probe_input_buttons(void)
{
    return g_buttons.load(std::memory_order_relaxed);
}

int probe_input_connected(void)
{
    return g_connected.load(std::memory_order_relaxed);
}

int probe_input_next(ProbePadEvent* out)
{
    const u32 tail = g_queue_tail.load(std::memory_order_relaxed);
    if (tail == g_queue_head.load(std::memory_order_acquire)) {
        return 0;
    }
    *out = g_queue[tail % QUEUE_SIZE];
    g_queue_tail.store(tail + 1, std::memory_order_release);
    return 1;
}

void probe_input_flush(void)
{
    g_queue_tail.store(g_queue_head.load(std::memory_order_acquire), std::memory_order_release);
}

// ---- medición -------------------------------------------------------------------

static void capture_start(int busy)
{
    g_change_count.store(0);
    g_read_count.store(0);
    g_packet_changes.store(0);
    g_state_changes.store(0);
    g_busy.store(busy);
    g_capture.store(1, std::memory_order_release);
}

static void capture_stop(void)
{
    g_capture.store(0, std::memory_order_release);
    g_busy.store(0);
    // El hilo puede estar a media vuelta: una pausa asegura que ya no escribe.
    probe_sleep_ms(10);
}

// Espera `ms` milisegundos mostrando `text` con la cuenta atrás, si hay pantalla.
static void wait_showing(const char* text, u32 ms)
{
    const u64 end = probe_time_us() + (u64)ms * 1000;
    while (probe_time_us() < end) {
        if (probe_gfx_has_display()) {
            char line[256];
            const u32 left = (u32)((end - probe_time_us() + 999999) / 1000000);
            snprintf(line, sizeof line, "%s\n\n%u s", text, (unsigned)left);
            if (!probe_gfx_frame(0x101828FF, 0, 0, line)) {
                probe_sleep_ms(16);
            }
        } else {
            probe_sleep_ms(16);
        }
    }
}

// Ritmo de lectura normal, con una pausa de 1 ms por vuelta: es la precisión con
// que se fecha una pulsación fuera de esta fase.
static void measure_idle(u32 ms)
{
    capture_start(0);
    const u64 start = probe_time_us();
    probe_sleep_ms(ms);
    const u64 elapsed = probe_time_us() - start;
    capture_stop();
    const u32 reads = g_read_count.load();
    probe_log("mando: con_pausa rondas=%u en_us=%u periodo_us=%u", (unsigned)reads, (unsigned)elapsed,
        reads != 0 ? (unsigned)(elapsed / reads) : 0u);
    probe_check("mando: con pausa de 1 ms se lee al menos cada 4 ms", reads != 0 && elapsed / reads <= 4000);
}

static void measure_rest(u32 ms)
{
    capture_start(1);
    const u64 start = probe_time_us();
    wait_showing("MANDO 1 de 2\n\nNo toques el mando.", ms);
    const u64 elapsed = probe_time_us() - start;
    capture_stop();
    const u32 reads = g_read_count.load();
    const u32 changes = g_change_count.load();
    // Cada ronda son cuatro lecturas, una por puerto.
    // Los cambios en reposo son el temblor de las palancas, si lo hay.
    probe_log("mando: reposo rondas=%u en_us=%u coste_por_ronda_ns=%u cambios=%u paquetes=%u", (unsigned)reads,
        (unsigned)elapsed, reads != 0 ? (unsigned)(elapsed * 1000 / reads) : 0u, (unsigned)changes,
        (unsigned)g_packet_changes.load());
    probe_check("mando: el hilo lee los cuatro puertos mas de 1000 veces por segundo",
        reads != 0 && elapsed / reads < 1000);
}

// Devuelve 1 si hubo movimiento suficiente para medir.
static int measure_moving(u32 ms)
{
    static u32 intervals[CAPTURE_MAX];
    ProbeSummary summary;
    capture_start(1);
    const u64 start = probe_time_us();
    wait_showing("MANDO 2 de 2\n\nGira la palanca izquierda en circulos,\nsin parar, hasta que acabe la cuenta.", ms);
    const u64 elapsed = probe_time_us() - start;
    capture_stop();
    const u32 changes = g_change_count.load();
    u32 count = 0;
    for (u32 i = 1; i < changes; i++) {
        intervals[count++] = (u32)(g_change_us[i] - g_change_us[i - 1]);
    }
    probe_log("mando: movimiento rondas=%u cambios=%u paquetes=%u en_us=%u", (unsigned)g_read_count.load(),
        (unsigned)changes, (unsigned)g_packet_changes.load(), (unsigned)elapsed);
    if (changes < 50) {
        probe_log("mando: movimiento omitido=pocos_cambios");
        return 0;
    }
    // Del primer cambio al último: el tiempo antes de empezar a mover no cuenta.
    const u64 moving_us = g_change_us[changes - 1] - g_change_us[0];
    probe_summarize(intervals, count, &summary);
    probe_log_summary("mando: intervalo_entre_cambios", &summary, "us");
    if (moving_us != 0) {
        probe_log("mando: cadencia_hz_x10=%u en_movimiento_us=%u", (unsigned)((u64)(changes - 1) * 10000000 / moving_us),
            (unsigned)moving_us);
    }
    return 1;
}

int probe_input_measure(void)
{
    probe_log("fase: mando");
    if (!g_thread) {
        probe_log("mando: omitido=sin_hilo");
        return 0;
    }
    // El hilo tarda unas vueltas en encontrar el puerto del mando.
    probe_sleep_ms(100);
    if (!probe_input_connected()) {
        probe_log("mando: omitido=sin_mando");
        return 0;
    }
    probe_log("mando: puertos_con_mando=0x%X", (unsigned)g_ports.load());
    measure_idle(1000);
    measure_rest(probe_gfx_has_display() ? REST_MS : 500);
    if (probe_gfx_has_display()) {
        return measure_moving(MOVE_MS);
    }
    probe_log("mando: movimiento omitido=sin_pantalla");
    return 0;
}
