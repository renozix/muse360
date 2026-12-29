// Programa de mediciones para Xbox 360 (hito M2). Ver probe.h.
//
// Orden: primero lo que no necesita a nadie (GPU, archivos, núcleo, audio,
// ritmo) y al final lo que pide a la persona mover el mando y pulsar. Todo
// tiene tope de tiempo: si nadie toca nada, el programa termina igual.
#include "probe.h"

#include <stdio.h>
#include <sys/stat.h>

#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/xam.h"

enum {
    INTRO_TIMEOUT_MS = 60000,
    FINAL_TIMEOUT_MS = 120000,
    ERROR_TIMEOUT_MS = 30000,
    PAGE_KIB = 4
};

static void log_memory(const char* when)
{
    MM_QUERY_STATISTICS_RESULT statistics;
    statistics = MM_QUERY_STATISTICS_RESULT();
    statistics.size = sizeof statistics;
    const NTSTATUS status = MmQueryStatistics(&statistics);
    if (!NT_SUCCESS(status)) {
        probe_log("memoria: MmQueryStatistics failed: 0x%08X", (unsigned)status);
        return;
    }
    probe_log("memoria: %s fisica_total_kib=%u titulo_disponible_kib=%u", when,
        (unsigned)(statistics.total_physical_pages * PAGE_KIB), (unsigned)(statistics.title.available_pages * PAGE_KIB));
}

// Muestra `text` hasta que se pulse uno de los botones de `mask` o pase el tope.
// Devuelve el botón pulsado, o 0 si se agotó el tiempo. Mientras la Guía de la
// consola está abierta el tope no corre: el sistema se queda con los botones, y
// salir del programa con la Guía abierta cuelga la consola.
static u32 wait_buttons(const char* text, u32 mask, u32 timeout_ms, const ProbeRect* rects, u32 count)
{
    u64 end = probe_time_us() + (u64)timeout_ms * 1000;
    u64 last = probe_time_us();
    u32 system_frames = probe_gfx_system_frames();
    probe_input_flush();
    for (;;) {
        ProbePadEvent event;
        const u64 now = probe_time_us();
        const u32 frames = probe_gfx_system_frames();
        // Dos señales: el aviso del sistema, que vale en cualquier modo de pantalla, y
        // los fotogramas que dibuja la Guía, que con salida entrelazada no existen.
        if (xsdk_system_ui_open() || frames != system_frames) {
            end += now - last;
            system_frames = frames;
        }
        last = now;
        if (now >= end) {
            return 0;
        }
        while (probe_input_next(&event)) {
            if (event.down && (event.button & mask) != 0) {
                return event.button;
            }
        }
        if (!probe_gfx_frame(0x101828FF, rects, count, text)) {
            probe_sleep_ms(16);
        }
    }
}

int main(void)
{
    char text[768];
    const char* const log_path = xsdk_log_path();
    // La primera llamada crea el oyente de los avisos del sistema.
    (void)xsdk_system_ui_open();
    probe_log("muse360_probe: version=0.3.1 xsdk=%s", PROBE_XSDK_COMMIT);
    probe_log("registro: ruta=%s", log_path != 0 ? log_path : "(ninguna)");
    log_memory("al_arrancar");

    probe_log("fase: gfx");
    const int gpu = probe_gfx_open();
    probe_check("gfx: la GPU se abre y los shaders cargan", gpu);
    if (gpu) {
        probe_gfx_selftest();
    }
    // Antes que el núcleo, para que la primera lectura del pack sea la del archivo sin leer.
    probe_files_run();
    probe_core_run();

    // Sin el pack no se miden la lectura ni la carga, y no hay portada que dibujar.
    struct stat pack_info;
    const int pack_missing = stat(PROBE_DEMO_PACK, &pack_info) != 0;
    static const char PACK_WARNING[] = "FALTA demo.mpk: copia la carpeta entera,\n"
        "no solo el .xex, y vuelve a ejecutar.\n\n";
    probe_log("inicio: pack_de_demostracion=%d", !pack_missing);

    const int display = gpu && probe_gfx_display_open();
    probe_log("gfx: salida_de_video=%d", display);
    const int input = probe_input_open();
    probe_check("mando: el hilo de lectura arranca", input);
    int aborted = 0;
    int moved = 0;
    int synced = 0;
    if (display && log_path == 0) {
        // Sin registro no hay nada que llevar de vuelta: mejor decirlo aquí.
        probe_sleep_ms(200);
        (void)wait_buttons(
            "MUSE360 - NO SE PUEDE ESCRIBIR EL REGISTRO\n\n"
            "La memoria esta protegida contra escritura o llena.\n"
            "Libera espacio o usa otra memoria y vuelve a ejecutar.\n\n"
            "BACK: salir",
            PROBE_PAD_BACK, ERROR_TIMEOUT_MS, 0, 0);
        aborted = 1;
    } else if (display) {
        // Sin mando no hay a quién esperar: la pantalla se queda unos segundos y sigue.
        probe_sleep_ms(200);
        snprintf(text, sizeof text,
            "MUSE360 - PRUEBA DE PLATAFORMA\n\n"
            "Mide audio, mando, lectura y refresco de la consola.\n"
            "Dura unos dos minutos. Al final pide mover el mando\n"
            "y pulsar A al ritmo de unos clics y unos destellos.\n\n"
            "Sube el volumen a un nivel normal.\n\n"
            "%s"
            "Registro: %s\n\n"
            "A: empezar     BACK: salir\n"
            "(empieza solo en 60 s)",
            pack_missing ? PACK_WARNING : "", log_path);
        const u32 pressed = wait_buttons(text, PROBE_PAD_A | PROBE_PAD_BACK,
            probe_input_connected() ? INTRO_TIMEOUT_MS : 5000, 0, 0);
        aborted = pressed == PROBE_PAD_BACK;
        probe_log("inicio: boton=0x%04X", (unsigned)pressed);
    }
    if (!aborted) {
        probe_audio_measure();
        probe_pace_run();
        moved = probe_input_measure();
        synced = probe_sync_run();
    } else {
        probe_log("inicio: cancelado");
    }
    log_memory("al_terminar");
    probe_log("resumen: mando_en_movimiento=%d sincronia=%d", moved, synced);
    probe_checks_summary();
    if (display && log_path != 0) {
        const ProbeRect cover = { 960.0f, 400.0f, 256.0f, 256.0f, 0xFFFFFFFF, 1 };
        snprintf(text, sizeof text,
            "MUSE360 - PRUEBA TERMINADA\n\n"
            "Comprobaciones con fallo: %u\n"
            "Mando en movimiento: %s\n"
            "Sincronia: %s\n\n"
            "%s%s"
            "Copia al PC este archivo:\n%s\n\n"
            "BACK: salir",
            (unsigned)probe_checks_failed(), moved ? "medido" : "SIN MEDIR", synced ? "medida" : "SIN MEDIR",
            (moved && synced) || aborted ? "" : "Falta una medida: si puedes, sal y repite.\n\n",
            pack_missing ? PACK_WARNING : "", log_path);
        // Sin pack no hay portada: el rectángulo saldría blanco.
        (void)wait_buttons(text, PROBE_PAD_BACK, FINAL_TIMEOUT_MS, &cover, pack_missing ? 0 : 1);
    }
    // Terminar con la Guía abierta cuelga la consola (documentado por xsdk): se
    // espera a que se cierre, también cuando la pantalla final agotó su tiempo.
    while (display && xsdk_system_ui_open()) {
        if (!probe_gfx_frame(0x101828FF, 0, 0, "Cierra la Guia para salir.")) {
            probe_sleep_ms(16);
        }
    }
    probe_input_close();
    probe_gfx_close();
    probe_log("muse360_probe: fin");
    return probe_checks_failed() != 0 ? 1 : 0;
}
