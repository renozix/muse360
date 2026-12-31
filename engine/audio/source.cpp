// AudioSource, AudioListener, AudioSettings y el módulo. Los datos del juego son 2D: la mezcla espacial, el efecto Doppler y la
// reverberación no están hechos.
#include "audio.h"
#include <math.h>

namespace
{
float master = 1;                                           // AudioManager.m_Volume
int32_t listeners;

float clamp01(float v) { return v > 0 ? (v < 1 ? v : 1) : 0; }
void gains_of(const AudioSource* s, float scale, float* gain, float* send)
{
	// Balance: el lado contrario baja en línea recta. Una fuente centrada sale a su nivel por los dos altavoces, también en mono.
	const float v = s->mute ? 0 : s->volume * scale * master, left = v * (s->pan > 0 ? 1 - s->pan : 1), right = v * (s->pan < 0 ? 1 + s->pan : 1);
	gain[0] = left * s->path.gain; gain[1] = right * s->path.gain;
	send[0] = left * s->path.send; send[1] = right * s->path.send;
}
float step_of(const AudioSource* s, const ClipData* d)
{
	if (s->pitch < 0) muse_warn_once("AudioSource.pitch negativo no se admite: la fuente se queda quieta", NULL);
	return s->pitch > 0 ? s->pitch * (float)d->frequency / AUDIO_RATE : 0;
}
void setup_of(const AudioSource* s, MuseId clip, ClipData* data, float scale, VoiceSetup* v)
{
	memset(v, 0, sizeof(*v));
	v->owner = s->id; v->clip_id = clip; v->clip = data; v->scale = scale; v->priority = s->priority; v->tap = -1;
	v->step = step_of(s, data);
	gains_of(s, scale, v->gain, v->send);
	v->ducked = s->path.ducked;
}
// Lleva los mandos de la fuente a sus voces.
void refresh(const AudioSource* s)
{
	VoicesLock lock;
	for (uint32_t i = 0; i < AUDIO_SLOTS; i++)
	{
		Voice& v = voices[i];
		if (v.owner != s->id || v.state == VOICE_FREE) continue;
		float gain[2], send[2];
		gains_of(s, v.one_shot_scale, gain, send);
		v.gain[0] = gain[0]; v.gain[1] = gain[1];
		v.send[0] = send[0]; v.send[1] = send[1]; v.ducked = s->path.ducked;
		v.step = step_of(s, v.clip);
		if (!v.one_shot) atomic_put(&v.loop, (int32_t)s->loop);
	}
}
void want(const AudioSource* s, int32_t to, bool main, bool one_shots)
{
	for (uint32_t i = 0; i < AUDIO_SLOTS; i++)
	{
		Voice& v = voices[i];
		if (v.owner == s->id && v.state != VOICE_FREE && v.want != VOICE_STOP && (v.one_shot ? one_shots : main)) atomic_put(&v.want, to);
	}
}
void stop(AudioSource* s, bool one_shots)
{
	VoicesLock lock;
	want(s, VOICE_STOP, true, one_shots);
	s->voice = 0; s->start = 0; s->paused = false; s->playing = false;
}
const AudioClip* sound_of(MuseId id)
{
	const AudioClip* c = muse_ref<AudioClip>(id);
	return c && c->data ? c : NULL;
}
void play(AudioSource* s, uint32_t delay)
{
	if (!s->live) { muse_warn_once("AudioSource.Play en una fuente desactivada", NULL); return; }
	if (AudioClip* late = muse_ref<AudioClip>(s->clip)) clip_retry(late);
	const AudioClip* c = sound_of(s->clip);
	VoicesLock lock;
	if (s->paused)
	{
		want(s, VOICE_RUN, true, true);
		s->paused = false;
		if (voice_get((uint32_t)s->voice)) return;
	}
	if (c == NULL) return;
	want(s, VOICE_STOP, true, false);
	VoiceSetup v;
	setup_of(s, c->id, c->data, 1, &v);
	v.start = s->start < c->data->frames ? s->start : 0; v.delay = delay; v.loop = s->loop;
	s->voice = (int32_t)voice_start(&v);
	s->start = 0; s->playing = s->voice != 0;
}
bool playing(const AudioSource* s)
{
	if (s->paused) return false;
	if (voice_get((uint32_t)s->voice)) return true;
	for (uint32_t i = 0; i < AUDIO_SLOTS; i++) if (voices[i].owner == s->id && voices[i].one_shot && voices[i].want != VOICE_STOP && voices[i].state != VOICE_FREE && !voice_heard_out(&voices[i])) return true;
	return false;
}
// Salto con la fuente sonando: otra voz sustituye a la primera en cuanto tenga datos, y entra donde le toque por el tiempo pasado.
// C# lo llama también desde otros hilos: usa lo que sostiene la voz y no la tabla de objetos.
void seek(AudioSource* s, uint32_t to)
{
	VoicesLock lock;
	Voice* old = voice_get((uint32_t)s->voice);
	if (old == NULL) { s->start = to; return; }
	if (to >= old->clip->frames) { muse_warn_once("AudioSource: posicion fuera del clip", NULL); return; }
	VoiceSetup v;
	setup_of(s, old->clip_id, old->clip, 1, &v);
	v.start = to; v.loop = s->loop; v.paused = s->paused; v.tap = old->tap;
	const uint32_t before = atomic_get(&old->replaces);
	v.replaces = before ? before : (uint32_t)s->voice;
	const uint32_t next = voice_start(&v);
	if (next == 0) return;
	old->tap = -1;
	if (before) atomic_put(&old->want, (int32_t)VOICE_STOP);
	s->voice = (int32_t)next;
}
double position(const AudioSource* s)
{
	VoicesLock lock;
	const Voice* v = voice_get((uint32_t)s->voice);
	return v ? voice_position(v) : (double)s->start;
}

// ---- AudioSource en los datos
void construct_source(MuseObject* o) { AudioSource* s = (AudioSource*)o; s->volume = s->pitch = s->path.gain = 1; s->priority = 128; s->play_on_awake = true; }
uint32_t read_curve(MuseReader* r, float* last)
{
	const uint32_t n = muse_read_count(r, 28);
	for (uint32_t i = 0; i < n; i++) { muse_read_f32(r); *last = muse_read_f32(r); muse_read_bytes(r, 20); }
	muse_read_align(r);
	muse_read_bytes(r, 12);
	return n;
}
bool read_source(MuseObject* o, MuseReader* r)
{
	AudioSource* s = (AudioSource*)o;
	muse_behaviour_read(s, r);
	s->group = muse_read_reference(r);
	s->clip = muse_read_reference(r);
	s->play_on_awake = muse_read_bool(r); muse_read_align(r);
	s->volume = clamp01(muse_read_f32(r)); s->pitch = muse_read_f32(r);
	s->loop = muse_read_bool(r); s->mute = muse_read_bool(r); muse_read_bool(r); muse_read_bool(r); muse_read_align(r);
	s->priority = muse_read_i32(r);
	muse_read_f32(r); muse_read_f32(r); muse_read_f32(r);    // Doppler y distancias
	s->pan = muse_read_f32(r);
	muse_read_i32(r);
	muse_read_bool(r); muse_read_bool(r); muse_read_bool(r); muse_read_align(r);
	float unused = 0;
	read_curve(r, &unused); read_curve(r, &s->spatial); read_curve(r, &unused); read_curve(r, &unused);
	if (s->spatial > 0) muse_warn_once("AudioSource 3D: suena como 2D", NULL);
	return !r->failed;
}
void clone_source(MuseObject* to, const MuseObject* from, const MuseRemap* remap)
{
	AudioSource* a = (AudioSource*)to; const AudioSource* b = (const AudioSource*)from;
	a->clip = muse_remap(remap, b->clip); a->volume = b->volume; a->pitch = b->pitch; a->pan = b->pan; a->loop = b->loop; a->mute = b->mute;
	a->play_on_awake = b->play_on_awake; a->priority = b->priority; a->spatial = b->spatial; a->group = muse_remap(remap, b->group);
}
void activate_source(MuseObject* o, bool active)
{
	AudioSource* s = (AudioSource*)o;
	s->path = group_path(s->group);
	s->live = active;
	if (!active) stop(s, true);
	else if (s->play_on_awake && s->clip) play(s, 0);
}
void visit_source(MuseObject* o, MuseVisitor* v) { muse_visit(v, ((AudioSource*)o)->clip); muse_visit(v, ((AudioSource*)o)->group); }
void destruct_source(MuseObject* o) { stop((AudioSource*)o, true); }
MuseTypeInfo source_type = { MUSE_CLASS_AudioSource, "AudioSource", NULL, sizeof(AudioSource), MUSE_TYPE_COMPONENT | MUSE_TYPE_ENABLED, "UnityEngine.AudioModule", "UnityEngine", 0xb2ae8766e6b79234ull,
	construct_source, read_source, NULL, clone_source, activate_source, visit_source, destruct_source };

// ---- AudioListener y AudioManager
struct Listener : MuseBehaviour { bool counted; };
bool read_listener(MuseObject* o, MuseReader* r) { muse_behaviour_read((Listener*)o, r); return !r->failed; }
void clone_listener(MuseObject*, const MuseObject*, const MuseRemap*) {}
void activate_listener(MuseObject* o, bool active)
{
	Listener* l = (Listener*)o;
	if (l->counted == active) return;
	l->counted = active; listeners += active ? 1 : -1;
	if (listeners > 1) muse_warn_once("mas de un AudioListener activo", NULL);
}
void destruct_listener(MuseObject* o) { activate_listener(o, false); }
MuseTypeInfo listener_type = { MUSE_CLASS_AudioListener, "AudioListener", NULL, sizeof(Listener), MUSE_TYPE_COMPONENT | MUSE_TYPE_ENABLED, "UnityEngine.AudioModule", "UnityEngine", 0x728d40ba2834c642ull,
	NULL, read_listener, NULL, clone_listener, activate_listener, NULL, destruct_listener };

bool each_group(MuseObject* o, void*)
{
	AudioSource* s = (AudioSource*)o;
	const GroupPath p = group_path(s->group);
	if (p.gain != s->path.gain || p.send != s->path.send || p.ducked != s->path.ducked) { s->path = p; refresh(s); }
	return true;
}
bool each_playing(MuseObject* o, void*) { AudioSource* s = (AudioSource*)o; s->playing = playing(s); return true; }
AudioSource* self_source(Il2CppObject* self) { return muse_self<AudioSource>(self); }
}

void source_types()
{
	source_type.base = listener_type.base = muse_type_by_id(MUSE_CLASS_Behaviour);
	muse_type_register(&source_type);
	muse_type_register(&listener_type);
}
void sources_phase()
{
	mixer_control(!muse_settings.run_in_background && !muse_Application_get_isFocused(), listeners > 0);
	VoicesLock lock;
	voices_collect();
	muse_object_each(MUSE_CLASS_AudioSource, each_playing, NULL);
}
void sources_regroup() { muse_object_each(MUSE_CLASS_AudioSource, each_group, NULL); }
void sources_stop_clip(ClipData* data)
{
	VoicesLock lock;
	for (uint32_t i = 0; i < AUDIO_SLOTS; i++) if (voices[i].state != VOICE_FREE && voices[i].clip == data) atomic_put(&voices[i].want, (int32_t)VOICE_STOP);
}
void sources_stop_all()
{
	VoicesLock lock;
	for (uint32_t i = 0; i < AUDIO_SLOTS; i++) if (voices[i].state != VOICE_FREE) atomic_put(&voices[i].want, (int32_t)VOICE_STOP);
}
// Un PlayOneShot no deja el clip en ningún objeto: sin esto, la limpieza lo soltaría a medio sonar.
void sources_visit(MuseVisitor* visitor)
{
	for (uint32_t i = 0; i < AUDIO_SLOTS; i++) if (voices[i].state != VOICE_FREE && voices[i].want != VOICE_STOP) muse_visit(visitor, voices[i].clip_id);
}

double muse_audio_source_time(const MuseAudioSource* source) { return position((const AudioSource*)source); }
double muse_audio_dsp_time() { VoicesLock lock; return mixer_dsp_time(output_clock()); }

// ---- AudioSource en C#
Il2CppObject* muse_AudioSource_get_clip(Il2CppObject* self) { return muse_managed_id(self_source(self)->clip); }
void muse_AudioSource_set_clip(Il2CppObject* self, Il2CppObject* value)
{
	AudioSource* s = self_source(self);
	const MuseId id = muse_id(muse_argument<MuseObject>(value));
	if (id == s->clip) return;
	stop(s, false);
	s->clip = id;
}
void muse_AudioSource_PlayHelper(Il2CppObject* self, uint64_t delay)
{
	// El retraso va en muestras a 44100 por segundo, sea cual sea la salida.
	const uint64_t frames = delay * AUDIO_RATE / 44100;
	play(self_source(self), frames > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)frames);
}
void muse_AudioSource_PlayOneShotHelper(Il2CppObject* self, Il2CppObject* clip, float scale)
{
	AudioSource* s = self_source(self);
	AudioClip* c = muse_argument<AudioClip>(clip);
	if (c != NULL) clip_retry(c);
	if (c == NULL || c->data == NULL) return;
	if (!s->live) { muse_warn_once("AudioSource.PlayOneShot en una fuente desactivada", NULL); return; }
	VoiceSetup v;
	setup_of(s, c->id, c->data, scale, &v);
	v.one_shot = true;
	VoicesLock lock;
	voice_start(&v);
	if (!s->paused) s->playing = true;
}
void muse_AudioSource_Pause(Il2CppObject* self)
{
	AudioSource* s = self_source(self);
	VoicesLock lock;
	if (!playing(s)) return;
	want(s, VOICE_PAUSE, true, true);
	s->paused = true; s->playing = false;
}
void muse_AudioSource_UnPause(Il2CppObject* self)
{
	AudioSource* s = self_source(self);
	VoicesLock lock;
	if (!s->paused) return;
	want(s, VOICE_RUN, true, true);
	s->paused = false; s->playing = playing(s);
}
void muse_AudioSource_Stop(Il2CppObject* self, bool one_shots) { stop(self_source(self), one_shots); }
bool muse_AudioSource_get_isPlaying(Il2CppObject* self) { const AudioSource* s = self_source(self); VoicesLock lock; return playing(s); }
float muse_AudioSource_get_time(Il2CppObject* self)
{
	const AudioSource* s = self_source(self);
	const AudioClip* c = sound_of(s->clip);
	return c ? (float)(position(s) / c->data->frequency) : 0;
}
int32_t muse_AudioSource_get_timeSamples(Il2CppObject* self) { return (int32_t)position(self_source(self)); }
void muse_AudioSource_set_timeSamples(Il2CppObject* self, int32_t value)
{
	AudioSource* s = self_source(self);
	if (value < 0) { muse_warn_once("AudioSource: posicion fuera del clip", NULL); return; }
	seek(s, (uint32_t)value);
}
float muse_AudioSource_get_volume(Il2CppObject* self) { return self_source(self)->volume; }
void muse_AudioSource_set_volume(Il2CppObject* self, float value) { AudioSource* s = self_source(self); s->volume = clamp01(value); refresh(s); }
float muse_AudioSource_GetPitch(Il2CppObject* self) { return self_source(self)->pitch; }
void muse_AudioSource_SetPitch(Il2CppObject* self, float value) { AudioSource* s = self_source(self); s->pitch = value; refresh(s); }
bool muse_AudioSource_get_mute(Il2CppObject* self) { return self_source(self)->mute; }
void muse_AudioSource_set_mute(Il2CppObject* self, bool value) { AudioSource* s = self_source(self); s->mute = value; refresh(s); }
void muse_AudioSource_set_loop(Il2CppObject* self, bool value) { AudioSource* s = self_source(self); s->loop = value; refresh(s); }
void muse_AudioSource_set_spatialBlend(Il2CppObject* self, float value) { self_source(self)->spatial = clamp01(value); if (value > 0) muse_warn_once("AudioSource 3D: suena como 2D", NULL); }
Il2CppObject* muse_AudioSource_get_outputAudioMixerGroup(Il2CppObject* self) { return muse_managed_id(self_source(self)->group); }
void muse_AudioSource_set_outputAudioMixerGroup(Il2CppObject* self, Il2CppObject* value)
{
	AudioSource* s = self_source(self);
	s->group = muse_id(muse_argument<MuseObject>(value));
	s->path = group_path(s->group);
	refresh(s);
}
void muse_AudioSource_set_playOnAwake(Il2CppObject* self, bool value) { self_source(self)->play_on_awake = value; }

// ---- AudioSettings
void muse_AudioSettings_GetConfiguration_Injected(MuseAudioConfiguration* c)
{
	c->speakerMode = audio_config.speaker_mode; c->dspBufferSize = audio_config.buffer; c->sampleRate = audio_config.rate;
	c->numRealVoices = audio_config.real; c->numVirtualVoices = audio_config.virtual_voices;
}
// La consola mezcla siempre a 48 kHz en bloques de 256: la frecuencia y el búfer se guardan y se devuelven, y nada más.
bool muse_AudioSettings_SetConfiguration_Injected(MuseAudioConfiguration* c)
{
	if (c->numRealVoices < 1 || c->numVirtualVoices < c->numRealVoices) { muse_warn_once("AudioSettings.Reset con voces no validas", NULL); return false; }
	sources_stop_all();                                      // como en Unity: al reiniciar el sonido callan todas las fuentes
	audio_config.speaker_mode = c->speakerMode; audio_config.buffer = c->dspBufferSize; audio_config.real = c->numRealVoices; audio_config.virtual_voices = c->numVirtualVoices;
	muse_guard("AudioSettings.OnAudioConfigurationChanged", [&] { muse_call_AudioSettings_InvokeOnAudioConfigurationChanged(false); });
	return true;
}

// ---- Módulo
namespace
{
bool init()
{
	audio_clip_types();
	source_types();
	groups_types();
	mixer_open();
	muse_unload_add_roots(sources_visit);
	return true;
}
bool settings()
{
	MuseReader r;
	if (muse_settings_read(11, &r))
	{
		master = muse_read_f32(&r);
		muse_read_f32(&r); muse_read_f32(&r);
		const int32_t speakers = muse_read_i32(&r), rate = muse_read_i32(&r), buffer = muse_read_i32(&r), virtual_voices = muse_read_i32(&r), real = muse_read_i32(&r);
		muse_free(muse_read_string(&r, MUSE_MEM_AUDIO)); muse_free(muse_read_string(&r, MUSE_MEM_AUDIO));
		muse_read_bool(&r); muse_read_bool(&r); muse_read_align(&r); muse_read_i32(&r);
		if (!muse_read_done(&r)) return false;
		audio_config.speaker_mode = speakers; audio_config.buffer = buffer; audio_config.virtual_voices = virtual_voices; audio_config.real = real;
		(void)rate;                                           // 0 en los datos: la del aparato, que aquí es siempre 48000
	}
	output_open();
	return true;
}
void phase(int p) { if (p == MUSE_PHASE_AUDIO) sources_phase(); }
void report()
{
	const MixerStats& m = mixer_stats; const StreamStats& s = stream_stats;
	MUSE_LOG("sonido: bloques=%u us_medio=%u us_mayor=%u voces_mayor=%u faltas=%u", (unsigned)m.blocks, (unsigned)(m.blocks ? m.busy_us / m.blocks : 0), (unsigned)m.longest_us, (unsigned)m.most_voices, (unsigned)m.starved);
	MUSE_LOG("sonido: flujos=%u paquetes=%u muestras=%llu us=%llu memoria_kb=%u", (unsigned)s.streams, (unsigned)s.packets, (unsigned long long)s.frames, (unsigned long long)s.busy_us, (unsigned)(muse_memory_used(MUSE_MEM_AUDIO) >> 10));
}
void shutdown()
{
	output_close();
	{
		VoicesLock lock;
		for (uint32_t i = 0; i < AUDIO_SLOTS; i++)
		{
			Voice& v = voices[i];
			if (v.state == VOICE_FREE) continue;
			stream_drop(v.stream); clip_release(v.clip);
			v.stream = NULL; v.clip = NULL; v.state = VOICE_FREE;
		}
	}
	streams_close();
}
}
extern const MuseModule muse_module_audio;
const MuseModule muse_module_audio = { "audio", init, settings, phase, report, shutdown };
