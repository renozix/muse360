// Ajustes del backend de pruebas. Solo los usan las pruebas y la aplicación sin ventana.
#ifndef PLAT_NULL_H
#define PLAT_NULL_H

#include "../plat.h"

// Tamaño del bloque del dispositivo de audio simulado, en frames (256 por defecto).
void plat_null_set_audio_block(u32 frames);
// Duración de cada fotograma simulado en microsegundos (16 667 por defecto).
void plat_null_set_frame_us(u32 frame_us);
// Vuelve al estado inicial: reloj, audio, texturas y entrada.
void plat_null_reset(void);
// Evento de entrada con marca de pared, como lo daría un mando.
void plat_null_push_input(u64 time_us, int button, int down);
// Capturas pedidas con plat_gfx_capture que no se pudieron escribir desde el último
// plat_null_reset.
u32 plat_null_capture_failures(void);

#endif
