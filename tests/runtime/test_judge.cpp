// Reglas de juicio de docs/GAMEPLAY.md, caso por caso.
#include <vector>

#include "../../runtime/core/muse_judge.h"
#include "packgen.h"
#include "muse_test.h"

namespace {

struct Chart {
    std::vector<MuseNote> notes;
    std::vector<MuseNoteState> states;
    MuseJudge judge;

    Chart& add(const GenNote& note)
    {
        notes.push_back(gen_core_note(note));
        return *this;
    }
    void start()
    {
        states.resize(notes.size() + 1);
        muse_judge_init(&judge, notes.data(), states.data(), (u32)notes.size());
    }
    void press(s32 time_us, int lane)
    {
        muse_judge_advance(&judge, time_us);
        muse_judge_press(&judge, time_us, lane);
    }
    void release(s32 time_us, int lane)
    {
        muse_judge_advance(&judge, time_us);
        muse_judge_release(&judge, time_us, lane);
    }
    void tap(s32 time_us, int lane)
    {
        press(time_us, lane);
        release(time_us + 20000, lane);
    }
    void advance(s32 time_us) { muse_judge_advance(&judge, time_us); }
    int result(size_t index) const { return states[index].result; }
    int phase(size_t index) const { return states[index].phase; }
};

const int TAP = MUSE_NOTE_TAP;
const int HOLD = MUSE_NOTE_HOLD;
const int MASH = MUSE_NOTE_MASH;
const int AVOID = MUSE_NOTE_AVOID;
const int PICKUP = MUSE_NOTE_PICKUP;
const int PERFECT = MUSE_RESULT_PERFECT;
const int GREAT = MUSE_RESULT_GREAT;
const int MISS = MUSE_RESULT_MISS;
const int NONE = MUSE_RESULT_NONE;
const s32 SECOND = 1000000;

// Una nota en 1 s y una pulsación con el desvío dado.
int single_tap(s32 delta_us)
{
    Chart chart;
    chart.add(gen_note(SECOND, TAP, 0)).start();
    chart.tap(SECOND + delta_us, 0);
    chart.advance(3 * SECOND);
    return chart.result(0);
}

}   // namespace

MUSE_TEST(judge_window_edges)
{
    CHECK_EQ(single_tap(0), PERFECT);
    CHECK_EQ(single_tap(50000), PERFECT);
    CHECK_EQ(single_tap(50001), GREAT);
    CHECK_EQ(single_tap(130000), GREAT);
    CHECK_EQ(single_tap(130001), MISS);
    CHECK_EQ(single_tap(-50000), PERFECT);
    CHECK_EQ(single_tap(-50001), GREAT);
    CHECK_EQ(single_tap(-130000), GREAT);
    CHECK_EQ(single_tap(-130001), MISS);
}

MUSE_TEST(judge_asymmetric_and_default_windows)
{
    // Ventanas distintas a cada lado.
    GenNote note = gen_note(SECOND, TAP, 0);
    note.perfect_early = 800;
    note.perfect_late = 1000;
    note.great_early = 800;
    note.great_late = 1600;
    Chart chart;
    chart.add(note).start();
    chart.press(SECOND + 100000, 0);
    CHECK_EQ(chart.result(0), PERFECT);
    Chart early;
    early.add(note).start();
    early.press(SECOND - 80001, 0);
    CHECK_EQ(early.result(0), NONE);          // fuera de la ventana anticipada
    early.press(SECOND + 160000, 0);
    CHECK_EQ(early.result(0), GREAT);
    // Todo a cero: valen 50 y 130 ms.
    note.perfect_early = note.perfect_late = note.great_early = note.great_late = 0;
    MuseWindows w;
    MuseNote core = gen_core_note(note);
    muse_note_windows(&core, &w);
    CHECK_EQ(w.perfect_early, 50000);
    CHECK_EQ(w.great_late, 130000);
    // Anticipada a cero con tardía abierta: la tardía vale para los dos lados.
    note.perfect_late = 1600;
    note.great_late = 1600;
    core = gen_core_note(note);
    muse_note_windows(&core, &w);
    CHECK_EQ(w.perfect_early, 160000);
    CHECK_EQ(w.great_early, 160000);
    // "Bien" nunca es más estrecha que "perfecto".
    note.perfect_early = 900;
    note.great_early = 300;
    core = gen_core_note(note);
    muse_note_windows(&core, &w);
    CHECK_EQ(w.great_early, 90000);
}

MUSE_TEST(judge_miss_when_window_passes)
{
    Chart chart;
    chart.add(gen_note(SECOND, TAP, 0)).add(gen_note(2 * SECOND, TAP, 0)).start();
    chart.advance(SECOND + 130000);
    CHECK_EQ(chart.result(0), NONE);          // todavía se puede golpear
    chart.advance(SECOND + 130001);
    CHECK_EQ(chart.result(0), MISS);
    CHECK_EQ(chart.judge.miss, 1);
    CHECK(!muse_judge_finished(&chart.judge));
    chart.tap(2 * SECOND, 0);
    CHECK(muse_judge_finished(&chart.judge));
    CHECK_EQ(chart.judge.resolved, 2);
}

MUSE_TEST(judge_press_takes_nearest_note)
{
    // Dos notas a 100 ms en el mismo carril: una pulsación sobre la segunda la
    // juzga a ella, aunque la primera siga abierta.
    Chart chart;
    chart.add(gen_note(SECOND, TAP, 0)).add(gen_note(SECOND + 100000, TAP, 0)).start();
    chart.tap(SECOND + 100000, 0);
    CHECK_EQ(chart.result(1), PERFECT);
    CHECK_EQ(chart.result(0), NONE);
    chart.advance(2 * SECOND);
    CHECK_EQ(chart.result(0), MISS);
    // A igual distancia gana la más antigua.
    Chart tie;
    tie.add(gen_note(SECOND, TAP, 0)).add(gen_note(SECOND + 100000, TAP, 0)).start();
    tie.tap(SECOND + 50000, 0);
    CHECK_EQ(tie.result(0), PERFECT);
    CHECK_EQ(tie.result(1), NONE);
}

MUSE_TEST(judge_lanes)
{
    Chart chart;
    chart.add(gen_note(SECOND, TAP, 0)).add(gen_note(2 * SECOND, TAP, 1));
    chart.add(gen_note(3 * SECOND, TAP, 2)).add(gen_note(4 * SECOND, TAP, 2)).start();
    chart.tap(SECOND, 1);                     // botón equivocado
    CHECK_EQ(chart.result(0), NONE);
    chart.tap(SECOND + 30000, 0);
    CHECK_EQ(chart.result(0), PERFECT);
    chart.tap(2 * SECOND, 1);
    CHECK_EQ(chart.result(1), PERFECT);
    chart.tap(3 * SECOND, 0);                 // "cualquier carril": vale el base
    CHECK_EQ(chart.result(2), PERFECT);
    chart.tap(4 * SECOND, 1);                 // y vale el alto
    CHECK_EQ(chart.result(3), PERFECT);
    CHECK_EQ(chart.states[3].lane, 1);
}

MUSE_TEST(judge_pair_needs_both_buttons)
{
    Chart chart;
    chart.add(gen_note(SECOND, TAP, 0, 0, MUSE_FLAG_DOUBLE));
    chart.add(gen_note(SECOND, TAP, 1, 0, MUSE_FLAG_DOUBLE)).start();
    chart.press(SECOND, 0);
    CHECK_EQ(chart.result(0), PERFECT);
    CHECK_EQ(chart.result(1), NONE);
    chart.press(SECOND + 10000, 1);
    CHECK_EQ(chart.result(1), PERFECT);
    CHECK_EQ(chart.judge.combo, 2);
}

MUSE_TEST(judge_same_button_notes_share_one_press)
{
    // Dos notas del mismo instante que aceptan el mismo botón: solo hay un botón.
    Chart chart;
    chart.add(gen_note(SECOND, TAP, 0)).add(gen_note(SECOND, TAP, 2)).start();
    chart.press(SECOND + 60000, 0);
    CHECK_EQ(chart.result(0), GREAT);
    CHECK_EQ(chart.result(1), GREAT);
    CHECK_EQ(chart.judge.great, 2);
}

MUSE_TEST(judge_hold_completes_or_breaks)
{
    Chart chart;
    chart.add(gen_note(SECOND, HOLD, 0, SECOND)).start();
    chart.press(SECOND, 0);
    CHECK_EQ(chart.phase(0), MUSE_PHASE_ACTIVE);
    CHECK_EQ(chart.result(0), PERFECT);
    CHECK_EQ(chart.judge.score, 100);
    chart.advance(2 * SECOND - 1);
    CHECK_EQ(chart.phase(0), MUSE_PHASE_ACTIVE);
    chart.advance(2 * SECOND);
    CHECK_EQ(chart.phase(0), MUSE_PHASE_DONE);
    CHECK_EQ(chart.judge.perfect, 1);
    CHECK_EQ(chart.judge.score, 200);         // cabeza y cierre

    // Soltar con margen (130 ms antes del final) la completa.
    Chart graceful;
    graceful.add(gen_note(SECOND, HOLD, 1, SECOND)).start();
    graceful.press(SECOND + 70000, 1);
    graceful.release(2 * SECOND - 130000, 1);
    CHECK_EQ(graceful.phase(0), MUSE_PHASE_DONE);
    CHECK_EQ(graceful.result(0), GREAT);
    CHECK_EQ(graceful.judge.great, 1);
    CHECK_EQ(graceful.judge.combo, 1);

    // Soltar antes rompe la nota y el combo.
    Chart broken;
    broken.add(gen_note(SECOND, HOLD, 0, SECOND)).start();
    broken.press(SECOND, 0);
    broken.release(2 * SECOND - 130001, 0);
    CHECK_EQ(broken.result(0), MISS);
    CHECK_EQ(broken.judge.miss, 1);
    CHECK_EQ(broken.judge.perfect, 0);
    CHECK_EQ(broken.judge.combo, 0);

    // Sin pulsar la cabeza es un fallo normal.
    Chart skipped;
    skipped.add(gen_note(SECOND, HOLD, 0, SECOND)).start();
    skipped.advance(3 * SECOND);
    CHECK_EQ(skipped.result(0), MISS);
    CHECK_EQ(skipped.judge.resolved, 1);
}

MUSE_TEST(judge_hold_covers_notes_on_its_button)
{
    Chart chart;
    chart.add(gen_note(SECOND, HOLD, 0, SECOND));
    chart.add(gen_note(SECOND + 500000, TAP, 0));           // dentro: cubierta
    chart.add(gen_note(SECOND + 600000, TAP, 1));           // otro carril: no
    chart.add(gen_note(SECOND + 700000, TAP, 2));           // cualquiera, el alto está libre: no
    chart.add(gen_note(2 * SECOND, TAP, 0)).start();        // justo al final: no
    chart.press(SECOND, 0);
    chart.advance(SECOND + 500000);
    CHECK_EQ(chart.result(1), PERFECT);
    CHECK_EQ(chart.states[1].delta_us, 0);
    chart.advance(SECOND + 900000);
    CHECK_EQ(chart.result(2), MISS);
    CHECK_EQ(chart.result(3), MISS);
    chart.advance(2 * SECOND + 200000);
    CHECK_EQ(chart.phase(0), MUSE_PHASE_DONE);
    CHECK_EQ(chart.result(4), MISS);

    // Con los dos botones sosteniendo, una nota de cualquier carril queda cubierta.
    Chart both;
    both.add(gen_note(SECOND, HOLD, 0, SECOND)).add(gen_note(SECOND, HOLD, 1, SECOND));
    both.add(gen_note(SECOND + 500000, TAP, 2));
    both.add(gen_note(SECOND + 600000, MASH, 2, 200000)).start();
    both.press(SECOND, 0);
    both.press(SECOND, 1);
    both.advance(SECOND + 700000);
    CHECK_EQ(both.result(2), PERFECT);
    CHECK_EQ(both.result(3), PERFECT);
    both.advance(3 * SECOND);
    CHECK_EQ(both.judge.perfect, 4);
    CHECK_EQ(both.judge.miss, 0);
}

MUSE_TEST(judge_graceful_release_settles_covered_notes)
{
    // Se suelta 100 ms antes del final: la nota que quedaba dentro no pide otra pulsación.
    Chart chart;
    chart.add(gen_note(SECOND, HOLD, 0, SECOND));
    chart.add(gen_note(2 * SECOND - 50000, TAP, 0)).start();
    chart.press(SECOND, 0);
    chart.release(2 * SECOND - 100000, 0);
    CHECK_EQ(chart.phase(0), MUSE_PHASE_DONE);
    CHECK_EQ(chart.result(1), PERFECT);
    chart.advance(3 * SECOND);
    CHECK_EQ(chart.judge.miss, 0);
    // Si se suelta demasiado pronto, esa nota queda sin cubrir.
    Chart early;
    early.add(gen_note(SECOND, HOLD, 0, SECOND));
    early.add(gen_note(2 * SECOND - 50000, TAP, 0)).start();
    early.press(SECOND, 0);
    early.release(SECOND + 500000, 0);
    early.advance(3 * SECOND);
    CHECK_EQ(early.result(0), MISS);
    CHECK_EQ(early.result(1), MISS);
}

MUSE_TEST(judge_obstacle_on_base_lane_is_jumped)
{
    Chart chart;
    chart.add(gen_note(SECOND, AVOID, 0)).add(gen_note(2 * SECOND, AVOID, 0)).start();
    CHECK_EQ(muse_note_press_mask(&chart.notes[0]), 2u);
    chart.tap(SECOND, 0);                     // el botón base no salta
    CHECK_EQ(chart.result(0), NONE);
    chart.tap(SECOND + 20000, 1);
    CHECK_EQ(chart.result(0), PERFECT);
    chart.advance(3 * SECOND);
    CHECK_EQ(chart.result(1), MISS);          // sin saltar: choque
    CHECK_EQ(chart.judge.combo, 0);

    // El salto y una nota del carril alto en el mismo instante: una sola pulsación.
    Chart shared;
    shared.add(gen_note(SECOND, AVOID, 0)).add(gen_note(SECOND, TAP, 1)).start();
    shared.tap(SECOND, 1);
    CHECK_EQ(shared.result(0), PERFECT);
    CHECK_EQ(shared.result(1), PERFECT);

    // Sostener el botón alto también salta.
    Chart held;
    held.add(gen_note(SECOND, HOLD, 1, SECOND)).add(gen_note(SECOND + 500000, AVOID, 0)).start();
    held.press(SECOND, 1);
    held.advance(3 * SECOND);
    CHECK_EQ(held.result(1), PERFECT);
}

MUSE_TEST(judge_obstacle_on_high_lane_is_left_alone)
{
    Chart chart;
    chart.add(gen_note(SECOND, AVOID, 1)).start();
    CHECK_EQ(muse_note_press_mask(&chart.notes[0]), 0u);
    chart.advance(SECOND + 50000);
    CHECK_EQ(chart.result(0), NONE);
    chart.advance(SECOND + 50001);
    CHECK_EQ(chart.result(0), PERFECT);       // pasó sin choque
    CHECK_EQ(chart.judge.combo, 1);

    // Pulsar el botón alto en falso junto al obstáculo es un choque.
    Chart crash;
    crash.add(gen_note(SECOND, AVOID, 1)).start();
    crash.tap(SECOND - 30000, 1);
    CHECK_EQ(crash.result(0), MISS);
    // El botón base no choca, y fuera de la ventana tampoco.
    Chart safe;
    safe.add(gen_note(SECOND, AVOID, 1)).start();
    safe.tap(SECOND, 0);
    safe.tap(SECOND - 60000, 1);
    safe.advance(2 * SECOND);
    CHECK_EQ(safe.result(0), PERFECT);
    // Una pulsación que golpea una nota no es en falso.
    Chart busy;
    busy.add(gen_note(SECOND, AVOID, 1)).add(gen_note(SECOND + 20000, TAP, 1)).start();
    busy.tap(SECOND + 20000, 1);
    busy.advance(2 * SECOND);
    CHECK_EQ(busy.result(0), PERFECT);
    CHECK_EQ(busy.result(1), PERFECT);
    // Obstáculo en los dos carriles: cualquier botón en falso choca.
    Chart wide;
    wide.add(gen_note(SECOND, AVOID, 2)).start();
    wide.tap(SECOND, 0);
    CHECK_EQ(wide.result(0), MISS);
}

MUSE_TEST(judge_pickup_and_hidden_are_soft)
{
    Chart chart;
    for (int i = 0; i < 3; ++i) {
        chart.add(gen_note((i + 1) * SECOND, TAP, 0));
    }
    GenNote pickup = gen_note(4 * SECOND, PICKUP, 1);
    pickup.perfect_early = 0;
    pickup.great_early = 0;
    pickup.perfect_late = 1600;
    pickup.great_late = 1600;
    chart.add(pickup);
    chart.add(gen_note(5 * SECOND, PICKUP, 1));
    chart.add(gen_note(6 * SECOND, TAP, 0, 0, MUSE_FLAG_HIDDEN));
    chart.add(gen_note(7 * SECOND, TAP, 0)).start();
    for (int i = 0; i < 3; ++i) {
        chart.tap((i + 1) * SECOND, 0);
    }
    CHECK_EQ(chart.judge.combo, 3);
    CHECK_EQ(chart.judge.score, 300);
    chart.tap(4 * SECOND - 100000, 1);        // recogido: siempre perfecto, no suma combo
    CHECK_EQ(chart.result(3), PERFECT);
    CHECK_EQ(chart.judge.combo, 3);
    CHECK_EQ(chart.judge.score, 400);
    chart.advance(5 * SECOND + 500000);       // sin recoger: fallo que no rompe el combo
    CHECK_EQ(chart.result(4), MISS);
    CHECK_EQ(chart.judge.combo, 3);
    chart.advance(6 * SECOND + 500000);       // nota oculta fallada: tampoco
    CHECK_EQ(chart.result(5), MISS);
    CHECK_EQ(chart.judge.combo, 3);
    chart.tap(7 * SECOND, 0);
    CHECK_EQ(chart.judge.combo, 4);
    CHECK_EQ(chart.judge.max_combo, 4);
    CHECK_EQ(chart.judge.miss, 2);
}

MUSE_TEST(judge_burst)
{
    // Ráfaga de 400 ms: el primer golpe la juzga y los demás suman hasta el tope.
    Chart chart;
    chart.add(gen_note(SECOND, MASH, 0, 400000)).start();
    chart.press(SECOND + 20000, 1);           // cualquier botón
    CHECK_EQ(chart.phase(0), MUSE_PHASE_ACTIVE);
    CHECK_EQ(chart.result(0), PERFECT);
    CHECK_EQ(chart.judge.score, 100);
    for (int i = 1; i <= 20; ++i) {
        chart.press(SECOND + 20000 + i * 15000, i & 1);
    }
    // Tope: 1 + 400 ms / 50 ms = 9 golpes; ocho extra a 25 puntos.
    CHECK_EQ(chart.judge.score, 100 + 8 * 25);
    CHECK_EQ(chart.states[0].hits, 21);
    chart.advance(SECOND + 400000 + 130000);
    CHECK_EQ(chart.phase(0), MUSE_PHASE_ACTIVE);
    chart.advance(SECOND + 400000 + 130001);
    CHECK_EQ(chart.phase(0), MUSE_PHASE_DONE);
    CHECK_EQ(chart.judge.perfect, 1);
    CHECK_EQ(chart.judge.combo, 1);

    // Un golpe en cualquier momento de su duración es perfecto; después del final, según el desvío.
    Chart late;
    late.add(gen_note(SECOND, MASH, 0, 400000)).start();
    late.press(SECOND + 400000 + 90000, 0);
    CHECK_EQ(late.result(0), GREAT);
    CHECK_EQ(late.states[0].delta_us, 90000);
    Chart missed;
    missed.add(gen_note(SECOND, MASH, 0, 400000)).start();
    missed.advance(2 * SECOND);
    CHECK_EQ(missed.result(0), MISS);

    // Sin duración es una nota puntual que vale con los dos botones.
    Chart point;
    point.add(gen_note(SECOND, MASH, 1)).start();
    point.tap(SECOND, 0);
    CHECK_EQ(point.phase(0), MUSE_PHASE_DONE);
    CHECK_EQ(point.result(0), PERFECT);

    // Una pulsación dentro de la ráfaga la golpea y además recoge la nota de ese instante.
    Chart mixed;
    mixed.add(gen_note(SECOND, MASH, 0, 400000)).add(gen_note(SECOND, TAP, 0)).start();
    mixed.press(SECOND, 0);
    CHECK_EQ(mixed.result(1), PERFECT);
    CHECK_EQ(mixed.phase(0), MUSE_PHASE_ACTIVE);
    CHECK_EQ(mixed.result(0), PERFECT);
    CHECK_EQ(mixed.judge.combo, 2);
}

namespace {

// Ráfaga de 1 s a 2 s con un toque del carril base en 1,5 s. Una pulsación del botón
// base con el desvío dado: devuelve el resultado del toque (NONE si no lo recoge).
int tap_inside_burst(s32 delta_us)
{
    Chart chart;
    chart.add(gen_note(SECOND, MASH, 2, SECOND));
    chart.add(gen_note(SECOND + 500000, TAP, 0)).start();
    chart.press(SECOND + 500000 + delta_us, 0);
    if (chart.phase(0) != MUSE_PHASE_ACTIVE || chart.states[0].hits != 1) {
        return -1;   // toda pulsación dentro de la ráfaga tiene que golpearla
    }
    return chart.result(1);
}

}   // namespace

MUSE_TEST(judge_notes_inside_a_burst)
{
    // Dentro de una ráfaga una nota se recoge desde 20 ms antes hasta su margen tardío
    // de perfecto. Fuera de ese tramo la pulsación es solo un golpe de ráfaga.
    CHECK_EQ(tap_inside_burst(0), PERFECT);
    CHECK_EQ(tap_inside_burst(-MUSE_BURST_EARLY_US), PERFECT);
    CHECK_EQ(tap_inside_burst(-MUSE_BURST_EARLY_US - 1), NONE);
    CHECK_EQ(tap_inside_burst(-100000), NONE);
    CHECK_EQ(tap_inside_burst(50000), PERFECT);
    CHECK_EQ(tap_inside_burst(50001), NONE);
    CHECK_EQ(tap_inside_burst(-600), PERFECT);
    CHECK_EQ(tap_inside_burst(600), PERFECT);

    // Aporrear no adelanta la nota, y si nadie la pulsa a tiempo se falla.
    Chart mashed;
    mashed.add(gen_note(SECOND, MASH, 2, SECOND));
    mashed.add(gen_note(SECOND + 500000, TAP, 0)).start();
    for (int i = 0; i < 5; ++i) {
        mashed.tap(SECOND + i * 90000, i & 1);
    }
    CHECK_EQ(mashed.result(1), NONE);
    mashed.advance(SECOND + 500000 + 130001);
    CHECK_EQ(mashed.result(1), MISS);

    // Un obstáculo del carril base dentro de la ráfaga se salta con el botón alto.
    Chart jump;
    jump.add(gen_note(SECOND, MASH, 2, SECOND));
    jump.add(gen_note(SECOND + 500000, AVOID, 0)).start();
    jump.press(SECOND + 500000 + 600, 0);
    CHECK_EQ(jump.result(1), NONE);
    jump.press(SECOND + 500000 + 700, 1);
    CHECK_EQ(jump.result(1), PERFECT);
    CHECK_EQ(jump.states[0].hits, 2);

    // En el margen de la ráfaga, fuera de su duración, se la lleva lo más cercano.
    Chart edge;
    edge.add(gen_note(SECOND, MASH, 2, 400000));
    edge.add(gen_note(SECOND + 450000, TAP, 0)).start();
    edge.press(SECOND + 440000, 0);          // a 40 ms de la ráfaga y a 10 ms del toque
    CHECK_EQ(edge.result(1), PERFECT);
    CHECK_EQ(edge.phase(0), MUSE_PHASE_PENDING);
    edge.press(SECOND + 410000, 1);          // el toque no acepta el botón alto
    CHECK_EQ(edge.result(0), PERFECT);
    CHECK_EQ(edge.states[0].delta_us, 10000);
    // Aunque la ráfaga quede más cerca, la nota que ya ha llegado o llega en 20 ms
    // se queda la pulsación.
    Chart close;
    close.add(gen_note(SECOND, MASH, 2, 400000));
    close.add(gen_note(SECOND + 430000, TAP, 0)).start();
    close.press(SECOND + 410000, 0);         // a 10 ms de la ráfaga y a 20 ms del toque
    CHECK_EQ(close.result(1), PERFECT);
    CHECK_EQ(close.phase(0), MUSE_PHASE_PENDING);
    // Fuera de esa ventana gana lo más cercano.
    Chart far;
    far.add(gen_note(SECOND, MASH, 2, 400000));
    far.add(gen_note(SECOND + 520000, TAP, 0)).start();
    far.press(SECOND + 405000, 0);           // a 5 ms de la ráfaga y a 115 ms del toque
    CHECK_EQ(far.result(1), NONE);
    CHECK_EQ(far.result(0), PERFECT);
}

MUSE_TEST(judge_cover_lasts_until_the_hold_ends)
{
    // Las dos notas largas acaban en 2 s y se sueltan 50 ms antes. La ráfaga que
    // empieza 1 ms antes de ese final sigue cubierta: nadie tiene que golpearla.
    Chart chart;
    chart.add(gen_note(SECOND, HOLD, 0, SECOND));
    chart.add(gen_note(SECOND, HOLD, 1, SECOND));
    chart.add(gen_note(2 * SECOND - 1000, MASH, 2, 7000)).start();
    chart.press(SECOND, 0);
    chart.press(SECOND, 1);
    chart.release(2 * SECOND - 50000, 0);
    chart.release(2 * SECOND - 50000, 1);
    chart.advance(3 * SECOND);
    CHECK_EQ(chart.result(2), PERFECT);
    CHECK_EQ(chart.judge.miss, 0);

    // Si una se suelta demasiado pronto, ese botón queda libre y hay que golpearla.
    Chart broken;
    broken.add(gen_note(SECOND, HOLD, 0, SECOND));
    broken.add(gen_note(SECOND, HOLD, 1, SECOND));
    broken.add(gen_note(2 * SECOND - 1000, MASH, 2, 7000)).start();
    broken.press(SECOND, 0);
    broken.press(SECOND, 1);
    broken.release(SECOND + 500000, 1);
    broken.release(2 * SECOND - 50000, 0);
    broken.advance(3 * SECOND);
    CHECK_EQ(broken.result(1), MISS);
    CHECK_EQ(broken.result(2), MISS);

    // Una nota larga posterior en el mismo botón no cubre el hueco entre las dos.
    Chart gap;
    gap.add(gen_note(SECOND, HOLD, 0, 500000));
    gap.add(gen_note(2950000, TAP, 0));
    gap.add(gen_note(3 * SECOND, HOLD, 0, 500000)).start();
    gap.press(SECOND, 0);
    gap.release(SECOND + 510000, 0);
    gap.press(3 * SECOND, 0);
    CHECK_EQ(gap.phase(2), MUSE_PHASE_ACTIVE);
    CHECK_EQ(gap.result(1), NONE);
    gap.advance(3200000);
    CHECK_EQ(gap.result(1), MISS);

    // Con la cabeza pulsada tarde, la cobertura cuenta desde el instante de la nota.
    Chart late;
    late.add(gen_note(SECOND, HOLD, 0, 500000));
    late.add(gen_note(SECOND + 10000, TAP, 0)).start();
    late.press(SECOND + 3000, 0);
    late.press(SECOND + 3000, 1);
    late.advance(SECOND + 400000);
    CHECK_EQ(late.result(1), PERFECT);
}

MUSE_TEST(judge_close_notes_share_one_press)
{
    // Dos notas del mismo botón separadas 1 µs por redondeo: una pulsación vale para
    // las dos, llegue un poco antes o un poco después.
    const s32 offsets[3] = { -600, 0, 600 };
    for (int k = 0; k < 3; ++k) {
        Chart chart;
        chart.add(gen_note(SECOND, HOLD, 0, 500000));
        chart.add(gen_note(SECOND + 1, TAP, 0)).start();
        chart.press(SECOND + offsets[k], 0);
        chart.advance(SECOND + 100000);
        CHECK_EQ(chart.phase(0), MUSE_PHASE_ACTIVE);
        CHECK_EQ(chart.result(0), PERFECT);
        CHECK_EQ(chart.result(1), PERFECT);
    }
    // Hasta 2 ms se consideran el mismo instante; más allá, cada nota pide su pulsación.
    Chart chart;
    chart.add(gen_note(SECOND, TAP, 0));
    chart.add(gen_note(SECOND + MUSE_SAME_INSTANT_US, TAP, 0));
    chart.add(gen_note(SECOND + 2 * MUSE_SAME_INSTANT_US + 1, TAP, 0)).start();
    chart.press(SECOND, 0);
    CHECK_EQ(chart.result(0), PERFECT);
    CHECK_EQ(chart.result(1), PERFECT);
    CHECK_EQ(chart.states[1].delta_us, -MUSE_SAME_INSTANT_US);
    CHECK_EQ(chart.result(2), NONE);
    // El otro botón no cuenta.
    Chart other;
    other.add(gen_note(SECOND, TAP, 0));
    other.add(gen_note(SECOND + 1, TAP, 1)).start();
    other.press(SECOND, 0);
    CHECK_EQ(other.result(0), PERFECT);
    CHECK_EQ(other.result(1), NONE);
}

MUSE_TEST(judge_score_and_combo_tiers)
{
    Chart chart;
    for (int i = 0; i < 61; ++i) {
        chart.add(gen_note((i + 1) * 200000, TAP, 0));
    }
    chart.start();
    for (int i = 0; i < 61; ++i) {
        chart.tap((i + 1) * 200000, 0);
    }
    // 9 notas a x1, 20 a x1,5, 30 a x2 y 2 a x3.
    CHECK_EQ(chart.judge.score, 9 * 100 + 20 * 150 + 30 * 200 + 2 * 300);
    CHECK_EQ(chart.judge.max_combo, 61);
    CHECK_EQ(chart.judge.max_abs_delta_us, 0);

    // "Bien" vale la mitad y un fallo reinicia el combo.
    Chart mixed;
    mixed.add(gen_note(SECOND, TAP, 0)).add(gen_note(2 * SECOND, TAP, 0));
    mixed.add(gen_note(3 * SECOND, TAP, 0)).start();
    mixed.tap(SECOND + 100000, 0);
    CHECK_EQ(mixed.judge.score, 50);
    mixed.advance(2 * SECOND + 500000);
    CHECK_EQ(mixed.judge.combo, 0);
    mixed.tap(3 * SECOND - 20000, 0);
    CHECK_EQ(mixed.judge.score, 150);
    CHECK_EQ(mixed.judge.max_combo, 1);
    CHECK_EQ(mixed.judge.max_abs_delta_us, 100000);
    CHECK_EQ(mixed.states[2].delta_us, -20000);
    // El último juicio queda disponible para la pantalla.
    CHECK_EQ(mixed.judge.feedback_total, 3);
    CHECK_EQ(mixed.judge.feedback[2].result, PERFECT);
    CHECK_EQ(mixed.judge.feedback[1].result, MISS);
}

MUSE_TEST(judge_empty_chart)
{
    Chart chart;
    chart.start();
    chart.tap(SECOND, 0);
    chart.advance(2 * SECOND);
    CHECK(muse_judge_finished(&chart.judge));
    CHECK_EQ(chart.judge.score, 0);
}

MUSE_TEST(judge_hold_released_before_its_head_breaks)
{
    // La cabeza se pulsa 40 ms antes de tiempo y el botón se suelta 10 ms antes de
    // que la nota empiece: nadie la sostiene, así que se falla como cualquier suelta.
    Chart chart;
    chart.add(gen_note(SECOND, HOLD, 0, SECOND)).start();
    chart.press(SECOND - 40000, 0);
    CHECK_EQ(chart.phase(0), MUSE_PHASE_ACTIVE);
    CHECK_EQ(chart.result(0), PERFECT);
    chart.release(SECOND - 10000, 0);
    CHECK_EQ(chart.phase(0), MUSE_PHASE_DONE);
    CHECK_EQ(chart.result(0), MISS);
    chart.advance(3 * SECOND);
    CHECK_EQ(chart.judge.perfect, 0);
    CHECK_EQ(chart.judge.miss, 1);
    CHECK_EQ(chart.judge.combo, 0);
    CHECK_EQ(chart.judge.score, 100);         // la cabeza puntuó; el cierre no

    // Misma pulsación sobre una nota larga de 100 ms: la suelta cae dentro del
    // margen de 130 ms antes del final y la completa.
    Chart brief;
    brief.add(gen_note(SECOND, HOLD, 0, 100000)).start();
    brief.press(SECOND - 40000, 0);
    brief.release(SECOND - 10000, 0);
    CHECK_EQ(brief.phase(0), MUSE_PHASE_DONE);
    CHECK_EQ(brief.result(0), PERFECT);
    CHECK_EQ(brief.judge.score, 200);
}

MUSE_TEST(judge_chained_hold_needs_the_button_down)
{
    // Otra nota larga que empieza dentro de la cobertura la alarga mientras el
    // botón sigue pulsado: todo lo que queda dentro se resuelve solo.
    Chart held;
    held.add(gen_note(SECOND, HOLD, 0, SECOND));
    held.add(gen_note(1950000, HOLD, 0, 2050000));
    held.add(gen_note(3 * SECOND, TAP, 0));
    held.add(gen_note(3600000, TAP, 0)).start();
    held.press(SECOND, 0);
    held.advance(1950000);
    CHECK_EQ(held.phase(1), MUSE_PHASE_ACTIVE);
    CHECK_EQ(held.judge.cover_until[0], 4 * SECOND);
    held.advance(4500000);
    CHECK_EQ(held.judge.perfect, 4);
    CHECK_EQ(held.judge.miss, 0);
    CHECK_EQ(held.judge.score, 600);          // cuatro notas y dos cierres

    // Si el botón se soltó dentro del margen de la primera, la cobertura que queda
    // no pulsa la cabeza de la segunda: sin otra pulsación se falla ella y lo suyo.
    Chart released;
    released.add(gen_note(SECOND, HOLD, 0, SECOND));
    released.add(gen_note(1950000, HOLD, 0, 2050000));
    released.add(gen_note(3 * SECOND, TAP, 0));
    released.add(gen_note(3600000, TAP, 0)).start();
    released.press(SECOND, 0);
    released.release(1900000, 0);
    CHECK_EQ(released.result(0), PERFECT);
    CHECK_EQ(released.phase(0), MUSE_PHASE_DONE);
    released.advance(1960000);
    CHECK_EQ(released.phase(1), MUSE_PHASE_PENDING);
    released.advance(4500000);
    CHECK_EQ(released.judge.perfect, 1);
    CHECK_EQ(released.judge.miss, 3);
    CHECK_EQ(released.judge.score, 200);

    // Con su propia pulsación la segunda nota larga se juega con normalidad.
    Chart again;
    again.add(gen_note(SECOND, HOLD, 0, SECOND));
    again.add(gen_note(1950000, HOLD, 0, 2050000));
    again.add(gen_note(3 * SECOND, TAP, 0));
    again.add(gen_note(3600000, TAP, 0)).start();
    again.press(SECOND, 0);
    again.release(1900000, 0);
    again.press(1950000, 0);
    CHECK_EQ(again.phase(1), MUSE_PHASE_ACTIVE);
    again.advance(4500000);
    CHECK_EQ(again.judge.perfect, 4);
    CHECK_EQ(again.judge.miss, 0);

    // Nota larga de cualquier carril con los dos botones cubiertos y uno ya suelto:
    // queda ligada al que sigue pulsado.
    Chart either;
    either.add(gen_note(SECOND, HOLD, 0, SECOND));
    either.add(gen_note(SECOND, HOLD, 1, 2 * SECOND));
    either.add(gen_note(1950000, HOLD, 2, 550000)).start();
    either.press(SECOND, 0);
    either.press(SECOND, 1);
    either.release(1900000, 0);
    either.advance(1950000);
    CHECK_EQ(either.phase(2), MUSE_PHASE_ACTIVE);
    CHECK_EQ(either.states[2].lane, 1);
    either.advance(3 * SECOND);
    CHECK_EQ(either.judge.perfect, 3);
    CHECK_EQ(either.judge.miss, 0);
}

MUSE_TEST(judge_late_hold_head_keeps_its_press)
{
    // La cabeza se pulsa 25 ms tarde y hay un toque del mismo botón 40 ms después
    // de ella, que queda más cerca. El toque se lleva la pulsación y la cabeza
    // también: el botón sostiene la nota larga y cubre lo que venga dentro.
    Chart chart;
    chart.add(gen_note(SECOND, HOLD, 0, SECOND));
    chart.add(gen_note(1040000, TAP, 0));
    chart.add(gen_note(1500000, TAP, 0)).start();
    chart.press(1025000, 0);
    CHECK_EQ(chart.result(1), PERFECT);
    CHECK_EQ(chart.states[1].delta_us, -15000);
    CHECK_EQ(chart.phase(0), MUSE_PHASE_ACTIVE);
    CHECK_EQ(chart.result(0), PERFECT);
    CHECK_EQ(chart.states[0].delta_us, 25000);
    chart.advance(2500000);
    CHECK_EQ(chart.judge.perfect, 3);
    CHECK_EQ(chart.judge.miss, 0);
    CHECK_EQ(chart.judge.combo, 3);

    // Con un objeto 100 ms después de la cabeza y la pulsación 51 ms tarde.
    GenNote pickup = gen_note(1100000, PICKUP, 0);
    pickup.perfect_early = 0;
    pickup.great_early = 0;
    pickup.perfect_late = 1600;
    pickup.great_late = 1600;
    Chart object;
    object.add(gen_note(SECOND, HOLD, 0, SECOND)).add(pickup).start();
    object.press(1051000, 0);
    CHECK_EQ(object.result(1), PERFECT);
    CHECK_EQ(object.phase(0), MUSE_PHASE_ACTIVE);
    CHECK_EQ(object.result(0), GREAT);
    object.advance(2500000);
    CHECK_EQ(object.judge.great, 1);
    CHECK_EQ(object.judge.miss, 0);

    // Quien solo quería el toque y suelta enseguida conserva el toque; la nota
    // larga se rompe como cualquier otra que se suelta antes de tiempo.
    Chart tapper;
    tapper.add(gen_note(SECOND, HOLD, 0, SECOND));
    tapper.add(gen_note(1110000, TAP, 0)).start();
    tapper.press(1070000, 0);
    tapper.release(1100000, 0);
    CHECK_EQ(tapper.result(1), PERFECT);
    CHECK_EQ(tapper.result(0), MISS);

    // Una nota que empieza cuando la nota larga ya acabó no arrastra su cabeza.
    Chart after;
    after.add(gen_note(SECOND, HOLD, 0, 20000));
    after.add(gen_note(1100000, TAP, 0)).start();
    after.press(1090000, 0);
    CHECK_EQ(after.result(1), PERFECT);
    CHECK_EQ(after.phase(0), MUSE_PHASE_PENDING);
    after.advance(2 * SECOND);
    CHECK_EQ(after.result(0), MISS);

    // Tampoco si la pulsación llega fuera de la ventana de la cabeza.
    GenNote narrow = gen_note(SECOND, HOLD, 0, SECOND);
    narrow.great_late = 500;
    Chart outside;
    outside.add(narrow).add(gen_note(1100000, TAP, 0)).start();
    outside.press(1060000, 0);
    CHECK_EQ(outside.result(1), PERFECT);
    CHECK_EQ(outside.result(0), MISS);

    // Dentro de una ráfaga la cabeza solo se recoge hasta su margen tardío de perfecto.
    Chart burst;
    burst.add(gen_note(900000, MASH, 2, 1100000));
    burst.add(gen_note(SECOND, HOLD, 0, 500000));
    burst.add(gen_note(1040000, TAP, 0));
    burst.add(gen_note(1200000, HOLD, 1, 500000));
    burst.add(gen_note(1280000, TAP, 1)).start();
    burst.press(1025000, 0);                  // 25 ms tarde: dentro del margen
    CHECK_EQ(burst.result(2), PERFECT);
    CHECK_EQ(burst.phase(1), MUSE_PHASE_ACTIVE);
    burst.press(1270000, 1);                  // 70 ms tarde: fuera del margen
    CHECK_EQ(burst.result(4), PERFECT);
    CHECK_EQ(burst.phase(3), MUSE_PHASE_PENDING);
}

MUSE_TEST(judge_any_lane_hold_moves_to_the_other_button)
{
    // Los dos botones sostienen notas largas cuando empieza una de cualquier
    // carril. Al acabar la del botón base se suelta ese botón; el alto sigue
    // pulsado y la nota de cualquier carril pasa a él.
    Chart chart;
    chart.add(gen_note(SECOND, HOLD, 0, 500000));
    chart.add(gen_note(SECOND, HOLD, 1, 2 * SECOND));
    chart.add(gen_note(1200000, HOLD, 2, 1300000)).start();
    chart.press(SECOND, 0);
    chart.press(SECOND, 1);
    chart.advance(1200000);
    CHECK_EQ(chart.states[2].lane, 0);
    chart.release(1500000, 0);
    CHECK_EQ(chart.phase(2), MUSE_PHASE_ACTIVE);
    CHECK_EQ(chart.states[2].lane, 1);
    chart.release(3 * SECOND, 1);
    CHECK_EQ(chart.judge.perfect, 3);
    CHECK_EQ(chart.judge.miss, 0);
    CHECK_EQ(chart.judge.combo, 3);

    // Si después se suelta también el otro antes de tiempo, se rompe.
    Chart broken;
    broken.add(gen_note(SECOND, HOLD, 0, 500000));
    broken.add(gen_note(SECOND, HOLD, 1, 2 * SECOND));
    broken.add(gen_note(1200000, HOLD, 2, 1300000)).start();
    broken.press(SECOND, 0);
    broken.press(SECOND, 1);
    broken.release(1500000, 0);
    broken.release(2 * SECOND, 1);
    CHECK_EQ(broken.result(1), MISS);
    CHECK_EQ(broken.result(2), MISS);

    // Una nota larga de un solo carril no cambia de botón.
    Chart fixed;
    fixed.add(gen_note(SECOND, HOLD, 0, SECOND)).start();
    fixed.press(SECOND, 0);
    fixed.press(SECOND + 100000, 1);
    fixed.release(SECOND + 200000, 0);
    CHECK_EQ(fixed.result(0), MISS);
}

MUSE_TEST(judge_hidden_hold_released_early_keeps_the_combo)
{
    Chart chart;
    for (int i = 0; i < 3; ++i) {
        chart.add(gen_note((i + 1) * SECOND, TAP, 0));
    }
    chart.add(gen_note(4 * SECOND, HOLD, 0, SECOND, MUSE_FLAG_HIDDEN)).start();
    for (int i = 0; i < 3; ++i) {
        chart.tap((i + 1) * SECOND, 0);
    }
    chart.press(4 * SECOND, 0);
    CHECK_EQ(chart.judge.combo, 4);
    chart.release(4 * SECOND + 500000, 0);
    CHECK_EQ(chart.result(3), MISS);
    CHECK_EQ(chart.judge.combo, 4);           // fallar una nota oculta no rompe el combo
}

namespace {

// Nueve obstáculos que pasan solos (combo 9), un toque en 1 s que nadie pulsa (se
// falla en 1,130001 s) y otro obstáculo en 1,078 s (pasa en 1,128001 s). El juicio
// avanza una vez por fotograma de 60 Hz, con el primer fotograma desplazado `phase_us`.
void run_frame_phase(s32 phase_us, u32* combo, u32* max_combo, u32* score)
{
    Chart chart;
    for (int i = 0; i < 9; ++i) {
        chart.add(gen_note((i + 1) * 100000, AVOID, 1));
    }
    chart.add(gen_note(SECOND, TAP, 0));
    chart.add(gen_note(1078000, AVOID, 1)).start();
    for (s32 time = phase_us; time < 2 * SECOND; time += 16667) {
        chart.advance(time);
    }
    *combo = chart.judge.combo;
    *max_combo = chart.judge.max_combo;
    *score = chart.judge.score;
}

}   // namespace

MUSE_TEST(judge_result_does_not_depend_on_frame_phase)
{
    // El obstáculo pasa 2 ms antes de que venza el toque: primero sube el combo a 10
    // y luego el fallo lo pone a cero, caiga donde caiga el fotograma.
    for (s32 phase = 0; phase < 16667; phase += 1000) {
        u32 combo = 0;
        u32 max_combo = 0;
        u32 score = 0;
        run_frame_phase(phase, &combo, &max_combo, &score);
        CHECK_EQ(combo, 0);
        CHECK_EQ(max_combo, 10);
        CHECK_EQ(score, 9 * 100 + 150);
    }
}

MUSE_TEST(judge_note_end_does_not_wrap)
{
    // Nota larga cuyo final pasa de 2^31 µs: el final se queda en el máximo en
    // lugar de dar la vuelta, así que no se completa un microsegundo después.
    Chart chart;
    chart.add(gen_note(2000 * SECOND, HOLD, 0, 200u * 1000000u)).start();
    chart.press(2000 * SECOND, 0);
    CHECK_EQ(chart.judge.cover_until[0], 0x7FFFFFFF);
    chart.advance(2000 * SECOND + 1);
    CHECK_EQ(chart.phase(0), MUSE_PHASE_ACTIVE);
    CHECK_EQ(chart.judge.score, 100);
    chart.advance(0x7FFFFFFF);
    CHECK_EQ(chart.phase(0), MUSE_PHASE_DONE);
    CHECK_EQ(chart.judge.score, 200);
}

MUSE_TEST(judge_leftover_cover_does_not_press_heads)
{
    // La primera nota larga se suelta dentro del margen y deja cobertura hasta su
    // final. La cabeza de la segunda cae en esa cobertura con el botón arriba. La
    // pulsación que llega 60 ms después es del toque: no convierte la cobertura que
    // quedaba en una pulsación de la cabeza, que se falla igual que sin la primera.
    Chart chart;
    chart.add(gen_note(SECOND, HOLD, 0, SECOND));
    chart.add(gen_note(1990000, HOLD, 0, 20000));
    chart.add(gen_note(2060000, TAP, 0)).start();
    chart.press(SECOND, 0);
    chart.release(1900000, 0);
    chart.press(2050000, 0);
    chart.release(2070000, 0);
    CHECK_EQ(chart.result(2), PERFECT);
    CHECK_EQ(chart.phase(1), MUSE_PHASE_PENDING);
    chart.advance(3 * SECOND);
    CHECK_EQ(chart.result(0), PERFECT);
    CHECK_EQ(chart.result(1), MISS);
    CHECK_EQ(chart.judge.perfect, 2);
    CHECK_EQ(chart.judge.miss, 1);
    CHECK_EQ(chart.judge.combo, 0);
    CHECK_EQ(chart.judge.score, 300);         // primera nota larga con su cierre y el toque

    Chart alone;
    alone.add(gen_note(1990000, HOLD, 0, 20000));
    alone.add(gen_note(2060000, TAP, 0)).start();
    alone.press(2050000, 0);
    alone.release(2070000, 0);
    alone.advance(3 * SECOND);
    CHECK_EQ(alone.result(0), MISS);
    CHECK_EQ(alone.result(1), PERFECT);

    // Lo mismo con una ráfaga: el golpe llega 110 ms después de la cabeza y es de la
    // ráfaga. La cabeza y el toque que la nota larga habría cubierto se fallan.
    Chart burst;
    burst.add(gen_note(SECOND, HOLD, 0, SECOND));
    burst.add(gen_note(1900000, MASH, 2, 400000));
    burst.add(gen_note(1950000, HOLD, 0, 2050000));
    burst.add(gen_note(3 * SECOND, TAP, 0)).start();
    burst.press(SECOND, 0);
    burst.release(1900000, 0);
    burst.press(2060000, 0);
    CHECK_EQ(burst.result(1), PERFECT);
    CHECK_EQ(burst.phase(2), MUSE_PHASE_PENDING);
    burst.release(4 * SECOND, 0);
    burst.advance(5 * SECOND);
    CHECK_EQ(burst.result(0), PERFECT);
    CHECK_EQ(burst.result(2), MISS);
    CHECK_EQ(burst.result(3), MISS);

    // Si la pulsación nueva golpea la cabeza de otra nota larga, el botón vuelve a
    // sostener desde ahí: la cabeza que empieza después se da por pulsada, pero no
    // la que cayó en el hueco en que el botón estuvo arriba.
    Chart again;
    again.add(gen_note(SECOND, HOLD, 0, SECOND));
    again.add(gen_note(1910000, HOLD, 0, 5000));
    again.add(gen_note(1960000, HOLD, 0, 1040000));
    again.add(gen_note(1980000, HOLD, 0, 520000));
    again.add(gen_note(2800000, TAP, 0)).start();
    again.press(SECOND, 0);
    again.release(1900000, 0);
    again.press(1960000, 0);
    CHECK_EQ(again.phase(2), MUSE_PHASE_ACTIVE);
    again.advance(1980000);
    CHECK_EQ(again.phase(1), MUSE_PHASE_PENDING);
    CHECK_EQ(again.phase(3), MUSE_PHASE_ACTIVE);
    again.release(3 * SECOND, 0);
    again.advance(4 * SECOND);
    CHECK_EQ(again.result(1), MISS);
    CHECK_EQ(again.result(2), PERFECT);
    CHECK_EQ(again.result(3), PERFECT);
    CHECK_EQ(again.result(4), PERFECT);
    CHECK_EQ(again.judge.perfect, 4);
    CHECK_EQ(again.judge.miss, 1);
}

MUSE_TEST(judge_late_outer_hold_head_covers_from_its_instant)
{
    // La pulsación llega 35 ms tarde a la primera cabeza y se la lleva la segunda,
    // que queda a 5 ms. La misma pulsación golpea también la primera, así que el
    // botón sostiene desde el instante de esa: el toque de en medio queda cubierto.
    Chart chart;
    chart.add(gen_note(SECOND, HOLD, 0, SECOND));
    chart.add(gen_note(1010000, TAP, 0));
    chart.add(gen_note(1040000, HOLD, 0, 2 * SECOND)).start();
    chart.press(1035000, 0);
    CHECK_EQ(chart.phase(0), MUSE_PHASE_ACTIVE);
    CHECK_EQ(chart.phase(2), MUSE_PHASE_ACTIVE);
    CHECK_EQ(chart.states[0].delta_us, 35000);
    CHECK_EQ(chart.states[2].delta_us, -5000);
    CHECK_EQ(chart.judge.cover_from[0], SECOND);
    CHECK_EQ(chart.judge.cover_until[0], 3040000);
    chart.release(3040000, 0);
    chart.advance(4 * SECOND);
    CHECK_EQ(chart.result(1), PERFECT);
    CHECK_EQ(chart.judge.perfect, 3);
    CHECK_EQ(chart.judge.miss, 0);
    CHECK_EQ(chart.judge.combo, 3);

    // Con un toque en lugar de la segunda nota larga ya salía igual.
    Chart tap;
    tap.add(gen_note(SECOND, HOLD, 0, SECOND));
    tap.add(gen_note(1010000, TAP, 0));
    tap.add(gen_note(1040000, TAP, 0)).start();
    tap.press(1035000, 0);
    tap.release(2 * SECOND, 0);
    tap.advance(3 * SECOND);
    CHECK_EQ(tap.judge.perfect, 3);
    CHECK_EQ(tap.judge.miss, 0);

    // Una pulsación puntual no retrocede la cobertura más allá de la cabeza que
    // golpea: el toque anterior a las dos cabezas sigue pidiendo su pulsación.
    Chart before;
    before.add(gen_note(990000, TAP, 0));
    before.add(gen_note(SECOND, HOLD, 0, SECOND));
    before.add(gen_note(1040000, HOLD, 0, 2 * SECOND)).start();
    before.press(1035000, 0);
    CHECK_EQ(before.judge.cover_from[0], SECOND);
    before.release(3040000, 0);
    before.advance(4 * SECOND);
    CHECK_EQ(before.result(0), MISS);
    CHECK_EQ(before.result(1), PERFECT);
    CHECK_EQ(before.result(2), PERFECT);
}
