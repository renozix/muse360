// Juicio: decide qué nota resuelve cada pulsación y con qué resultado.
//
// Las reglas completas están en docs/GAMEPLAY.md. Todo trabaja con tiempos de
// canción en microsegundos; no hay coma flotante ni reservas de memoria.
#ifndef MUSE_JUDGE_H
#define MUSE_JUDGE_H

#include "muse_pack.h"

enum {
    MUSE_RESULT_NONE = 0,
    MUSE_RESULT_PERFECT = 1,
    MUSE_RESULT_GREAT = 2,
    MUSE_RESULT_MISS = 3
};

enum {
    MUSE_PHASE_PENDING = 0,
    MUSE_PHASE_ACTIVE = 1,   // nota larga sostenida o ráfaga en curso
    MUSE_PHASE_DONE = 2
};

enum {
    MUSE_FEEDBACK_MAX = 8,
    MUSE_DEFAULT_PERFECT_US = 50000,
    MUSE_DEFAULT_GREAT_US = 130000,
    MUSE_MASH_HIT_US = 50000,       // una ráfaga puntúa como mucho un golpe cada 50 ms
    MUSE_HOLD_RELEASE_US = 130000,  // soltar una nota larga con este margen la completa
    MUSE_BURST_EARLY_US = 20000,    // dentro de una ráfaga, antelación con que se recoge una nota
    MUSE_SAME_INSTANT_US = 2000     // notas del mismo botón a esta distancia comparten pulsación
};

struct MuseWindows {
    s32 perfect_early;
    s32 perfect_late;
    s32 great_early;
    s32 great_late;
};

struct MuseNoteState {
    s32 delta_us;   // desvío del golpe que la resolvió (negativo: anticipado)
    u16 hits;       // golpes de una ráfaga
    u8 phase;
    u8 result;
    u8 lane;        // botón que la golpeó
    u8 reserved[3];
};

struct MuseFeedback {
    s32 time_us;
    u8 result;
    u8 lane;
    u8 type;
    u8 reserved;
};

struct MuseJudge {
    const MuseNote* notes;
    MuseNoteState* states;
    u32 count;
    u32 first_open;       // primera nota sin terminar
    u32 max_early_us;     // mayor ventana anticipada entre todas las notas
    u8 down[2];           // botón pulsado
    u8 cover_on[2];       // hay cobertura: el botón sostiene una nota larga o la soltó en el margen
    u8 cover_held[2];     // el botón sigue pulsado desde que empezó a sostener
    s32 cover_from[2];
    s32 cover_until[2];
    s32 cover_held_from[2];   // instante desde el que lo sostiene sin haberse soltado
    u32 perfect;
    u32 great;
    u32 miss;
    u32 resolved;
    u32 combo;
    u32 max_combo;
    u32 score;
    s32 max_abs_delta_us;
    MuseFeedback feedback[MUSE_FEEDBACK_MAX];
    u32 feedback_total;   // juicios emitidos; el último está en (feedback_total - 1) % MUSE_FEEDBACK_MAX
};

// Botones que resuelven la nota: bit 0 carril base, bit 1 carril alto. 0 si no se golpea.
u32 muse_note_press_mask(const MuseNote* note);
// Botones cuya pulsación en falso junto a la nota cuenta como choque.
u32 muse_note_block_mask(const MuseNote* note);
// Ventanas efectivas, con los valores por defecto donde el pack trae ceros.
void muse_note_windows(const MuseNote* note, MuseWindows* out);

void muse_judge_init(MuseJudge* judge, const MuseNote* notes, MuseNoteState* states, u32 count);
// Resuelve todo lo que vence hasta `time_us`. Se llama antes de cada evento y una vez por fotograma.
void muse_judge_advance(MuseJudge* judge, s32 time_us);
// Pulsación y suelta de un botón de carril (0 o 1). Los eventos llegan en orden de tiempo.
void muse_judge_press(MuseJudge* judge, s32 time_us, int lane);
void muse_judge_release(MuseJudge* judge, s32 time_us, int lane);
int muse_judge_finished(const MuseJudge* judge);

#endif
