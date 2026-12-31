// AudioClip: datos en memoria o en flujo, y los que crea C#.
#include "audio.h"
#include "mub.h"

namespace
{
enum { MAX_SETUPS = 64 };
SharedSetup setups[MAX_SETUPS];
pthread_mutex_t setups_lock = PTHREAD_MUTEX_INITIALIZER;

// Un sonido corto no exige la reserva de las cargas grandes: con 8 MB libres se quedaban mudos los de la pantalla de resultados.
void* clip_alloc(size_t bytes) { return muse_try_alloc_keep(bytes, MUSE_MEM_AUDIO, bytes > (1u << 20) ? 8 << 20 : 4 << 20); }
void* setup_alloc(size_t n) { return clip_alloc(n); }

// Los 814 clips Vorbis usan 30 tablas distintas de unos 400 KB: se comparten.
SharedSetup* setup_get(const uint8_t* id, uint32_t id_size, const uint8_t* setup, uint32_t setup_size, const char** error)
{
	const uint64_t hash = muse_hash64((const char*)setup, setup_size, false) ^ muse_hash64((const char*)id, id_size, false);
	pthread_mutex_lock(&setups_lock);
	SharedSetup* found = NULL;
	for (uint32_t i = 0; i < MAX_SETUPS && (found == NULL || found->hash != hash); i++)
		if (setups[i].users ? setups[i].hash == hash : found == NULL) found = &setups[i];
	if (found == NULL) *error = "demasiadas tablas de Vorbis";
	else if (found->users) found->users++;
	else if ((found->setup = vorbis_open(id, id_size, setup, setup_size, setup_alloc, muse_free, error)) != NULL) { found->hash = hash; found->users = 1; }
	else found = NULL;
	pthread_mutex_unlock(&setups_lock);
	return found;
}
void setup_drop(SharedSetup* s)
{
	if (s == NULL) return;
	pthread_mutex_lock(&setups_lock);
	if (--s->users == 0) { vorbis_close(s->setup); s->setup = NULL; }
	pthread_mutex_unlock(&setups_lock);
}

// Descodifica desde el primer paquete hasta llenar to. packets_end: hasta dónde hay bytes.
bool decode_head(const ClipData* d, const uint8_t* packets, uint32_t size, int16_t* to, uint32_t frames)
{
	VorbisState* state = (VorbisState*)muse_alloc(sizeof(VorbisState), MUSE_MEM_AUDIO);
	VorbisWork* work = (VorbisWork*)muse_alloc(sizeof(VorbisWork), MUSE_MEM_AUDIO);
	uint32_t at = 0, done = 0;
	bool ok = true;
	for (uint32_t p = 0; p < d->packets && done < frames; p++)
	{
		const uint32_t n = at + 2 <= size ? mub_u16(packets + at) : 0xFFFFFFFFu;
		if (n > size - at - 2) { ok = false; break; }
		const int got = vorbis_decode(d->setup->setup, state, work, packets + at + 2, n);
		at += 2 + n;
		if (got < 0) { ok = false; break; }
		const uint32_t k = (uint32_t)got < frames - done ? (uint32_t)got : frames - done;
		vorbis_pcm(work, d->channels, 0, k, to + (size_t)done * d->channels);
		done += k;
	}
	muse_free(state); muse_free(work);
	return ok && done == frames;
}

bool fill(ClipData* d, const MuseSeries* series, const MuseResource& r, bool from_file, const char** error)
{
	d->channels = r.parameters[0]; d->frequency = r.parameters[1]; d->frames = d->loop_frames = r.parameters[2];
	if (d->channels < 1 || d->channels > 2 || d->frequency == 0 || d->frames == 0 || d->frames > 0x20000000) { *error = "canales, frecuencia o muestras"; return false; }
	// El último de la vuelta va incluido; la vuelta empieza siempre en 0 en los datos.
	if (r.parameters[3] == 0 && r.parameters[4] != 0 && r.parameters[4] < d->frames) d->loop_frames = r.parameters[4] + 1;
	const uint32_t whole = d->frames * d->channels * 2;
	if (r.format == 1)
	{
		if (r.loose != whole) { *error = "tamano de PCM"; return false; }
		if ((d->pcm = (int16_t*)clip_alloc(whole)) == NULL) { *error = "sin memoria"; return false; }
		d->pcm_frames = d->frames;
		if (!muse_resource_read(&r, 0, d->pcm, whole)) { *error = "lectura"; return false; }
		return true;
	}
	if (r.format != 2) { *error = "formato desconocido"; return false; }
	const uint32_t id = r.parameters[5], setup = r.parameters[6], id_room = (id + 3) & ~3u, setup_room = (setup + 3) & ~3u, table = r.parameters[7] * 8, first = id_room + setup_room + table;
	d->index_count = r.parameters[7]; d->packets = r.parameters[8];
	if (first >= r.loose || d->index_count == 0 || id > 256 || setup > 65536 || r.parameters[9] > CHUNK_BYTES - 2) { *error = "cabecera de Vorbis"; return false; }
	uint8_t* head = (uint8_t*)muse_alloc(first + 8, MUSE_MEM_AUDIO);
	bool ok = muse_resource_read(&r, 0, head, first);
	if (!ok) *error = "lectura";
	else
	{
		d->setup = setup_get(head, id, head + id_room, setup, error);
		ok = d->setup != NULL && vorbis_channels(d->setup->setup) == d->channels;
		if (d->setup != NULL && !ok) *error = "canales distintos";
		d->index = (uint32_t*)muse_alloc(table, MUSE_MEM_AUDIO);
		for (uint32_t i = 0; i < d->index_count * 2; i++) d->index[i] = mub_u32(head + id_room + setup_room + 4 * i);
	}
	muse_free(head);
	if (!ok) return false;
	d->packed_size = r.loose - first; d->file_at = r.at + first;
	d->kind = whole <= WHOLE_BYTES ? CLIP_WHOLE : from_file ? CLIP_FILE : CLIP_MEMORY;
	uint32_t bytes = d->packed_size;
	uint8_t* packed = d->kind == CLIP_FILE ? NULL : (uint8_t*)clip_alloc(bytes + 8);
	if (packed == NULL)
	{
		// En flujo, o sin sitio para el clip entero: basta con el primer tramo para el principio.
		if (bytes > CHUNK_BYTES) bytes = CHUNK_BYTES;
		if (d->kind == CLIP_WHOLE || (packed = (uint8_t*)clip_alloc(bytes + 8)) == NULL) { *error = "sin memoria"; return false; }
		d->kind = CLIP_FILE;
	}
	d->pcm_frames = d->kind == CLIP_WHOLE || d->frames < HEAD_FRAMES ? d->frames : (uint32_t)HEAD_FRAMES;
	d->pcm = (int16_t*)clip_alloc(d->pcm_frames * d->channels * 2);
	ok = d->pcm != NULL && muse_resource_read(&r, first, packed, bytes);
	if (!ok) *error = d->pcm ? "lectura" : "sin memoria";
	else if (!(ok = decode_head(d, packed, bytes, d->pcm, d->pcm_frames))) *error = "paquetes de Vorbis";
	if (ok && d->kind == CLIP_MEMORY) d->packed = packed; else muse_free(packed);
	// El archivo queda abierto por su cuenta: el bundle se puede cerrar con el clip vivo.
	if (ok && d->kind == CLIP_FILE && (d->file = muse_file_open(series->pack->hash)) == MUSE_FILE_NONE) { *error = "archivo"; ok = false; }
	return ok;
}
}

ClipData* clip_load(const MuseSeries* series, int32_t resource, bool from_file, const char** error)
{
	MuseResource r;
	if (!muse_resource_get(series, resource, &r) || memcmp(r.kind, "AUDI", 4) != 0) { *error = "sin recurso de sonido"; return NULL; }
	ClipData* d = (ClipData*)muse_alloc(sizeof(ClipData), MUSE_MEM_AUDIO);
	d->users = 1; d->file = MUSE_FILE_NONE;
	if (fill(d, series, r, from_file, error)) return d;
	clip_release(d);
	return NULL;
}
void clip_retain(ClipData* d) { __atomic_fetch_add(&d->users, 1, __ATOMIC_RELAXED); }
void clip_release(ClipData* d)
{
	if (d == NULL || __atomic_sub_fetch(&d->users, 1, __ATOMIC_ACQ_REL) != 0) return;
	if (d->file != MUSE_FILE_NONE) muse_file_close(d->file);
	setup_drop(d->setup);
	muse_free(d->pcm); muse_free(d->packed); muse_free(d->index); muse_free(d);
}

namespace
{
bool read_clip(MuseObject* o, MuseReader* r)
{
	AudioClip* c = (AudioClip*)o;
	c->name = muse_read_string(r, MUSE_MEM_AUDIO);
	c->load_type = muse_read_i32(r); c->channels = muse_read_i32(r); c->frequency = muse_read_i32(r);
	muse_read_i32(r);                                        // bits por muestra
	c->length = muse_read_f32(r);
	muse_read_bool(r); c->ambisonic = muse_read_bool(r); muse_read_align(r);
	muse_read_i32(r);                                        // sonido dentro del banco
	muse_read_bool(r); c->background = muse_read_bool(r); muse_read_bool(r); muse_read_align(r);
	muse_free(muse_read_string(r, MUSE_MEM_AUDIO)); muse_read_i64(r); muse_read_i64(r);
	muse_read_i32(r);                                        // compresión original
	if (r->failed) return false;
	c->resource_series = r->series ? r->series->index : 0; c->resource = r->resource;
	const char* error = "?";
	c->data = clip_load(r->series, r->resource, c->load_type == 2, &error);
	if (c->data == NULL) { c->load_state = 3; c->pending = strcmp(error, "sin memoria") == 0; muse_warn_once("AudioClip que no se puede cargar", error); return true; }
	c->load_state = 2; c->channels = (int32_t)c->data->channels; c->frequency = (int32_t)c->data->frequency; c->samples = c->data->frames;
	return true;
}
void clone_clip(MuseObject* to, const MuseObject* from, const MuseRemap*)
{
	AudioClip* a = (AudioClip*)to; const AudioClip* b = (const AudioClip*)from;
	a->load_type = b->load_type; a->channels = b->channels; a->frequency = b->frequency; a->length = b->length; a->ambisonic = b->ambisonic; a->background = b->background;
	a->samples = b->samples; a->load_state = b->load_state; a->resource_series = b->resource_series; a->resource = b->resource; a->pending = b->pending;
	if ((a->data = b->data) != NULL) clip_retain(a->data);
}
void destruct_clip(MuseObject* o)
{
	AudioClip* c = (AudioClip*)o;
	if (c->data == NULL) return;
	sources_stop_clip(c->data);
	clip_release(c->data);
	c->data = NULL;
}
MuseTypeInfo clip_type = { MUSE_CLASS_AudioClip, "AudioClip", NULL, sizeof(AudioClip), MUSE_TYPE_ASSET, "UnityEngine.AudioModule", "UnityEngine", 0xcc350b2b1ed01669ull,
	NULL, read_clip, NULL, clone_clip, NULL, NULL, destruct_clip };
AudioClip* self_clip(Il2CppObject* self) { return muse_self<AudioClip>(self); }
}
void audio_clip_types() { clip_type.base = muse_type_by_id(MUSE_CLASS_Object); muse_type_register(&clip_type); }

// El que no cupo al cargar se vuelve a leer cuando se pide que suene; sin esto quedaba mudo mientras viviera el objeto.
void clip_retry(AudioClip* c)
{
	if (c->data != NULL || !c->pending || (uint32_t)muse_clock.frame < c->retry) return;
	c->retry = (uint32_t)muse_clock.frame + 60;
	if (muse_memory_free() < (6u << 20)) return;
	const MuseSeries* series = muse_series_get(c->resource_series);
	if (series == NULL) return;
	const char* error = "?";
	ClipData* d = clip_load(series, c->resource, c->load_type == 2, &error);
	if (d == NULL) { c->pending = strcmp(error, "sin memoria") == 0; return; }
	c->data = d; c->pending = false; c->load_state = 2;
	c->channels = (int32_t)d->channels; c->frequency = (int32_t)d->frequency; c->samples = d->frames;
}

// ---- C#
Il2CppObject* muse_AudioClip_Construct_Internal()
{
	MuseObject* o = muse_object_new(&clip_type, 0);
	muse_object_publish(o);
	return muse_managed(o);
}
void muse_AudioClip_CreateUserSound(Il2CppObject* self, Il2CppString* name, int32_t frames, int32_t channels, int32_t frequency, bool stream)
{
	// C# ya comprobó que los tres números son positivos.
	AudioClip* c = self_clip(self);
	if (channels > 2) { muse_warn_once("AudioClip.Create con mas de dos canales no se admite", NULL); return; }
	if (stream) muse_warn_once("AudioClip.Create en flujo: no se piden datos a PCMReaderCallback", NULL);
	char text[256];
	muse_string_utf8(name, text, sizeof(text));
	muse_object_set_name(c, text);
	int16_t* pcm = (int16_t*)clip_alloc((size_t)frames * (size_t)channels * 2);
	if (pcm == NULL) { c->load_state = 3; muse_warn_once("AudioClip.Create sin memoria", NULL); return; }
	ClipData* d = (ClipData*)muse_alloc(sizeof(ClipData), MUSE_MEM_AUDIO);
	d->users = 1; d->file = MUSE_FILE_NONE; d->channels = (uint32_t)channels; d->frequency = (uint32_t)frequency;
	d->frames = d->loop_frames = d->pcm_frames = (uint32_t)frames; d->pcm = pcm;
	destruct_clip(c);
	c->data = d; c->pending = false; c->load_state = 2; c->channels = channels; c->frequency = frequency; c->samples = (uint32_t)frames; c->length = (float)frames / (float)frequency; c->resource = -1;
	if (stream) return;
	// Sin flujo, Unity pide todas las muestras una sola vez al crearlo. En C# no hace nada si nadie dio la función.
	Il2CppArray* all = (Il2CppArray*)il2cpp_array_new(il2cpp_class_from_name(il2cpp_get_corlib(), "System", "Single"), (il2cpp_array_size_t)frames * (uint32_t)channels);
	muse_guard("AudioClip.PCMReaderCallback", [&] { muse_call_AudioClip_InvokePCMReaderCallback_Internal(self, all); });
	muse_AudioClip_SetData(self, all, frames, 0);
}
bool muse_AudioClip_SetData(Il2CppObject* clip, Il2CppArray* data, int32_t frames, int32_t from)
{
	AudioClip* c = self_clip(clip);
	ClipData* d = c->data;
	if (d == NULL || d->kind != CLIP_WHOLE || data == NULL || from < 0 || frames < 0 || (uint32_t)from >= d->frames) return false;
	const uint32_t channels = d->channels, length = (uint32_t)il2cpp_array_length(data);
	uint32_t n = (uint32_t)frames < length / channels ? (uint32_t)frames : length / channels;
	if (n > d->frames) n = d->frames;
	const float* in = muse_items<float>(data);
	// Si no cabe desde from, sigue por el principio, como en Unity.
	for (uint32_t i = 0; i < n; i++)
		for (uint32_t k = 0; k < channels; k++)
		{
			const float v = in[i * channels + k] * 32768.0f;
			d->pcm[(((uint32_t)from + i) % d->frames) * channels + k] = (int16_t)(v >= 32767.0f ? 32767 : v <= -32768.0f ? -32768 : (int)(v + (v < 0 ? -0.5f : 0.5f)));
		}
	return true;
}
bool muse_AudioClip_GetData(Il2CppObject* clip, Il2CppArray* data, int32_t frames, int32_t from)
{
	AudioClip* c = self_clip(clip);
	const ClipData* d = c->data;
	if (d == NULL || data == NULL || from < 0 || frames < 0) return false;
	if (d->kind != CLIP_WHOLE) { muse_warn_once("AudioClip.GetData: el clip se descodifica mientras suena", NULL); return false; }
	const uint32_t channels = d->channels, length = (uint32_t)il2cpp_array_length(data);
	const uint32_t n = (uint32_t)frames < length / channels ? (uint32_t)frames : length / channels;
	float* out = muse_items<float>(data);
	for (uint32_t i = 0; i < n * channels; i++) out[i] = d->pcm_frames ? d->pcm[((uint32_t)from * channels + i) % (d->pcm_frames * channels)] * (1 / 32768.0f) : 0;
	return true;
}
// Los clips quedan listos al cargarse; solo falta algo en el que no cupo entonces.
bool muse_AudioClip_LoadAudioData(Il2CppObject* self) { AudioClip* c = self_clip(self); clip_retry(c); return c->data != NULL; }
Il2CppString* muse_AudioClip_GetName(Il2CppObject* self) { return muse_string_new(muse_object_name(self_clip(self))); }
int32_t muse_AudioClip_get_channels(Il2CppObject* self) { return self_clip(self)->channels; }
int32_t muse_AudioClip_get_frequency(Il2CppObject* self) { return self_clip(self)->frequency; }
int32_t muse_AudioClip_get_samples(Il2CppObject* self) { return (int32_t)self_clip(self)->samples; }
float muse_AudioClip_get_length(Il2CppObject* self) { return self_clip(self)->length; }
bool muse_AudioClip_get_ambisonic(Il2CppObject* self) { return self_clip(self)->ambisonic; }
bool muse_AudioClip_get_loadInBackground(Il2CppObject* self) { return self_clip(self)->background; }
int32_t muse_AudioClip_get_loadState(Il2CppObject* self) { return self_clip(self)->load_state; }
int32_t muse_AudioClip_get_loadType(Il2CppObject* self) { return self_clip(self)->load_type; }

uint32_t muse_audio_clip_bytes(const MuseObject* clip)
{
	const ClipData* d = ((const AudioClip*)clip)->data;
	return d == NULL ? 0 : d->pcm_frames * d->channels * 2 + (d->packed ? d->packed_size : 0);
}
