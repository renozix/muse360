// Partida completa sobre el backend de pruebas: estados, reloj, audio, entrada y dibujo.
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

#include "../../runtime/core/muse_bytes.h"
#include "../../runtime/core/muse_game.h"
#include "../../runtime/plat/null/plat_null.h"
#include "packgen.h"
#include "muse_test.h"

#ifdef _MSC_VER
#include <crtdbg.h>
#include <stdlib.h>
#endif

namespace {

#ifdef _MSC_VER
// En una compilación de depuración, un fallo que detecta la biblioteca de C (índice
// fuera de rango, pila dañada, variable sin iniciar) abre un cuadro de diálogo y la
// prueba se queda esperando. Aquí se manda a la salida de error para que la prueba
// termine sola y diga el motivo.
struct DebugReports {
    DebugReports()
    {
        _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
        _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
        _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
        _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
        _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    }
};
DebugReports debug_reports;
#endif

enum Mode { AUTOPLAY, ROBOT, SCRIPT };

struct Run {
    u32 count;
    u32 perfect;
    u32 great;
    u32 miss;
    u32 resolved;
    u32 score;
    s32 max_delta;
    int state;
    u32 frames;
    u32 slow_frames;
    u32 loops;
    u32 dropped;
    u32 max_rects;
    u64 frames_filled;
    u64 frames_played;                  // contador del dispositivo al llegar a resultados
    u32 audio_stops;                    // veces que la partida pidió parar el audio
    u32 lead_ms;
    std::vector<s32> deltas;
    std::vector<u8> results;
};

struct Setup {
    Mode mode;
    u32 frame_us;
    u32 block;
    s32 user_audio_us;
    s32 user_video_us;
    s32 script_shift_us;                // desvío que se añade a cada pulsación del guion
    Setup() : mode(AUTOPLAY), frame_us(16667), block(256), user_audio_us(0), user_video_us(0),
              script_shift_us(0) {}
};

std::vector<u8> build_pack(const std::vector<GenNote>& notes, s32 audio_offset_us = 0,
                           u32 seconds = 0, bool with_cover = false)
{
    GenPack pack;
    s64 end = 1000000;
    for (size_t i = 0; i < notes.size(); ++i) {
        s64 last = (s64)notes[i].time_us + notes[i].duration_us + 500000;
        if (last > end) {
            end = last;
        }
    }
    pack.notes = notes;
    pack.audio_offset_us = audio_offset_us;
    gen_fill_pcm(pack, seconds != 0 ? seconds * 48000u : (u32)(end * 48 / 1000));
    if (with_cover) {
        gen_fill_cover(pack, 16, true);
    }
    return gen_build(pack);
}

// Una vuelta del bucle de runtime/app/main.cpp hasta antes de dibujar. Devuelve 1
// si la partida pidió parar el audio. Deja en `frames_played` el contador leído.
u32 app_step(MuseGame& game, u64* frames_played)
{
    PlatInputEvent events[64];
    u32 count = plat_input_poll(events, 64);
    // El contador antes que el reloj de pared, como pide muse_clock.h.
    u64 played = plat_audio_frames_played();
    u64 wall_us = plat_time_us();
    u32 stopped = 0;
    muse_game_frame(&game, events, count, wall_us, played);
    if (game.start_audio) {
        game.start_audio = 0;
        plat_audio_start();
    }
    if (game.stop_audio) {
        game.stop_audio = 0;
        plat_audio_close();
        stopped = 1;
    }
    *frames_played = played;
    return stopped;
}

// El mismo bucle que runtime/app/main.cpp.
Run play(const std::vector<u8>& bytes, const Setup& setup)
{
    static PlatRect rects[8192];
    MemorySource memory(bytes);
    MusePack pack;
    MuseSettings settings;
    MuseAudioSource audio;
    MuseGame game;
    MuseDrawList list;
    Run run;
    std::vector<PlatScriptEvent> script;
    memset(&run, 0, offsetof(Run, deltas));
    plat_null_reset();
    plat_null_set_frame_us(setup.frame_us);
    plat_null_set_audio_block(setup.block);
    if (muse_pack_load(&pack, &memory.source, MUSE_PACK_LOAD_AUDIO) != MUSE_PACK_OK) {
        CHECK(!"el pack de prueba no carga");
        return run;
    }
    std::vector<MuseNoteState> states(pack.note_count + 1);
    settings.audio_offset_us = setup.user_audio_us;
    settings.video_offset_us = setup.user_video_us;
    settings.autoplay = setup.mode == AUTOPLAY;
    settings.mute = 0;
    settings.auto_start = 1;
    run.lead_ms = muse_game_lead_ms(&pack);
    muse_audio_source_init(&audio, &pack, (u32)((u64)run.lead_ms * 48000u / 1000u), 0);
    CHECK(plat_gfx_open("prueba"));
    CHECK(plat_audio_open(48000, muse_audio_fill, &audio));
    muse_game_init(&game, &pack, &settings, states.data(), 0, run.lead_ms);
    muse_draw_init(&list, rects, 8192);
    if (setup.mode != AUTOPLAY) {
        MuseAutoplay bot;
        MuseButtonEvent events[32];
        u32 count;
        muse_autoplay_init(&bot, pack.notes, pack.note_count);
        while ((count = muse_autoplay_step(&bot, 0x7FFFFFFF, events, 32)) != 0) {
            for (u32 k = 0; k < count; ++k) {
                PlatScriptEvent event;
                event.audio_us = (s64)events[k].time_us + game.lead_us + pack.meta.audio_offset_us
                                 + (setup.mode == ROBOT ? setup.user_audio_us : 0)
                                 + setup.script_shift_us;
                event.button = events[k].lane == 0 ? (u8)PLAT_BUTTON_LANE0 : (u8)PLAT_BUTTON_LANE1;
                event.down = events[k].down;
                script.push_back(event);
            }
        }
        CHECK(plat_input_script(script.data(), (u32)script.size()));
    }
    for (run.loops = 0; run.loops < 2000000; ++run.loops) {
        run.audio_stops += app_step(game, &run.frames_played);
        if (game.state == MUSE_STATE_QUIT) {
            break;
        }
        muse_game_draw(&game, &list);
        run.dropped += list.dropped;
        if (list.count > run.max_rects) {
            run.max_rects = list.count;
        }
        plat_gfx_present(list.rects, list.count, 0x0B1020FFu);
        if (game.state == MUSE_STATE_RESULTS) {
            break;
        }
    }
    run.count = game.judge.count;
    run.perfect = game.judge.perfect;
    run.great = game.judge.great;
    run.miss = game.judge.miss;
    run.resolved = game.judge.resolved;
    run.score = game.judge.score;
    run.max_delta = game.judge.max_abs_delta_us;
    run.state = game.state;
    run.frames = game.frames;
    run.slow_frames = game.slow_frames;
    run.frames_filled = audio.cursor;
    for (u32 i = 0; i < pack.note_count; ++i) {
        run.deltas.push_back(states[i].delta_us);
        run.results.push_back(states[i].result);
    }
    plat_audio_close();
    plat_gfx_close();
    muse_pack_free(&pack, &memory.source);
    return run;
}

void report(const char* label, const Run& run)
{
    printf("  %s: %u notas, %u perfectas, %u bien, %u fallos, desvio max %d us, estado %d\n", label,
           run.count, run.perfect, run.great, run.miss, run.max_delta, run.state);
}

bool all_perfect(const char* label, const Run& run)
{
    bool ok = run.state == MUSE_STATE_RESULTS && run.count != 0 && run.perfect == run.count
              && run.resolved == run.count && run.dropped == 0;
    if (!ok) {
        report(label, run);
    }
    return ok;
}

std::vector<GenNote> taps_only()
{
    std::vector<GenNote> notes;
    for (int i = 0; i < 24; ++i) {
        notes.push_back(gen_note(1000000 + i * 250000, MUSE_NOTE_TAP, i % 3 == 0 ? 1 : 0));
    }
    return notes;
}

}   // namespace

MUSE_TEST(game_autoplay_is_perfect_at_any_frame_rate)
{
    const std::vector<u8> bytes = build_pack(gen_all_types_chart(), 0, 0, true);
    const u32 frame_times[6] = { 16667, 33333, 6944, 1000, 120000, 700000 };
    u32 score = 0;
    for (int i = 0; i < 6; ++i) {
        Setup setup;
        setup.frame_us = frame_times[i];
        Run run = play(bytes, setup);
        CHECK(all_perfect("autoplay", run));
        CHECK_EQ(run.max_delta, 0);
        if (i == 0) {
            score = run.score;
        }
        CHECK_EQ(run.score, score);         // la puntuación no depende de los fotogramas
    }
    CHECK(score > 0);
}

MUSE_TEST(game_robot_presses_arrive_through_the_platform)
{
    const std::vector<u8> bytes = build_pack(gen_all_types_chart());
    const u32 blocks[3] = { 256, 480, 1024 };
    const u32 frame_times[3] = { 16667, 33333, 6944 };
    for (int b = 0; b < 3; ++b) {
        for (int f = 0; f < 3; ++f) {
            Setup setup;
            setup.mode = ROBOT;
            setup.block = blocks[b];
            setup.frame_us = frame_times[f];
            Run run = play(bytes, setup);
            CHECK(all_perfect("robot", run));
            // El error del reloj nunca pasa de un bloque del dispositivo.
            s32 limit = (s32)(blocks[b] * 1000000ull / 48000) + 30;
            if (run.max_delta > limit) {
                report("robot", run);
            }
            CHECK(run.max_delta <= limit);
        }
    }
    // Con el dispositivo de 256 frames a 60 fps, pasado el arranque el error es mínimo.
    Setup setup;
    setup.mode = ROBOT;
    Run run = play(bytes, setup);
    for (size_t i = 0; i < run.deltas.size(); ++i) {
        CHECK(run.deltas[i] <= 0 && run.deltas[i] >= -700);
    }
}

MUSE_TEST(game_user_audio_offset_shifts_judgment)
{
    const std::vector<u8> bytes = build_pack(taps_only());
    // Pulsaciones 70 ms tarde: todas "bien".
    Setup late;
    late.mode = SCRIPT;
    late.script_shift_us = 70000;
    Run run = play(bytes, late);
    CHECK_EQ(run.great, run.count);
    CHECK_EQ(run.perfect, 0);
    for (size_t i = 0; i < run.deltas.size(); ++i) {
        CHECK(run.deltas[i] > 69000 && run.deltas[i] <= 70000);
    }
    // El mismo retraso con un desfase de audio de 70 ms: todas perfectas.
    late.user_audio_us = 70000;
    run = play(bytes, late);
    CHECK(all_perfect("desfase de audio", run));
    CHECK(run.max_delta < 1000);
    // Pulsaciones 40 ms antes, compensadas con desfase negativo.
    Setup early;
    early.mode = SCRIPT;
    early.script_shift_us = -40000;
    run = play(bytes, early);
    CHECK_EQ(run.perfect, run.count);
    for (size_t i = 0; i < run.deltas.size(); ++i) {
        CHECK(run.deltas[i] < -40000 && run.deltas[i] > -41000);
    }
    early.user_audio_us = -40000;
    run = play(bytes, early);
    CHECK(run.max_delta < 1000);
    // El desfase de imagen no cambia el juicio.
    Setup video;
    video.mode = ROBOT;
    video.user_video_us = 120000;
    run = play(bytes, video);
    CHECK(all_perfect("desfase de imagen", run));
}

MUSE_TEST(game_pack_audio_offset_and_early_notes)
{
    // El pack dice que el audio va 250 ms después del chart, o antes.
    const s32 offsets[3] = { 250000, -250000, -3000000 };
    for (int i = 0; i < 3; ++i) {
        const std::vector<u8> bytes = build_pack(taps_only(), offsets[i], 12);
        Setup setup;
        Run run = play(bytes, setup);
        CHECK(all_perfect("desfase del pack, autoplay", run));
        setup.mode = ROBOT;
        run = play(bytes, setup);
        CHECK(all_perfect("desfase del pack, robot", run));
        // El silencio inicial deja siempre al menos 2 s antes de la primera nota.
        CHECK((s64)run.lead_ms * 1000 + offsets[i] + 1000000 >= 2000000);
    }
    // Notas anteriores al inicio del audio.
    std::vector<GenNote> notes;
    notes.push_back(gen_note(-1500000, MUSE_NOTE_TAP, 0));
    notes.push_back(gen_note(-200000, MUSE_NOTE_HOLD, 1, 700000));
    notes.push_back(gen_note(0, MUSE_NOTE_TAP, 0));
    notes.push_back(gen_note(900000, MUSE_NOTE_TAP, 1));
    const std::vector<u8> bytes = build_pack(notes);
    Setup setup;
    Run run = play(bytes, setup);
    CHECK(all_perfect("notas tempranas, autoplay", run));
    CHECK_EQ(run.lead_ms, 3500);
    setup.mode = ROBOT;
    run = play(bytes, setup);
    CHECK(all_perfect("notas tempranas, robot", run));
}

MUSE_TEST(game_without_input_misses_everything)
{
    const std::vector<u8> bytes = build_pack(taps_only());
    Setup setup;
    setup.mode = SCRIPT;
    // Guion desplazado dos segundos: ninguna pulsación cae en su ventana.
    setup.script_shift_us = 2000000;
    std::vector<GenNote> lonely;
    lonely.push_back(gen_note(1000000, MUSE_NOTE_TAP, 0));
    Run run = play(build_pack(lonely, 0, 6), setup);
    CHECK_EQ(run.miss, 1);
    CHECK_EQ(run.perfect, 0);
    CHECK_EQ(run.state, MUSE_STATE_RESULTS);
    (void)bytes;
}

MUSE_TEST(game_audio_source_plays_lead_in_then_pcm)
{
    GenPack source;
    gen_fill_pcm(source, 1000);
    const std::vector<u8> bytes = gen_build(source);
    MemorySource memory(bytes);
    MusePack pack;
    CHECK_EQ(muse_pack_load(&pack, &memory.source, MUSE_PACK_LOAD_AUDIO), MUSE_PACK_OK);
    MuseAudioSource audio;
    muse_audio_source_init(&audio, &pack, 300, 0);
    std::vector<s16> out(2 * 1600);
    // En trozos de tamaño irregular, como los pide un dispositivo.
    u32 done = 0;
    const u32 chunks[4] = { 256, 1, 479, 864 };
    for (int i = 0; i < 4; ++i) {
        muse_audio_fill(&audio, out.data() + 2 * done, chunks[i]);
        done += chunks[i];
    }
    CHECK_EQ(done, 1600);
    CHECK_EQ(audio.cursor, 1600);
    bool ok = true;
    for (u32 i = 0; i < 1600; ++i) {
        s16 left = 0;
        s16 right = 0;
        if (i >= 300 && i < 1300) {
            u32 frame = i - 300;
            left = (s16)(u16)((frame * 7u) & 0xFFFFu);
            right = (s16)(u16)((0x8000u + frame * 13u) & 0xFFFFu);
        }
        ok = ok && out[2 * i] == left && out[2 * i + 1] == right;
    }
    CHECK(ok);
    // En silencio no sale nada, pero el cursor avanza igual.
    muse_audio_source_init(&audio, &pack, 0, 1);
    muse_audio_fill(&audio, out.data(), 500);
    bool silent = true;
    for (u32 i = 0; i < 1000; ++i) {
        silent = silent && out[i] == 0;
    }
    CHECK(silent);
    CHECK_EQ(audio.cursor, 500);
    muse_pack_free(&pack, &memory.source);
}

MUSE_TEST(game_plays_all_the_audio)
{
    const std::vector<u8> bytes = build_pack(taps_only());
    Setup setup;
    Run run = play(bytes, setup);
    size_t offset = 0;
    size_t size = 0;
    gen_find(bytes, "PCM0", &offset, &size);
    // Se pidió todo el silencio inicial y todo el PCM antes de pasar a resultados.
    CHECK(run.frames_filled >= (u64)run.lead_ms * 48 + size / 4);
    CHECK(run.frames > 300);
    CHECK_EQ(run.slow_frames, 0);
    CHECK_EQ(run.audio_stops, 1);                  // al llegar a resultados se para el audio
    setup.frame_us = 40000;
    run = play(bytes, setup);
    CHECK(run.slow_frames > 0 && run.slow_frames == run.frames);
}

MUSE_TEST(game_ends_when_the_audio_ends_whatever_the_offsets)
{
    // El audio acaba en el tiempo de canción `duración - desfase del pack - desfase del
    // usuario`. La partida no puede acabar antes (cortaría el final) ni quedarse
    // esperando después.
    const s32 pack_offsets[5] = { -3000000, 0, 0, 250000, -250000 };
    const s32 user_offsets[5] = { 0, -500000, 500000, 0, -500000 };
    for (int i = 0; i < 5; ++i) {
        const std::vector<u8> bytes = build_pack(taps_only(), pack_offsets[i], 12);
        Setup setup;
        setup.user_audio_us = user_offsets[i];
        for (int mode = 0; mode < 2; ++mode) {
            setup.mode = mode == 0 ? AUTOPLAY : ROBOT;
            Run run = play(bytes, setup);
            const u64 total = (u64)run.lead_ms * 48 + 12u * 48000u;
            CHECK(all_perfect("final con desfases", run));
            if (run.frames_played + setup.block < total || run.frames_played > total + 2400) {
                printf("  desfase del pack %d us, del usuario %d us: reproducidos %llu de %llu frames\n",
                       pack_offsets[i], user_offsets[i], (unsigned long long)run.frames_played,
                       (unsigned long long)total);
            }
            // El contador va a saltos de un bloque; después del final caben dos fotogramas.
            CHECK(run.frames_played + setup.block >= total);
            CHECK(run.frames_played <= total + 2400);
        }
    }
    // Una nota que acaba después del audio alarga la partida hasta que se resuelve.
    std::vector<GenNote> notes = taps_only();
    notes.push_back(gen_note(9000000, MUSE_NOTE_HOLD, 0, 2500000));
    GenPack late;
    late.notes = notes;
    gen_fill_pcm(late, 8u * 48000u);
    Setup setup;
    Run run = play(gen_build(late), setup);
    CHECK(all_perfect("nota después del audio", run));
    CHECK(run.frames_played >= (u64)run.lead_ms * 48 + 11500u * 48u);
}

namespace {

PlatInputEvent input(int button, int down)
{
    PlatInputEvent event;
    event.time_us = plat_time_us();
    event.button = (u8)button;
    event.down = (u8)down;
    return event;
}

}   // namespace

MUSE_TEST(game_states_and_offset_keys)
{
    const std::vector<u8> bytes = build_pack(taps_only());
    MemorySource memory(bytes);
    MusePack pack;
    MuseSettings settings;
    MuseGame game;
    plat_null_reset();
    CHECK_EQ(muse_pack_load(&pack, &memory.source, MUSE_PACK_LOAD_AUDIO), MUSE_PACK_OK);
    std::vector<MuseNoteState> states(pack.note_count + 1);
    settings.audio_offset_us = 0;
    settings.video_offset_us = 0;
    settings.autoplay = 0;
    settings.mute = 1;
    settings.auto_start = 0;
    muse_game_init(&game, &pack, &settings, states.data(), 0, 2000);
    PlatInputEvent event;
    muse_game_frame(&game, 0, 0, 1000, 0);
    CHECK_EQ(game.state, MUSE_STATE_READY);          // espera a que se confirme
    CHECK_EQ(game.song_us, -2000000);
    event = input(PLAT_BUTTON_RIGHT, 1);
    muse_game_frame(&game, &event, 1, 2000, 0);
    muse_game_frame(&game, &event, 1, 3000, 0);
    event = input(PLAT_BUTTON_LEFT, 1);
    muse_game_frame(&game, &event, 1, 4000, 0);
    event = input(PLAT_BUTTON_DOWN, 1);
    muse_game_frame(&game, &event, 1, 5000, 0);
    CHECK_EQ(game.settings.audio_offset_us, 5000);
    CHECK_EQ(game.settings.video_offset_us, -5000);
    CHECK(game.settings_changed);
    event = input(PLAT_BUTTON_UP, 0);              // soltar no cuenta
    muse_game_frame(&game, &event, 1, 6000, 0);
    CHECK_EQ(game.settings.video_offset_us, -5000);
    for (int i = 0; i < 300; ++i) {                // el ajuste tiene tope
        event = input(PLAT_BUTTON_UP, 1);
        muse_game_frame(&game, &event, 1, 7000, 0);
    }
    CHECK_EQ(game.settings.video_offset_us, MUSE_OFFSET_LIMIT_US);
    event = input(PLAT_BUTTON_LANE0, 1);           // los carriles no hacen nada aquí
    muse_game_frame(&game, &event, 1, 8000, 0);
    CHECK_EQ(game.state, MUSE_STATE_READY);
    CHECK(!game.start_audio);
    event = input(PLAT_BUTTON_CONFIRM, 1);
    muse_game_frame(&game, &event, 1, 9000, 0);
    CHECK_EQ(game.state, MUSE_STATE_PLAYING);
    CHECK(game.start_audio);
    CHECK(!game.stop_audio);
    event = input(PLAT_BUTTON_BACK, 1);            // salir de la canción lleva a resultados
    muse_game_frame(&game, &event, 1, 10000, 0);
    CHECK_EQ(game.state, MUSE_STATE_RESULTS);
    CHECK(game.stop_audio);                        // y pide parar el audio
    event = input(PLAT_BUTTON_CONFIRM, 1);
    muse_game_frame(&game, &event, 1, 11000, 0);
    CHECK_EQ(game.state, MUSE_STATE_QUIT);

    // Cerrar la ventana sale desde cualquier estado; atrás en la pantalla inicial también.
    muse_game_init(&game, &pack, &settings, states.data(), 0, 2000);
    event = input(PLAT_BUTTON_QUIT, 1);
    muse_game_frame(&game, &event, 1, 1000, 0);
    CHECK_EQ(game.state, MUSE_STATE_QUIT);
    muse_game_init(&game, &pack, &settings, states.data(), 0, 2000);
    event = input(PLAT_BUTTON_BACK, 1);
    muse_game_frame(&game, &event, 1, 1000, 0);
    CHECK_EQ(game.state, MUSE_STATE_QUIT);
    muse_pack_free(&pack, &memory.source);
}

MUSE_TEST(game_leaving_a_song_stops_the_audio)
{
    // Con el bucle de la aplicación: tras abandonar la canción el dispositivo no
    // vuelve a pedir audio. Antes seguía sonando debajo de los resultados.
    const std::vector<u8> bytes = build_pack(taps_only(), 0, 12);
    MemorySource memory(bytes);
    MusePack pack;
    MuseSettings settings;
    MuseAudioSource audio;
    MuseGame game;
    u64 played = 0;
    u32 stops = 0;
    plat_null_reset();
    CHECK_EQ(muse_pack_load(&pack, &memory.source, MUSE_PACK_LOAD_AUDIO), MUSE_PACK_OK);
    std::vector<MuseNoteState> states(pack.note_count + 1);
    settings.audio_offset_us = 0;
    settings.video_offset_us = 0;
    settings.autoplay = 1;
    settings.mute = 0;
    settings.auto_start = 1;
    muse_audio_source_init(&audio, &pack, 2000u * 48u, 0);
    CHECK(plat_gfx_open("prueba"));
    CHECK(plat_audio_open(48000, muse_audio_fill, &audio));
    muse_game_init(&game, &pack, &settings, states.data(), 0, 2000);
    for (int frame = 0; frame < 180; ++frame) {    // tres segundos de canción
        stops += app_step(game, &played);
        plat_gfx_present(0, 0, 0x0B1020FFu);
    }
    CHECK_EQ(game.state, MUSE_STATE_PLAYING);
    CHECK_EQ(stops, 0);
    CHECK(played > 2u * 48000u);
    plat_null_push_input(plat_time_us(), PLAT_BUTTON_BACK, 1);
    stops += app_step(game, &played);
    CHECK_EQ(game.state, MUSE_STATE_RESULTS);
    CHECK_EQ(stops, 1);
    const u64 cursor = audio.cursor;
    for (int frame = 0; frame < 120; ++frame) {    // dos segundos en resultados
        plat_gfx_present(0, 0, 0x0B1020FFu);
        stops += app_step(game, &played);
    }
    CHECK_EQ(game.state, MUSE_STATE_RESULTS);
    CHECK_EQ(stops, 1);
    CHECK(audio.cursor == cursor);                 // nadie pidió más muestras
    CHECK_EQ(played, 0);
    plat_audio_close();                            // cerrar dos veces no hace daño
    plat_gfx_close();
    muse_pack_free(&pack, &memory.source);
}

MUSE_TEST(game_saves_only_the_offsets_the_player_moved)
{
    const std::vector<u8> bytes = build_pack(taps_only());
    MemorySource memory(bytes);
    MusePack pack;
    MuseSettings stored;
    MuseSettings initial;
    MuseSettings out;
    MuseGame game;
    PlatInputEvent event;
    plat_null_reset();
    CHECK_EQ(muse_pack_load(&pack, &memory.source, MUSE_PACK_LOAD_AUDIO), MUSE_PACK_OK);
    std::vector<MuseNoteState> states(pack.note_count + 1);
    // Guardado: audio 40 ms, imagen -10 ms. Esta ejecución empieza con audio 0
    // (--audio-offset-ms 0).
    stored.audio_offset_us = 40000;
    stored.video_offset_us = -10000;
    stored.autoplay = 0;
    stored.mute = 1;
    stored.auto_start = 0;
    initial = stored;
    initial.audio_offset_us = 0;
    muse_game_init(&game, &pack, &initial, states.data(), 0, 2000);
    muse_game_offsets_to_save(&game, &stored, &out);
    CHECK_EQ(out.audio_offset_us, 40000);
    CHECK_EQ(out.video_offset_us, -10000);
    event = input(PLAT_BUTTON_UP, 1);              // el jugador solo toca la imagen
    muse_game_frame(&game, &event, 1, 1000, 0);
    CHECK(game.settings_changed);
    muse_game_offsets_to_save(&game, &stored, &out);
    CHECK_EQ(out.audio_offset_us, 40000);          // la calibración guardada no se pierde
    CHECK_EQ(out.video_offset_us, -5000);
    event = input(PLAT_BUTTON_RIGHT, 1);           // ahora ajusta el audio: vale lo que ve
    muse_game_frame(&game, &event, 1, 2000, 0);
    muse_game_frame(&game, &event, 1, 3000, 0);
    muse_game_offsets_to_save(&game, &stored, &out);
    CHECK_EQ(out.audio_offset_us, 10000);
    CHECK_EQ(out.video_offset_us, -5000);
    event = input(PLAT_BUTTON_LEFT, 1);            // lo deja como empezó: sigue lo guardado
    muse_game_frame(&game, &event, 1, 4000, 0);
    muse_game_frame(&game, &event, 1, 5000, 0);
    muse_game_offsets_to_save(&game, &stored, &out);
    CHECK_EQ(out.audio_offset_us, 40000);
    muse_pack_free(&pack, &memory.source);
}

MUSE_TEST(null_backend_has_no_interactive_input)
{
    // La aplicación sin ventana lo consulta para exigir --batch en vez de esperar
    // para siempre una pulsación.
    CHECK_EQ(plat_input_interactive(), 0);
}

MUSE_TEST(null_capture_reports_a_file_it_cannot_write)
{
    plat_null_reset();
    CHECK_EQ(plat_null_capture_failures(), 0);
    CHECK(plat_gfx_capture("muse_carpeta_que_no_existe/captura.bmp"));
    plat_gfx_present(0, 0, 0x0B1020FFu);
    CHECK_EQ(plat_null_capture_failures(), 1);
    const char* path = "muse_test_capture_ok.bmp";
    CHECK(plat_gfx_capture(path));
    plat_gfx_present(0, 0, 0x0B1020FFu);
    CHECK_EQ(plat_null_capture_failures(), 1);     // la buena no cuenta
    FILE* file = fopen(path, "rb");
    CHECK(file != 0);
    if (file != 0) {
        fclose(file);
        remove(path);
    }
    plat_null_reset();
    CHECK_EQ(plat_null_capture_failures(), 0);
}

MUSE_TEST(game_draws_every_screen)
{
    static PlatRect rects[8192];
    const std::vector<u8> bytes = build_pack(gen_all_types_chart(), 0, 0, true);
    MemorySource memory(bytes);
    MusePack pack;
    MuseSettings settings;
    MuseGame game;
    MuseDrawList list;
    plat_null_reset();
    CHECK_EQ(muse_pack_load(&pack, &memory.source, MUSE_PACK_LOAD_AUDIO), MUSE_PACK_OK);
    std::vector<MuseNoteState> states(pack.note_count + 1);
    PlatTextureDesc desc;
    desc.width = pack.cover.width;
    desc.height = pack.cover.height;
    desc.format = PLAT_TEXTURE_DXT5;
    desc.flags = PLAT_TEXTURE_SWAP16;
    desc.data = pack.cover.data;
    desc.size = pack.cover.size;
    u32 texture = plat_gfx_texture_create(&desc);
    CHECK(texture != 0);
    settings.audio_offset_us = 0;
    settings.video_offset_us = 0;
    settings.autoplay = 1;
    settings.mute = 1;
    settings.auto_start = 0;
    muse_game_init(&game, &pack, &settings, states.data(), texture, 2000);
    muse_draw_init(&list, rects, 8192);

    muse_game_draw(&game, &list);                    // pantalla inicial, con portada
    CHECK(list.count > 100);
    CHECK_EQ(list.dropped, 0);
    u32 images = 0;
    for (u32 i = 0; i < list.count; ++i) {
        images += rects[i].texture == texture ? 1u : 0u;
    }
    CHECK_EQ(images, 1);
    // El primer rectángulo es el fondo a pantalla completa.
    CHECK(rects[0].x == 0.0f && rects[0].w == 1280.0f && rects[0].h == 720.0f);

    // Captura: un BMP de 1280x720 con el color de fondo en la esquina.
    const char* path = "muse_test_capture.bmp";
    CHECK(plat_gfx_capture(path));
    plat_gfx_present(list.rects, list.count, 0x0B1020FFu);
    FILE* file = fopen(path, "rb");
    CHECK(file != 0);
    if (file != 0) {
        u8 header[54];
        u8 pixel[3];
        CHECK_EQ(fread(header, 1, 54, file), 54);
        CHECK(header[0] == 'B' && header[1] == 'M');
        CHECK_EQ(header[18] | (header[19] << 8), 1280);
        CHECK_EQ(header[22] | (header[23] << 8), 720);
        CHECK_EQ(fread(pixel, 1, 3, file), 3);
        CHECK(pixel[0] == 0x20 && pixel[1] == 0x10 && pixel[2] == 0x0B);   // B, G, R
        fseek(file, 0, SEEK_END);
        CHECK_EQ(ftell(file), 54 + 1280 * 720 * 3);
        fclose(file);
        remove(path);
    }

    // Durante la canción: todos los rectángulos tienen tamaño positivo y hay notas en pantalla.
    PlatInputEvent event;
    event.time_us = 0;
    event.button = PLAT_BUTTON_CONFIRM;
    event.down = 1;
    muse_game_frame(&game, &event, 1, 1000000, 0);
    u32 most = 0;
    for (u32 frame = 1; frame < 900; ++frame) {
        u64 wall = 1000000 + (u64)frame * 16667;
        muse_game_frame(&game, 0, 0, wall, (u64)frame * 16667 * 48 / 1000 / 256 * 256);
        muse_game_draw(&game, &list);
        CHECK_EQ(list.dropped, 0);
        if (list.count > most) {
            most = list.count;
        }
        for (u32 i = 0; i < list.count; ++i) {
            if (!(rects[i].w > 0.0f && rects[i].h > 0.0f)) {
                CHECK(!"rectangulo vacio en la lista");
                break;
            }
        }
    }
    CHECK(most > 150);
    CHECK_EQ(game.state, MUSE_STATE_RESULTS);
    muse_game_draw(&game, &list);                    // resultados
    CHECK(list.count > 100);
    CHECK_EQ(list.dropped, 0);
    plat_gfx_texture_destroy(texture);
    muse_pack_free(&pack, &memory.source);
}

namespace {

const u32 TEXT_COLOR = 0xE8ECF8FFu;
const u32 DIM_COLOR = 0x8A93B5FFu;

// Carga un pack y deja la partida lista para dibujar sus pantallas.
struct Screens {
    MemorySource memory;
    MusePack pack;
    std::vector<MuseNoteState> states;
    MuseGame game;
    MuseDrawList list;
    bool loaded;
    Screens(const std::vector<u8>& bytes, PlatRect* rects, u32 cover_texture) : memory(bytes)
    {
        MuseSettings settings;
        plat_null_reset();
        loaded = muse_pack_load(&pack, &memory.source, MUSE_PACK_LOAD_AUDIO) == MUSE_PACK_OK;
        CHECK(loaded);
        if (!loaded) {
            return;
        }
        states.resize(pack.note_count + 1);
        settings.audio_offset_us = 0;
        settings.video_offset_us = 0;
        settings.autoplay = 1;
        settings.mute = 1;
        settings.auto_start = 0;
        muse_game_init(&game, &pack, &settings, states.data(), cover_texture, 2000);
        muse_draw_init(&list, rects, 8192);
    }
    ~Screens()
    {
        if (loaded) {
            muse_pack_free(&pack, &memory.source);
        }
    }
};

std::vector<u8> pack_with_texts(const std::string& title, const std::string& artist,
                                const std::string& level)
{
    GenPack source;
    source.notes = taps_only();
    source.strings[0] = title;
    source.strings[1] = artist;
    source.strings[3] = level;
    gen_fill_pcm(source, 8u * 48000u);
    return gen_build(source);
}

}   // namespace

MUSE_TEST(game_long_texts_stay_in_their_area)
{
    static PlatRect rects[8192];
    const std::string titles[3] = { "CANCION DE PRUEBA CON UN TITULO MUY LARGO", std::string(120, 'W'),
                                    "Prueba" };
    for (int t = 0; t < 3; ++t) {
        const std::string filler = t == 2 ? std::string("Nadie") : std::string(110, 'M');
        const std::vector<u8> bytes = pack_with_texts(titles[t], filler, t == 2 ? "5" : filler);
        Screens screens(bytes, rects, 0);
        if (!screens.loaded) {
            continue;
        }
        MuseGame& game = screens.game;
        MuseDrawList& list = screens.list;
        // Pantalla inicial y resultados: nada se sale del lienzo.
        for (int screen = 0; screen < 2; ++screen) {
            float right = 0.0f;
            game.state = screen == 0 ? MUSE_STATE_READY : MUSE_STATE_RESULTS;
            muse_game_draw(&game, &list);
            CHECK_EQ(list.dropped, 0);
            for (u32 i = 0; i < list.count; ++i) {
                if (rects[i].x + rects[i].w > right) {
                    right = rects[i].x + rects[i].w;
                }
            }
            if (right > 1280.0f) {
                printf("  titulo %d, pantalla %d: el dibujo llega a x=%d\n", t, screen, (int)right);
            }
            CHECK(right <= 1280.0f);
        }
        // Durante la canción, antes de que entre ninguna nota: el título, el artista y el
        // nivel se quedan a la izquierda de los carriles (el primero empieza en x=432).
        game.state = MUSE_STATE_PLAYING;
        muse_game_draw(&game, &list);
        float right = 0.0f;
        u32 texts = 0;
        for (u32 i = 1; i < list.count; ++i) {
            const PlatRect& r = rects[i];
            if ((r.rgba == TEXT_COLOR || r.rgba == DIM_COLOR) && r.y >= 20.0f && r.y < 110.0f
                && r.x < 880.0f) {
                texts += 1;
                if (r.x + r.w > right) {
                    right = r.x + r.w;
                }
            }
        }
        if (right > 430.0f) {
            printf("  titulo %d: el texto de la izquierda llega a x=%d\n", t, (int)right);
        }
        CHECK(texts > 20);
        CHECK(right <= 430.0f);
    }
}

MUSE_TEST(game_cover_keeps_its_proportions)
{
    static PlatRect rects[8192];
    // Ancho, alto y el rectángulo que le toca dentro del hueco de 320x320 en (120, 180).
    const int cases[4][6] = { { 16, 16, 120, 180, 320, 320 },
                              { 32, 16, 120, 260, 320, 160 },
                              { 16, 32, 200, 180, 160, 320 },
                              { 512, 4, 120, 339, 320, 3 } };
    for (int c = 0; c < 4; ++c) {
        GenPack source;
        source.notes = taps_only();
        gen_fill_pcm(source, 8u * 48000u);
        source.cover_width = (u16)cases[c][0];
        source.cover_height = (u16)cases[c][1];
        source.cover_format = 3;
        source.cover_flags = 0;
        source.cover_data.assign((size_t)(cases[c][0] / 4) * (size_t)(cases[c][1] / 4) * 16u, 0xFF);
        const std::vector<u8> bytes = gen_build(source);
        Screens screens(bytes, rects, 5);
        if (!screens.loaded) {
            continue;
        }
        muse_game_draw(&screens.game, &screens.list);
        u32 images = 0;
        for (u32 i = 0; i < screens.list.count; ++i) {
            const PlatRect& r = rects[i];
            if (r.texture != 5) {
                continue;
            }
            images += 1;
            if ((int)(r.x + 0.5f) != cases[c][2] || (int)(r.y + 0.5f) != cases[c][3]
                || (int)(r.w + 0.5f) != cases[c][4] || (int)(r.h + 0.5f) != cases[c][5]) {
                printf("  portada %dx%d: dibujada en (%d, %d) con %dx%d\n", cases[c][0], cases[c][1],
                       (int)r.x, (int)r.y, (int)r.w, (int)r.h);
            }
            CHECK_EQ((int)(r.x + 0.5f), cases[c][2]);
            CHECK_EQ((int)(r.y + 0.5f), cases[c][3]);
            CHECK_EQ((int)(r.w + 0.5f), cases[c][4]);
            CHECK_EQ((int)(r.h + 0.5f), cases[c][5]);
        }
        CHECK_EQ(images, 1);
    }
}

MUSE_TEST(game_dense_chart_fits_the_draw_list)
{
    // 3000 notas en 20 s, todas de las que más rectángulos piden.
    std::vector<GenNote> notes;
    for (int i = 0; i < 3000; ++i) {
        int kind = i % 3;
        GenNote note = gen_note(1000000 + i * 6667, kind == 0 ? MUSE_NOTE_MASH : (kind == 1 ? MUSE_NOTE_AVOID : MUSE_NOTE_HOLD),
                                kind == 0 ? 2 : i % 2, kind == 1 ? 0 : 900000, 15);
        note.speed = 1;
        notes.push_back(note);
    }
    Setup setup;
    Run run = play(build_pack(notes), setup);
    CHECK_EQ(run.state, MUSE_STATE_RESULTS);
    CHECK_EQ(run.dropped, 0);
    CHECK(run.max_rects > 1000 && run.max_rects <= 8192);
}
