// Privado de sonido. Tres hilos:
// - principal (y los del juego, en timeSamples): crean voces y cambian sus mandos, con voices_lock;
// - descodificador: llena el anillo de cada voz larga; suelta los flujos muertos;
// - mezclador: un bloque de 256 muestras cada 5,3 ms. No reserva memoria, no espera a nadie y no usa cerrojos.
// Las órdenes no van en una lista: cada voz tiene su buzón (state y want) y sus mandos son palabras sueltas.
#pragma once
#include "muse_media.h"
#include "muse_player.h"
#include "muse_bundle.h"
#include "muse_icalls.gen.h"
#include "vorbis.h"
#include <pthread.h>

enum
{
	AUDIO_BLOCK = 256, AUDIO_RATE = 48000,
	// Bloques en cola por delante del que suena: 32 ms, los mismos que 4 tandas de 384 muestras, que es lo que pide el juego en PC.
	AUDIO_AHEAD = 6,
	AUDIO_SLOTS = 128, AUDIO_MARKS = 16,
	RING_FRAMES = 32768,             // 0,7 s por delante en una voz larga
	HEAD_FRAMES = 8192,              // principio ya descodificado de cada clip largo: empezar no espera a nadie
	WHOLE_BYTES = 512 << 10,         // hasta aquí un Vorbis se guarda entero ya descodificado
	CHUNK_BYTES = 64 << 10,          // tramo de archivo de un clip en flujo
	TAP_FRAMES = 16384, TAPS = 4
};

// ---- Clips
enum ClipKind { CLIP_WHOLE, CLIP_MEMORY, CLIP_FILE };        // todo en pcm; paquetes en memoria; paquetes en el archivo
struct SharedSetup { VorbisSetup* setup; uint64_t hash; uint32_t users; };
struct ClipData                      // lo que suena, aparte del objeto: lo sostienen el clip y sus voces
{
	int32_t users;
	uint32_t kind, channels, frequency, frames, loop_frames;     // loop_frames: vuelta con bucle; frames si no hay otra
	int16_t* pcm; uint32_t pcm_frames;                           // entero o solo el principio
	SharedSetup* setup;
	uint8_t* packed; uint32_t packed_size;                       // paquetes; NULL si van en el archivo
	uint32_t file, file_at;
	uint32_t* index; uint32_t index_count, packets;              // parejas de muestra y posición, una cada 64 paquetes
};
struct AudioClip : MuseAudioClip { ClipData* data; float length; int32_t load_type; bool ambisonic, background; bool pending; uint32_t retry; };   // pending: no cupo al cargar
void clip_retry(AudioClip* clip);                                // hilo principal: vuelve a leer el que no cupo
ClipData* clip_load(const MuseSeries* series, int32_t resource, bool from_file, const char** error);   // hilo de carga
void clip_retain(ClipData* data);
void clip_release(ClipData* data);
void audio_clip_types();

// ---- Flujos
struct Chunk { int32_t state; uint32_t number; uint8_t* data; const ClipData* clip; };
struct Stream
{
	ClipData* clip;
	int16_t* ring;
	uint32_t origin, lap;                                        // muestra del clip que abre el anillo; muestras por vuelta
	uint32_t written; int32_t read;                              // cuentan desde origin sin volver a cero; read puede ir por delante
	bool dead, failed;
	// Solo del descodificador
	bool located, waiting;
	uint32_t target, frame, skip, packet, offset, previous_offset, previous_half, sample;
	VorbisState* overlap;
	Chunk chunks[2];
	uint8_t* scratch;
};
Stream* stream_new(ClipData* clip, uint32_t from, uint32_t lap);
void stream_drop(Stream* stream);
void streams_open();
void streams_close();
struct StreamStats { uint32_t packets, streams; uint64_t busy_us, frames; };
extern StreamStats stream_stats;

// ---- Voces
enum VoiceState { VOICE_FREE, VOICE_START, VOICE_PLAYING, VOICE_ENDED };       // libre y empezar los pone el principal; los otros, el mezclador
enum VoiceWant { VOICE_RUN, VOICE_PAUSE, VOICE_STOP };
struct Mark { uint32_t block, at; float fraction, step; };       // dónde estaba la voz al empezar ese bloque
struct Voice
{
	int32_t state, want;
	uint32_t serial;
	MuseId owner, clip_id;
	bool one_shot;
	ClipData* clip; Stream* stream;
	uint32_t start, lap, delay, order;
	uint32_t replaces;                                           // voz a la que sustituye cuando tenga datos (salto a mitad)
	// Mandos: los cambia el principal en cualquier momento
	float gain[2], step;
	int32_t loop, priority, tap;
	float one_shot_scale;
	float send[2]; int32_t ducked;                               // lo que manda al atenuador; si el atenuador la baja
	// Solo del mezclador
	uint32_t at, fraction, end_block, turn;
	float now[2];
	bool held, fresh, dismissed;
	Mark marks[AUDIO_MARKS];
};
struct VoiceSetup { MuseId owner, clip_id; ClipData* clip; uint32_t start, delay, replaces; bool one_shot, loop, paused; float gain[2], send[2], step, scale; int32_t priority, tap, ducked; };
extern pthread_mutex_t voices_lock;
extern Voice voices[AUDIO_SLOTS];
struct VoicesLock { VoicesLock() { pthread_mutex_lock(&voices_lock); } ~VoicesLock() { pthread_mutex_unlock(&voices_lock); } };
// Con voices_lock tomado. Una referencia deja de valer cuando la voz terminó de oírse.
uint32_t voice_start(const VoiceSetup* setup);                   // 0 si no hay sitio
Voice* voice_get(uint32_t reference);
double voice_position(const Voice* voice);                       // muestras del clip ya oídas
bool voice_heard_out(const Voice* voice);                        // terminó y ya sonó su último bloque
void voices_collect();                                           // recoge las que terminaron

// ---- Mezcla y salida
struct AudioConfig { int32_t speaker_mode, buffer, rate, real, virtual_voices; };
extern AudioConfig audio_config;
void mixer_open();                                               // tablas y estado a cero
void mixer_block(float* out, uint32_t block);                    // 256 parejas izquierda y derecha
void mixer_control(bool paused, bool listener);
double mixer_dsp_time(double clock);                             // segundos de mezcla sin contar las pausas
// Atenuador: baja unas voces según lo fuerte que suenen otras. Solo hay uno; niveles en decibelios.
struct Duck { float threshold, slope, knee, makeup, attack, release; };        // slope: 1/razón - 1; attack y release: parte que se anda en un bloque
void mixer_duck(const Duck* duck);                               // hilo principal; NULL lo quita
void output_open();
void output_close();
extern double output_idle;                                       // sin salida abierta, el reloj y los bloques recogidos salen de aquí
double output_clock();                                           // muestras a 48 kHz ya oídas desde que se abrió; continua y nunca retrocede
uint32_t output_played();                                        // bloques recogidos por la consola
struct MixerStats { uint32_t blocks, starved, most_voices, longest_us; uint64_t busy_us; };
extern MixerStats mixer_stats;
extern void (*output_tap)(uint32_t block, const float* frame);   // para las pruebas: cada bloque entregado, seis canales
// Lo último mezclado, para los espectros. tap -1: la mezcla entera.
int32_t tap_of(MuseId owner);
void tap_read(int32_t tap, int32_t channel, float* to, uint32_t count);

// ---- AudioMixer: el volumen de cada grupo y un atenuador con sus envíos. Los demás efectos y el tono no están hechos.
struct MixerGuid { uint32_t word[4]; bool operator==(const MixerGuid& o) const { return memcmp(word, o.word, sizeof(word)) == 0; } };
struct MixerGroup : MuseObject { MuseId mixer; MixerGuid guid; MuseArray<MuseId> children; };
struct GroupPath { float gain, send; bool ducked; };             // de un grupo a la salida: volumen, parte que va al atenuador, si pasa por él
void groups_types();
GroupPath group_path(MuseId group);                              // 1, 0 y false sin grupo

// ---- Fuentes
struct AudioSource : MuseAudioSource { uint32_t start; float spatial; bool paused, live; MuseId group; GroupPath path; };
void source_types();
void sources_phase();                                            // ganancias, playing y voces terminadas
void sources_stop_clip(ClipData* data);
void sources_stop_all();
void sources_visit(MuseVisitor* visitor);
void sources_regroup();                                          // cambió algún valor de un AudioMixer

template<class T> inline T atomic_get(const T* p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
template<class T> inline void atomic_put(T* p, T v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }
