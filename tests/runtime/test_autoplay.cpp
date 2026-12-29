// El autoplay resuelve todas las notas en su instante exacto, a cualquier paso de tiempo.
#include <vector>

#include "../../runtime/core/muse_autoplay.h"
#include "../../runtime/core/muse_judge.h"
#include "packgen.h"
#include "muse_test.h"

namespace {

struct Outcome {
    u32 count;
    u32 perfect;
    u32 great;
    u32 miss;
    u32 resolved;
    u32 score;
    u32 max_combo;
    s32 max_delta;
    u32 events;
    bool ordered;
    bool bot_done;
    std::vector<u8> results;
};

u32 next_random(u32* seed)
{
    *seed = *seed * 1664525u + 1013904223u;
    return *seed >> 8;
}

// Mismo recorrido que hace la partida: los eventos del autoplay se juzgan en su
// instante y el juicio avanza una vez por paso. Con `jitter_us` cada evento llega
// con un error al azar de hasta ese valor, como las pulsaciones de un mando real.
Outcome run(const std::vector<MuseNote>& notes, s32 step_us, s32 jitter_us = 0, u32 jitter_seed = 1)
{
    std::vector<MuseNoteState> states(notes.size() + 1);
    MuseJudge judge;
    MuseAutoplay bot;
    Outcome out;
    s64 end = 0;
    s32 last_event = -0x7FFFFFFF;
    s32 last_judged = -0x7FFFFFFF;
    muse_judge_init(&judge, notes.data(), states.data(), (u32)notes.size());
    muse_autoplay_init(&bot, notes.data(), (u32)notes.size());
    out.events = 0;
    out.ordered = true;
    for (size_t i = 0; i < notes.size(); ++i) {
        s64 last = (s64)notes[i].time_us + notes[i].duration_us + 1000000;
        if (last > end) {
            end = last;
        }
    }
    s64 time = notes.empty() ? 0 : (s64)notes[0].time_us - 500000;
    for (;;) {
        MuseButtonEvent events[16];
        u32 count;
        do {
            count = muse_autoplay_step(&bot, (s32)time, events, 16);
            for (u32 k = 0; k < count; ++k) {
                s32 at = events[k].time_us;
                if (events[k].time_us < last_event || events[k].time_us > time) {
                    out.ordered = false;
                }
                last_event = events[k].time_us;
                if (jitter_us != 0) {
                    at += (s32)(next_random(&jitter_seed) % (u32)(2 * jitter_us + 1)) - jitter_us;
                    if (at < last_judged) {
                        at = last_judged;   // los eventos llegan en orden
                    }
                }
                last_judged = at;
                muse_judge_advance(&judge, at);
                if (events[k].down) {
                    muse_judge_press(&judge, at, events[k].lane);
                } else {
                    muse_judge_release(&judge, at, events[k].lane);
                }
            }
            out.events += count;
        } while (count != 0);
        muse_judge_advance(&judge, (s32)time);
        if (time > end) {
            break;
        }
        time += step_us;
    }
    out.count = judge.count;
    out.perfect = judge.perfect;
    out.great = judge.great;
    out.miss = judge.miss;
    out.resolved = judge.resolved;
    out.score = judge.score;
    out.max_combo = judge.max_combo;
    out.max_delta = judge.max_abs_delta_us;
    out.bot_done = muse_autoplay_done(&bot) != 0;
    for (size_t i = 0; i < notes.size(); ++i) {
        out.results.push_back(states[i].result);
    }
    return out;
}

std::vector<MuseNote> core_notes(const std::vector<GenNote>& source)
{
    std::vector<MuseNote> notes;
    for (size_t i = 0; i < source.size(); ++i) {
        notes.push_back(gen_core_note(source[i]));
    }
    return notes;
}

// Comprueba el 100 % de perfectos y que el resultado no depende del paso de tiempo.
// El desvío es 0 salvo en charts con notas del mismo botón a menos de 2 ms o con
// ráfagas sin sitio para un golpe limpio: ahí se indica el máximo admitido.
bool check_perfect(const std::vector<MuseNote>& notes, const char* label, s32 max_delta = 0)
{
    const s32 steps[6] = { 16667, 33333, 6944, 1000, 250000, 3000000 };
    Outcome first = run(notes, steps[0]);
    bool ok = first.perfect == first.count && first.miss == 0 && first.great == 0
              && first.resolved == first.count && first.max_delta <= max_delta && first.ordered
              && first.bot_done;
    for (int s = 1; s < 6 && ok; ++s) {
        Outcome other = run(notes, steps[s]);
        ok = other.perfect == first.perfect && other.score == first.score
             && other.max_combo == first.max_combo && other.results == first.results
             && other.events == first.events && other.ordered && other.bot_done;
    }
    if (!ok) {
        printf("  chart %s: %u notas, %u perfectas, %u bien, %u fallos, desvio %d\n", label,
               first.count, first.perfect, first.great, first.miss, first.max_delta);
        for (size_t i = 0; i < notes.size() && i < first.results.size(); ++i) {
            if (first.results[i] != MUSE_RESULT_PERFECT) {
                printf("    nota %u: t=%d tipo=%d carril=%d dur=%u resultado=%d\n", (unsigned)i,
                       notes[i].time_us, notes[i].type, notes[i].lane, notes[i].duration_us,
                       first.results[i]);
            }
        }
    }
    return ok;
}

// Chart al azar con las combinaciones que dan los datos medidos: carril "cualquiera"
// solo en toques y ráfagas, y duración solo en notas largas y ráfagas. Con `spaced`
// las notas caen en el mismo instante, a 1 µs (redondeo) o a 10 ms o más, que es lo
// que un jugador puede pulsar por separado.
std::vector<MuseNote> random_chart(u32 seed, u32 count, u32 max_gap_ms, bool spaced = false)
{
    std::vector<GenNote> notes;
    s32 time = 0;
    for (u32 i = 0; i < count; ++i) {
        u32 roll = next_random(&seed) % 100;
        if (spaced) {
            u32 gap = next_random(&seed) % (max_gap_ms + 1);
            time += gap < 10 ? (gap < 5 ? 0 : 1) : (s32)gap * 1000;
        } else {
            time += (s32)(next_random(&seed) % (max_gap_ms + 1)) * 1000;
            if (next_random(&seed) % 5 == 0) {
                time += (s32)(next_random(&seed) % 997);      // tiempos que no caen en milisegundos
            }
        }
        int lane = (int)(next_random(&seed) % 2);
        int type = MUSE_NOTE_TAP;
        u32 duration = 0;
        if (roll < 55) {
            if (next_random(&seed) % 8 == 0) {
                lane = MUSE_LANE_ANY;
            }
        } else if (roll < 68) {
            type = MUSE_NOTE_HOLD;
            duration = (100 + next_random(&seed) % 1400) * 1000;
        } else if (roll < 75) {
            type = MUSE_NOTE_MASH;
            lane = MUSE_LANE_ANY;
            duration = next_random(&seed) % 4 == 0 ? 0 : (150 + next_random(&seed) % 1200) * 1000;
        } else if (roll < 87) {
            type = MUSE_NOTE_AVOID;
        } else {
            type = MUSE_NOTE_PICKUP;
        }
        GenNote note = gen_note(time, type, lane, duration, (int)(next_random(&seed) % 16));
        if (type == MUSE_NOTE_PICKUP) {
            note.perfect_early = 0;
            note.great_early = 0;
            note.perfect_late = 1600;
            note.great_late = 1600;
        } else if (type == MUSE_NOTE_AVOID) {
            note.perfect_early = 800;
            note.perfect_late = 1000;
            note.great_early = 800;
            note.great_late = 1600;
        }
        note.speed = (u8)(next_random(&seed) % 4);
        notes.push_back(note);
    }
    return core_notes(notes);
}

}   // namespace

MUSE_TEST(autoplay_all_types_chart)
{
    std::vector<MuseNote> notes = core_notes(gen_all_types_chart());
    CHECK(check_perfect(notes, "todos los tipos"));
    Outcome out = run(notes, 16667);
    CHECK_EQ(out.count, 26);
    CHECK_EQ(out.perfect, 26);
}

MUSE_TEST(autoplay_tricky_shapes)
{
    const s32 MS = 1000;
    std::vector<GenNote> c;
    // Notas muy juntas en el mismo carril (menos que la duración de un toque).
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_TAP, 0));
    c.push_back(gen_note(1010 * MS, MUSE_NOTE_TAP, 0));
    c.push_back(gen_note(1020 * MS, MUSE_NOTE_TAP, 0));
    c.push_back(gen_note(1020 * MS, MUSE_NOTE_TAP, 1));
    CHECK(check_perfect(core_notes(c), "notas juntas"));

    // Varias notas del mismo instante que aceptan el mismo botón.
    c.clear();
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_TAP, 2));
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_TAP, 2));
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_TAP, 0));
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_AVOID, 0));
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_PICKUP, 1));
    CHECK(check_perfect(core_notes(c), "mismo instante"));

    // Notas largas encadenadas en el mismo carril y cabeza dentro de otra nota larga.
    c.clear();
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_HOLD, 0, 500 * MS));
    c.push_back(gen_note(1500 * MS, MUSE_NOTE_HOLD, 0, 500 * MS));
    c.push_back(gen_note(1700 * MS, MUSE_NOTE_HOLD, 0, 900 * MS));
    c.push_back(gen_note(2500 * MS, MUSE_NOTE_TAP, 0));
    c.push_back(gen_note(2600 * MS, MUSE_NOTE_TAP, 0));
    c.push_back(gen_note(2700 * MS, MUSE_NOTE_TAP, 2));
    CHECK(check_perfect(core_notes(c), "notas largas encadenadas"));

    // Nota larga de cualquier carril mientras el base ya sostiene otra.
    c.clear();
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_HOLD, 0, 1000 * MS));
    c.push_back(gen_note(1200 * MS, MUSE_NOTE_HOLD, 2, 500 * MS));
    c.push_back(gen_note(1400 * MS, MUSE_NOTE_TAP, 2));
    c.push_back(gen_note(1400 * MS, MUSE_NOTE_AVOID, 0));
    c.push_back(gen_note(1800 * MS, MUSE_NOTE_AVOID, 0));
    c.push_back(gen_note(1900 * MS, MUSE_NOTE_AVOID, 1));
    CHECK(check_perfect(core_notes(c), "nota larga de cualquier carril"));

    // Ráfagas: con una nota larga a la vez, con notas dentro, solapadas y muy cortas.
    c.clear();
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_HOLD, 1, 1500 * MS));
    c.push_back(gen_note(1200 * MS, MUSE_NOTE_MASH, 2, 600 * MS));
    c.push_back(gen_note(1400 * MS, MUSE_NOTE_TAP, 0));
    c.push_back(gen_note(1480 * MS, MUSE_NOTE_TAP, 0));
    c.push_back(gen_note(3000 * MS, MUSE_NOTE_MASH, 2, 500 * MS));
    c.push_back(gen_note(3200 * MS, MUSE_NOTE_MASH, 2, 900 * MS));
    c.push_back(gen_note(3200 * MS, MUSE_NOTE_TAP, 0));
    c.push_back(gen_note(3200 * MS, MUSE_NOTE_TAP, 1));
    c.push_back(gen_note(5000 * MS, MUSE_NOTE_MASH, 2, 1));
    c.push_back(gen_note(5000 * MS, MUSE_NOTE_TAP, 0));
    c.push_back(gen_note(5000 * MS, MUSE_NOTE_TAP, 1));
    CHECK(check_perfect(core_notes(c), "rafagas"));

    // Ráfaga que empieza cuando los dos botones empiezan a sostener notas largas.
    c.clear();
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_MASH, 2, 400 * MS));
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_HOLD, 0, 800 * MS));
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_HOLD, 1, 800 * MS));
    c.push_back(gen_note(1300 * MS, MUSE_NOTE_MASH, 2, 300 * MS));
    c.push_back(gen_note(1900 * MS, MUSE_NOTE_AVOID, 2));
    CHECK(check_perfect(core_notes(c), "rafaga con los dos botones ocupados"));

    // Ráfaga muy corta que empieza justo cuando acaban las notas largas de los dos
    // botones, o la de uno solo mientras el otro sigue ocupado.
    c.clear();
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_HOLD, 0, 500 * MS));
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_HOLD, 1, 500 * MS));
    c.push_back(gen_note(1500 * MS, MUSE_NOTE_MASH, 2, 7 * MS));
    c.push_back(gen_note(3000 * MS, MUSE_NOTE_HOLD, 1, 600 * MS));
    c.push_back(gen_note(3400 * MS, MUSE_NOTE_HOLD, 0, 600 * MS));
    c.push_back(gen_note(3600 * MS, MUSE_NOTE_MASH, 0, 7 * MS));
    c.push_back(gen_note(3700 * MS, MUSE_NOTE_TAP, 1));
    CHECK(check_perfect(core_notes(c), "rafaga al acabar las notas largas"));

    // Tiempos negativos y nota en el tiempo 0.
    c.clear();
    c.push_back(gen_note(-1500 * MS, MUSE_NOTE_TAP, 0));
    c.push_back(gen_note(-1000 * MS, MUSE_NOTE_HOLD, 1, 1000 * MS));
    c.push_back(gen_note(0, MUSE_NOTE_TAP, 1));
    c.push_back(gen_note(1, MUSE_NOTE_TAP, 0));
    CHECK(check_perfect(core_notes(c), "tiempos negativos"));

    // Sin notas: no hace nada y termina.
    std::vector<MuseNote> empty;
    Outcome out = run(empty, 16667);
    CHECK_EQ(out.events, 0);
    CHECK(out.bot_done);
}

MUSE_TEST(autoplay_random_charts)
{
    int failed = 0;
    for (u32 seed = 1; seed <= 400 && failed < 5; ++seed) {
        std::vector<MuseNote> notes = random_chart(seed * 7919u, 120, seed % 4 == 0 ? 60 : 400);
        char label[32];
        sprintf(label, "al azar %u", seed);
        if (!check_perfect(notes, label, MUSE_BURST_EARLY_US)) {
            failed += 1;
        }
    }
    CHECK_EQ(failed, 0);
}

MUSE_TEST(autoplay_survives_imprecise_presses)
{
    // Las mismas pulsaciones con hasta 1 ms de error cada una siguen dando todo
    // perfecto: las reglas no dependen de acertar el microsegundo.
    int failed = 0;
    u32 worst = 0;
    for (u32 seed = 1; seed <= 300 && failed < 5; ++seed) {
        std::vector<MuseNote> notes = random_chart(seed * 104729u, 120, seed % 4 == 0 ? 80 : 400, true);
        for (u32 round = 1; round <= 3; ++round) {
            Outcome out = run(notes, 16667, 1000, seed * 31u + round);
            if ((u32)out.max_delta > worst) {
                worst = (u32)out.max_delta;
            }
            if (out.perfect != out.count || out.resolved != out.count) {
                printf("  chart %u ronda %u: %u notas, %u perfectas, %u bien, %u fallos\n", seed, round,
                       out.count, out.perfect, out.great, out.miss);
                size_t first_bad = notes.size();
                for (size_t i = 0; i < notes.size() && i < out.results.size(); ++i) {
                    if (out.results[i] != MUSE_RESULT_PERFECT && first_bad == notes.size()) {
                        first_bad = i;
                    }
                }
                for (size_t i = 0; i < notes.size() && first_bad < notes.size(); ++i) {
                    s64 gap = (s64)notes[i].time_us - notes[first_bad].time_us;
                    s64 reach = gap + notes[i].duration_us;
                    if (gap <= 300000 && (gap >= -300000 || reach >= -300000)) {
                        printf("    %s nota %u: dt=%d tipo=%d carril=%d dur=%u resultado=%d\n",
                               i == first_bad ? ">" : " ", (unsigned)i, (int)gap, notes[i].type,
                               notes[i].lane, notes[i].duration_us, out.results[i]);
                    }
                }
                failed += 1;
                break;
            }
        }
    }
    CHECK_EQ(failed, 0);
    CHECK(worst <= (u32)MUSE_BURST_EARLY_US + 1000u);
}

MUSE_TEST(autoplay_small_output_buffer)
{
    // Con sitio para dos eventos por llamada sale la misma secuencia.
    std::vector<MuseNote> notes = random_chart(424242u, 200, 200);
    MuseAutoplay wide;
    MuseAutoplay narrow;
    std::vector<MuseButtonEvent> a;
    std::vector<MuseButtonEvent> b;
    MuseButtonEvent buffer[64];
    u32 count;
    muse_autoplay_init(&wide, notes.data(), (u32)notes.size());
    muse_autoplay_init(&narrow, notes.data(), (u32)notes.size());
    while ((count = muse_autoplay_step(&wide, 0x7FFFFFFF, buffer, 64)) != 0) {
        a.insert(a.end(), buffer, buffer + count);
    }
    while ((count = muse_autoplay_step(&narrow, 0x7FFFFFFF, buffer, 2)) != 0) {
        b.insert(b.end(), buffer, buffer + count);
    }
    CHECK(a.size() == b.size() && a.size() > notes.size());
    bool same = a.size() == b.size();
    for (size_t i = 0; same && i < a.size(); ++i) {
        same = a[i].time_us == b[i].time_us && a[i].lane == b[i].lane && a[i].down == b[i].down;
    }
    CHECK(same);
    CHECK(muse_autoplay_done(&wide) && muse_autoplay_done(&narrow));
    // Con sitio para uno solo no puede escribir nada y no se queda en un bucle.
    MuseAutoplay tiny;
    muse_autoplay_init(&tiny, notes.data(), (u32)notes.size());
    CHECK_EQ(muse_autoplay_step(&tiny, 0x7FFFFFFF, buffer, 1), 0);
}

MUSE_TEST(autoplay_overlapping_bursts)
{
    const s32 MS = 1000;
    std::vector<GenNote> c;
    // Dos ráfagas de 50 ms a la vez: cada pulsación golpea una sola, hacen falta dos.
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_MASH, 2, 50 * MS));
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_MASH, 2, 50 * MS));
    CHECK(check_perfect(core_notes(c), "dos rafagas cortas a la vez"));

    // Tres a la vez y más cortas que la separación entre golpes.
    c.clear();
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_MASH, 2, 10 * MS));
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_MASH, 2, 10 * MS));
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_MASH, 2, 10 * MS));
    CHECK(check_perfect(core_notes(c), "tres rafagas cortas a la vez"));

    // Dos ráfagas solapadas con una nota de cualquier carril al empezar la segunda.
    c.clear();
    c.push_back(gen_note(1500 * MS, MUSE_NOTE_MASH, 2, 100 * MS));
    c.push_back(gen_note(1523 * MS, MUSE_NOTE_MASH, 2, 100 * MS));
    c.push_back(gen_note(1523 * MS + 1, MUSE_NOTE_TAP, 2));
    c.push_back(gen_note(1623 * MS + 1, MUSE_NOTE_TAP, 0));
    c.push_back(gen_note(1623 * MS + 1, MUSE_NOTE_TAP, 1));
    CHECK(check_perfect(core_notes(c), "dos rafagas solapadas", MUSE_BURST_EARLY_US));

    // Ráfaga de 10 ms dentro de una larga, con toques en los dos carriles justo después.
    c.clear();
    c.push_back(gen_note(3000 * MS, MUSE_NOTE_MASH, 2, 1000 * MS));
    c.push_back(gen_note(3410 * MS, MUSE_NOTE_MASH, 2, 10 * MS));
    c.push_back(gen_note(3430 * MS, MUSE_NOTE_TAP, 0));
    c.push_back(gen_note(3430 * MS, MUSE_NOTE_TAP, 1));
    CHECK(check_perfect(core_notes(c), "rafaga corta dentro de una larga", MUSE_BURST_EARLY_US));
}

MUSE_TEST(autoplay_burst_next_to_resolved_notes)
{
    const s32 MS = 1000;
    std::vector<GenNote> c;
    // La nota de cualquier carril que viene 1 µs después de la ráfaga ya la resolvió
    // la pulsación del primer toque: no trae otra pulsación que golpee la ráfaga.
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_TAP, 0));
    c.push_back(gen_note(1000 * MS + 1, MUSE_NOTE_MASH, 2, 50 * MS));
    c.push_back(gen_note(1000 * MS + 2, MUSE_NOTE_TAP, 2));
    CHECK(check_perfect(core_notes(c), "rafaga tras una nota compartida", MUSE_SAME_INSTANT_US));

    // El golpe forzado de la primera ráfaga adelanta el toque; la segunda ráfaga
    // no puede esperar a ese toque, que ya no se va a pulsar.
    c.clear();
    c.push_back(gen_note(1025 * MS, MUSE_NOTE_MASH, 2, 10 * MS));
    c.push_back(gen_note(1040 * MS, MUSE_NOTE_MASH, 2, 5 * MS));
    c.push_back(gen_note(1040 * MS + 1, MUSE_NOTE_TAP, 2));
    CHECK(check_perfect(core_notes(c), "dos rafagas cortas y un toque", MUSE_BURST_EARLY_US));
}

MUSE_TEST(autoplay_hold_merged_with_an_earlier_press)
{
    const s32 MS = 1000;
    std::vector<GenNote> c;
    // La cabeza del carril base comparte la pulsación del toque de 1 ms antes, así
    // que el botón sostiene desde esa pulsación y la ráfaga de en medio se resuelve
    // sola: golpearla más tarde adelantaría el último toque.
    c.push_back(gen_note(1100 * MS, MUSE_NOTE_HOLD, 1, 80 * MS));
    c.push_back(gen_note(1110 * MS, MUSE_NOTE_TAP, 0));
    c.push_back(gen_note(1111 * MS, MUSE_NOTE_MASH, 2, 100 * MS));
    c.push_back(gen_note(1111 * MS + 2, MUSE_NOTE_HOLD, 0, 79 * MS));
    c.push_back(gen_note(1241 * MS + 2, MUSE_NOTE_TAP, 0));
    CHECK(check_perfect(core_notes(c), "cabeza compartida y rafaga", MUSE_SAME_INSTANT_US));

    // Nota larga de cualquier carril que comparte la pulsación del botón alto antes
    // de que el base empiece a sostener: queda ligada al alto.
    c.clear();
    c.push_back(gen_note(1002001, MUSE_NOTE_HOLD, 1, 30 * MS));
    c.push_back(gen_note(1002002, MUSE_NOTE_HOLD, 0, 500 * MS));
    c.push_back(gen_note(1003002, MUSE_NOTE_HOLD, 2, 300 * MS));
    c.push_back(gen_note(1100 * MS, MUSE_NOTE_TAP, 2));
    c.push_back(gen_note(1400 * MS, MUSE_NOTE_TAP, 1));
    CHECK(check_perfect(core_notes(c), "nota larga de cualquier carril compartida",
                        MUSE_SAME_INSTANT_US));

    // Nota larga de menos de 2 ms y, pegada a ella, un toque y otra nota larga del
    // mismo botón: la primera pulsación vale para las tres.
    c.clear();
    c.push_back(gen_note(1000 * MS, MUSE_NOTE_HOLD, 0, 1 * MS));
    c.push_back(gen_note(1000 * MS + 1200, MUSE_NOTE_TAP, 0));
    c.push_back(gen_note(1000 * MS + 1500, MUSE_NOTE_HOLD, 0, 400 * MS));
    c.push_back(gen_note(1200 * MS, MUSE_NOTE_AVOID, 1));
    CHECK(check_perfect(core_notes(c), "nota larga muy corta", MUSE_SAME_INSTANT_US));
    Outcome out = run(core_notes(c), 16667);
    CHECK_EQ(out.events, 2);                  // una pulsación y una suelta
}

MUSE_TEST(autoplay_shared_press_respects_windows)
{
    // Dos toques a 1,5 ms con ventanas de 1 ms: la pulsación del primero no entra en
    // la ventana del segundo, así que el segundo pide la suya.
    std::vector<GenNote> c;
    for (int i = 0; i < 2; ++i) {
        GenNote note = gen_note(1000000 + i * 1500, MUSE_NOTE_TAP, 0);
        note.perfect_early = 10;
        note.perfect_late = 10;
        note.great_early = 10;
        note.great_late = 10;
        c.push_back(note);
    }
    CHECK(check_perfect(core_notes(c), "ventanas de 1 ms"));
}

MUSE_TEST(autoplay_note_end_does_not_wrap)
{
    // Nota larga cuyo final pasa de 2^31 µs: la suelta no sale con un tiempo negativo.
    std::vector<GenNote> c;
    c.push_back(gen_note(2000 * 1000000, MUSE_NOTE_HOLD, 0, 200u * 1000000u));
    std::vector<MuseNote> notes = core_notes(c);
    MuseAutoplay bot;
    MuseButtonEvent events[8];
    muse_autoplay_init(&bot, notes.data(), (u32)notes.size());
    u32 count = muse_autoplay_step(&bot, 0x7FFFFFFF, events, 8);
    CHECK_EQ(count, 2);
    CHECK_EQ(events[0].time_us, 2000 * 1000000);
    CHECK_EQ(events[0].down, 1);
    CHECK_EQ(events[1].time_us, 0x7FFFFFFF);
    CHECK_EQ(events[1].down, 0);
    CHECK(muse_autoplay_done(&bot));
}

namespace {

// Cinco ráfagas solapadas y, dentro, tres notas largas que ocupan los dos botones
// desde 35 ms después. Las dos ráfagas cortas duran `short_us`.
std::vector<MuseNote> bursts_before_holds(u32 short_us)
{
    std::vector<GenNote> c;
    GenNote pickup = gen_note(1343191, MUSE_NOTE_PICKUP, 1);
    pickup.perfect_early = 0;
    pickup.great_early = 0;
    pickup.perfect_late = 1600;
    pickup.great_late = 1600;
    c.push_back(gen_note(1340000, MUSE_NOTE_MASH, 2, 414000));
    c.push_back(gen_note(1340000, MUSE_NOTE_MASH, 2, 433000));
    c.push_back(gen_note(1341796, MUSE_NOTE_MASH, 2, 165000));
    c.push_back(gen_note(1343191, MUSE_NOTE_MASH, 2, short_us));
    c.push_back(pickup);
    c.push_back(gen_note(1343191, MUSE_NOTE_MASH, 2, short_us));
    c.push_back(gen_note(1345769, MUSE_NOTE_HOLD, 0, 12000));
    c.push_back(gen_note(1378769, MUSE_NOTE_HOLD, 2, 186000));
    c.push_back(gen_note(1378894, MUSE_NOTE_HOLD, 1, 57000));
    return core_notes(c);
}

// Tres ráfagas abiertas a la vez con un solo botón libre: la más corta es la
// tercera de la lista y acaba 81 ms después, así que al ritmo de 80 ms solo
// llegaría un golpe más antes de su final.
std::vector<MuseNote> bursts_faster_than_the_mash()
{
    std::vector<GenNote> c;
    c.push_back(gen_note(1000000, MUSE_NOTE_HOLD, 0, 500000));
    c.push_back(gen_note(1021425, MUSE_NOTE_MASH, 2, 21000));
    c.push_back(gen_note(1021425, MUSE_NOTE_MASH, 2, 302000));
    c.push_back(gen_note(1021425, MUSE_NOTE_MASH, 2, 81000));
    c.push_back(gen_note(1106427, MUSE_NOTE_HOLD, 2, 137000));
    return core_notes(c);
}

// Tres ráfagas empiezan justo antes de dos notas largas que van a ocupar los dos
// botones. La única pulsación que viene es la de esas cabezas, y con ella los
// botones pasan a sostener.
std::vector<MuseNote> bursts_before_two_heads()
{
    std::vector<GenNote> c;
    c.push_back(gen_note(1000000, MUSE_NOTE_MASH, 2, 198000));
    c.push_back(gen_note(1392607, MUSE_NOTE_MASH, 2, 109000));
    c.push_back(gen_note(1392608, MUSE_NOTE_MASH, 2, 609000));
    c.push_back(gen_note(1392609, MUSE_NOTE_MASH, 2, 34000));
    c.push_back(gen_note(1395025, MUSE_NOTE_HOLD, 2, 334000));
    c.push_back(gen_note(1395025, MUSE_NOTE_HOLD, 0, 108000));
    c.push_back(gen_note(1422255, MUSE_NOTE_HOLD, 2, 365000));
    return core_notes(c);
}

}   // namespace

MUSE_TEST(autoplay_forced_press_before_holds_take_the_buttons)
{
    // Tras el golpe forzado quedan ráfagas sin golpe y el siguiente, 80 ms después,
    // caería con los dos botones sosteniendo notas largas. Hay que darlo antes. Con
    // ráfagas cortas de menos de 80 ms ya salía bien; con 80 ms justos o más, no.
    CHECK(check_perfect(bursts_before_holds(79999), "rafagas de 79,999 ms antes de notas largas",
                        MUSE_BURST_EARLY_US));
    CHECK(check_perfect(bursts_before_holds(80000), "rafagas de 80 ms antes de notas largas",
                        MUSE_BURST_EARLY_US));
    CHECK(check_perfect(bursts_before_holds(80001), "rafagas de 80,001 ms antes de notas largas",
                        MUSE_BURST_EARLY_US));
    CHECK(check_perfect(bursts_before_holds(120000), "rafagas de 120 ms antes de notas largas",
                        MUSE_BURST_EARLY_US));
}

MUSE_TEST(autoplay_counts_the_presses_that_will_really_come)
{
    // Las pulsaciones que van a llegar se cuentan jugando por delante: una nota
    // que para entonces estará cubierta por una nota larga no pulsa, y un golpe
    // que tocaría cuando los dos botones sostienen no se puede dar.
    CHECK(check_perfect(bursts_faster_than_the_mash(), "rafaga que acaba antes del segundo golpe",
                        MUSE_BURST_EARLY_US));
    CHECK(check_perfect(bursts_before_two_heads(), "rafagas antes de dos cabezas de nota larga",
                        MUSE_BURST_EARLY_US));
}
