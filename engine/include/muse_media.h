// Animación, partículas y sonido. Solo se fija aquí lo que otros módulos necesitan; se escriben en la ronda posterior.
#pragma once
#include <stdint.h>
struct MuseObject;
uint32_t muse_audio_clip_bytes(const MuseObject* clip);   // memoria del sonido, descodificado o empaquetado
#include "muse_scene.h"
#include "muse_value.h"

// ---- Sonido. Mezcla siempre su propio hilo; el juego manda órdenes por una cola y lee una foto de la posición.
struct MuseAudioClip : MuseObject { int32_t channels, frequency; uint32_t samples; int32_t load_state; uint32_t resource_series; int32_t resource; };
struct MuseAudioSource : MuseBehaviour { MuseId clip; float volume, pitch, pan; bool loop, mute, play_on_awake, playing; int32_t priority, voice; };
// Muestras reproducidas: sale de los bloques que ya recogió la consola, interpoladas con el reloj de la CPU; nunca retrocede.
double muse_audio_source_time(const MuseAudioSource* source);
double muse_audio_dsp_time();

// ---- Animación. Escribe por muse_plan_find en los guiones y por MuseTypeInfo en los nativos.
struct MuseAnimator : MuseBehaviour { MuseId controller, avatar; float speed; int32_t update_mode, culling_mode; void* graph; };
void muse_animator_update(float delta, bool fixed);
// Propiedad de un ParticleSystem animada por un clip. attribute: CRC32 de su ruta ("EmissionModule.rateOverTime.scalar"). Lee o escribe
// un número; false si no la conoce. La define partículas.
bool muse_particle_property(MuseId system, uint32_t attribute, float* value, bool write);

// ---- Física. Los datos solo traen cajas 3D: hay rayos contra ellas y no hay simulación. physics no está en MUSE_MODULES.
struct MuseCollider : MuseComponent { bool enabled, trigger; MuseId material; };
struct MuseBoxCollider : MuseCollider { MuseVector3 size, center; };
extern const MuseModule muse_module_physics __attribute__((weak));
