#include "muse_autoplay.h"

#include "muse_judge.h"

static const s64 NEVER = (s64)1 << 62;
static const s32 TIME_MAX = 0x7FFFFFFF;

// Suma que se queda en el mayor tiempo representable en lugar de dar la vuelta.
static s32 time_add(s32 time_us, s64 delta_us)
{
    s64 sum = (s64)time_us + delta_us;
    return sum > (s64)TIME_MAX ? TIME_MAX : (s32)sum;
}

static s32 note_end(const MuseNote* note)
{
    return time_add(note->time_us, (s64)note->duration_us);
}

void muse_autoplay_init(MuseAutoplay* bot, const MuseNote* notes, u32 count)
{
    int lane;
    u32 i;
    bot->notes = notes;
    bot->count = count;
    bot->next = 0;
    for (lane = 0; lane < 2; ++lane) {
        bot->down[lane] = 0;
        bot->holding[lane] = 0;
        bot->pressed[lane] = 0;
        bot->release_at[lane] = 0;
        bot->hold_from[lane] = 0;
        bot->last_press[lane] = 0;
        bot->press_order[lane] = 0;
        bot->shared_count[lane] = 0;
        for (i = 0; i < MUSE_AUTOPLAY_SHARED; ++i) {
            bot->shared_heads[lane][i] = 0;
        }
        bot->past_count[lane] = 0;
        for (i = 0; i < MUSE_AUTOPLAY_PAST; ++i) {
            bot->past_ref[lane][i] = 0;
            bot->past_press[lane][i] = 0;
        }
    }
    bot->press_counter = 0;
    bot->mash_on = 0;
    bot->mash_next = 0;
    bot->mash_until = 0;
    bot->mash_from = 0;
    bot->mash_lane = 0;
    bot->mash_hit = 0;
    bot->taken[0] = 0;
    bot->taken[1] = 0;
    bot->reserved[0] = 0;
    bot->reserved[1] = 0;
    bot->taken_time[0] = 0;
    bot->taken_time[1] = 0;
    for (i = 0; i < MUSE_AUTOPLAY_BURSTS; ++i) {
        bot->bursts[i].from = 0;
        bot->bursts[i].until = 0;
        bot->bursts[i].hit = 0;
        bot->bursts[i].reserved[0] = 0;
        bot->bursts[i].reserved[1] = 0;
        bot->bursts[i].reserved[2] = 0;
    }
    bot->burst_count = 0;
}

static u32 emit(MuseButtonEvent* out, u32 n, s32 time_us, int lane, int down)
{
    out[n].time_us = time_us;
    out[n].lane = (u8)lane;
    out[n].down = (u8)down;
    out[n].reserved[0] = 0;
    out[n].reserved[1] = 0;
    return n + 1;
}

// Mismo criterio que el juicio: el botón sostiene una nota larga que abarca el instante.
static int covered(const MuseAutoplay* bot, int lane, s32 time_us)
{
    return bot->down[lane] && bot->holding[lane] && bot->hold_from[lane] <= time_us
           && time_us < bot->release_at[lane];
}

// 1 si todos los botones que acepta la nota sostienen notas largas en su instante:
// el juicio la resuelve sola.
static int all_covered(const MuseAutoplay* bot, u32 mask, s32 time_us)
{
    int lane;
    for (lane = 0; lane < 2; ++lane) {
        if ((mask & (1u << lane)) != 0 && !covered(bot, lane, time_us)) {
            return 0;
        }
    }
    return 1;
}

static int pressed_now(const MuseAutoplay* bot, int lane, s32 time_us)
{
    return bot->down[lane] && bot->pressed[lane] && bot->last_press[lane] == time_us;
}

// 1 si la pulsación hecha en `press_us`, que recibió una nota de `ref_us`, resolvió
// también esta nota. El juicio da por golpeadas con una misma pulsación las notas
// que están a MUSE_SAME_INSTANT_US o menos de la que la recibe, siempre que la
// pulsación caiga dentro de la ventana de cada una.
static int shares_press(const MuseNote* note, s32 ref_us, s32 press_us)
{
    MuseWindows w;
    s64 since = (s64)note->time_us - (s64)ref_us;
    s64 delta = (s64)press_us - (s64)note->time_us;
    if (since < 0 || since > MUSE_SAME_INSTANT_US) {
        return 0;
    }
    muse_note_windows(note, &w);
    return delta >= -w.great_early && delta <= w.great_late;
}

// 1 si una pulsación de ese botón ya resolvió la nota: la última (que recibió la
// nota de su instante, o la que un golpe de ráfaga adelantó) o una anterior muy
// reciente. Vale aunque el botón ya se haya soltado.
static int resolved_now(const MuseAutoplay* bot, int lane, const MuseNote* note)
{
    u32 i;
    if (!bot->pressed[lane]) {
        return 0;
    }
    if (shares_press(note, bot->taken[lane] ? bot->taken_time[lane] : bot->last_press[lane],
                     bot->last_press[lane])) {
        return 1;
    }
    for (i = 0; i < bot->past_count[lane]; ++i) {
        if (shares_press(note, bot->past_ref[lane][i], bot->past_press[lane][i])) {
            return 1;
        }
    }
    return 0;
}

static int is_burst(const MuseNote* note)
{
    return note->type == MUSE_NOTE_MASH && note->duration_us != 0;
}

// Pulsa un botón; si seguía pulsado por un toque anterior, lo suelta primero.
static u32 press(MuseAutoplay* bot, MuseButtonEvent* out, u32 n, s32 time_us, int lane)
{
    u32 i;
    if (bot->down[lane]) {
        n = emit(out, n, time_us, lane, 0);
    }
    n = emit(out, n, time_us, lane, 1);
    if (bot->pressed[lane]) {
        // La pulsación anterior se recuerda mientras pueda haber resuelto notas que
        // aún no han llegado; las más viejas que eso se olvidan.
        s32 ref = bot->taken[lane] ? bot->taken_time[lane] : bot->last_press[lane];
        s32 press_us = bot->last_press[lane];
        u32 kept = 0;
        for (i = 0; i < bot->past_count[lane] + 1u && kept < MUSE_AUTOPLAY_PAST; ++i) {
            s32 next_ref = i < bot->past_count[lane] ? bot->past_ref[lane][i] : 0;
            s32 next_press = i < bot->past_count[lane] ? bot->past_press[lane][i] : 0;
            if ((s64)ref + MUSE_SAME_INSTANT_US >= (s64)time_us) {
                bot->past_ref[lane][kept] = ref;
                bot->past_press[lane][kept] = press_us;
                kept += 1;
            }
            ref = next_ref;
            press_us = next_press;
        }
        bot->past_count[lane] = kept;
    }
    bot->down[lane] = 1;
    bot->taken[lane] = 0;
    bot->holding[lane] = 0;
    bot->pressed[lane] = 1;
    bot->last_press[lane] = time_us;
    bot->press_order[lane] = ++bot->press_counter;
    bot->shared_count[lane] = 0;
    bot->release_at[lane] = time_add(time_us, MUSE_AUTOPLAY_TAP_US);
    // Dentro de una ráfaga toda pulsación la golpea. Si hay varias a la vez, el
    // juicio se la da a una sola: la primera que sigue sin golpe.
    for (i = 0; i < bot->burst_count; ++i) {
        MuseAutoplayBurst* burst = &bot->bursts[i];
        if (!burst->hit && burst->from <= time_us && time_us <= burst->until) {
            burst->hit = 1;
            break;
        }
    }
    return n;
}

// Antelación con que el juicio recoge una nota puntual desde dentro de una ráfaga.
static s32 early_reach(const MuseNote* note)
{
    MuseWindows w;
    muse_note_windows(note, &w);
    return w.perfect_early < MUSE_BURST_EARLY_US ? w.perfect_early : MUSE_BURST_EARLY_US;
}

// Primera nota puntual por llegar que una pulsación de ese botón en ese instante
// recogería antes de tiempo, o `count` si no hay ninguna. Con `guard` se deja además
// un margen para que una pulsación algo imprecisa tampoco la roce. Las que ya
// resolvió una pulsación anterior no cuentan: el juicio no las vuelve a tocar.
static u32 early_target(const MuseAutoplay* bot, int lane, s32 time_us, s32 guard)
{
    u32 bit = 1u << lane;
    u32 i;
    for (i = bot->next; i < bot->count; ++i) {
        const MuseNote* note = &bot->notes[i];
        u32 mask = muse_note_press_mask(note);
        int other;
        int resolved = 0;
        if ((s64)note->time_us - MUSE_BURST_EARLY_US - guard > (s64)time_us) {
            break;
        }
        if (is_burst(note) || (mask & bit) == 0) {
            continue;
        }
        for (other = 0; other < 2; ++other) {
            if ((mask & (1u << other)) != 0 && resolved_now(bot, other, note)) {
                resolved = 1;
            }
        }
        if (!resolved && (s64)time_us >= (s64)note->time_us - early_reach(note) - guard) {
            return i;
        }
    }
    return bot->count;
}

// Quita de la lista las ráfagas que ya acabaron y las que empiezan con los dos
// botones sosteniendo notas largas: el juicio las resuelve solas. Si una de esas
// notas largas empieza en el mismo instante que la ráfaga, su pulsación la golpea
// o no según llegue un instante después o antes, así que tampoco se aporrea: lo
// que se pulsase de más podría ser una pulsación en falso. Deja en `mash_until`
// el final de la última que queda y apaga el aporreo si no queda ninguna.
static void bursts_refresh(MuseAutoplay* bot, s32 time_us)
{
    u32 kept = 0;
    s32 until = 0;
    int all_hit = 1;
    u32 i;
    for (i = 0; i < bot->burst_count; ++i) {
        MuseAutoplayBurst burst = bot->bursts[i];
        if (burst.until < time_us
            || (covered(bot, 0, burst.from) && covered(bot, 1, burst.from))) {
            continue;
        }
        if (kept == 0 || burst.until > until) {
            until = burst.until;
        }
        if (!burst.hit) {
            all_hit = 0;
        }
        bot->bursts[kept] = burst;
        kept += 1;
    }
    bot->burst_count = kept;
    bot->mash_until = until;
    bot->mash_hit = all_hit;
    if (kept == 0) {
        bot->mash_on = 0;
    }
}

// El botón pasa a sostener una nota larga hasta su final. `from_us` es el instante
// de la pulsación que golpeó la cabeza: desde ahí cuenta la cobertura en el juicio.
static void hold(MuseAutoplay* bot, int lane, s32 from_us, s32 end)
{
    if (!bot->holding[lane]) {
        bot->holding[lane] = 1;
        bot->hold_from[lane] = from_us;
        bot->release_at[lane] = end;
    } else if (end > bot->release_at[lane]) {
        bot->release_at[lane] = end;
    }
}

// La pulsación que se acaba de hacer golpea también las cabezas de nota larga que
// están a MUSE_SAME_INSTANT_US o menos de la nota que la recibe. El botón las
// sostiene desde ya: si se esperase a tratar cada cabeza en su instante, hasta
// entonces faltaría esa cobertura y el botón podría soltarse antes de tiempo.
// Se apuntan, para saber después a qué botón quedó ligada cada una.
static void hold_shared_heads(MuseAutoplay* bot, int lane, s32 press_us, s32 target_us, u32 from)
{
    u32 bit = 1u << lane;
    u32 i;
    for (i = from; i < bot->count; ++i) {
        const MuseNote* note = &bot->notes[i];
        u32 mask = muse_note_press_mask(note);
        MuseWindows w;
        s64 delta;
        if ((s64)note->time_us > (s64)target_us + MUSE_SAME_INSTANT_US) {
            break;
        }
        if (note->type != MUSE_NOTE_HOLD || (mask & bit) == 0
            || all_covered(bot, mask, note->time_us)) {
            continue;   // no es una cabeza, no acepta el botón o la resuelve la cobertura
        }
        if ((mask & (1u << (lane ^ 1))) != 0 && resolved_now(bot, lane ^ 1, note)) {
            continue;   // ya la golpeó antes una pulsación del otro botón
        }
        muse_note_windows(note, &w);
        delta = (s64)press_us - (s64)note->time_us;
        if (delta >= -w.great_early && delta <= w.great_late) {
            hold(bot, lane, press_us, note_end(note));
            if (bot->shared_count[lane] < MUSE_AUTOPLAY_SHARED) {
                bot->shared_heads[lane][bot->shared_count[lane]] = i;
                bot->shared_count[lane] += 1;
            }
        }
    }
}

static u32 handle_note(MuseAutoplay* bot, u32 index, MuseButtonEvent* out, u32 n)
{
    const MuseNote* note = &bot->notes[index];
    u32 mask = muse_note_press_mask(note);
    s32 time_us = note->time_us;
    s32 end = note_end(note);
    s32 from_us = time_us;
    int lane;
    int chosen = -1;
    int pressed = 0;
    if (mask == 0u) {
        return n;   // obstáculo que se esquiva sin pulsar
    }
    if (is_burst(note)) {
        MuseAutoplayBurst* burst;
        if (covered(bot, 0, time_us) && covered(bot, 1, time_us)) {
            return n;   // los dos botones están ocupados: el juicio la da por buena
        }
        bursts_refresh(bot, time_us);
        if (bot->burst_count == MUSE_AUTOPLAY_BURSTS) {
            // No cabe otra: se trata junto con la última, como una sola.
            burst = &bot->bursts[MUSE_AUTOPLAY_BURSTS - 1];
            if (end > burst->until) {
                burst->until = end;
            }
        } else {
            burst = &bot->bursts[bot->burst_count];
            burst->from = time_us;
            burst->until = end;
            bot->burst_count += 1;
        }
        burst->hit = 0;
        if (!bot->mash_on || time_us < bot->mash_next) {
            bot->mash_next = time_us;
        }
        bot->mash_on = 1;
        bot->mash_from = time_us;
        bursts_refresh(bot, time_us);
        return n;
    }
    for (lane = 0; lane < 2; ++lane) {
        u32 k;
        for (k = 0; k < bot->shared_count[lane]; ++k) {
            if (bot->shared_heads[lane][k] == index && bot->down[lane]) {
                chosen = lane;   // cabeza que la pulsación de ese botón ya golpeó de paso
            }
        }
    }
    if (chosen >= 0) {
        from_us = bot->last_press[chosen];
    } else if (all_covered(bot, mask, time_us)) {
        // Cubierta por una nota larga: se resuelve sola en el carril más bajo.
        chosen = (mask & 1u) != 0 ? 0 : 1;
    } else {
        // ¿Ya hay una pulsación que la resuelve? Vale la primera que se hizo.
        for (lane = 0; lane < 2; ++lane) {
            if ((mask & (1u << lane)) != 0 && resolved_now(bot, lane, note)
                && (chosen < 0 || bot->press_order[lane] < bot->press_order[chosen])) {
                chosen = lane;
            }
        }
        if (chosen >= 0 && note->type == MUSE_NOTE_HOLD && !bot->down[chosen]) {
            chosen = -1;   // nadie la sostiene: hay que volver a pulsar
        }
        if (chosen >= 0) {
            from_us = bot->last_press[chosen];
        } else {
            for (lane = 0; lane < 2 && chosen < 0; ++lane) {
                if ((mask & (1u << lane)) != 0 && !covered(bot, lane, time_us)) {
                    chosen = lane;
                }
            }
            n = press(bot, out, n, time_us, chosen);
            pressed = 1;
        }
    }
    if (note->type == MUSE_NOTE_HOLD) {
        hold(bot, chosen, from_us, end);
    }
    if (pressed) {
        hold_shared_heads(bot, chosen, time_us, time_us, index + 1);
    }
    return n;
}

static u32 handle_mash(MuseAutoplay* bot, MuseButtonEvent* out, u32 n);

// Trata lo siguiente que toca hasta `until_us`: una nota, un golpe de ráfaga o una
// suelta. Devuelve 0 si hasta entonces no queda nada. Con `notes_only` deja fuera
// las ráfagas: ni apunta las que empiezan ni las golpea.
static int step_one(MuseAutoplay* bot, s32 until_us, MuseButtonEvent* out, u32* n, int notes_only)
{
    s64 note_time = bot->next < bot->count ? (s64)bot->notes[bot->next].time_us : NEVER;
    s64 mash_time = (bot->mash_on && !notes_only) ? (s64)bot->mash_next : NEVER;
    s64 release_time = NEVER;
    int release_lane = -1;
    int lane;
    for (lane = 0; lane < 2; ++lane) {
        if (bot->down[lane] && (s64)bot->release_at[lane] < release_time) {
            release_time = bot->release_at[lane];
            release_lane = lane;
        }
    }
    // En un mismo instante van primero las notas (si el botón sigue pulsado, la
    // propia pulsación lo suelta antes), luego las ráfagas y al final las sueltas.
    if (note_time <= mash_time && note_time <= release_time) {
        if (note_time > (s64)until_us) {
            return 0;
        }
        if (!notes_only || !is_burst(&bot->notes[bot->next])) {
            *n = handle_note(bot, bot->next, out, *n);
        }
        bot->next += 1;
    } else if (mash_time <= release_time) {
        if (mash_time > (s64)until_us) {
            return 0;
        }
        *n = handle_mash(bot, out, *n);
    } else {
        if (release_time > (s64)until_us) {
            return 0;
        }
        *n = emit(out, *n, (s32)release_time, release_lane, 0);
        bot->down[release_lane] = 0;
        bot->holding[release_lane] = 0;
    }
    return 1;
}

// Juega por delante, sobre una copia, las notas que llegan hasta `until_us` como
// si no hubiera más golpes de ráfaga. Deja en `ahead` el estado al que se llega y
// en `times` los instantes de las primeras `max` pulsaciones, en orden. Con `stop`
// distinto de 0 para al llegar a ese número de pulsaciones. Devuelve cuántas contó.
static u32 look_ahead(const MuseAutoplay* bot, s32 until_us, MuseAutoplay* ahead, s32* times, u32 max,
                      u32 stop)
{
    MuseButtonEvent events[4];
    u32 found = 0;
    u32 n = 0;
    u32 k;
    *ahead = *bot;
    while ((stop == 0 || found < stop) && step_one(ahead, until_us, events, &n, 1)) {
        for (k = 0; k < n; ++k) {
            if (events[k].down) {
                if (found < max) {
                    times[found] = events[k].time_us;
                }
                found += 1;
            }
        }
        n = 0;
    }
    return found;
}

// Cuántas ráfagas se quedarían sin golpe. Cada pulsación golpea una sola ráfaga,
// la primera que sigue sin golpe, así que la que hace el número k entre ellas
// necesita k pulsaciones antes de su final. Se cuentan las pulsaciones que las
// notas por llegar van a pedir de verdad, con los botones que para entonces estén
// sosteniendo notas largas. Con `with_mash` se cuentan además los golpes del
// aporreo, el primero en `mash_us` y los demás a su ritmo. Deja en `until` el
// final más cercano de las que están en ese caso.
static int bursts_short(const MuseAutoplay* bot, int with_mash, s32 mash_us, s32* until)
{
    MuseAutoplay ahead;
    s32 times[MUSE_AUTOPLAY_BURSTS];
    s32 last = 0;
    u32 open = 0;
    u32 coming;
    u32 used = 0;
    int found = 0;
    u32 i;
    for (i = 0; i < bot->burst_count; ++i) {
        if (!bot->bursts[i].hit) {
            if (open == 0 || bot->bursts[i].until > last) {
                last = bot->bursts[i].until;
            }
            open += 1;
        }
    }
    if (open == 0) {
        return 0;
    }
    coming = look_ahead(bot, last, &ahead, times, MUSE_AUTOPLAY_BURSTS, open);
    if (coming > MUSE_AUTOPLAY_BURSTS) {
        coming = MUSE_AUTOPLAY_BURSTS;
    }
    for (i = 0; i < bot->burst_count; ++i) {
        const MuseAutoplayBurst* burst = &bot->bursts[i];
        int late;
        if (burst->hit) {
            continue;
        }
        // La ráfaga se lleva la pulsación que llegue antes: la de una nota o el
        // siguiente golpe del aporreo.
        if (used < coming && (!with_mash || times[used] <= mash_us)) {
            late = times[used] > burst->until;
            used += 1;
        } else if (with_mash) {
            late = mash_us > burst->until;
            mash_us = time_add(mash_us, MUSE_AUTOPLAY_MASH_US);
        } else {
            late = 1;
        }
        if (late) {
            if (!found || burst->until < *until) {
                *until = burst->until;
            }
            found += 1;
        }
    }
    return found;
}

static int bursts_unserved(const MuseAutoplay* bot, s32* until)
{
    return bursts_short(bot, 0, 0, until);
}

// 1 si en `time_us` los dos botones van a estar sosteniendo notas largas, contando
// las que empiezan hasta entonces: un golpe de ráfaga que se deje para ese instante
// no tendría botón.
static int blocked_at(const MuseAutoplay* bot, s32 time_us)
{
    MuseAutoplay ahead;
    int lane;
    look_ahead(bot, time_us, &ahead, 0, 0, 0);
    for (lane = 0; lane < 2; ++lane) {
        if (!(ahead.down[lane] && ahead.holding[lane] && ahead.release_at[lane] > time_us)) {
            return 0;
        }
    }
    return 1;
}

static u32 handle_mash(MuseAutoplay* bot, MuseButtonEvent* out, u32 n)
{
    s32 time_us = bot->mash_next;
    s32 next;
    s32 need_until = 0;
    int need;
    int first = bot->mash_lane;
    int lane = -1;
    int pass;
    int k;
    bursts_refresh(bot, time_us);
    if (!bot->mash_on) {
        return n;
    }
    // Primera pasada: botones libres cuya pulsación no adelanta otra nota. Si no hay
    // ninguno y alguna ráfaga se va a quedar sin un solo golpe, porque no viene
    // ninguna pulsación que se lo dé, la segunda pasada acepta adelantarla.
    need = bursts_unserved(bot, &need_until);
    for (pass = 0; pass < 2 && lane < 0; ++pass) {
        if (pass == 1 && !need) {
            break;
        }
        for (k = 0; k < 2 && lane < 0; ++k) {
            int candidate = (first + k) & 1;
            // Un botón que sostiene una nota larga no sirve, salvo que esa nota acabe
            // justo ahora: entonces se suelta y se vuelve a pulsar.
            int busy = bot->down[candidate] && bot->holding[candidate]
                       && bot->release_at[candidate] > time_us;
            if (!busy && !pressed_now(bot, candidate, time_us)
                && (pass == 1
                    || early_target(bot, candidate, time_us, MUSE_AUTOPLAY_GUARD_US) == bot->count)) {
                lane = candidate;
            }
        }
    }
    if (lane < 0) {
        // En este instante no se golpea: los botones están ocupados o pulsar
        // adelantaría una nota sin necesidad. Si es por una pulsación de ahora
        // mismo, se reintenta un microsegundo después.
        int busy_now = pressed_now(bot, 0, time_us) || pressed_now(bot, 1, time_us);
        next = time_add(time_us, busy_now ? 1 : MUSE_AUTOPLAY_MASH_US);
        if (need && !busy_now) {
            // Una ráfaga sigue sin golpe y los botones sostienen notas largas: se
            // reintenta en cuanto acabe la primera, si eso llega antes que su final.
            for (k = 0; k < 2; ++k) {
                if (bot->down[k] && bot->holding[k] && bot->release_at[k] > time_us
                    && bot->release_at[k] <= need_until && bot->release_at[k] < next) {
                    next = bot->release_at[k];
                }
            }
        }
    } else {
        u32 target = early_target(bot, lane, time_us, 0);
        n = press(bot, out, n, time_us, lane);
        if (target < bot->count) {
            // El juicio da por golpeadas las notas de ese instante que aceptan el botón.
            bot->taken[lane] = 1;
            bot->taken_time[lane] = bot->notes[target].time_us;
            if (bot->release_at[lane] <= bot->taken_time[lane]) {
                bot->release_at[lane] = time_add(bot->taken_time[lane], 1);
            }
            hold_shared_heads(bot, lane, time_us, bot->taken_time[lane], target);
            // Si lo adelantado es la cabeza de una nota larga, el botón sostiene
            // desde ahora y puede dejar cubierta una ráfaga que empieza en este instante.
            bursts_refresh(bot, time_us);
            if (!bot->mash_on) {
                return n;
            }
        }
        bot->mash_lane = lane ^ 1;
        next = time_add(time_us, MUSE_AUTOPLAY_MASH_US);
        if (bursts_unserved(bot, &need_until)
            && (bursts_short(bot, 1, next, &need_until) || blocked_at(bot, next))) {
            // Otra ráfaga sigue sin golpe y no puede esperar: al ritmo normal
            // alguna acabaría antes de que le toque el suyo, o para el siguiente
            // los dos botones van a estar sosteniendo notas largas. Se golpea ya
            // con el otro botón, o un microsegundo después si tampoco está libre.
            next = time_us;
        }
    }
    bot->mash_next = next;
    if (next > bot->mash_until || time_us == TIME_MAX) {
        bot->mash_on = 0;
    }
    return n;
}

u32 muse_autoplay_step(MuseAutoplay* bot, s32 until_us, MuseButtonEvent* out, u32 max_events)
{
    u32 n = 0;
    // Cada paso escribe como mucho dos eventos (soltar y pulsar).
    while (n + 2 <= max_events) {
        if (!step_one(bot, until_us, out, &n, 0)) {
            break;
        }
    }
    return n;
}

int muse_autoplay_done(const MuseAutoplay* bot)
{
    return bot->next >= bot->count && !bot->mash_on && !bot->down[0] && !bot->down[1];
}
