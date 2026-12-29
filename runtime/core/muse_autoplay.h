// Autoplay: genera las pulsaciones que resuelven todas las notas en su instante exacto.
//
// No toca el juicio: produce eventos de botón como los de un jugador, y el juicio
// los trata igual. Así el autoplay prueba las reglas en lugar de saltárselas.
#ifndef MUSE_AUTOPLAY_H
#define MUSE_AUTOPLAY_H

#include "muse_pack.h"

enum {
    MUSE_AUTOPLAY_TAP_US = 30000,    // cuánto dura pulsado un toque
    MUSE_AUTOPLAY_MASH_US = 80000,   // separación entre golpes de una ráfaga
    MUSE_AUTOPLAY_GUARD_US = 5000,   // margen para no rozar la ventana de otra nota
    MUSE_AUTOPLAY_BURSTS = 8,        // ráfagas solapadas que se siguen por separado
    MUSE_AUTOPLAY_SHARED = 4,        // cabezas de nota larga que se recuerdan por pulsación
    MUSE_AUTOPLAY_PAST = 3           // pulsaciones anteriores de un botón que se recuerdan
};

struct MuseButtonEvent {
    s32 time_us;
    u8 lane;
    u8 down;
    u8 reserved[2];
};

// Ráfaga en curso. Cada pulsación golpea una sola ráfaga, así que se apunta por
// separado cuáles siguen sin golpe.
struct MuseAutoplayBurst {
    s32 from;
    s32 until;
    u8 hit;              // ya ha recibido una pulsación
    u8 reserved[3];
};

struct MuseAutoplay {
    const MuseNote* notes;
    u32 count;
    u32 next;            // siguiente nota sin tratar
    u8 down[2];
    u8 holding[2];       // el botón sostiene una nota larga
    u8 pressed[2];       // el botón se ha pulsado alguna vez
    s32 release_at[2];
    s32 hold_from[2];
    s32 last_press[2];
    u32 press_order[2];
    u32 press_counter;
    int mash_on;
    s32 mash_next;
    s32 mash_until;      // final de la última ráfaga en curso
    s32 mash_from;       // inicio de la última ráfaga
    int mash_lane;
    int mash_hit;        // todas las ráfagas en curso han recibido alguna pulsación
    u8 taken[2];         // un golpe de ráfaga adelantó las notas de `taken_time`
    u8 reserved[2];
    s32 taken_time[2];
    MuseAutoplayBurst bursts[MUSE_AUTOPLAY_BURSTS];   // en orden de nota
    u32 burst_count;
    // Cabezas de nota larga que la última pulsación de cada botón golpeó de paso.
    u32 shared_heads[2][MUSE_AUTOPLAY_SHARED];
    u32 shared_count[2];
    // Pulsaciones anteriores a la última que aún pueden haber resuelto notas por
    // llegar: instante de la nota que recibió cada una e instante de la pulsación.
    s32 past_ref[2][MUSE_AUTOPLAY_PAST];
    s32 past_press[2][MUSE_AUTOPLAY_PAST];
    u32 past_count[2];
};

void muse_autoplay_init(MuseAutoplay* bot, const MuseNote* notes, u32 count);
// Escribe los eventos con tiempo menor o igual que `until_us`, en orden. Devuelve
// cuántos escribió; si devuelve `max_events`, hay que volver a llamar.
u32 muse_autoplay_step(MuseAutoplay* bot, s32 until_us, MuseButtonEvent* out, u32 max_events);
// 1 cuando ya no queda nada por pulsar ni soltar.
int muse_autoplay_done(const MuseAutoplay* bot);

#endif
