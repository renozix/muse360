#include "muse_game.h"

#include "muse_bytes.h"
#include "muse_text.h"

// ---- audio -------------------------------------------------------------------

void muse_audio_source_init(MuseAudioSource* source, const MusePack* pack, u32 lead_frames, int mute)
{
    source->pcm = pack->pcm;
    source->frames = pack->pcm != 0 ? pack->pcm_frames : 0;
    source->lead_frames = lead_frames;
    source->cursor = 0;
    source->mute = mute;
}

void muse_audio_fill(void* user, s16* frames, u32 frame_count)
{
    MuseAudioSource* source = (MuseAudioSource*)user;
    u32 i;
    for (i = 0; i < frame_count; ++i) {
        u64 position = source->cursor + i;
        s16 left = 0;
        s16 right = 0;
        if (!source->mute && position >= source->lead_frames
            && position - source->lead_frames < source->frames) {
            const u8* sample = source->pcm + (size_t)(position - source->lead_frames) * 4u;
            left = muse_be16s(sample);
            right = muse_be16s(sample + 2);
        }
        frames[2 * i] = left;
        frames[2 * i + 1] = right;
    }
    source->cursor += frame_count;
}

// ---- partida -----------------------------------------------------------------

u32 muse_game_lead_ms(const MusePack* pack)
{
    u32 lead_ms = MUSE_LEAD_IN_MS;
    // El tiempo de canción arranca en -(silencio + desfase del pack). Si con eso la
    // primera nota quedara a menos de MUSE_LEAD_IN_MS, se alarga el silencio.
    s64 first_us = pack->note_count != 0 ? (s64)pack->notes[0].time_us : 0;
    s64 short_by = -(first_us + (s64)pack->meta.audio_offset_us);
    if (short_by > 0) {
        if (short_by > MUSE_PACK_LEAD_MAX_US) {
            short_by = MUSE_PACK_LEAD_MAX_US;
        }
        lead_ms += (u32)((short_by + 999) / 1000);
    }
    return lead_ms;
}

static s32 clamp_s32(s64 value)
{
    if (value > 0x7FFFFFFF) {
        return 0x7FFFFFFF;
    }
    if (value < -(s64)0x7FFFFFFF) {
        return -0x7FFFFFFF;
    }
    return (s32)value;
}

void muse_game_init(MuseGame* game, const MusePack* pack, const MuseSettings* settings,
                  MuseNoteState* states, u32 cover_texture, u32 lead_ms)
{
    // El audio acaba en el tiempo de canción `duración - desfase del pack`.
    s64 end_us = (s64)pack->meta.duration_us - pack->meta.audio_offset_us;
    s64 notes_end_us = -(s64)0x7FFFFFFF;
    u32 i;
    game->pack = pack;
    game->settings = *settings;
    game->start_settings = *settings;
    game->state = MUSE_STATE_READY;
    muse_judge_init(&game->judge, pack->notes, states, pack->note_count);
    muse_autoplay_init(&game->bot, pack->notes, pack->note_count);
    muse_clock_reset(&game->clock, pack->meta.sample_rate);
    game->lead_us = (s64)lead_ms * 1000;
    game->song_us = (s32)(-game->lead_us);
    for (i = 0; i < pack->note_count; ++i) {
        MuseWindows w;
        s64 last;
        muse_note_windows(&pack->notes[i], &w);
        last = (s64)pack->notes[i].time_us + pack->notes[i].duration_us + w.great_late + 1000000;
        if (last > notes_end_us) {
            notes_end_us = last;
        }
    }
    if (notes_end_us > end_us) {
        end_us = notes_end_us;
    }
    game->end_us = clamp_s32(end_us);
    game->notes_end_us = clamp_s32(notes_end_us);
    game->cover_texture = cover_texture;
    game->labels[0] = "BASE";
    game->labels[1] = "ALTO";
    game->labels[2] = "CONFIRMAR";
    game->labels[3] = "ATRAS";
    game->first_visible = 0;
    game->start_audio = 0;
    game->stop_audio = 0;
    game->settings_changed = 0;
    game->last_frame_wall_us = 0;
    game->frames = 0;
    game->slow_frames = 0;
    game->max_frame_us = 0;
    game->frame_us_total = 0;
}

void muse_game_set_labels(MuseGame* game, const char* lane0, const char* lane1, const char* confirm,
                        const char* back)
{
    game->labels[0] = lane0;
    game->labels[1] = lane1;
    game->labels[2] = confirm;
    game->labels[3] = back;
}

static s32 clamp_offset(s32 value)
{
    if (value > MUSE_OFFSET_LIMIT_US) {
        return MUSE_OFFSET_LIMIT_US;
    }
    if (value < -MUSE_OFFSET_LIMIT_US) {
        return -MUSE_OFFSET_LIMIT_US;
    }
    return value;
}

static int adjust_offsets(MuseGame* game, int button)
{
    if (button == PLAT_BUTTON_LEFT) {
        game->settings.audio_offset_us = clamp_offset(game->settings.audio_offset_us - MUSE_OFFSET_STEP_US);
    } else if (button == PLAT_BUTTON_RIGHT) {
        game->settings.audio_offset_us = clamp_offset(game->settings.audio_offset_us + MUSE_OFFSET_STEP_US);
    } else if (button == PLAT_BUTTON_DOWN) {
        game->settings.video_offset_us = clamp_offset(game->settings.video_offset_us - MUSE_OFFSET_STEP_US);
    } else if (button == PLAT_BUTTON_UP) {
        game->settings.video_offset_us = clamp_offset(game->settings.video_offset_us + MUSE_OFFSET_STEP_US);
    } else {
        return 0;
    }
    game->settings_changed = 1;
    return 1;
}

// Tiempo de canción que corresponde a una posición de audio.
static s32 song_time(const MuseGame* game, s64 audio_us)
{
    return clamp_s32(audio_us - game->lead_us - game->pack->meta.audio_offset_us
                     - game->settings.audio_offset_us);
}

static void start_song(MuseGame* game)
{
    game->state = MUSE_STATE_PLAYING;
    game->start_audio = 1;
}

// La canción acaba, por su final o porque el jugador la abandona: se pasa a
// resultados y la aplicación para el audio, que si no seguiría sonando debajo.
static void finish_song(MuseGame* game)
{
    game->state = MUSE_STATE_RESULTS;
    game->stop_audio = 1;
}

void muse_game_offsets_to_save(const MuseGame* game, const MuseSettings* stored, MuseSettings* out)
{
    *out = *stored;
    if (game->settings.audio_offset_us != game->start_settings.audio_offset_us) {
        out->audio_offset_us = game->settings.audio_offset_us;
    }
    if (game->settings.video_offset_us != game->start_settings.video_offset_us) {
        out->video_offset_us = game->settings.video_offset_us;
    }
}

void muse_game_frame(MuseGame* game, const PlatInputEvent* events, u32 event_count, u64 wall_us,
                   u64 frames_played)
{
    s64 audio_us;
    u32 i;
    if (game->state == MUSE_STATE_READY && game->settings.auto_start) {
        start_song(game);
    }
    if (game->state == MUSE_STATE_PLAYING) {
        muse_clock_observe(&game->clock, wall_us, frames_played);
    }
    for (i = 0; i < event_count; ++i) {
        const PlatInputEvent* event = &events[i];
        if (event->button == PLAT_BUTTON_QUIT) {
            game->state = MUSE_STATE_QUIT;
            return;
        }
        if (game->state == MUSE_STATE_READY) {
            if (!event->down) {
                continue;
            }
            if (event->button == PLAT_BUTTON_CONFIRM) {
                start_song(game);
            } else if (event->button == PLAT_BUTTON_BACK) {
                game->state = MUSE_STATE_QUIT;
                return;
            } else {
                adjust_offsets(game, event->button);
            }
        } else if (game->state == MUSE_STATE_PLAYING) {
            if (event->button == PLAT_BUTTON_LANE0 || event->button == PLAT_BUTTON_LANE1) {
                if (!game->settings.autoplay) {
                    // La pulsación se juzga en el instante en que ocurrió, no en el del fotograma.
                    s32 when = song_time(game, muse_clock_audio_us_at(&game->clock, event->time_us));
                    int lane = event->button == PLAT_BUTTON_LANE0 ? 0 : 1;
                    muse_judge_advance(&game->judge, when);
                    if (event->down) {
                        muse_judge_press(&game->judge, when, lane);
                    } else {
                        muse_judge_release(&game->judge, when, lane);
                    }
                }
            } else if (event->down && event->button == PLAT_BUTTON_BACK) {
                finish_song(game);
            } else if (event->down) {
                adjust_offsets(game, event->button);
            }
        } else if (game->state == MUSE_STATE_RESULTS) {
            if (event->down
                && (event->button == PLAT_BUTTON_CONFIRM || event->button == PLAT_BUTTON_BACK)) {
                game->state = MUSE_STATE_QUIT;
                return;
            }
        }
    }
    if (game->state != MUSE_STATE_PLAYING) {
        return;
    }
    audio_us = muse_clock_audio_us(&game->clock, wall_us);
    game->song_us = song_time(game, audio_us);
    if (game->settings.autoplay) {
        MuseButtonEvent presses[16];
        u32 count;
        do {
            u32 k;
            count = muse_autoplay_step(&game->bot, game->song_us, presses, 16);
            for (k = 0; k < count; ++k) {
                muse_judge_advance(&game->judge, presses[k].time_us);
                if (presses[k].down) {
                    muse_judge_press(&game->judge, presses[k].time_us, presses[k].lane);
                } else {
                    muse_judge_release(&game->judge, presses[k].time_us, presses[k].lane);
                }
            }
        } while (count != 0);
    }
    muse_judge_advance(&game->judge, game->song_us);
    while (game->first_visible < game->pack->note_count) {
        const MuseNote* note = &game->pack->notes[game->first_visible];
        if ((s64)note->time_us + note->duration_us + 800000 >= (s64)game->song_us) {
            break;
        }
        game->first_visible += 1;
    }
    if (game->clock.running) {
        if (game->last_frame_wall_us != 0) {
            u64 elapsed = wall_us - game->last_frame_wall_us;
            game->frames += 1;
            game->frame_us_total += elapsed;
            if (elapsed > MUSE_SLOW_FRAME_US) {
                game->slow_frames += 1;
            }
            if (elapsed > game->max_frame_us) {
                game->max_frame_us = (u32)(elapsed > 0xFFFFFFFFu ? 0xFFFFFFFFu : elapsed);
            }
        }
        game->last_frame_wall_us = wall_us;
    }
    // Final: el dispositivo ya reprodujo todo el audio y la última nota está resuelta.
    // El audio se mide por su posición. Con el tiempo de canción, un desfase negativo
    // del pack o del usuario daría el final antes de que sonara la cola.
    if (audio_us >= game->lead_us + (s64)game->pack->meta.duration_us
        && game->song_us >= game->notes_end_us && muse_judge_finished(&game->judge)) {
        finish_song(game);
    }
}

// ---- dibujo ------------------------------------------------------------------

static const u32 COLOR_BACK = 0x0B1020FFu;
static const u32 COLOR_LANE = 0x141B33FFu;
static const u32 COLOR_EDGE = 0x2A3560FFu;
static const u32 COLOR_TEXT = 0xE8ECF8FFu;
static const u32 COLOR_DIM = 0x8A93B5FFu;
static const u32 COLOR_BASE = 0x2EC4B6FFu;     // carril base
static const u32 COLOR_HIGH = 0xFFB347FFu;     // carril alto
static const u32 COLOR_HAZARD = 0xE5484DFFu;
static const u32 COLOR_PICKUP = 0xF5F2D0FFu;
static const u32 COLOR_BURST = 0xB388FFFFu;
static const u32 COLOR_PERFECT = 0x7CF29CFFu;
static const u32 COLOR_GREAT = 0x6CB8FFFFu;
static const u32 COLOR_MISS = 0xFF6B6BFFu;
static const u32 COLOR_HEART = 0xFF8FB8FFu;

static const float LANE_X[2] = { 432.0f, 648.0f };
static const float LANE_W = 200.0f;
static const float HIT_Y = 590.0f;
static const float NOTE_H = 26.0f;
static const float SPAWN_Y = -60.0f;

// Tiempo que tarda una nota en bajar hasta la línea, según su velocidad.
static s32 approach_us(u32 speed)
{
    static const s32 TABLE[4] = { 1200000, 1500000, 1150000, 850000 };
    return TABLE[speed < 4 ? speed : 0];
}

static float note_y(s32 note_time, s32 draw_time, s32 lead_us)
{
    float distance = (float)((s64)note_time - (s64)draw_time) / (float)lead_us;
    return HIT_Y - distance * (HIT_Y - SPAWN_Y);
}

static u32 lane_color(int lane)
{
    return lane == 0 ? COLOR_BASE : COLOR_HIGH;
}

static void draw_block(MuseDrawList* list, float x, float w, float y, u32 color, u32 alpha)
{
    muse_draw_rect(list, x, y - NOTE_H * 0.5f, w, NOTE_H, muse_color_alpha(color, alpha));
    muse_draw_rect(list, x, y - NOTE_H * 0.5f, w, 5.0f, muse_color_alpha(0xFFFFFFFFu, alpha / 3u));
}

static void draw_note(const MuseGame* game, MuseDrawList* list, u32 index, s32 draw_time)
{
    const MuseNote* note = &game->pack->notes[index];
    const MuseNoteState* state = &game->judge.states[index];
    s32 lead = approach_us(note->speed);
    float y = note_y(note->time_us, draw_time, lead);
    u32 alpha = (note->flags & MUSE_FLAG_HIDDEN) != 0 ? 0x55u : 0xFFu;
    int lane = note->lane == MUSE_LANE_HIGH ? 1 : 0;
    float x = LANE_X[lane] + 12.0f;
    float w = LANE_W - 24.0f;
    if (state->phase == MUSE_PHASE_DONE) {
        if (state->result != MUSE_RESULT_MISS || note->type == MUSE_NOTE_AVOID) {
            return;   // resuelta: desaparece
        }
        alpha = 0x40u;   // fallada: sigue bajando atenuada
    }
    if (note->lane == MUSE_LANE_ANY || note->type == MUSE_NOTE_MASH) {
        x = LANE_X[0] + 12.0f;
        w = LANE_X[1] + LANE_W - 12.0f - x;
    }
    if (note->type == MUSE_NOTE_HOLD || (note->type == MUSE_NOTE_MASH && note->duration_us != 0)) {
        float y_end = note_y((s32)((s64)note->time_us + note->duration_us), draw_time, lead);
        float y_head = y;
        u32 color = note->type == MUSE_NOTE_HOLD ? lane_color(lane) : COLOR_BURST;
        if (state->phase == MUSE_PHASE_ACTIVE && y_head > HIT_Y) {
            y_head = HIT_Y;   // mientras se sostiene, la cabeza se queda en la línea
        }
        if (y_end < SPAWN_Y) {
            y_end = SPAWN_Y;
        }
        if (y_head > y_end) {
            float inset = note->type == MUSE_NOTE_HOLD ? 50.0f : 24.0f;
            muse_draw_rect(list, x + inset, y_end, w - 2.0f * inset, y_head - y_end,
                         muse_color_alpha(color, alpha * 150u / 255u));
            if (note->type == MUSE_NOTE_MASH) {
                // Franjas: una ráfaga se distingue de una nota larga.
                float stripe;
                for (stripe = y_head - 24.0f; stripe > y_end; stripe -= 24.0f) {
                    muse_draw_rect(list, x + inset, stripe, w - 2.0f * inset, 6.0f,
                                 muse_color_alpha(0xFFFFFFFFu, alpha / 4u));
                }
            }
            muse_draw_rect(list, x + inset - 8.0f, y_end - 4.0f, w - 2.0f * inset + 16.0f, 8.0f,
                         muse_color_alpha(color, alpha));
        }
        draw_block(list, x, w, y_head, color, alpha);
    } else if (note->type == MUSE_NOTE_AVOID) {
        // Obstáculo: bloque rojo con hueco oscuro. Si está en el carril base hay que
        // saltarlo pulsando el alto, y se marca allí con un marco.
        draw_block(list, x, w, y, COLOR_HAZARD, alpha);
        muse_draw_rect(list, x + w * 0.5f - 30.0f, y - 4.0f, 60.0f, 8.0f, muse_color_alpha(COLOR_BACK, alpha));
        if (note->lane == MUSE_LANE_BASE) {
            muse_draw_frame(list, LANE_X[1] + 12.0f, y - NOTE_H * 0.5f, LANE_W - 24.0f, NOTE_H, 4.0f,
                          muse_color_alpha(COLOR_HIGH, alpha));
            muse_draw_rect(list, LANE_X[0] + LANE_W - 12.0f, y - 2.0f, 40.0f, 4.0f,
                         muse_color_alpha(COLOR_HAZARD, alpha));
        }
    } else if (note->type == MUSE_NOTE_PICKUP) {
        float cx = x + w * 0.5f;
        muse_draw_rect(list, cx - 18.0f, y - 18.0f, 36.0f, 36.0f, muse_color_alpha(COLOR_PICKUP, alpha));
        muse_draw_rect(list, cx - 8.0f, y - 8.0f, 16.0f, 16.0f, muse_color_alpha(lane_color(lane), alpha));
    } else {
        u32 color = note->type == MUSE_NOTE_MASH ? COLOR_BURST
                    : (note->lane == MUSE_LANE_ANY ? COLOR_TEXT : lane_color(lane));
        draw_block(list, x, w, y, color, alpha);
    }
    if ((note->flags & MUSE_FLAG_BOSS) != 0) {
        muse_draw_rect(list, x, y + NOTE_H * 0.5f, w, 3.0f, muse_color_alpha(COLOR_BURST, alpha));
    }
    if ((note->flags & MUSE_FLAG_HEART) != 0) {
        muse_draw_rect(list, x - 8.0f, y - 8.0f, 16.0f, 16.0f, muse_color_alpha(COLOR_HEART, alpha));
    }
    if ((note->flags & MUSE_FLAG_DOUBLE) != 0) {
        muse_draw_rect(list, LANE_X[0] + LANE_W - 12.0f, y - 2.0f, LANE_X[1] - LANE_X[0] - LANE_W + 24.0f,
                     4.0f, muse_color_alpha(COLOR_TEXT, alpha));
    }
}

static void draw_offsets(const MuseGame* game, MuseDrawList* list, float x, float y)
{
    char line[64];
    muse_text_copy(line, (u32)sizeof(line), "AUDIO ");
    muse_text_append_int(line, (u32)sizeof(line), game->settings.audio_offset_us / 1000);
    muse_text_append(line, (u32)sizeof(line), " MS   IMAGEN ");
    muse_text_append_int(line, (u32)sizeof(line), game->settings.video_offset_us / 1000);
    muse_text_append(line, (u32)sizeof(line), " MS");
    muse_draw_text(list, x, y, 2.0f, COLOR_DIM, line);
}

static void draw_track(const MuseGame* game, MuseDrawList* list, s32 draw_time)
{
    const MusePack* pack = game->pack;
    int lane;
    u32 i;
    for (lane = 0; lane < 2; ++lane) {
        muse_draw_rect(list, LANE_X[lane], 0.0f, LANE_W, (float)PLAT_CANVAS_HEIGHT, COLOR_LANE);
        muse_draw_rect(list, LANE_X[lane] - 2.0f, 0.0f, 2.0f, (float)PLAT_CANVAS_HEIGHT, COLOR_EDGE);
        muse_draw_rect(list, LANE_X[lane] + LANE_W, 0.0f, 2.0f, (float)PLAT_CANVAS_HEIGHT, COLOR_EDGE);
    }
    if (pack->meta.bpm_milli != 0) {
        // Una línea tenue por pulso, a la velocidad de aproximación media.
        s64 beat_us = (s64)60000000 * 1000 / pack->meta.bpm_milli;
        s32 lead = approach_us(0);
        if (beat_us >= 100000) {
            s64 beat = (s64)draw_time / beat_us;
            s64 k;
            if (draw_time < 0) {
                beat -= 1;
            }
            for (k = beat; k < beat + 40; ++k) {
                float y = note_y(clamp_s32(k * beat_us), draw_time, lead);
                if (y < 0.0f) {
                    break;
                }
                if (y <= HIT_Y) {
                    muse_draw_rect(list, LANE_X[0], y, LANE_X[1] + LANE_W - LANE_X[0], 1.0f,
                                 muse_color_alpha(COLOR_EDGE, 0xC0u));
                }
            }
        }
    }
    // Línea de golpeo y pulsadores.
    muse_draw_rect(list, LANE_X[0], HIT_Y - 2.0f, LANE_X[1] + LANE_W - LANE_X[0], 4.0f, COLOR_TEXT);
    for (lane = 0; lane < 2; ++lane) {
        u32 color = lane_color(lane);
        u32 alpha = game->judge.down[lane] ? 0xFFu : 0x50u;
        muse_draw_rect(list, LANE_X[lane] + 12.0f, HIT_Y + 14.0f, LANE_W - 24.0f, 44.0f,
                     muse_color_alpha(color, alpha));
        muse_draw_text_centered(list, LANE_X[lane] + LANE_W * 0.5f, HIT_Y + 72.0f, 2.0f, COLOR_DIM,
                              lane == 0 ? "BASE" : "ALTO");
    }
    for (i = game->first_visible; i < pack->note_count; ++i) {
        const MuseNote* note = &pack->notes[i];
        if ((s64)note->time_us - 1600000 > (s64)draw_time) {
            break;
        }
        if ((s64)note->time_us - approach_us(note->speed) > (s64)draw_time) {
            continue;   // todavía no ha entrado en pantalla
        }
        draw_note(game, list, i, draw_time);
    }
}

static void draw_feedback(const MuseGame* game, MuseDrawList* list)
{
    const MuseJudge* judge = &game->judge;
    const MuseFeedback* last;
    const char* word;
    u32 color;
    s64 age;
    if (judge->feedback_total == 0) {
        return;
    }
    last = &judge->feedback[(judge->feedback_total - 1) % MUSE_FEEDBACK_MAX];
    age = (s64)game->song_us - last->time_us;
    if (age < 0 || age > 450000) {
        return;
    }
    if (last->result == MUSE_RESULT_PERFECT) {
        word = "PERFECTO";
        color = COLOR_PERFECT;
    } else if (last->result == MUSE_RESULT_GREAT) {
        word = "BIEN";
        color = COLOR_GREAT;
    } else {
        word = "FALLO";
        color = COLOR_MISS;
    }
    // A la izquierda de los carriles y a la altura de la línea: no tapa las notas.
    muse_draw_text(list, LANE_X[0] - 24.0f - muse_draw_text_width(word, 4.0f),
                 HIT_Y - 14.0f - (float)age / 30000.0f, 4.0f,
                 muse_color_alpha(color, 0xFFu - (u32)(age * 200 / 450000)), word);
}

static void draw_stat(MuseDrawList* list, float x, float y, const char* label, s64 value, u32 color)
{
    char number[24];
    number[0] = 0;
    muse_text_append_int(number, (u32)sizeof(number), value);
    muse_draw_text(list, x, y, 2.0f, COLOR_DIM, label);
    muse_draw_text(list, x, y + 22.0f, 4.0f, color, number);
}

// Título, artista y nivel en un ancho máximo: los textos del pack pueden llegar a
// 127 bytes y sin límite taparían los carriles o se saldrían del lienzo.
static void draw_song_title(const MuseGame* game, MuseDrawList* list, float x, float y, float max_width)
{
    const MuseMeta* meta = &game->pack->meta;
    // Un título sin ningún carácter que el tipo de letra sepa dibujar saldría como
    // una fila de recuadros: se muestra el identificador del pack en su lugar.
    const char* title = muse_draw_text_drawable(meta->title) != 0 ? meta->title : meta->source_id;
    // Un título largo se escribe más pequeño; si ni así cabe, se corta.
    float scale = muse_draw_text_width(title, 3.0f) <= max_width ? 3.0f : 2.0f;
    muse_draw_text_fit(list, x, y, scale, COLOR_TEXT, title, max_width);
    muse_draw_text_fit(list, x, y + 34.0f, 2.0f, COLOR_DIM, meta->artist, max_width);
    if (meta->level[0] != 0) {
        char line[MUSE_PACK_TEXT_MAX + 16];
        muse_text_copy(line, (u32)sizeof(line), "NIVEL ");
        muse_text_append(line, (u32)sizeof(line), meta->level);
        muse_draw_text_fit(list, x, y + 60.0f, 2.0f, COLOR_DIM, line, max_width);
    }
}

static void draw_playing(const MuseGame* game, MuseDrawList* list)
{
    const MuseJudge* judge = &game->judge;
    s32 draw_time = clamp_s32((s64)game->song_us + game->settings.video_offset_us);
    draw_track(game, list, draw_time);
    draw_feedback(game, list);
    // Hasta 24 puntos antes del borde del primer carril.
    draw_song_title(game, list, 24.0f, 28.0f, LANE_X[0] - 48.0f);
    draw_stat(list, 884.0f, 28.0f, "PUNTOS", judge->score, COLOR_TEXT);
    draw_stat(list, 884.0f, 108.0f, "COMBO", judge->combo, COLOR_HIGH);
    draw_stat(list, 884.0f, 188.0f, "PERFECTO", judge->perfect, COLOR_PERFECT);
    draw_stat(list, 884.0f, 268.0f, "BIEN", judge->great, COLOR_GREAT);
    draw_stat(list, 884.0f, 348.0f, "FALLO", judge->miss, COLOR_MISS);
    if (game->settings.autoplay) {
        muse_draw_text(list, 24.0f, 150.0f, 3.0f, COLOR_BURST, "AUTO");
    }
    draw_offsets(game, list, 24.0f, 690.0f);
    if (game->end_us > 0) {
        // Barra de avance.
        float done = (float)game->song_us / (float)game->end_us;
        if (done < 0.0f) {
            done = 0.0f;
        }
        if (done > 1.0f) {
            done = 1.0f;
        }
        muse_draw_rect(list, 0.0f, 0.0f, (float)PLAT_CANVAS_WIDTH, 4.0f, COLOR_LANE);
        muse_draw_rect(list, 0.0f, 0.0f, (float)PLAT_CANVAS_WIDTH * done, 4.0f, COLOR_BASE);
    }
}

static void draw_ready(const MuseGame* game, MuseDrawList* list)
{
    const MusePack* pack = game->pack;
    char line[64];
    float x = 120.0f;
    muse_draw_text(list, 120.0f, 70.0f, 5.0f, COLOR_BASE, "MUSE360");
    if (game->cover_texture != 0) {
        // La portada puede no ser cuadrada: se ajusta al hueco de 320x320 sin
        // deformarla y se centra.
        float w = 320.0f;
        float h = 320.0f;
        if (pack->cover.width > pack->cover.height && pack->cover.width != 0) {
            h = 320.0f * (float)pack->cover.height / (float)pack->cover.width;
        } else if (pack->cover.height > pack->cover.width) {
            w = 320.0f * (float)pack->cover.width / (float)pack->cover.height;
        }
        muse_draw_frame(list, 116.0f, 176.0f, 328.0f, 328.0f, 4.0f, COLOR_EDGE);
        muse_draw_image(list, 120.0f + (320.0f - w) * 0.5f, 180.0f + (320.0f - h) * 0.5f, w, h,
                      game->cover_texture);
        x = 500.0f;
    }
    draw_song_title(game, list, x, 190.0f, (float)PLAT_CANVAS_WIDTH - 40.0f - x);
    muse_text_copy(line, (u32)sizeof(line), "NOTAS ");
    muse_text_append_int(line, (u32)sizeof(line), pack->note_count);
    muse_draw_text(list, x, 290.0f, 2.0f, COLOR_DIM, line);
    muse_text_copy(line, (u32)sizeof(line), "BPM ");
    muse_text_append_fixed(line, (u32)sizeof(line), pack->meta.bpm_milli / 10u, 2);
    muse_draw_text(list, x, 316.0f, 2.0f, COLOR_DIM, line);
    if (game->settings.autoplay) {
        muse_draw_text(list, x, 350.0f, 3.0f, COLOR_BURST, "AUTO");
    }
    muse_text_copy(line, (u32)sizeof(line), game->labels[2]);
    muse_text_append(line, (u32)sizeof(line), ": EMPEZAR");
    muse_draw_text(list, x, 400.0f, 3.0f, COLOR_TEXT, line);
    muse_text_copy(line, (u32)sizeof(line), "CARRIL BASE: ");
    muse_text_append(line, (u32)sizeof(line), game->labels[0]);
    muse_draw_text(list, x, 444.0f, 2.0f, COLOR_BASE, line);
    muse_text_copy(line, (u32)sizeof(line), "CARRIL ALTO: ");
    muse_text_append(line, (u32)sizeof(line), game->labels[1]);
    muse_draw_text(list, x, 468.0f, 2.0f, COLOR_HIGH, line);
    muse_draw_text(list, x, 504.0f, 2.0f, COLOR_DIM, "IZQUIERDA / DERECHA: DESFASE DE AUDIO");
    muse_draw_text(list, x, 528.0f, 2.0f, COLOR_DIM, "ARRIBA / ABAJO: DESFASE DE IMAGEN");
    muse_text_copy(line, (u32)sizeof(line), game->labels[3]);
    muse_text_append(line, (u32)sizeof(line), ": SALIR");
    muse_draw_text(list, x, 552.0f, 2.0f, COLOR_DIM, line);
    draw_offsets(game, list, 120.0f, 620.0f);
}

static void draw_results(const MuseGame* game, MuseDrawList* list)
{
    const MuseJudge* judge = &game->judge;
    u32 total = judge->count;
    // Precisión en centésimas de punto: un perfecto vale 1 y un bien vale 0,5.
    u32 accuracy = total != 0 ? (u32)(((u64)judge->perfect * 10000u + (u64)judge->great * 5000u) / total) : 0;
    char line[64];
    muse_draw_text(list, 120.0f, 70.0f, 5.0f, COLOR_BASE, "RESULTADO");
    draw_song_title(game, list, 120.0f, 150.0f, (float)PLAT_CANVAS_WIDTH - 160.0f);
    draw_stat(list, 120.0f, 260.0f, "PERFECTO", judge->perfect, COLOR_PERFECT);
    draw_stat(list, 360.0f, 260.0f, "BIEN", judge->great, COLOR_GREAT);
    draw_stat(list, 600.0f, 260.0f, "FALLO", judge->miss, COLOR_MISS);
    draw_stat(list, 840.0f, 260.0f, "SIN JUGAR", total - judge->resolved, COLOR_DIM);
    draw_stat(list, 120.0f, 360.0f, "PUNTOS", judge->score, COLOR_TEXT);
    draw_stat(list, 360.0f, 360.0f, "COMBO MAXIMO", judge->max_combo, COLOR_HIGH);
    line[0] = 0;
    muse_text_append_fixed(line, (u32)sizeof(line), accuracy, 2);
    muse_text_append(line, (u32)sizeof(line), " %");
    muse_draw_text(list, 700.0f, 360.0f, 2.0f, COLOR_DIM, "PRECISION");
    muse_draw_text(list, 700.0f, 382.0f, 4.0f, COLOR_TEXT, line);
    if (game->settings.autoplay) {
        muse_draw_text(list, 120.0f, 470.0f, 3.0f, COLOR_BURST, "AUTO");
    }
    muse_text_copy(line, (u32)sizeof(line), game->labels[2]);
    muse_text_append(line, (u32)sizeof(line), ": SALIR");
    muse_draw_text(list, 120.0f, 620.0f, 2.0f, COLOR_DIM, line);
}

void muse_game_draw(const MuseGame* game, MuseDrawList* list)
{
    muse_draw_reset(list);
    muse_draw_rect(list, 0.0f, 0.0f, (float)PLAT_CANVAS_WIDTH, (float)PLAT_CANVAS_HEIGHT, COLOR_BACK);
    if (game->state == MUSE_STATE_READY) {
        draw_ready(game, list);
    } else if (game->state == MUSE_STATE_PLAYING) {
        draw_playing(game, list);
    } else {
        draw_results(game, list);
    }
}
