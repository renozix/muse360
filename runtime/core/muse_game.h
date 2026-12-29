// Partida: une pack, reloj, juicio, autoplay y dibujo. No conoce la plataforma.
#ifndef MUSE_GAME_H
#define MUSE_GAME_H

#include "muse_autoplay.h"
#include "muse_clock.h"
#include "muse_draw.h"
#include "muse_judge.h"
#include "muse_pack.h"

enum {
    MUSE_STATE_READY = 0,
    MUSE_STATE_PLAYING = 1,
    MUSE_STATE_RESULTS = 2,
    MUSE_STATE_QUIT = 3
};

enum {
    MUSE_LEAD_IN_MS = 2000,          // silencio antes del primer frame de la canción
    MUSE_OFFSET_STEP_US = 5000,      // paso del ajuste de desfase
    MUSE_OFFSET_LIMIT_US = 500000,
    MUSE_SLOW_FRAME_US = 25000       // un fotograma más largo que esto cuenta como salto
};

struct MuseSettings {
    s32 audio_offset_us;   // latencia de la salida de audio: retrasa el reloj de canción
    s32 video_offset_us;   // latencia de la pantalla: adelanta el dibujo
    int autoplay;
    int mute;
    int auto_start;        // empezar sin esperar a que se pulse confirmar
};

// Lo que lee el hilo de audio. Se prepara antes de abrir la salida y no se toca después.
struct MuseAudioSource {
    const u8* pcm;        // 16 bits big-endian, estéreo intercalado; puede ser 0
    u32 frames;
    u32 lead_frames;      // silencio inicial
    u64 cursor;           // frames ya entregados
    int mute;
};

struct MuseGame {
    const MusePack* pack;
    MuseSettings settings;
    int state;
    MuseJudge judge;
    MuseAutoplay bot;
    MuseClock clock;
    s64 lead_us;
    s32 song_us;           // tiempo de canción del último fotograma
    s32 end_us;            // final previsto en tiempo de canción; solo para la barra de avance
    s32 notes_end_us;      // la última nota ya no puede juzgarse y ha pasado un segundo
    u32 cover_texture;
    u32 first_visible;     // primera nota que aún puede verse
    const char* labels[4]; // nombres de los controles: base, alto, confirmar, atrás
    int start_audio;       // la aplicación debe llamar a plat_audio_start y ponerlo a 0
    int stop_audio;        // la canción acabó o se abandonó: la aplicación debe llamar a
                           // plat_audio_close y ponerlo a 0
    int settings_changed;
    MuseSettings start_settings;   // ajustes con los que empezó la partida
    u64 last_frame_wall_us;
    u32 frames;            // fotogramas durante la canción
    u32 slow_frames;
    u32 max_frame_us;
    u64 frame_us_total;
};

void muse_audio_source_init(MuseAudioSource* source, const MusePack* pack, u32 lead_frames, int mute);
// Tiene la forma de PlatAudioFill; `user` es un MuseAudioSource.
void muse_audio_fill(void* user, s16* frames, u32 frame_count);

// Silencio inicial que necesita el pack, en milisegundos.
u32 muse_game_lead_ms(const MusePack* pack);
void muse_game_init(MuseGame* game, const MusePack* pack, const MuseSettings* settings,
                  MuseNoteState* states, u32 cover_texture, u32 lead_ms);
// Nombres de los controles para las ayudas en pantalla. Los punteros deben seguir
// siendo válidos mientras dure la partida.
void muse_game_set_labels(MuseGame* game, const char* lane0, const char* lane1, const char* confirm,
                        const char* back);
// Un fotograma: eventos de entrada con su marca de pared, reloj de pared y frames
// reproducidos. Quien llama lee `frames_played` antes que `wall_us` (ver muse_clock.h).
//
// La canción acaba cuando el dispositivo ha reproducido todo el audio del pack y la
// última nota está resuelta. Se mide con la posición de audio, no con el tiempo de
// canción: los desfases del pack y del usuario no cortan el final ni lo alargan.
void muse_game_frame(MuseGame* game, const PlatInputEvent* events, u32 event_count, u64 wall_us,
                   u64 frames_played);
// Desfases que hay que guardar al salir. `stored` son los que estaban guardados. Un
// desfase que el jugador movió durante la partida se guarda como quedó en pantalla.
// Uno que no movió conserva el valor guardado, aunque la partida empezara con otro
// (un desfase dado por línea de órdenes vale solo para esa ejecución).
void muse_game_offsets_to_save(const MuseGame* game, const MuseSettings* stored, MuseSettings* out);
void muse_game_draw(const MuseGame* game, MuseDrawList* list);

#endif
