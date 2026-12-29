// Fuentes por el C# de Unity ya convertido. Primero la mezcla bloque a bloque, sin hilo, contra valores calculados aquí;
// después la salida de verdad: reloj, saltos, pausa y bloques entregados.
#include "render/tests/common.h"
#include "audio/audio.h"
#include "data/data.h"
#include "xsdk/thread.h"
#include <stdlib.h>
#include <vector>

static const double TAU = 6.283185307179586;
static float out[512] __attribute__((aligned(16)));
static uint32_t block;
static void mix(uint32_t n = 1) { while (n--) { mixer_block(out, block); output_idle = (double)block * 256; block++; } }
// Mezcla n bloques y guarda el resultado. El reloj queda a mitad del último.
static std::vector<float> mixed(uint32_t n) { std::vector<float> v; while (n--) { mix(); v.insert(v.end(), out, out + 512); } return v; }
static void drain() { sources_stop_all(); mix(4); voices_collect(); }

static Il2CppObject* clip_new(const std::vector<float>& data, int32_t channels, int32_t rate)
{
	int32_t frames = (int32_t)data.size() / channels, from = 0;
	bool stream = false;
	void* args[] = { text("prueba"), &frames, &channels, &rate, &stream };
	Il2CppObject* c = invoke_on(engine_class("AudioClip"), NULL, "Create", "String,Int32,Int32,Int32,Boolean", args);
	if (c == NULL) return NULL;
	Il2CppArray* a = new_array<float>(il2cpp_class_from_name(il2cpp_get_corlib(), "System", "Single"), (uint32_t)data.size(), data.data());
	void* set[] = { a, &from };
	Il2CppObject* ok = invoke_on(engine_class("AudioClip"), c, "SetData", "Single[],Int32", set);
	CHECK("SetData", value<bool>(ok));
	return c;
}
static std::vector<float> sine(double hz, int32_t rate, uint32_t frames, int32_t channels, float amplitude)
{
	std::vector<float> v;
	for (uint32_t i = 0; i < frames; i++) for (int32_t c = 0; c < channels; c++) v.push_back((float)(amplitude * sin(TAU * hz * i / rate + c)));
	return v;
}
static float s16(float v) { return (float)(int)(v * 32768.0f + (v < 0 ? -0.5f : 0.5f)) / 32768.0f; }
struct Node { Il2CppObject *object, *source; AudioSource* s; };
static Node node()
{
	Node n;
	n.object = make("UnityEngine", "GameObject");
	MuseGameObject* g = (MuseGameObject*)muse_native(n.object);
	n.s = (AudioSource*)muse_component_add(g, engine_class("AudioSource"));
	n.source = muse_managed(n.s);
	return n;
}
static int32_t samples_of(const Node& n) { return muse_AudioSource_get_timeSamples(n.source); }
static bool is_playing(const Node& n) { return muse_AudioSource_get_isPlaying(n.source); }
static void play(const Node& n) { call(n.source, "Play"); }

static void exact()
{
	const std::vector<float> d = sine(440, 48000, 48000, 2, 0.5f);
	Node n = node();
	CHECK("valores de una fuente nueva", n.s->volume == 1 && n.s->pitch == 1 && n.s->priority == 128 && !is_playing(n));
	Il2CppObject* c = clip_new(d, 2, 48000);
	CHECK("clip nuevo", muse_AudioClip_get_samples(c) == 48000 && muse_AudioClip_get_channels(c) == 2 && muse_AudioClip_get_loadState(c) == 2);
	NEAR("longitud", muse_AudioClip_get_length(c), 1);
	call(n.source, "set_clip", "AudioClip", c);
	play(n);
	CHECK("suena al pedirlo", is_playing(n) && samples_of(n) == 0);
	std::vector<float> v = mixed(10);
	float worst = 0;
	for (size_t i = 0; i < v.size(); i++) worst = fmaxf(worst, fabsf(v[i] - s16(d[i])));
	CHECK("48 kHz sale como entro", worst == 0);
	CHECK("posicion en el bloque 9", samples_of(n) == 9 * 256);
	output_idle += 100;
	CHECK("posicion dentro del bloque", samples_of(n) == 9 * 256 + 100);
	float half = 0.5f;
	call(n.source, "set_volume", "Single", &half);
	v = mixed(2);
	worst = 0;
	for (size_t i = 0; i < 256; i++) worst = fmaxf(worst, fabsf(v[2 * i] - s16(d[2 * (2560 + i)]) * (1 - 0.5f * i / 256)));
	for (size_t i = 512; i < 1024; i++) worst = fmaxf(worst, fabsf(v[i] - s16(d[5120 + i]) * 0.5f));
	CHECK("el volumen cambia en rampa de un bloque", worst < 1e-6f);
	call(n.source, "Pause");
	CHECK("en pausa no suena", !is_playing(n));
	mix(3);
	const int32_t held = samples_of(n);
	v = mixed(3);
	worst = 0; for (float x : v) worst = fmaxf(worst, fabsf(x));
	CHECK("en pausa se queda quieta y callada", samples_of(n) == held && held == 13 * 256 && worst == 0);
	call(n.source, "UnPause");
	v = mixed(2);
	worst = 0; for (size_t i = 512; i < 1024; i++) worst = fmaxf(worst, fabsf(v[i] - s16(d[2 * 13 * 256 + i]) * 0.5f));
	CHECK("sigue donde estaba", is_playing(n) && worst < 1e-6f && samples_of(n) == 14 * 256);
	int32_t to = 30000;
	call(n.source, "set_timeSamples", "Int32", &to);
	CHECK("el salto se lee en el acto", samples_of(n) == 30000);
	v = mixed(2);
	worst = 0; for (size_t i = 512; i < 1024; i++) worst = fmaxf(worst, fabsf(v[i] - s16(d[60000 + i]) * 0.5f));
	CHECK("salto a mitad", worst < 1e-6f && samples_of(n) == 30256);
	call(n.source, "Stop");
	CHECK("parada", !is_playing(n) && samples_of(n) == 0);
	v = mixed(2);
	CHECK("se despide en un bloque", v[0] != 0 && fabsf(v[511]) < 0.01f && v[512] == 0 && v[1023] == 0);
	to = 47900;
	call(n.source, "set_timeSamples", "Int32", &to);
	CHECK("posicion con la fuente parada", samples_of(n) == 47900);
	play(n);
	v = mixed(1);
	CHECK("empieza donde se le dijo y acaba en silencio", v[2] == s16(d[2 * 47901]) * 0.5f && v[198] == s16(d[2 * 47999]) * 0.5f && v[200] == 0 && is_playing(n));
	mix(3);
	CHECK("termina sola", !is_playing(n) && samples_of(n) == 0);
	drain();

	// Balance y silencio
	n.s->pan = 0.25f;
	call(n.source, "set_volume", "Single", &(half = 1));
	play(n);
	v = mixed(1);
	CHECK("balance", fabsf(v[20] - s16(d[20]) * 0.75f) < 1e-6f && v[21] == s16(d[21]));
	n.s->pan = 0;
	bool yes = true;
	call(n.source, "set_mute", "Boolean", &yes);
	v = mixed(2);
	CHECK("silenciada sigue avanzando", v[600] == 0 && samples_of(n) == 512 && is_playing(n));
	drain();
	muse_object_destroy_now(n.s->game_object, false);
	drain();
}

static void resample()
{
	// 44100 a 48000, mono: contra la senoide exacta en cada instante.
	const std::vector<float> d = sine(1000, 44100, 44100, 1, 0.5f);
	Node n = node();
	Il2CppObject* c = clip_new(d, 1, 44100);
	call(n.source, "set_clip", "AudioClip", c);
	play(n);
	std::vector<float> v = mixed(80);
	float worst = 0, sides = 0;
	for (size_t i = 16; i < v.size() / 2; i++) { worst = fmaxf(worst, fabsf(v[2 * i] - 0.5f * (float)sin(TAU * 1000 * i / 48000))); sides = fmaxf(sides, fabsf(v[2 * i] - v[2 * i + 1])); }
	MUSE_LOG("remuestreo 44100 a 48000, 1 kHz: error mayor %g", (double)worst);
	CHECK("remuestreo", worst < 5e-4f && sides == 0);
	CHECK("posicion en muestras del clip", abs(samples_of(n) - (int32_t)(79 * 256 * 44100.0 / 48000)) <= 1);
	float pitch = 1.5f;
	call(n.source, "set_pitch", "Single", &pitch);
	const int32_t before = samples_of(n);
	mix(11);
	CHECK("el tono cambia el paso", abs(samples_of(n) - before - (int32_t)((1 + 1.5 * 10) * 256 * 44100.0 / 48000)) <= 2);
	drain();
	// Vuelta sin corte: 441 ciclos justos.
	bool yes = true;
	call(n.source, "set_pitch", "Single", &(pitch = 1));
	call(n.source, "set_loop", "Boolean", &yes);
	int32_t to = 43900;
	call(n.source, "set_timeSamples", "Int32", &to);
	play(n);
	v = mixed(8);
	worst = 0;
	for (size_t i = 16; i < v.size() / 2; i++) worst = fmaxf(worst, fabsf(v[2 * i] - 0.5f * (float)sin(TAU * 1000 * (43900 / 44100.0 + i / 48000.0))));
	MUSE_LOG("vuelta: error mayor %g", (double)worst);
	CHECK("la vuelta no se nota", worst < 5e-4f && is_playing(n) && samples_of(n) < 2000);
	drain();
	muse_object_destroy_now(n.s->game_object, false);
	drain();
}

static void many()
{
	// Cada clip es una constante distinta: la suma dice quién suena.
	Node n = node();
	Il2CppObject* clips[3];
	for (int i = 0; i < 3; i++) clips[i] = clip_new(std::vector<float>(48000, (float)(1 << i) / 16), 1, 48000);
	float one = 1, half = 0.5f;
	for (int i = 0; i < 3; i++) call(n.source, "PlayOneShot", "AudioClip,Single", clips[i], i == 2 ? &half : &one);
	std::vector<float> v = mixed(1);
	CHECK("tres a la vez con su volumen", v[100] == (1 + 2 + 2) / 16.0f && is_playing(n));
	const int32_t real = audio_config.real;
	audio_config.real = 1;
	v = mixed(1);
	CHECK("con una sola voz real suena la mas nueva", v[100] == 2 / 16.0f);
	audio_config.real = real;
	for (int i = 0; i < AUDIO_SLOTS; i++) if (voices[i].state != VOICE_FREE && voices[i].clip == ((AudioClip*)muse_native(clips[0]))->data) voices[i].priority = 0;
	audio_config.real = 1;
	mix(1); v = mixed(1);
	CHECK("la prioridad manda", v[100] == 1 / 16.0f);
	audio_config.real = real;
	mix(1);
	muse_object_destroy_now(muse_native(clips[1]), true);
	mix(1); v = mixed(1);
	CHECK("clip destruido: calla solo el suyo", v[100] == 3 / 16.0f);
	const uint32_t before = muse_memory_used(MUSE_MEM_AUDIO);
	mix(3); voices_collect();
	CHECK("y suelta su memoria", muse_memory_used(MUSE_MEM_AUDIO) + 90000 < before);
	bool no = false;
	call(n.source, "set_enabled", "Boolean", &no);
	mix(1); v = mixed(1);
	CHECK("desactivar la fuente la calla", v[100] == 0 && !is_playing(n));
	bool yes = true;
	n.s->play_on_awake = true;
	call(n.source, "set_clip", "AudioClip", clips[0]);
	call(n.source, "set_enabled", "Boolean", &yes);
	v = mixed(1);
	CHECK("playOnAwake al activar", v[100] == 1 / 16.0f && is_playing(n));
	uint64_t delay = 441 * 100;                             // un segundo menos lo que se mezcla
	muse_AudioSource_Stop(n.source, true);
	mix(3);
	muse_AudioSource_PlayHelper(n.source, delay / 100);     // 10 ms: 480 muestras
	v = mixed(3);
	CHECK("Play con retraso", v[2 * 479] == 0 && v[2 * 480] == 1 / 16.0f && samples_of(n) == 512 - 480);
	mixer_control(true, true);
	mix(1);
	const int32_t at = samples_of(n);
	const double dsp = mixer_dsp_time(output_idle);
	mix(5);
	CHECK("sin foco todo se para", out[100] == 0 && samples_of(n) == at + 256 && mixer_dsp_time(output_idle) - dsp < 0.0054);
	mixer_control(false, true);
	v = mixed(3);
	CHECK("y vuelve", v[1100] == 1 / 16.0f && samples_of(n) == at + 256 * 3);
	mixer_control(false, false);
	mix(2);
	CHECK("sin oyente calla y avanza", out[100] == 0 && samples_of(n) == at + 256 * 5);
	mixer_control(false, true);
	drain();
	Il2CppObject* loud = clip_new(std::vector<float>(48000, -0.75f), 1, 48000);
	for (int i = 0; i < 2; i++) call(n.source, "PlayOneShot", "AudioClip,Single", loud, &one);
	v = mixed(1);
	CHECK("la suma se recorta en -1", v[100] == -1 && v[101] == -1);
	MuseAudioConfiguration before_reset, after;
	muse_AudioSettings_GetConfiguration_Injected(&before_reset);
	after = before_reset;
	after.dspBufferSize = 384;
	CHECK("AudioSettings.Reset", muse_AudioSettings_SetConfiguration_Injected(&after) && !is_playing(n));
	mix(1); v = mixed(1);
	muse_AudioSettings_GetConfiguration_Injected(&after);
	CHECK("calla las fuentes y guarda el bufer", v[100] == 0 && after.dspBufferSize == 384 && after.sampleRate == 48000 && after.numRealVoices == before_reset.numRealVoices);
	drain();
	// Coste, con las cuentas del emulador: 64 voces con filtro.
	Il2CppObject* long_clip = clip_new(sine(300, 44100, 44100, 2, 0.01f), 2, 44100);
	for (int i = 0; i < 64; i++) call(n.source, "PlayOneShot", "AudioClip,Single", long_clip, &one);
	mix(1);
	const int64_t from = muse_time_us();
	mix(100);
	MUSE_LOG("64 voces estereo remuestreadas: %d us por bloque de 5333", (int)((muse_time_us() - from) / 100));
	muse_AudioSource_Stop(n.source, true);
	drain();
	muse_object_destroy_now(n.s->game_object, false);
	drain();
}

static void analysis()
{
	Node n = node();
	// Banda 100 de 1024: 100 * 24000 / 1024 Hz.
	Il2CppObject* c = clip_new(sine(100 * 24000.0 / 1024, 48000, 48000, 1, 0.5f), 1, 48000);
	call(n.source, "set_clip", "AudioClip", c);
	float half = 0.5f;
	call(n.source, "set_volume", "Single", &half);
	play(n);
	mix(4);
	std::vector<float> zero(1024, 0.0f);
	Il2CppArray* a = new_array<float>(il2cpp_class_from_name(il2cpp_get_corlib(), "System", "Single"), 1024, zero.data());
	int32_t channel = 0;
	muse_AudioSource_GetSpectrumDataHelper(n.source, a, channel, 0);
	mix(16);
	const float* p = muse_items<float>(a);
	for (int32_t w = 0; w < 6; w++)
	{
		for (int side = 0; side < 2; side++)
		{
			if (side) muse_AudioSource_GetSpectrumDataHelper(n.source, a, channel, w); else muse_AudioListener_GetSpectrumDataHelper(a, channel, w);
			float far = 0;
			for (int i = 0; i < 1024; i++) if (abs(i - 100) > 4) far = fmaxf(far, p[i]);
			if (!(fabsf(p[100] - 0.25f) < 1e-3f && far < 5e-3f)) MUSE_LOG("  ventana %d lado %d: pico %f fuera %f", (int)w, side, (double)p[100], (double)far);
			CHECK("espectro", fabsf(p[100] - 0.25f) < 1e-3f && far < 5e-3f);
		}
	}
	muse_AudioListener_GetOutputDataHelper(a, 0);
	CHECK("ultimas muestras", p[1023] == out[510] && p[768] == out[0]);
	drain();
	muse_object_destroy_now(n.s->game_object, false);
	drain();
}

// ---- Clips de los datos en flujo, con el descodificador en su hilo
static AudioClip* load(uint64_t hash, uint32_t channels, uint32_t rate, uint32_t kind, uint32_t least)
{
	MusePack* p = muse_pack_open(hash);
	AudioClip* found = NULL;
	for (uint32_t s = 0; p && s < p->series_count && !found; s++)
		for (uint32_t i = 0; i < series_extra(&p->series[s])->object_count && !found; i++)
		{
			const ObjectRow row = object_row(&p->series[s], i);
			ObjectBytes b;
			if (row.class_id != 83 || !object_bytes_open(&p->series[s], i, &b)) continue;
			AudioClip* c = (AudioClip*)muse_object_new(muse_type_by_id(83), series_id(&p->series[s], i));
			MuseReader r;
			memset((void*)&r, 0, sizeof(r));
			r.data = b.data; r.size = b.size; r.series = &p->series[s]; r.object = c->id; r.resource = mub_object(&p->mub, p->series[s].record, i).resource;
			c->type->read(c, &r);
			object_bytes_close(&b);
			if (c->data && c->data->channels == channels && c->data->frequency == rate && c->data->kind == kind && c->data->frames >= least) { muse_object_publish(c); found = c; }
			else { c->type->destruct(c); muse_free(c->name); muse_free(c); }
		}
	if (p) { series_cache_trim(0); muse_pack_close(p); }          // el clip tiene que vivir sin su bundle
	return found;
}
// Los clips largos salen de los datos de quien prueba: clips.txt, junto al programa, trae la huella de un archivo por línea, en hexadecimal.
static std::vector<uint64_t> clip_files;
static void read_clip_files()
{
	char line[64];
	FILE* f = fopen("clips.txt", "rb");
	while (f != NULL && fgets(line, sizeof(line), f) != NULL) if (const uint64_t h = strtoull(line, NULL, 16)) clip_files.push_back(h);
	if (f != NULL) fclose(f);
}
static AudioClip* pick(uint32_t channels, uint32_t rate, uint32_t kind, uint32_t least) { for (uint64_t h : clip_files) if (AudioClip* c = load(h, channels, rate, kind, least)) return c; return NULL; }
// El clip entero, descodificado de una vez.
static std::vector<int16_t> all_of(const ClipData* d)
{
	uint8_t* packed = d->packed;
	if (packed == NULL) { packed = (uint8_t*)muse_alloc(d->packed_size + 8, MUSE_MEM_AUDIO); if (!muse_file_read(d->file, d->file_at, packed, d->packed_size)) failures++; }
	VorbisState* state = (VorbisState*)muse_alloc(sizeof(VorbisState), MUSE_MEM_AUDIO);
	VorbisWork* work = (VorbisWork*)muse_alloc(sizeof(VorbisWork), MUSE_MEM_AUDIO);
	std::vector<int16_t> v((size_t)(d->frames + 2048) * d->channels);
	uint32_t at = 0, done = 0;
	for (uint32_t p = 0; p < d->packets && done < d->frames; p++)
	{
		const uint32_t n = mub_u16(packed + at);
		const int got = vorbis_decode(d->setup->setup, state, work, packed + at + 2, n);
		at += 2 + n;
		if (got > 0) { vorbis_pcm(work, d->channels, 0, (uint32_t)got, &v[(size_t)done * d->channels]); done += (uint32_t)got; }
	}
	if (packed != d->packed) muse_free(packed);
	muse_free(state); muse_free(work);
	v.resize((size_t)d->frames * d->channels);
	return v;
}
static uint32_t wrong(const std::vector<float>& got, const std::vector<int16_t>& all, uint32_t channels, uint32_t from, size_t skip)
{
	uint32_t bad = 0;
	const uint32_t frames = (uint32_t)all.size() / channels;
	for (size_t i = skip; i < got.size() / 2; i++) for (uint32_t c = 0; c < 2; c++) if (got[2 * i + c] != all[((from + i) % frames) * channels + (channels == 2 ? c : 0)] / 32768.0f) bad++;
	return bad;
}
static void streams(uint32_t kind, const char* name)
{
	AudioClip* c = pick(2, 48000, kind, 200000);
	if (c == NULL) { MUSE_LOG("no hay clip de esa clase"); failures++; return; }
	const std::vector<int16_t> all = all_of(c->data);
	const uint32_t frames = c->data->frames, starved = mixer_stats.starved;
	Node n = node();
	call(n.source, "set_clip", "AudioClip", muse_managed(c));
	play(n);
	std::vector<float> v;
	// Al ritmo del descodificador, no al de la salida: 8 bloques y un respiro.
	const auto run = [&](uint32_t blocks) { v.clear(); while (blocks) { const uint32_t k = blocks < 8 ? blocks : 8; std::vector<float> w = mixed(k); v.insert(v.end(), w.begin(), w.end()); blocks -= k; xsdk_thread_sleep(4); } };
	run(200);
	uint32_t bad = wrong(v, all, 2, 0, 0);
	MUSE_LOG("%s: %u muestras; seguido, distintas=%u faltas=%u", name, frames, bad, mixer_stats.starved - starved);
	CHECK("flujo seguido", bad == 0 && mixer_stats.starved == starved);
	uint32_t seed = 12345;
	for (int k = 0; k < 12; k++)
	{
		seed = seed * 1103515245u + 12345u;
		int32_t to = (int32_t)((seed >> 4) % (frames - 40000));
		if (k == 0) to = 8191;
		if (k == 1) to = 0;
		call(n.source, "set_timeSamples", "Int32", &to);
		// La voz nueva avanza callada hasta tener datos: hay que darle tiempo al otro hilo.
		mix(2);
		for (int w = 0; w < 200 && voices[((uint32_t)n.s->voice - 1) % AUDIO_SLOTS].replaces; w++) { xsdk_thread_sleep(2); if (w % 4 == 3) mix(1); }
		mix(2);
		const uint32_t at = voices[((uint32_t)n.s->voice - 1) % AUDIO_SLOTS].at;
		run(16);
		bad = wrong(v, all, 2, at, 0);
		if (bad) MUSE_LOG("  salto %d a %d: distintas=%u", k, (int)to, bad);
		CHECK("salto en flujo", bad == 0 && at < (uint32_t)to + 256 * 60);
	}
	bool yes = true;
	call(n.source, "Stop");
	mix(3);
	call(n.source, "set_loop", "Boolean", &yes);
	const uint32_t lap = c->data->loop_frames;
	int32_t to = (int32_t)lap - 9000;
	call(n.source, "set_timeSamples", "Int32", &to);
	play(n);
	xsdk_thread_sleep(60);
	run(80);
	std::vector<int16_t> once(all.begin(), all.begin() + (size_t)lap * 2);
	bad = wrong(v, once, 2, (uint32_t)to, voices[((uint32_t)n.s->voice - 1) % AUDIO_SLOTS].stream->origin == (uint32_t)to ? 256 * 4 : 0);
	CHECK("vuelta en flujo", bad == 0 && samples_of(n) == 79 * 256 - 9000);
	if (bad) MUSE_LOG("  vuelta: distintas=%u", bad);
	drain();
	muse_object_destroy_now(n.s->game_object, false);
	muse_object_destroy_now(c, true);
	drain();
}

// ---- Salida de verdad
static uint32_t tapped, disorder, nonzero;
static void tap(uint32_t b, const float* frame) { if (b != tapped) disorder++; tapped = b + 1; bool any = false; for (int i = 0; i < 512; i++) if (frame[i] != 0) any = true; for (int i = 512; i < 1536; i++) if (frame[i] != 0) disorder++; nonzero += any; }
static void live()
{
	AudioClip* c = pick(2, 44100, CLIP_FILE, 44100 * 20);
	if (c == NULL) { failures++; return; }
	Node n = node();
	call(n.source, "set_clip", "AudioClip", muse_managed(c));
	output_tap = tap;
	memset(&mixer_stats, 0, sizeof(mixer_stats));
	output_open();
	xsdk_thread_sleep(100);
	int64_t zero = muse_time_us(), last_us = zero;
	play(n);
	double last = 0, last_dsp = 0, jump = 0, drift_low = 1e9, drift_high = -1e9;
	int64_t longest = 0, first = 0;
	uint32_t back = 0, reads = 0, still = 0;
	const auto watch = [&](int ms, double base, int64_t base_us)
	{
		const int64_t end = muse_time_us() + ms * 1000;
		last = muse_audio_source_time(n.s); last_us = muse_time_us();
		while (muse_time_us() < end)
		{
			const double t = muse_audio_source_time(n.s), d = muse_audio_dsp_time();
			const int64_t now = muse_time_us();
			if (t < last || d < last_dsp) back++;
			if (t == last) still++;
			if (t - last > jump) { jump = t - last; longest = now - last_us; }
			if (t > base && first == 0) first = now;
			// Ya sonando: segundos de canción menos segundos de reloj.
			if (now - base_us > 200000) { const double x = (t - base) / 44100 * 1000 - (double)(now - base_us) / 1000; if (x < drift_low) drift_low = x; if (x > drift_high) drift_high = x; }
			last = t; last_dsp = d; last_us = now; reads++;
			if (reads % 64 == 0) xsdk_thread_sleep(1);
		}
	};
	watch(3000, 0, zero);
	MUSE_LOG("reloj: lecturas=%u atras=%u iguales=%u salto mayor=%.1f muestras en %d us; primera muestra oida a los %d us", reads, back, still, jump, (int)longest, (int)(first - zero));
	MUSE_LOG("cancion menos reloj: de %.2f a %.2f ms", drift_low, drift_high);
	CHECK("el reloj no retrocede", back == 0 && reads > 100);
	CHECK("avanza con el sonido", muse_audio_source_time(n.s) > 44100);
	int32_t to = 44100 * 10;
	const int64_t asked = muse_time_us();
	call(n.source, "set_timeSamples", "Int32", &to);
	CHECK("salto", samples_of(n) >= to && samples_of(n) < to + 100);
	drift_low = 1e9; drift_high = -1e9; back = 0; first = 0; jump = 0;
	watch(1000, to, asked);
	MUSE_LOG("tras el salto: atras=%u cancion menos reloj de %.2f a %.2f ms", back, drift_low, drift_high);
	CHECK("tras el salto no retrocede", back == 0);
	mixer_control(true, true);
	xsdk_thread_sleep(100);
	const double stopped = muse_audio_source_time(n.s), dsp = muse_audio_dsp_time();
	xsdk_thread_sleep(100);
	CHECK("sin foco el reloj se para", muse_audio_source_time(n.s) == stopped && muse_audio_dsp_time() == dsp);
	mixer_control(false, true);
	xsdk_thread_sleep(150);
	CHECK("y sigue", muse_audio_source_time(n.s) > stopped);
	MUSE_LOG("entregados=%u con sonido=%u desorden=%u faltas=%u", tapped, nonzero, disorder, mixer_stats.starved);
	CHECK("bloques en orden y con sonido", disorder == 0 && nonzero > 100 && tapped > 300);
	muse_module_audio.report();
}

int main()
{
	const int64_t start = muse_time_us();
	if (!start_engine() || !muse_module_audio.init()) { MUSE_LOG("PRUEBA sonido_mezcla FALLO al iniciar"); return 1; }
	muse_worker_start();
	mixer_control(false, true);
	mix(2);
	muse_step(1, "mezcla exacta"); exact();
	muse_step(2, "remuestreo y vuelta"); resample();
	muse_step(3, "varias voces"); many();
	muse_step(4, "espectro"); analysis();
	read_clip_files();
	FILE* f = clip_files.empty() ? NULL : fopen("datos/tipos.mue", "rb");
	if (clip_files.empty()) MUSE_LOG("sin clips.txt: no se prueban los clips en flujo ni la salida");
	else if (f)
	{
		fseek(f, 0, SEEK_END); const long size = ftell(f); rewind(f);
		uint8_t* types = (uint8_t*)muse_alloc(size, MUSE_MEM_SERIAL);
		CHECK("esquemas", fread(types, 1, size, f) == (size_t)size && muse_schemas_open(types, size) && muse_file_mount("datos"));
		fclose(f);
		muse_step(5, "flujo en memoria"); streams(CLIP_MEMORY, "memoria");
		muse_step(6, "flujo del archivo"); streams(CLIP_FILE, "archivo");
		muse_step(7, "salida"); live();
	}
	else failures++;
	muse_module_audio.shutdown();
	muse_warn_report();
	muse_icalls_report();
	MUSE_LOG("ms=%d comprobaciones=%u fallos=%u", (int)((muse_time_us() - start) / 1000), checks, failures);
	MUSE_LOG("PRUEBA sonido_mezcla %s", failures == 0 ? "correcto" : "FALLO");
	return failures != 0;
}
