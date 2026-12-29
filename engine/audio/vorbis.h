// Descodificador de Vorbis I, escrito a partir de la especificación pública. No depende del motor: se prueba también en PC.
// Admite lo que traen los datos: suelo 1, residuos 1 y 2, uno o dos canales, un submapa. Lo demás es un error al abrir.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { VORBIS_HALF_MAX = 1024, VORBIS_CHANNELS = 2 };       // bloque mayor de 2048: 1024 líneas

struct VorbisSetup;                                         // tablas; solo lectura, las comparten todos los flujos
struct VorbisState                                          // solape de un flujo
{
	float tail[VORBIS_CHANNELS][VORBIS_HALF_MAX / 2] __attribute__((aligned(16)));
	uint32_t half;                                          // medio bloque anterior; 0: el paquete siguiente no devuelve nada
};
struct VorbisWork                                           // memoria de trabajo de quien descodifica: uno por hilo
{
	float residue[VORBIS_CHANNELS * VORBIS_HALF_MAX] __attribute__((aligned(16)));
	float line[VORBIS_CHANNELS][VORBIS_HALF_MAX] __attribute__((aligned(16)));
	float fft[4][VORBIS_HALF_MAX / 2] __attribute__((aligned(16)));
	float out[VORBIS_CHANNELS][VORBIS_HALF_MAX] __attribute__((aligned(16)));
	uint8_t classes[VORBIS_CHANNELS][VORBIS_HALF_MAX * VORBIS_CHANNELS / 8 + 16];
};

// Las dos cabeceras son paquetes estándar. NULL si algo no cuadra, con el motivo en error. alloc y release son malloc y free
// del que llama; setup tiene que poder leerse 8 bytes más allá de su final, como cada paquete.
VorbisSetup* vorbis_open(const uint8_t* id, uint32_t id_size, const uint8_t* setup, uint32_t setup_size, void* (*alloc)(size_t), void (*release)(void*), const char** error);
void vorbis_close(VorbisSetup* setup);
uint32_t vorbis_bytes(const VorbisSetup* setup);
uint32_t vorbis_channels(const VorbisSetup* setup);
uint32_t vorbis_rate(const VorbisSetup* setup);
// Medio bloque del paquete con solo mirar su primer byte; 0 si no es de sonido.
uint32_t vorbis_packet_half(const VorbisSetup* setup, uint8_t first);
// Descodifica un paquete en work->out. Devuelve las muestras por canal, o -1 si el paquete no vale (el solape se pierde).
int vorbis_decode(const VorbisSetup* setup, VorbisState* state, VorbisWork* work, const uint8_t* packet, uint32_t size);
// Pasa n muestras de out, desde from, a enteros de 16 bits intercalados.
void vorbis_pcm(const VorbisWork* work, uint32_t channels, uint32_t from, uint32_t n, int16_t* to);
