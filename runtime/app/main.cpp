// Muse360: punto de entrada común a todos los backends.
//
// Carga un pack, abre la plataforma y repite el bucle de fotogramas. No hay
// ningún #ifdef: el backend se elige al enlazar.
#include "../core/muse_game.h"
#include "../core/muse_text.h"
#include "../plat/plat.h"

enum {
    MAX_RECTS = 8192,
    MAX_EVENTS = 64,
    EXIT_OK = 0,
    EXIT_ERROR = 1,
    EXIT_NOT_PERFECT = 2
};

static const u32 CLEAR_COLOR = 0x0B1020FFu;
static const char SETTINGS_FILE[] = "muse360.cfg";

struct Options {
    const char* pack_path;
    const char* shot_path;
    const char* shot_ready_path;
    const char* shot_results_path;
    s32 shot_at_ms;
    int autoplay;
    int robot;
    int mute;
    int display;
    int background;
    int batch;
    int expect_perfect;
    int list_misses;
    int frame_log;
    int has_audio_offset;
    int has_video_offset;
    s32 audio_offset_ms;
    s32 video_offset_ms;
};

static PlatRect g_rects[MAX_RECTS];

static void usage(void)
{
    plat_log("uso: muse360 <pack.mpk> [opciones]");
    plat_log("  --autoplay             el juego pulsa todas las notas en su instante exacto");
    plat_log("  --robot                como --autoplay, pero las pulsaciones entran por la capa de");
    plat_log("                         plataforma con su marca de tiempo (solo backend de pruebas)");
    plat_log("  --mute                 reproduce silencio");
    plat_log("  --batch                empieza sin esperar, sale al terminar y no guarda ajustes;");
    plat_log("                         obligatoria en el programa sin ventana, que no tiene entrada");
    plat_log("  --expect-perfect       sale con código 2 si no todas las notas son perfectas");
    plat_log("  --display N            pantalla en la que se abre (1 = principal)");
    plat_log("  --background           se abre sin quitar el foco a la ventana activa");
    plat_log("  --list-misses          lista las notas que no salieron perfectas y sus vecinas");
    plat_log("  --frame-log            anota cada fotograma lento: número, instante y duración");
    plat_log("  --audio-offset-ms N    desfase de audio para esta ejecución; no se guarda salvo");
    plat_log("                         que se ajuste durante la partida");
    plat_log("  --video-offset-ms N    desfase de imagen para esta ejecución; igual que el anterior");
    plat_log("  --shot ARCHIVO.bmp     guarda un fotograma de la partida (ver --shot-at-ms)");
    plat_log("  --shot-at-ms N         instante de canción del fotograma (por defecto 5000)");
    plat_log("  --shot-ready ARCHIVO   guarda la pantalla inicial");
    plat_log("  --shot-results ARCHIVO guarda la pantalla de resultados");
}

static int parse_options(int argc, char** argv, Options* options)
{
    int i;
    s32 number = 0;
    options->pack_path = 0;
    options->shot_path = 0;
    options->shot_ready_path = 0;
    options->shot_results_path = 0;
    options->shot_at_ms = 5000;
    options->autoplay = 0;
    options->robot = 0;
    options->mute = 0;
    options->display = 1;
    options->background = 0;
    options->batch = 0;
    options->expect_perfect = 0;
    options->list_misses = 0;
    options->frame_log = 0;
    options->has_audio_offset = 0;
    options->has_video_offset = 0;
    options->audio_offset_ms = 0;
    options->video_offset_ms = 0;
    for (i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        const char* value = i + 1 < argc ? argv[i + 1] : 0;
        if (muse_text_equal(arg, "--autoplay")) {
            options->autoplay = 1;
        } else if (muse_text_equal(arg, "--robot")) {
            options->robot = 1;
        } else if (muse_text_equal(arg, "--mute")) {
            options->mute = 1;
        } else if (muse_text_equal(arg, "--background")) {
            options->background = 1;
        } else if (muse_text_equal(arg, "--display") && value != 0
                   && muse_text_parse_int(value, &number) && number >= 1 && number <= 16) {
            options->display = (int)number;
            i += 1;
        } else if (muse_text_equal(arg, "--batch")) {
            options->batch = 1;
        } else if (muse_text_equal(arg, "--expect-perfect")) {
            options->expect_perfect = 1;
        } else if (muse_text_equal(arg, "--list-misses")) {
            options->list_misses = 1;
        } else if (muse_text_equal(arg, "--frame-log")) {
            options->frame_log = 1;
        } else if (muse_text_equal(arg, "--audio-offset-ms") && value != 0
                   && muse_text_parse_int(value, &options->audio_offset_ms)) {
            options->has_audio_offset = 1;
            ++i;
        } else if (muse_text_equal(arg, "--video-offset-ms") && value != 0
                   && muse_text_parse_int(value, &options->video_offset_ms)) {
            options->has_video_offset = 1;
            ++i;
        } else if (muse_text_equal(arg, "--shot-at-ms") && value != 0
                   && muse_text_parse_int(value, &options->shot_at_ms)) {
            ++i;
        } else if (muse_text_equal(arg, "--shot") && value != 0) {
            options->shot_path = value;
            ++i;
        } else if (muse_text_equal(arg, "--shot-ready") && value != 0) {
            options->shot_ready_path = value;
            ++i;
        } else if (muse_text_equal(arg, "--shot-results") && value != 0) {
            options->shot_results_path = value;
            ++i;
        } else if (arg[0] != '-' && options->pack_path == 0) {
            options->pack_path = arg;
        } else {
            return 0;
        }
    }
    return options->pack_path != 0 && !(options->autoplay && options->robot);
}

// ---- ajustes guardados ---------------------------------------------------------

static s32 clamp_ms(s32 value)
{
    const s32 limit = MUSE_OFFSET_LIMIT_US / 1000;
    return value > limit ? limit : (value < -limit ? -limit : value);
}

// Busca "clave=número" al principio de una línea del texto.
static int setting_value(const char* text, const char* key, s32* out)
{
    u32 key_length = muse_text_length(key);
    const char* line = text;
    while (*line != 0) {
        const char* end = line;
        u32 k = 0;
        while (*end != 0 && *end != '\n') {
            ++end;
        }
        while (k < key_length && line[k] == key[k]) {
            ++k;
        }
        if (k == key_length && line[k] == '=') {
            char number[16];
            u32 n = 0;
            const char* p = line + k + 1;
            while (p < end && *p != '\r' && n + 1 < sizeof(number)) {
                number[n++] = *p++;
            }
            number[n] = 0;
            return muse_text_parse_int(number, out);
        }
        line = *end != 0 ? end + 1 : end;
    }
    return 0;
}

static void load_settings(MuseSettings* settings)
{
    char text[256];
    PlatFile* file = plat_fs_open(SETTINGS_FILE);
    u64 size;
    s32 value;
    if (file == 0) {
        return;
    }
    size = plat_fs_size(file);
    if (size != 0 && size < sizeof(text) && plat_fs_read(file, 0, text, (u32)size)) {
        text[size] = 0;
        if (setting_value(text, "audio_offset_ms", &value)) {
            settings->audio_offset_us = clamp_ms(value) * 1000;
        }
        if (setting_value(text, "video_offset_ms", &value)) {
            settings->video_offset_us = clamp_ms(value) * 1000;
        }
    }
    plat_fs_close(file);
}

static void save_settings(const MuseSettings* settings)
{
    char text[96];
    muse_text_copy(text, (u32)sizeof(text), "audio_offset_ms=");
    muse_text_append_int(text, (u32)sizeof(text), settings->audio_offset_us / 1000);
    muse_text_append(text, (u32)sizeof(text), "\nvideo_offset_ms=");
    muse_text_append_int(text, (u32)sizeof(text), settings->video_offset_us / 1000);
    muse_text_append(text, (u32)sizeof(text), "\n");
    if (!plat_fs_write_all(SETTINGS_FILE, text, muse_text_length(text))) {
        plat_log("aviso: no se pudieron guardar los ajustes en muse360.cfg");
    }
}

// ---- pack ----------------------------------------------------------------------

static int read_pack(void* user, u64 offset, void* dst, u32 size)
{
    return plat_fs_read((PlatFile*)user, offset, dst, size);
}

static int load_pack(const char* path, MusePack* pack, MusePackSource* source)
{
    char line[160];
    PlatFile* file = plat_fs_open(path);
    int code;
    if (file == 0) {
        muse_text_copy(line, (u32)sizeof(line), "error: no se puede abrir ");
        muse_text_append(line, (u32)sizeof(line), path);
        plat_log(line);
        return 0;
    }
    source->read = read_pack;
    source->user = file;
    source->size = plat_fs_size(file);
    source->alloc = plat_mem_alloc;
    source->free = plat_mem_free;
    code = muse_pack_load(pack, source, MUSE_PACK_LOAD_AUDIO);
    plat_fs_close(file);
    source->user = 0;
    if (code != MUSE_PACK_OK) {
        muse_text_copy(line, (u32)sizeof(line), "error: pack no válido: ");
        muse_text_append(line, (u32)sizeof(line), muse_pack_error_text(code));
        plat_log(line);
        return 0;
    }
    return 1;
}

// ---- pulsaciones por la capa de plataforma ---------------------------------------

// Convierte las pulsaciones del autoplay en un guion que el backend entrega como
// si vinieran de un mando, en la posición de audio que corresponde a cada una.
static PlatScriptEvent* build_script(const MusePack* pack, const MuseSettings* settings, s64 lead_us,
                                     u32* out_count)
{
    PlatScriptEvent* script = 0;
    u32 total = 0;
    int pass;
    for (pass = 0; pass < 2; ++pass) {
        MuseAutoplay bot;
        MuseButtonEvent events[32];
        u32 written = 0;
        u32 count;
        muse_autoplay_init(&bot, pack->notes, pack->note_count);
        do {
            u32 k;
            count = muse_autoplay_step(&bot, 0x7FFFFFFF, events, 32);
            for (k = 0; k < count; ++k) {
                if (pass == 1) {
                    script[written].audio_us = (s64)events[k].time_us + lead_us
                                               + pack->meta.audio_offset_us
                                               + settings->audio_offset_us;
                    script[written].button = events[k].lane == 0 ? (u8)PLAT_BUTTON_LANE0
                                                                 : (u8)PLAT_BUTTON_LANE1;
                    script[written].down = events[k].down;
                }
                written += 1;
            }
        } while (count != 0);
        if (pass == 0) {
            total = written;
            script = (PlatScriptEvent*)plat_mem_alloc((total + 1u) * (u32)sizeof(PlatScriptEvent));
            if (script == 0) {
                return 0;
            }
        }
    }
    *out_count = total;
    return script;
}

// ---- resultado -------------------------------------------------------------------

static void field(char* line, u32 capacity, const char* name, s64 value)
{
    muse_text_append(line, capacity, " ");
    muse_text_append(line, capacity, name);
    muse_text_append(line, capacity, "=");
    muse_text_append_int(line, capacity, value);
}

static void report(const MuseGame* game, u32 dropped_rects)
{
    const MuseJudge* judge = &game->judge;
    char line[384];
    muse_text_copy(line, (u32)sizeof(line), "resultado:");
    field(line, (u32)sizeof(line), "notas", judge->count);
    field(line, (u32)sizeof(line), "perfectos", judge->perfect);
    field(line, (u32)sizeof(line), "bien", judge->great);
    field(line, (u32)sizeof(line), "fallos", judge->miss);
    field(line, (u32)sizeof(line), "sin_resolver", judge->count - judge->resolved);
    field(line, (u32)sizeof(line), "puntos", judge->score);
    field(line, (u32)sizeof(line), "combo_max", judge->max_combo);
    field(line, (u32)sizeof(line), "desvio_max_us", judge->max_abs_delta_us);
    field(line, (u32)sizeof(line), "omitidas", game->pack->unknown_notes);
    plat_log(line);
    muse_text_copy(line, (u32)sizeof(line), "fotogramas:");
    field(line, (u32)sizeof(line), "total", game->frames);
    field(line, (u32)sizeof(line), "lentos", game->slow_frames);
    field(line, (u32)sizeof(line), "max_us", game->max_frame_us);
    field(line, (u32)sizeof(line), "media_us",
          game->frames != 0 ? (s64)(game->frame_us_total / game->frames) : 0);
    field(line, (u32)sizeof(line), "rectangulos_descartados", dropped_rects);
    plat_log(line);
}

// Lista las notas que no salieron perfectas, con las que tienen a menos de 400 ms,
// para ver qué forma del chart las provoca. Como mucho 12 grupos.
static void list_misses(const MuseGame* game)
{
    const MusePack* pack = game->pack;
    u32 groups = 0;
    u32 i;
    for (i = 0; i < pack->note_count && groups < 12; ++i) {
        u32 k;
        if (game->judge.states[i].result == MUSE_RESULT_PERFECT) {
            continue;
        }
        groups += 1;
        for (k = 0; k < pack->note_count; ++k) {
            const MuseNote* note = &pack->notes[k];
            s64 gap = (s64)note->time_us - (s64)pack->notes[i].time_us;
            s64 reach = (s64)note->time_us + note->duration_us - (s64)pack->notes[i].time_us;
            char line[256];
            if (gap > 400000 || (gap < -400000 && reach < -400000)) {
                continue;
            }
            muse_text_copy(line, (u32)sizeof(line), k == i ? "  >" : "   ");
            field(line, (u32)sizeof(line), "nota", k);
            field(line, (u32)sizeof(line), "dt_us", gap);
            field(line, (u32)sizeof(line), "tipo", note->type);
            field(line, (u32)sizeof(line), "carril", note->lane);
            field(line, (u32)sizeof(line), "dur_us", note->duration_us);
            field(line, (u32)sizeof(line), "banderas", note->flags);
            field(line, (u32)sizeof(line), "resultado", game->judge.states[k].result);
            plat_log(line);
        }
        plat_log("   --");
    }
}

int main(int argc, char** argv)
{
    Options options;
    MusePack pack;
    MusePackSource source;
    MuseSettings settings;
    MuseSettings stored;
    MuseAudioSource audio;
    MuseGame game;
    MuseDrawList list;
    MuseNoteState* states;
    PlatScriptEvent* script = 0;
    PlatInputEvent events[MAX_EVENTS];
    u32 cover_texture = 0;
    u32 lead_ms;
    u32 dropped_rects = 0;
    int shot_done = 0;
    int results_shot_done = 0;
    int saved_at_results = 0;
    u32 logged_frames = 0;
    u64 last_wall_us = 0;
    int exit_code = EXIT_OK;

    if (!parse_options(argc, argv, &options)) {
        usage();
        return EXIT_ERROR;
    }
    if (!options.batch && !plat_input_interactive()) {
        // Sin --batch la partida espera a que alguien confirme, y aquí nadie puede.
        plat_log("error: este programa no tiene teclado ni mando; use --batch para que la partida "
                 "empiece y termine sola");
        return EXIT_ERROR;
    }
    if (!load_pack(options.pack_path, &pack, &source)) {
        return EXIT_ERROR;
    }
    if (pack.unknown_notes != 0) {
        plat_log("aviso: el pack trae notas de un tipo o de un carril que esta versión no conoce; se omiten");
    }
    settings.audio_offset_us = 0;
    settings.video_offset_us = 0;
    settings.autoplay = options.autoplay;
    settings.mute = options.mute;
    settings.auto_start = options.batch;
    if (!options.batch) {
        load_settings(&settings);
    }
    // Lo guardado se recuerda aparte: los desfases de la línea de órdenes valen para
    // esta ejecución y no deben acabar en el archivo.
    stored = settings;
    if (options.has_audio_offset) {
        settings.audio_offset_us = clamp_ms(options.audio_offset_ms) * 1000;
    }
    if (options.has_video_offset) {
        settings.video_offset_us = clamp_ms(options.video_offset_ms) * 1000;
    }
    states = (MuseNoteState*)plat_mem_alloc((pack.note_count + 1u) * (u32)sizeof(MuseNoteState));
    if (states == 0) {
        plat_log("error: no hay memoria para el estado de las notas");
        muse_pack_free(&pack, &source);
        return EXIT_ERROR;
    }
    lead_ms = muse_game_lead_ms(&pack);
    muse_audio_source_init(&audio, &pack, (u32)((u64)lead_ms * pack.meta.sample_rate / 1000u),
                         options.mute);
    plat_gfx_placement(options.display, !options.background);
    if (!plat_gfx_open("Muse360") || !plat_audio_open(pack.meta.sample_rate, muse_audio_fill, &audio)) {
        plat_log("error: no se pudo abrir la ventana o la salida de audio");
        plat_audio_close();
        plat_gfx_close();
        plat_mem_free(states);
        muse_pack_free(&pack, &source);
        return EXIT_ERROR;
    }
    if (pack.cover.format != 0) {
        PlatTextureDesc desc;
        desc.width = pack.cover.width;
        desc.height = pack.cover.height;
        desc.format = (u16)(pack.cover.format == MUSE_COVER_DXT5 ? PLAT_TEXTURE_DXT5 : PLAT_TEXTURE_DXT1);
        desc.flags = (u16)((pack.cover.flags & 1u) != 0 ? (u32)PLAT_TEXTURE_SWAP16 : 0u);
        desc.data = pack.cover.data;
        desc.size = pack.cover.size;
        cover_texture = plat_gfx_texture_create(&desc);
        if (cover_texture == 0) {
            plat_log("aviso: no se pudo crear la textura de la portada");
        }
    }
    muse_game_init(&game, &pack, &settings, states, cover_texture, lead_ms);
    muse_game_set_labels(&game, plat_input_label(PLAT_BUTTON_LANE0),
                       plat_input_label(PLAT_BUTTON_LANE1), plat_input_label(PLAT_BUTTON_CONFIRM),
                       plat_input_label(PLAT_BUTTON_BACK));
    muse_draw_init(&list, g_rects, MAX_RECTS);
    if (options.robot) {
        u32 script_count = 0;
        script = build_script(&pack, &settings, game.lead_us, &script_count);
        if (script == 0 || !plat_input_script(script, script_count)) {
            plat_log("error: este backend no admite --robot");
            exit_code = EXIT_ERROR;
        }
    }
    if (exit_code == EXIT_OK && options.shot_ready_path != 0) {
        muse_game_draw(&game, &list);
        plat_gfx_capture(options.shot_ready_path);
        plat_gfx_present(list.rects, list.count, CLEAR_COLOR);
    }
    while (exit_code == EXIT_OK) {
        u32 count = plat_input_poll(events, MAX_EVENTS);
        // Primero el contador y después el reloj de pared: si el hilo se retrasa entre
        // las dos llamadas, la lectura llega tarde y el reloj de canción la descarta.
        // Al revés llegaría adelantada y el reloj iría por delante del audio.
        u64 frames_played = plat_audio_frames_played();
        u64 wall_us = plat_time_us();
        u32 slow_before = game.slow_frames;
        muse_game_frame(&game, events, count, wall_us, frames_played);
        if (options.frame_log && game.slow_frames != slow_before && logged_frames < 40) {
            char line[160];
            muse_text_copy(line, (u32)sizeof(line), "fotograma lento:");
            field(line, (u32)sizeof(line), "n", game.frames);
            field(line, (u32)sizeof(line), "cancion_ms", (s64)game.song_us / 1000);
            field(line, (u32)sizeof(line), "us", (s64)(wall_us - last_wall_us));
            plat_log(line);
            logged_frames += 1;
        }
        last_wall_us = wall_us;
        if (game.start_audio) {
            game.start_audio = 0;
            plat_audio_start();
        }
        if (game.stop_audio) {
            // La canción acabó o se abandonó: la salida se cierra para que no siga
            // sonando debajo de los resultados.
            game.stop_audio = 0;
            plat_audio_close();
        }
        if (game.state == MUSE_STATE_QUIT) {
            break;
        }
        // En consola se puede salir sin pasar por el final de main (botón Guía,
        // apagado): lo ajustado en la partida se guarda al llegar a los resultados.
        if (game.state != MUSE_STATE_RESULTS) {
            saved_at_results = 0;
        } else if (!options.batch && game.settings_changed && !saved_at_results) {
            MuseSettings to_save;
            muse_game_offsets_to_save(&game, &stored, &to_save);
            save_settings(&to_save);
            saved_at_results = 1;
        }
        muse_game_draw(&game, &list);
        dropped_rects += list.dropped;
        if (options.shot_path != 0 && !shot_done && game.state == MUSE_STATE_PLAYING
            && (s64)game.song_us >= (s64)options.shot_at_ms * 1000) {
            shot_done = plat_gfx_capture(options.shot_path) ? 1 : -1;
        }
        if (game.state == MUSE_STATE_RESULTS && options.shot_results_path != 0 && !results_shot_done) {
            results_shot_done = plat_gfx_capture(options.shot_results_path) ? 1 : -1;
        }
        plat_gfx_present(list.rects, list.count, CLEAR_COLOR);
        if (game.state == MUSE_STATE_RESULTS && options.batch) {
            break;
        }
    }
    plat_audio_close();
    if (exit_code == EXIT_OK) {
        report(&game, dropped_rects);
        if (options.list_misses) {
            list_misses(&game);
        }
        if (shot_done < 0 || results_shot_done < 0) {
            plat_log("aviso: este backend no guarda fotogramas");
        }
        if (options.expect_perfect
            && (game.judge.perfect != game.judge.count || game.judge.count == 0)) {
            exit_code = EXIT_NOT_PERFECT;
        }
        if (options.batch && game.state == MUSE_STATE_QUIT && exit_code == EXIT_OK) {
            // En una pasada desatendida nadie abandona: la cerró la plataforma (se
            // perdió la salida de vídeo o se cerró la ventana) y no vale como buena.
            plat_log("error: la partida se interrumpió antes de terminar");
            exit_code = EXIT_ERROR;
        }
        if (!options.batch && game.settings_changed) {
            MuseSettings to_save;
            muse_game_offsets_to_save(&game, &stored, &to_save);
            save_settings(&to_save);
        }
    }
    if (cover_texture != 0) {
        plat_gfx_texture_destroy(cover_texture);
    }
    plat_gfx_close();
    plat_mem_free(script);
    plat_mem_free(states);
    muse_pack_free(&pack, &source);
    return exit_code;
}
