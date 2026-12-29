// Programa de mediciones para Xbox 360 (hito M2).
//
// No es el juego: comprueba en la consola lo que el runtime va a necesitar de
// xsdk y mide lo que solo se puede medir allí. Todo lo que averigua lo escribe
// en el registro (muse360_probe.log, junto al .xex) como líneas `clave=valor`,
// porque quien lo lanza no ve más que la pantalla y quien lo analiza solo ve el
// registro.
#ifndef MUSE360_PROBE_H
#define MUSE360_PROBE_H

#include "../../../core/muse_types.h"

// ---- registro y comprobaciones ----------------------------------------------

void probe_log(const char* format, ...) __attribute__((format(printf, 1, 2)));
// Escribe `PASS: nombre` o `FAIL: nombre` y lo cuenta.
void probe_check(const char* name, int passed);
// Escribe `checks: N passed, M failed`.
void probe_checks_summary(void);
u32 probe_checks_failed(void);

// ---- tiempo -------------------------------------------------------------------

// Reloj monótono en microsegundos; el mismo para audio, entrada y vídeo.
u64 probe_time_us(void);
void probe_sleep_ms(u32 milliseconds);
// Espera hasta 2 s a que termine el hilo `thread` (un HANDLE del sistema) y lo
// cierra. Sondea en vez de bloquearse: un hilo esperando a otro detiene el audio
// del sistema. Devuelve 0, y deja el aviso en el registro, si el hilo no terminó.
int probe_join(u32 thread, const char* who);

// ---- estadísticas ---------------------------------------------------------------

struct ProbeSummary {
    u32 count;
    u32 min;
    u32 max;
    u32 mean;
    u32 p50;
    u32 p95;
    u32 p99;
};

// Ordena `values` y resume. Con `count` a 0 deja todo a 0.
void probe_summarize(u32* values, u32 count, ProbeSummary* out);
// Una línea `clave: n= min= p50= media= p95= p99= max=` con la unidad dada.
void probe_log_summary(const char* key, const ProbeSummary* summary, const char* unit);
// Mediana de valores con signo (ordena `values`). 0 si no hay ninguno.
s32 probe_median(s32* values, u32 count);

// ---- pantalla -----------------------------------------------------------------

// Lienzo de 1280x720 con el origen arriba a la izquierda, como plat.h.
enum {
    PROBE_CANVAS_WIDTH = 1280,
    PROBE_CANVAS_HEIGHT = 720,
    PROBE_MAX_RECTS = 1024
};

struct ProbeRect {
    float x;
    float y;
    float w;
    float h;
    u32 rgba;      // 0xRRGGBBAA, sin premultiplicar
    u32 texture;   // 0 = color liso; 1 = la portada del pack, si se cargó
};

// GPU, shaders y texto. Devuelve 1 si la GPU quedó lista (también en Xenia).
int probe_gfx_open(void);
// Abre la salida de vídeo. Devuelve 0 donde no hay (Xenia).
int probe_gfx_display_open(void);
int probe_gfx_has_display(void);
void probe_gfx_close(void);
// Comprobaciones con lectura de píxeles en una textura; no necesitan pantalla.
void probe_gfx_selftest(void);
// Sube una portada DXT (bloques en orden lineal, palabras de 16 bits en el orden
// de la consola) para dibujarla con `texture` = 1. Devuelve 1 si la creó.
int probe_gfx_cover_create(u32 width, u32 height, int dxt5, const u8* data, u32 size);
// Dibuja la portada en una textura y la compara con `rgba` (width * height * 4
// bytes R, G, B, A). Devuelve cuántos píxeles de la muestra difieren, o -1.
int probe_gfx_cover_compare(u32 width, u32 height, const u8* rgba);
// Un fotograma en pantalla: fondo, rectángulos y texto de varias líneas. Espera
// al refresco vertical. Devuelve 0 si la salida de vídeo falla o no existe.
int probe_gfx_frame(u32 clear_rgba, const ProbeRect* rects, u32 count, const char* text);
// Instante (probe_time_us) en que el fotograma ANTERIOR al último probe_gfx_frame
// llegó a la pantalla: es cuando la espera del refresco devolvió el control.
u64 probe_gfx_previous_flip_us(void);
// Microsegundos que el último probe_gfx_frame tardó en preparar y encolar el
// fotograma, sin contar la espera del refresco.
u32 probe_gfx_last_draw_us(void);
// Microsegundos que el último probe_gfx_frame esperó a que quedara libre un buffer.
u32 probe_gfx_last_wait_us(void);
// Fotogramas en los que el sistema mostró su propia imagen (la Guía abierta).
u32 probe_gfx_system_frames(void);

// ---- mando ----------------------------------------------------------------------

enum {
    PROBE_PAD_UP = 0x0001,
    PROBE_PAD_DOWN = 0x0002,
    PROBE_PAD_LEFT = 0x0004,
    PROBE_PAD_RIGHT = 0x0008,
    PROBE_PAD_START = 0x0010,
    PROBE_PAD_BACK = 0x0020,
    PROBE_PAD_LB = 0x0100,
    PROBE_PAD_RB = 0x0200,
    PROBE_PAD_A = 0x1000,
    PROBE_PAD_B = 0x2000,
    PROBE_PAD_X = 0x4000,
    PROBE_PAD_Y = 0x8000
};

struct ProbePadEvent {
    u64 time_us;   // instante de la lectura que vio el cambio
    u16 button;    // un solo bit PROBE_PAD_*
    u16 down;
};

// Arranca el hilo que lee el mando cada milisegundo, más o menos. 1 si arrancó.
int probe_input_open(void);
void probe_input_close(void);
// Botones pulsados en la última lectura; 0 si no hay mando.
u32 probe_input_buttons(void);
int probe_input_connected(void);
// Saca el siguiente cambio de botón. Devuelve 0 si no hay ninguno pendiente.
int probe_input_next(ProbePadEvent* out);
void probe_input_flush(void);
// Fase «mando»: coste de una lectura y cadencia con la que cambia el estado.
// Devuelve 1 si se midió el mando en movimiento.
int probe_input_measure(void);

// ---- audio --------------------------------------------------------------------

// Abre el audio con `frames_ahead` bloques en cola y arranca el hilo que lo alimenta.
int probe_audio_open(u32 frames_ahead);
void probe_audio_close(void);
// Muestras (a 48 kHz) que el sistema ya ha recogido de la cola.
u64 probe_audio_samples_played(void);
// Clics: uno cada `period_samples` muestras, el primero en `first_sample`. 0 los apaga.
void probe_audio_clicks(u64 first_sample, u32 period_samples);
// Tono continuo suave, para oír cortes. 0 lo apaga.
void probe_audio_tone(int on);
// Posición (en muestras) de la última muestra ya entregada a la cola.
u64 probe_audio_samples_queued(void);
// Fase «audio»: ritmo del contador, deriva frente al reloj y cortes con cada cola.
void probe_audio_measure(void);

// ---- fases ------------------------------------------------------------------------

// Núcleo del runtime en la consola: orden de bytes, pack de demostración, juicio y autoplay.
void probe_core_run(void);
// Velocidad de lectura de los packs que haya junto al .xex.
void probe_files_run(void);
// Estabilidad del refresco vertical, con poca y con mucha carga de dibujo.
void probe_pace_run(void);
// Pruebas con una persona: pulsar al oír el clic y al ver el destello.
// Devuelve 1 si salieron las dos medidas y su diferencia.
int probe_sync_run(void);

// Ruta del pack de demostración junto al .xex.
#define PROBE_DEMO_PACK "game:\\demo.mpk"

#endif
