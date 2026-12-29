#include "muse_judge.h"

static const u32 NO_NOTE = 0xFFFFFFFFu;
static const s32 TIME_MAX = 0x7FFFFFFF;

u32 muse_note_press_mask(const MuseNote* note)
{
    if (note->type == MUSE_NOTE_MASH) {
        return 3u;
    }
    if (note->type == MUSE_NOTE_AVOID) {
        // Un obstáculo en el carril base se salta pulsando el carril alto.
        // Los demás se esquivan sin pulsar.
        return note->lane == MUSE_LANE_BASE ? 2u : 0u;
    }
    if (note->lane == MUSE_LANE_ANY) {
        return 3u;
    }
    return 1u << note->lane;
}

u32 muse_note_block_mask(const MuseNote* note)
{
    if (note->type != MUSE_NOTE_AVOID) {
        return 0u;
    }
    if (note->lane == MUSE_LANE_HIGH) {
        return 2u;
    }
    if (note->lane == MUSE_LANE_ANY) {
        return 3u;
    }
    return 0u;
}

void muse_note_windows(const MuseNote* note, MuseWindows* out)
{
    s32 pe = (s32)note->perfect_early_us;
    s32 pl = (s32)note->perfect_late_us;
    s32 ge = (s32)note->great_early_us;
    s32 gl = (s32)note->great_late_us;
    if (pe == 0 && pl == 0 && ge == 0 && gl == 0) {
        pe = MUSE_DEFAULT_PERFECT_US;
        pl = MUSE_DEFAULT_PERFECT_US;
        ge = MUSE_DEFAULT_GREAT_US;
        gl = MUSE_DEFAULT_GREAT_US;
    }
    // Una ventana anticipada de 0 con la tardía abierta describe algo que se recoge
    // al pasar. Para golpearlo con un botón se usa la misma ventana a los dos lados.
    if (pe == 0) {
        pe = pl;
    }
    if (ge == 0) {
        ge = gl;
    }
    if (ge < pe) {
        ge = pe;
    }
    if (gl < pl) {
        gl = pl;
    }
    out->perfect_early = pe;
    out->perfect_late = pl;
    out->great_early = ge;
    out->great_late = gl;
}

static int is_burst(const MuseNote* note)
{
    return note->type == MUSE_NOTE_MASH && note->duration_us != 0;
}

static int is_soft(const MuseNote* note)
{
    // Fallarlas no rompe el combo.
    return note->type == MUSE_NOTE_PICKUP || (note->flags & MUSE_FLAG_HIDDEN) != 0;
}

// Final de una nota con duración. Si la suma no cabe en s32 se queda en el máximo:
// al dar la vuelta, el final caería antes que el inicio.
static s32 note_end(const MuseNote* note)
{
    s64 end = (s64)note->time_us + (s64)note->duration_us;
    return end > (s64)TIME_MAX ? TIME_MAX : (s32)end;
}

void muse_judge_init(MuseJudge* judge, const MuseNote* notes, MuseNoteState* states, u32 count)
{
    u32 i;
    judge->notes = notes;
    judge->states = states;
    judge->count = count;
    judge->first_open = 0;
    judge->max_early_us = 0;
    for (i = 0; i < 2; ++i) {
        judge->down[i] = 0;
        judge->cover_on[i] = 0;
        judge->cover_held[i] = 0;
        judge->cover_from[i] = 0;
        judge->cover_until[i] = 0;
        judge->cover_held_from[i] = 0;
    }
    judge->perfect = 0;
    judge->great = 0;
    judge->miss = 0;
    judge->resolved = 0;
    judge->combo = 0;
    judge->max_combo = 0;
    judge->score = 0;
    judge->max_abs_delta_us = 0;
    judge->feedback_total = 0;
    for (i = 0; i < MUSE_FEEDBACK_MAX; ++i) {
        judge->feedback[i].time_us = 0;
        judge->feedback[i].result = MUSE_RESULT_NONE;
        judge->feedback[i].lane = 0;
        judge->feedback[i].type = 0;
        judge->feedback[i].reserved = 0;
    }
    for (i = 0; i < count; ++i) {
        MuseWindows w;
        states[i].delta_us = 0;
        states[i].hits = 0;
        states[i].phase = MUSE_PHASE_PENDING;
        states[i].result = MUSE_RESULT_NONE;
        states[i].lane = 0;
        states[i].reserved[0] = 0;
        states[i].reserved[1] = 0;
        states[i].reserved[2] = 0;
        muse_note_windows(&notes[i], &w);
        if ((u32)w.great_early > judge->max_early_us) {
            judge->max_early_us = (u32)w.great_early;
        }
    }
}

static u32 combo_tenths(u32 combo)
{
    if (combo < 10) {
        return 10;
    }
    if (combo < 30) {
        return 15;
    }
    if (combo < 60) {
        return 20;
    }
    return 30;
}

// Deja la nota terminada con su resultado definitivo.
static void finish(MuseJudge* judge, u32 index, int result)
{
    MuseNoteState* state = &judge->states[index];
    state->phase = MUSE_PHASE_DONE;
    state->result = (u8)result;
    judge->resolved += 1;
    if (result == MUSE_RESULT_PERFECT) {
        judge->perfect += 1;
    } else if (result == MUSE_RESULT_GREAT) {
        judge->great += 1;
    } else {
        judge->miss += 1;
    }
    while (judge->first_open < judge->count
           && judge->states[judge->first_open].phase == MUSE_PHASE_DONE) {
        judge->first_open += 1;
    }
}

// Aplica el efecto inmediato de un juicio: aviso en pantalla, combo y puntos.
static void award(MuseJudge* judge, u32 index, int result, s32 delta_us, s32 time_us, int lane)
{
    const MuseNote* note = &judge->notes[index];
    MuseNoteState* state = &judge->states[index];
    MuseFeedback* feedback = &judge->feedback[judge->feedback_total % MUSE_FEEDBACK_MAX];
    s32 magnitude = delta_us < 0 ? -delta_us : delta_us;
    feedback->time_us = time_us;
    feedback->result = (u8)result;
    feedback->lane = (u8)lane;
    feedback->type = note->type;
    judge->feedback_total += 1;
    state->delta_us = delta_us;
    state->result = (u8)result;
    state->lane = (u8)lane;
    if (result == MUSE_RESULT_MISS) {
        if (!is_soft(note)) {
            judge->combo = 0;
        }
        return;
    }
    if (magnitude > judge->max_abs_delta_us) {
        judge->max_abs_delta_us = magnitude;
    }
    if (note->type == MUSE_NOTE_PICKUP) {
        judge->score += note->value;   // lo recogido puntúa fijo y no cuenta para el combo
        return;
    }
    judge->combo += 1;
    if (judge->combo > judge->max_combo) {
        judge->max_combo = judge->combo;
    }
    judge->score += (u32)note->value * combo_tenths(judge->combo)
                    / (result == MUSE_RESULT_PERFECT ? 10u : 20u);
}

static int grade_for(const MuseWindows* w, s32 delta_us)
{
    return (delta_us >= -w->perfect_early && delta_us <= w->perfect_late) ? MUSE_RESULT_PERFECT
                                                                         : MUSE_RESULT_GREAT;
}

// El botón pasa a sostener en `time_us` una nota larga que cubre de `from_us` a
// `end_us`. Si ya había cobertura sin acabar, se junta con ella: va de la cabeza más
// temprana al final más tardío. Aparte se apunta desde cuándo sostiene el botón sin
// haberse soltado, que es lo que cuenta para dar por pulsada otra cabeza.
static void cover_add(MuseJudge* judge, int lane, s32 from_us, s32 end_us, s32 time_us)
{
    if (!judge->cover_on[lane] || time_us >= judge->cover_until[lane]) {
        judge->cover_on[lane] = 1;
        judge->cover_held[lane] = 1;
        judge->cover_from[lane] = from_us;
        judge->cover_until[lane] = end_us;
        judge->cover_held_from[lane] = from_us;
        return;
    }
    if (from_us < judge->cover_from[lane]) {
        judge->cover_from[lane] = from_us;
    }
    if (end_us > judge->cover_until[lane]) {
        judge->cover_until[lane] = end_us;
    }
    if (!judge->cover_held[lane] || from_us < judge->cover_held_from[lane]) {
        // Tras una suelta dentro del margen quedaba cobertura sin botón: vuelve a
        // sostener desde aquí, no desde antes.
        judge->cover_held[lane] = 1;
        judge->cover_held_from[lane] = from_us;
    }
}

// Golpea una nota puntual o la cabeza de una nota larga.
static void hit_point(MuseJudge* judge, u32 index, s32 delta_us, s32 time_us, int lane)
{
    const MuseNote* note = &judge->notes[index];
    MuseWindows w;
    int result;
    muse_note_windows(note, &w);
    result = note->type == MUSE_NOTE_PICKUP ? MUSE_RESULT_PERFECT : grade_for(&w, delta_us);
    award(judge, index, result, delta_us, time_us, lane);
    if (note->type == MUSE_NOTE_HOLD) {
        judge->states[index].phase = MUSE_PHASE_ACTIVE;
        // Con una pulsación tardía la cobertura cuenta desde el instante de la nota.
        cover_add(judge, lane, time_us < note->time_us ? time_us : note->time_us, note_end(note),
                  time_us);
        return;
    }
    finish(judge, index, result);
}

// 1 si el botón del carril sostiene una nota larga que abarca el instante. También
// vale si se soltó dentro del margen final: la nota larga cubre hasta su final.
// El final no cuenta: una nota en el instante exacto en que acaba la nota larga
// pide su propia pulsación.
static int lane_covered(const MuseJudge* judge, int lane, s32 time_us)
{
    return judge->cover_on[lane] && judge->cover_from[lane] <= time_us
           && time_us < judge->cover_until[lane];
}

// Carril que cubre la nota, o -1. Una nota de "cualquier carril" solo queda
// cubierta si los dos botones están ocupados: si uno está libre, hay que pulsarlo.
static int covering_lane(const MuseJudge* judge, u32 mask, s32 time_us)
{
    int lane;
    int found = -1;
    for (lane = 0; lane < 2; ++lane) {
        if ((mask & (1u << lane)) == 0) {
            continue;
        }
        if (!lane_covered(judge, lane, time_us)) {
            return -1;
        }
        if (found < 0) {
            found = lane;
        }
    }
    return found;
}

// 1 si en ese instante el botón sostenía una nota larga sin haberse soltado. Tras
// soltar dentro del margen queda cobertura hasta el final, pero ya nadie sostiene
// nada; una pulsación posterior que no golpee otra cabeza no cambia eso.
static int lane_held(const MuseJudge* judge, int lane, s32 time_us)
{
    return judge->cover_held[lane] && judge->cover_held_from[lane] <= time_us;
}

// Botón que resuelve la nota por cobertura, o -1. La cabeza de otra nota larga solo
// se da por pulsada si en su instante ese botón seguía sosteniendo. No se mira si
// el botón está pulsado ahora: la cabeza puede seguir pendiente cuando llega una
// pulsación que es de otra nota. Si la cabeza acepta los dos botones, vale el que
// siga sosteniendo.
static int cover_lane(const MuseJudge* judge, const MuseNote* note, u32 mask)
{
    int lane = covering_lane(judge, mask, note->time_us);
    if (lane >= 0 && note->type == MUSE_NOTE_HOLD && !lane_held(judge, lane, note->time_us)) {
        int other = lane ^ 1;
        lane = ((mask & (1u << other)) != 0 && lane_held(judge, other, note->time_us)) ? other : -1;
    }
    return lane;
}

// Instante en que la nota se resuelve sola si no llega ninguna pulsación más.
static s64 due_time(const MuseJudge* judge, u32 index)
{
    const MuseNote* note = &judge->notes[index];
    const MuseNoteState* state = &judge->states[index];
    MuseWindows w;
    u32 mask;
    muse_note_windows(note, &w);
    if (is_burst(note)) {
        if (state->phase == MUSE_PHASE_PENDING && covering_lane(judge, 3u, note->time_us) >= 0) {
            return note->time_us;   // los dos botones sostienen notas largas
        }
        return (s64)note_end(note) + w.great_late + 1;
    }
    if (state->phase == MUSE_PHASE_ACTIVE) {
        return note_end(note);      // nota larga sostenida hasta su final
    }
    mask = muse_note_press_mask(note);
    if (mask == 0u) {
        return (s64)note->time_us + w.perfect_late + 1;   // obstáculo que se deja pasar
    }
    if (cover_lane(judge, note, mask) >= 0) {
        return note->time_us;
    }
    return (s64)note->time_us + w.great_late + 1;
}

// Resuelve la nota en el instante que dio `due_time`.
static void resolve_due(MuseJudge* judge, u32 index, s32 time_us)
{
    const MuseNote* note = &judge->notes[index];
    MuseNoteState* state = &judge->states[index];
    u32 mask = muse_note_press_mask(note);
    int lane;
    if (is_burst(note)) {
        if (state->phase != MUSE_PHASE_PENDING) {
            finish(judge, index, state->result);
        } else if (covering_lane(judge, 3u, note->time_us) >= 0) {
            // Los dos botones sostienen notas largas: no se puede golpear.
            award(judge, index, MUSE_RESULT_PERFECT, 0, note->time_us, 0);
            finish(judge, index, MUSE_RESULT_PERFECT);
        } else {
            award(judge, index, MUSE_RESULT_MISS, 0, time_us, note->lane == MUSE_LANE_HIGH ? 1 : 0);
            finish(judge, index, MUSE_RESULT_MISS);
        }
        return;
    }
    if (state->phase == MUSE_PHASE_ACTIVE) {
        // Nota larga sostenida: llega a su final sin que el botón se haya soltado.
        judge->score += note->value;
        finish(judge, index, state->result);
        return;
    }
    if (mask == 0u) {
        // Obstáculo que se esquiva sin pulsar: pasa su ventana sin choque.
        award(judge, index, MUSE_RESULT_PERFECT, 0, note->time_us, note->lane == MUSE_LANE_HIGH ? 1 : 0);
        finish(judge, index, MUSE_RESULT_PERFECT);
        return;
    }
    lane = cover_lane(judge, note, mask);
    if (lane >= 0) {
        hit_point(judge, index, 0, note->time_us, lane);
    } else {
        award(judge, index, MUSE_RESULT_MISS, 0, time_us, (mask & 1u) != 0 ? 0 : 1);
        finish(judge, index, MUSE_RESULT_MISS);
    }
}

void muse_judge_advance(MuseJudge* judge, s32 time_us)
{
    // Lo que vence se resuelve por orden de instante y no por orden de lista: un
    // fallo y un obstáculo que pasa pueden vencer en el mismo fotograma en el orden
    // contrario al de sus notas, y el combo depende de cuál va primero. Así el
    // resultado es el mismo se llame cuando se llame. Tras cada instante se vuelve
    // a mirar, porque una nota larga que empieza sola cambia la cobertura.
    for (;;) {
        s64 first = 0;
        int found = 0;
        int resolved = 0;
        u32 i;
        for (i = judge->first_open; i < judge->count && judge->notes[i].time_us <= time_us; ++i) {
            if (judge->states[i].phase != MUSE_PHASE_DONE) {
                s64 due = due_time(judge, i);
                if (due <= (s64)time_us && (!found || due < first)) {
                    first = due;
                    found = 1;
                }
            }
        }
        if (!found) {
            return;
        }
        // Las que vencen en ese mismo instante van en orden de lista.
        for (i = judge->first_open; i < judge->count && judge->notes[i].time_us <= time_us; ++i) {
            if (judge->states[i].phase != MUSE_PHASE_DONE && due_time(judge, i) == first) {
                resolve_due(judge, i, (s32)first);
                resolved = 1;
            }
        }
        if (!resolved) {
            return;
        }
    }
}

// Golpe a una ráfaga: el primero la califica y los demás suman puntos.
static void hit_burst(MuseJudge* judge, u32 index, s32 time_us, int lane)
{
    const MuseNote* note = &judge->notes[index];
    MuseNoteState* state = &judge->states[index];
    if (state->phase == MUSE_PHASE_PENDING) {
        MuseWindows w;
        s32 end = note_end(note);
        s32 delta = time_us < note->time_us ? time_us - note->time_us
                                            : (time_us > end ? time_us - end : 0);
        muse_note_windows(note, &w);
        award(judge, index, grade_for(&w, delta), delta, time_us, lane);
        state->phase = MUSE_PHASE_ACTIVE;
        state->hits = 1;
    } else {
        u32 limit = 1u + note->duration_us / MUSE_MASH_HIT_US;
        if (state->hits < 0xFFFFu) {
            state->hits += 1;
        }
        if (state->hits <= limit) {
            judge->score += note->value / 4u;
        }
    }
}

void muse_judge_press(MuseJudge* judge, s32 time_us, int lane)
{
    u32 bit = 1u << lane;
    u32 point = NO_NOTE;           // nota puntual más cercana dentro de su ventana
    u32 point_inside = NO_NOTE;    // la más cercana que se recoge aunque haya una ráfaga
    u32 burst = NO_NOTE;
    s64 point_distance = 0;
    s64 point_inside_distance = 0;
    s64 burst_distance = 0;
    int burst_rank = 0;
    int inside = 0;                // la nota elegida es la que se recoge junto a una ráfaga
    u32 i;
    judge->down[lane] = 1;
    for (i = judge->first_open; i < judge->count; ++i) {
        const MuseNote* note = &judge->notes[i];
        const MuseNoteState* state = &judge->states[i];
        MuseWindows w;
        if ((s64)note->time_us - (s64)judge->max_early_us > (s64)time_us) {
            break;
        }
        if (state->phase == MUSE_PHASE_DONE || (muse_note_press_mask(note) & bit) == 0) {
            continue;
        }
        muse_note_windows(note, &w);
        if (is_burst(note)) {
            s64 start = note->time_us;
            s64 end = note_end(note);
            s64 distance;
            int rank = state->phase == MUSE_PHASE_PENDING ? 1 : 2;
            if ((s64)time_us < start - w.great_early || (s64)time_us > end + w.great_late) {
                continue;
            }
            distance = (s64)time_us < start ? start - time_us : ((s64)time_us > end ? time_us - end : 0);
            // A igual distancia gana la ráfaga que aún no ha empezado y luego la más antigua.
            if (burst == NO_NOTE || distance < burst_distance
                || (distance == burst_distance && rank < burst_rank)) {
                burst = i;
                burst_distance = distance;
                burst_rank = rank;
            }
        } else {
            s64 delta = (s64)time_us - (s64)note->time_us;
            s64 distance = delta < 0 ? -delta : delta;
            if (state->phase != MUSE_PHASE_PENDING || delta < -w.great_early || delta > w.great_late) {
                continue;
            }
            if (point == NO_NOTE || distance < point_distance) {
                point = i;
                point_distance = distance;
            }
            if (delta >= -w.perfect_early && delta >= -MUSE_BURST_EARLY_US && delta <= w.perfect_late
                && (point_inside == NO_NOTE || distance < point_inside_distance)) {
                point_inside = i;
                point_inside_distance = distance;
            }
        }
    }
    if (burst != NO_NOTE) {
        if (burst_distance == 0) {
            // Dentro de una ráfaga toda pulsación es un golpe de ráfaga. Además recoge
            // la nota puntual que ya ha llegado (hasta su margen tardío de perfecto) o
            // que llega en MUSE_BURST_EARLY_US. Las que vienen más lejos no se tocan,
            // para que aporrear no las adelante.
            hit_burst(judge, burst, time_us, lane);
            point = point_inside;
            inside = 1;
        } else if (point_inside != NO_NOTE) {
            // En el margen de la ráfaga manda la nota puntual que cumple esa misma
            // condición: la ráfaga no le quita una pulsación que era suya.
            point = point_inside;
            inside = 1;
        } else if (point == NO_NOTE || burst_distance < point_distance) {
            // Si no, se la lleva lo que esté más cerca.
            hit_burst(judge, burst, time_us, lane);
            return;
        }
        if (point == NO_NOTE) {
            return;
        }
    }
    if (point == NO_NOTE) {
        // Pulsación en falso: choca con los obstáculos que piden no pulsar ese botón.
        for (i = judge->first_open; i < judge->count; ++i) {
            const MuseNote* note = &judge->notes[i];
            MuseWindows w;
            if ((s64)note->time_us - (s64)judge->max_early_us > (s64)time_us) {
                break;
            }
            if (judge->states[i].phase != MUSE_PHASE_PENDING || (muse_note_block_mask(note) & bit) == 0) {
                continue;
            }
            muse_note_windows(note, &w);
            if ((s64)time_us >= (s64)note->time_us - w.perfect_early
                && (s64)time_us <= (s64)note->time_us + w.perfect_late) {
                award(judge, i, MUSE_RESULT_MISS, 0, time_us, lane);
                finish(judge, i, MUSE_RESULT_MISS);
            }
        }
        return;
    }
    {
        s32 target_time = judge->notes[point].time_us;
        s32 delta = time_us - target_time;
        hit_point(judge, point, delta, time_us, lane);
        // La misma pulsación resuelve las demás notas puntuales del mismo instante
        // que aceptan este botón: solo hay un botón por carril. "Mismo instante"
        // admite MUSE_SAME_INSTANT_US, porque dos notas tan juntas no se pueden pulsar
        // por separado. Las que ya cubre una nota larga se resuelven solas; la
        // cabeza que cae en cobertura sin botón no, y comparte la pulsación.
        for (i = judge->first_open; i < judge->count; ++i) {
            const MuseNote* note = &judge->notes[i];
            MuseWindows w;
            s64 other;
            if ((s64)note->time_us > (s64)target_time + MUSE_SAME_INSTANT_US) {
                break;
            }
            if ((s64)note->time_us < (s64)target_time - MUSE_SAME_INSTANT_US
                || judge->states[i].phase != MUSE_PHASE_PENDING || is_burst(note)
                || (muse_note_press_mask(note) & bit) == 0
                || cover_lane(judge, note, muse_note_press_mask(note)) >= 0) {
                continue;
            }
            muse_note_windows(note, &w);
            other = (s64)time_us - (s64)note->time_us;
            if (other >= -w.great_early && other <= w.great_late) {
                hit_point(judge, i, (s32)other, time_us, lane);
            }
        }
        // Si la nota elegida empieza dentro de una nota larga pendiente que acepta
        // este botón y la pulsación cae también en la ventana de su cabeza, la misma
        // pulsación golpea además esa cabeza. Sin esto, quien llega algo tarde a una
        // nota larga la pierde con el botón puesto porque otra nota quedaba más cerca.
        // Junto a una ráfaga la cabeza se recoge con el mismo límite que cualquier nota.
        for (i = judge->first_open; i < point; ++i) {
            const MuseNote* note = &judge->notes[i];
            MuseWindows w;
            s64 late;
            if (note->type != MUSE_NOTE_HOLD || judge->states[i].phase != MUSE_PHASE_PENDING
                || (muse_note_press_mask(note) & bit) == 0
                || (s64)target_time - (s64)note->time_us <= MUSE_SAME_INSTANT_US
                || target_time >= note_end(note)) {
                continue;
            }
            muse_note_windows(note, &w);
            late = (s64)time_us - (s64)note->time_us;
            if (late >= 0 && late <= (inside ? w.perfect_late : w.great_late)) {
                hit_point(judge, i, (s32)late, time_us, lane);
            }
        }
    }
}

// El botón se suelta dentro del margen final de su nota larga, que se da por
// completada. Las notas puntuales que esa nota larga iba a cubrir hasta su final
// se resuelven ya: quien suelta con margen no tiene que volver a pulsar por ellas.
static void settle_covered(MuseJudge* judge, s32 time_us, int lane)
{
    u32 bit = 1u << lane;
    s32 until = judge->cover_until[lane];
    u32 i;
    for (i = judge->first_open; i < judge->count && judge->notes[i].time_us < until; ++i) {
        const MuseNote* note = &judge->notes[i];
        u32 mask = muse_note_press_mask(note);
        if (note->time_us <= time_us || judge->states[i].phase != MUSE_PHASE_PENDING
            || note->type == MUSE_NOTE_HOLD || is_burst(note) || (mask & bit) == 0) {
            continue;
        }
        if (mask != bit && !lane_covered(judge, lane ^ 1, note->time_us)) {
            continue;   // acepta los dos botones y el otro está libre: hay que pulsarlo
        }
        hit_point(judge, i, 0, note->time_us, lane);
    }
}

void muse_judge_release(MuseJudge* judge, s32 time_us, int lane)
{
    u32 i;
    judge->down[lane] = 0;
    judge->cover_held[lane] = 0;
    if (judge->cover_on[lane]) {
        if ((s64)time_us >= (s64)judge->cover_until[lane] - MUSE_HOLD_RELEASE_US) {
            // Soltada con margen: la cobertura sigue hasta el final de la nota larga,
            // así una ráfaga que empiece justo ahí se resuelve igual que con el botón
            // puesto. Lo que ya no hace es pulsar la cabeza de otra nota larga.
            settle_covered(judge, time_us, lane);
        } else {
            judge->cover_on[lane] = 0;
        }
    }
    // Una cabeza pulsada con antelación pertenece a una nota que empieza después de
    // este instante, así que se mira hasta donde alcanza la mayor ventana anticipada.
    for (i = judge->first_open; i < judge->count
                                && (s64)judge->notes[i].time_us - (s64)judge->max_early_us <= (s64)time_us;
         ++i) {
        const MuseNote* note = &judge->notes[i];
        MuseNoteState* state = &judge->states[i];
        s32 end;
        int other = lane ^ 1;
        if (note->type != MUSE_NOTE_HOLD || state->phase != MUSE_PHASE_ACTIVE || state->lane != lane) {
            continue;
        }
        end = note_end(note);
        if ((s64)time_us >= (s64)end - MUSE_HOLD_RELEASE_US) {
            // Soltar un poco antes del final cuenta como completarla.
            judge->score += note->value;
            finish(judge, i, state->result);
        } else if ((muse_note_press_mask(note) & (1u << other)) != 0 && judge->down[other]) {
            // Acepta los dos botones y el otro sigue pulsado: pasa a sostenerla él.
            state->lane = (u8)other;
            cover_add(judge, other, time_us, end, time_us);
        } else {
            MuseFeedback* feedback = &judge->feedback[judge->feedback_total % MUSE_FEEDBACK_MAX];
            feedback->time_us = time_us;
            feedback->result = MUSE_RESULT_MISS;
            feedback->lane = (u8)lane;
            feedback->type = note->type;
            judge->feedback_total += 1;
            if (!is_soft(note)) {
                judge->combo = 0;
            }
            finish(judge, i, MUSE_RESULT_MISS);
        }
    }
}

int muse_judge_finished(const MuseJudge* judge)
{
    return judge->resolved == judge->count;
}
