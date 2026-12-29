// Reloj de canción: posición de audio estimada a partir de los frames reproducidos.
//
// El dispositivo solo dice cuántos frames ha reproducido, y ese contador avanza a
// saltos (un bloque cada 5 o 10 ms). Entre saltos el reloj avanza con el reloj de
// pared. La relación entre ambos se estima con las últimas lecturas.
//
// Cada lectura son dos valores: el contador y el reloj de pared. Quien llama lee
// primero el contador y después el reloj de pared. Así una lectura solo puede
// llegar tarde, que es el error que el reloj sabe descartar; al revés, un retraso
// entre las dos llamadas daría una lectura adelantada y el reloj iría por delante
// del audio hasta que saliera de la ventana.
#ifndef MUSE_CLOCK_H
#define MUSE_CLOCK_H

#include "muse_types.h"

enum {
    MUSE_CLOCK_WINDOW = 64,       // lecturas recientes que se conservan
    MUSE_CLOCK_SNAP_COUNT = 8,    // primeras lecturas: la estimación se adopta sin suavizar;
                                // también las lecturas seguidas que confirman un parón
    MUSE_CLOCK_SNAP_US = 20000,   // un cambio mayor es una discontinuidad, no ruido
    MUSE_CLOCK_SMOOTHING = 32     // fracción del cambio que se aplica en cada lectura
};

struct MuseClock {
    u32 sample_rate;
    u64 last_frames;        // último valor visto del contador
    u64 min_step_frames;    // menor avance visto del contador: cota del bloque del dispositivo; 0 sin datos
    s64 offsets[MUSE_CLOCK_WINDOW];
    u32 count;
    u32 next;
    s64 offset_us;          // estimación suavizada de (posición de audio - reloj de pared)
    s64 last_audio_us;      // última posición devuelta; el reloj nunca retrocede
    int running;
};

void muse_clock_reset(MuseClock* clock, u32 sample_rate);
// Frames reproducidos a microsegundos, con división entera exacta.
s64 muse_clock_frames_to_us(u32 sample_rate, u64 frames);
// Registra una lectura del contador. `wall_us` se toma después de leer el contador.
void muse_clock_observe(MuseClock* clock, u64 wall_us, u64 frames_played);
// Posición de audio (microsegundos desde el primer frame) en el instante `wall_us`.
// Antes de que el dispositivo empiece a reproducir devuelve 0.
s64 muse_clock_audio_us(MuseClock* clock, u64 wall_us);
// La misma estimación sin el tope que impide retroceder; para marcas de entrada pasadas.
s64 muse_clock_audio_us_at(const MuseClock* clock, u64 wall_us);

#endif
