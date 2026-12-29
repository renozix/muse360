// Flujos: un hilo descodifica por delante de cada voz larga. Los del archivo piden sus tramos a los hilos de carga.
#include "audio.h"
#include "mub.h"
#include "xsdk/thread.h"

StreamStats stream_stats;

namespace
{
enum { STACK = 64 << 10, IDLE_MS = 2, READ_PRIORITY = 1000, HARDWARE_THREAD = 2 };
enum ChunkState { CHUNK_EMPTY, CHUNK_LOADING, CHUNK_READY, CHUNK_FAILED };
const uint32_t NONE = 0xFFFFFFFFu;

MuseArray<Stream*> streams;
pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
pthread_t thread;
bool running, stopping;
VorbisWork* work;

// ---- Paquetes
void load_chunk(void* argument)
{
	Chunk* c = (Chunk*)argument;
	const uint32_t at = c->number * CHUNK_BYTES, left = c->clip->packed_size - at;
	const bool ok = muse_file_read(c->clip->file, c->clip->file_at + at, c->data, left < CHUNK_BYTES ? left : (uint32_t)CHUNK_BYTES);
	atomic_put(&c->state, (int32_t)(ok ? CHUNK_READY : CHUNK_FAILED));
}
// Pide un tramo en el hueco que no tenga keep.
Chunk* chunk_want(Stream* s, uint32_t number, uint32_t keep)
{
	Chunk* c = NULL;
	for (int i = 0; i < 2; i++) if (s->chunks[i].number == number && s->chunks[i].state != CHUNK_EMPTY) return &s->chunks[i];
	for (int i = 0; i < 2 && c == NULL; i++) if (atomic_get(&s->chunks[i].state) != CHUNK_LOADING && (s->chunks[i].number != keep || s->chunks[i].state == CHUNK_EMPTY)) c = &s->chunks[i];
	if (c == NULL) return NULL;
	c->number = number;
	atomic_put(&c->state, (int32_t)CHUNK_LOADING);
	muse_worker_push(load_chunk, c, READ_PRIORITY);
	return c;
}
// 1 si copió los bytes, 0 si hay que esperar a la lectura, -1 si no se puede.
int gather(Stream* s, uint32_t at, uint32_t n, uint8_t* to)
{
	const ClipData* d = s->clip;
	if (at > d->packed_size || n > d->packed_size - at) return -1;
	const uint32_t first = at / CHUNK_BYTES, last = n ? (at + n - 1) / CHUNK_BYTES : first, count = (d->packed_size + CHUNK_BYTES - 1) / CHUNK_BYTES;
	const uint32_t next = last != first ? last : (first + 1) % count;
	Chunk* a = chunk_want(s, first, next);
	Chunk* b = next == first ? a : chunk_want(s, next, first);
	for (uint32_t c = first; c <= last; c++)
	{
		Chunk* k = c == first ? a : b;
		const int32_t state = k ? atomic_get(&k->state) : (int32_t)CHUNK_LOADING;
		if (state == CHUNK_FAILED) return -1;
		if (state != CHUNK_READY) return 0;
		const uint32_t from = at - c * CHUNK_BYTES, room = CHUNK_BYTES - from, m = n < room ? n : room;
		memcpy(to, k->data + from, m);
		to += m; at += m; n -= m;
	}
	return 1;
}
// Paquete en offset. header: solo hace falta su primer byte.
int packet_at(Stream* s, uint32_t offset, bool header, const uint8_t** data, uint32_t* size)
{
	const ClipData* d = s->clip;
	if (d->kind == CLIP_MEMORY)
	{
		if (offset + 2 > d->packed_size) return -1;
		*size = mub_u16(d->packed + offset);
		if (*size == 0 || *size > d->packed_size - offset - 2) return -1;
		*data = d->packed + offset + 2;
		return 1;
	}
	int r = gather(s, offset, 3, s->scratch);
	if (r != 1) return r;
	*size = mub_u16(s->scratch); *data = s->scratch + 2;
	if (*size == 0) return -1;
	return header ? 1 : gather(s, offset + 2, *size, s->scratch + 2);
}

// ---- Localizar una muestra. El índice dice qué muestra devuelve primero cada paquete múltiplo de 64; entre medias se suman
// los tamaños de bloque, que están en el primer byte. Se empieza un paquete antes, porque el primero no devuelve nada.
void locate(Stream* s, uint32_t target)
{
	const ClipData* d = s->clip;
	uint32_t a = 0, b = d->index_count;
	while (b - a > 1) { const uint32_t m = (a + b) / 2; if (d->index[2 * m] <= target) a = m; else b = m; }
	const uint32_t entry = a ? a - 1 : 0;
	s->target = target; s->packet = entry * 64; s->offset = d->index[2 * entry + 1]; s->previous_half = 0; s->previous_offset = s->offset; s->sample = 0; s->located = false;
}
int locate_step(Stream* s)
{
	const ClipData* d = s->clip;
	const uint8_t* data; uint32_t size;
	const int r = s->packet < d->packets ? packet_at(s, s->offset, true, &data, &size) : -1;
	if (r != 1) return r;
	const uint32_t half = vorbis_packet_half(d->setup->setup, data[0]), got = s->previous_half ? (s->previous_half + half) / 2 : 0;
	if (half == 0) return -1;
	// Hasta la siguiente entrada del índice la cuenta se queda corta en un paquete, y target está siempre más allá.
	if (s->packet % 64 == 0) s->sample = d->index[2 * (s->packet / 64)];
	if (s->previous_half && s->target >= s->sample && s->target < s->sample + got)
	{
		s->skip = s->target - s->sample; s->frame = s->target;
		s->offset = s->previous_offset; s->packet--;
		s->overlap->half = 0;
		s->located = true;
		return 1;
	}
	s->sample += got; s->previous_half = half; s->previous_offset = s->offset;
	s->offset += 2 + size; s->packet++;
	return 1;
}

int decode_step(Stream* s)
{
	const ClipData* d = s->clip;
	const uint8_t* data; uint32_t size;
	const int r = s->packet < d->packets ? packet_at(s, s->offset, false, &data, &size) : -1;
	if (r != 1) return r;
	const int64_t start = muse_time_us();
	int got = vorbis_decode(d->setup->setup, s->overlap, work, data, size);
	if (got < 0) { muse_warn_once("sonido: paquete de Vorbis danado", NULL); got = 0; }
	s->offset += 2 + size; s->packet++;
	uint32_t from = s->skip < (uint32_t)got ? s->skip : (uint32_t)got, n = (uint32_t)got - from;
	s->skip -= from;
	if (n > s->lap - s->frame) n = s->lap - s->frame;
	s->frame += n;
	uint32_t at = s->written;
	const uint32_t end = at + n;
	while (at != end)
	{
		const uint32_t place = at & (RING_FRAMES - 1), k = end - at < RING_FRAMES - place ? end - at : RING_FRAMES - place;
		vorbis_pcm(work, d->channels, from, k, s->ring + place * d->channels);
		at += k; from += k;
	}
	atomic_put(&s->written, end);
	stream_stats.packets++; stream_stats.frames += n; stream_stats.busy_us += (uint64_t)(muse_time_us() - start);
	// La vuelta se descodifica siempre, también sin bucle: quien decide si se oye es el mezclador.
	if (s->frame >= s->lap) locate(s, 0);
	return 1;
}

bool idle_chunks(const Stream* s) { return atomic_get(&s->chunks[0].state) != CHUNK_LOADING && atomic_get(&s->chunks[1].state) != CHUNK_LOADING; }
void stream_free(Stream* s)
{
	clip_release(s->clip);
	muse_free(s->ring); muse_free(s->overlap); muse_free(s->chunks[0].data); muse_free(s->scratch); muse_free(s);
}

// Un paso para el flujo con menos margen. false si no había nada que hacer.
bool step()
{
	Stream* best = NULL;
	int32_t least = 0;
	pthread_mutex_lock(&lock);
	for (uint32_t i = 0; i < streams.count;)
	{
		Stream* s = streams[i];
		if (atomic_get(&s->dead)) { if (idle_chunks(s)) { stream_free(s); streams.remove_swap(i); } else i++; continue; }
		// Con signo: tras un salto o una lectura lenta, la voz puede ir por delante de lo escrito.
		const int32_t ahead = (int32_t)(s->written - (uint32_t)atomic_get(&s->read));
		if (!s->failed && ahead <= RING_FRAMES - VORBIS_HALF_MAX && (best == NULL || ahead < least))
		{
			if (s->waiting && !idle_chunks(s)) { i++; continue; }      // espera al disco: no tapa a los demás
			best = s; least = ahead;
		}
		i++;
	}
	pthread_mutex_unlock(&lock);
	if (best == NULL) return false;
	const int r = best->located ? decode_step(best) : locate_step(best);
	if (r < 0) { best->failed = true; muse_warn_once("sonido: flujo cortado", NULL); }
	best->waiting = r == 0;
	return true;
}

void* run(void*)
{
	xsdk_thread_move(HARDWARE_THREAD);
	while (!atomic_get(&stopping)) if (!step()) xsdk_thread_sleep(IDLE_MS);
	return NULL;
}
}

Stream* stream_new(ClipData* d, uint32_t from, uint32_t lap)
{
	Stream* s = (Stream*)muse_alloc(sizeof(Stream), MUSE_MEM_AUDIO);
	clip_retain(d);
	s->clip = d; s->lap = lap; s->origin = from;
	s->ring = (int16_t*)muse_alloc(RING_FRAMES * d->channels * 2, MUSE_MEM_AUDIO);
	s->overlap = (VorbisState*)muse_alloc(sizeof(VorbisState), MUSE_MEM_AUDIO);
	if (d->kind == CLIP_FILE)
	{
		s->chunks[0].data = (uint8_t*)muse_alloc(2 * CHUNK_BYTES, MUSE_MEM_AUDIO);
		s->chunks[1].data = s->chunks[0].data + CHUNK_BYTES;
		s->chunks[0].clip = s->chunks[1].clip = d; s->chunks[0].number = s->chunks[1].number = NONE;
		s->scratch = (uint8_t*)muse_alloc(CHUNK_BYTES + 16, MUSE_MEM_AUDIO);
	}
	locate(s, from);
	streams_open();
	pthread_mutex_lock(&lock);
	streams.push(s, MUSE_MEM_AUDIO);
	stream_stats.streams++;
	pthread_mutex_unlock(&lock);
	return s;
}
void stream_drop(Stream* s) { if (s) atomic_put(&s->dead, true); }

void streams_open()
{
	if (running) return;
	work = (VorbisWork*)muse_alloc(sizeof(VorbisWork), MUSE_MEM_AUDIO);
	stopping = false;
	pthread_attr_t a;
	pthread_attr_init(&a);
	pthread_attr_setstacksize(&a, STACK);
	running = pthread_create(&thread, &a, run, NULL) == 0;
	pthread_attr_destroy(&a);
	if (!running) { muse_free(work); work = NULL; muse_warn_once("sonido: no hay hilo de descodificacion", NULL); }
}
void streams_close()
{
	if (!running) return;
	atomic_put(&stopping, true);
	pthread_join(thread, NULL);
	running = false;
	for (uint32_t i = 0; i < streams.count; i++)
	{
		for (int k = 0; k < 500 && !idle_chunks(streams[i]); k++) xsdk_thread_sleep(2);
		if (idle_chunks(streams[i])) stream_free(streams[i]);
	}
	streams.clear();
	muse_free(work); work = NULL;
}
