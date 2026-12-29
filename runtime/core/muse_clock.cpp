#include "muse_clock.h"

void muse_clock_reset(MuseClock* clock, u32 sample_rate)
{
    u32 i;
    clock->sample_rate = sample_rate;
    clock->last_frames = 0;
    clock->min_step_frames = 0;
    for (i = 0; i < MUSE_CLOCK_WINDOW; ++i) {
        clock->offsets[i] = 0;
    }
    clock->count = 0;
    clock->next = 0;
    clock->offset_us = 0;
    clock->last_audio_us = 0;
    clock->running = 0;
}

s64 muse_clock_frames_to_us(u32 sample_rate, u64 frames)
{
    // Se separan segundos enteros y resto para no desbordar en canciones largas.
    u64 seconds = frames / sample_rate;
    u64 rest = frames % sample_rate;
    return (s64)(seconds * 1000000u + rest * 1000000u / sample_rate);
}

void muse_clock_observe(MuseClock* clock, u64 wall_us, u64 frames_played)
{
    s64 offset;
    s64 best;
    s64 difference;
    s64 stall_us;
    u32 i;
    if (frames_played == clock->last_frames) {
        return;   // el contador no se ha movido: la lectura no aporta nada
    }
    if (frames_played > clock->last_frames) {
        u64 step = frames_played - clock->last_frames;
        if (clock->min_step_frames == 0 || step < clock->min_step_frames) {
            clock->min_step_frames = step;
        }
    }
    clock->last_frames = frames_played;
    // Una lectura puede llegar hasta un bloque tarde, así que el desfase observado
    // baila eso mismo. El contador avanza en múltiplos del bloque: su menor avance lo
    // acota. Un parón tiene que bajar el desfase más que ese baile, con un cuarto de
    // margen; con los bloques de PC y de consola manda MUSE_CLOCK_SNAP_US.
    stall_us = muse_clock_frames_to_us(clock->sample_rate, clock->min_step_frames);
    stall_us += stall_us / 4;
    if (stall_us < MUSE_CLOCK_SNAP_US) {
        stall_us = MUSE_CLOCK_SNAP_US;
    }
    offset = muse_clock_frames_to_us(clock->sample_rate, frames_played) - (s64)wall_us;
    clock->offsets[clock->next] = offset;
    clock->next = (clock->next + 1) % MUSE_CLOCK_WINDOW;
    if (clock->count < MUSE_CLOCK_WINDOW) {
        clock->count += 1;
    }
    if (clock->count > MUSE_CLOCK_SNAP_COUNT) {
        // Si el dispositivo se queda sin datos, el contador se para y al volver todas
        // las lecturas quedan por debajo de las de antes. Las viejas seguirían siendo
        // el máximo hasta salir de la ventana, y el reloj iría por delante del audio
        // todo ese tiempo. Cuando las últimas MUSE_CLOCK_SNAP_COUNT lecturas coinciden
        // en que el desfase bajó más que el ruido, las anteriores se descartan. Una
        // sola lectura baja no basta: puede ser una lectura que llegó tarde.
        s64 recent[MUSE_CLOCK_SNAP_COUNT];
        s64 recent_best;
        for (i = 0; i < MUSE_CLOCK_SNAP_COUNT; ++i) {
            recent[i] = clock->offsets[(clock->next + MUSE_CLOCK_WINDOW - MUSE_CLOCK_SNAP_COUNT + i)
                                       % MUSE_CLOCK_WINDOW];
        }
        recent_best = recent[0];
        for (i = 1; i < MUSE_CLOCK_SNAP_COUNT; ++i) {
            if (recent[i] > recent_best) {
                recent_best = recent[i];
            }
        }
        if (recent_best < clock->offset_us - stall_us) {
            for (i = 0; i < MUSE_CLOCK_SNAP_COUNT; ++i) {
                clock->offsets[i] = recent[i];
            }
            clock->count = MUSE_CLOCK_SNAP_COUNT;
            clock->next = MUSE_CLOCK_SNAP_COUNT;
        }
    }
    // Una lectura llega siempre después del salto del contador, nunca antes: el
    // desfase observado es menor o igual que el real. La mejor estimación es el
    // máximo de las lecturas recientes.
    best = clock->offsets[0];
    for (i = 1; i < clock->count; ++i) {
        if (clock->offsets[i] > best) {
            best = clock->offsets[i];
        }
    }
    difference = best - clock->offset_us;
    if (clock->count <= MUSE_CLOCK_SNAP_COUNT || difference > MUSE_CLOCK_SNAP_US
        || difference < -MUSE_CLOCK_SNAP_US) {
        // Arranque o discontinuidad (el dispositivo se quedó sin datos y la ventana
        // se acaba de vaciar): se adopta tal cual.
        clock->offset_us = best;
    } else {
        // El máximo cambia a saltos cuando entra o sale una lectura. Se sigue poco a
        // poco para que el tiempo de canción avance a ritmo constante.
        s64 magnitude = difference < 0 ? -difference : difference;
        s64 step = magnitude / MUSE_CLOCK_SMOOTHING;
        if (step == 0 && magnitude != 0) {
            step = 1;
        }
        clock->offset_us += difference < 0 ? -step : step;
    }
    clock->running = 1;
}

s64 muse_clock_audio_us_at(const MuseClock* clock, u64 wall_us)
{
    s64 audio_us;
    if (!clock->running) {
        return 0;
    }
    audio_us = (s64)wall_us + clock->offset_us;
    return audio_us < 0 ? 0 : audio_us;
}

s64 muse_clock_audio_us(MuseClock* clock, u64 wall_us)
{
    s64 audio_us = muse_clock_audio_us_at(clock, wall_us);
    if (audio_us < clock->last_audio_us) {
        audio_us = clock->last_audio_us;
    }
    clock->last_audio_us = audio_us;
    return audio_us;
}
