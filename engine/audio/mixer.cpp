// Mezclador y voces. mixer_block es toda la mezcla de un bloque; quién lo llama y dónde va lo decide output.cpp.
#include "audio.h"
#include <math.h>
#ifdef __ALTIVEC__
#include <altivec.h>
#undef vector
#undef pixel
#undef bool
#endif

typedef float V4 __attribute__((vector_size(16)));

pthread_mutex_t voices_lock = PTHREAD_MUTEX_INITIALIZER;
Voice voices[AUDIO_SLOTS] __attribute__((aligned(16)));
AudioConfig audio_config = { 2, 1024, AUDIO_RATE, 64, 512 };
MixerStats mixer_stats;

namespace
{
enum { TAPS_FIR = 8, PHASES = 64, MAX_STEP = 8, ROOM = MAX_STEP * AUDIO_BLOCK + 16 };
uint32_t serials, orders;
bool master_paused, listener_present = true;
float master_now, master_goal;
Mark clock_marks[AUDIO_MARKS];                              // reloj de la mezcla: at cuenta muestras sin pausas
uint32_t clock_at;
float tap_ring[TAPS + 1][TAP_FRAMES * 2] __attribute__((aligned(16)));
uint32_t tap_count[TAPS + 1], tap_used[TAPS + 1], tap_turn;
MuseId tap_owner[TAPS];
Duck duck;                                                  // lo escribe el principal, palabra a palabra: a lo sumo un bloque sale con mandos mezclados
bool duck_on;
float duck_energy, duck_db, duck_gain = 1;                  // solo del mezclador: lo enviado en el bloque, bajada y ganancia de ahora
// Filtro de 8 puntos en 64 fases y su diferencia con la siguiente: cada coeficiente va repetido para izquierda y derecha.
float filter[PHASES][2][TAPS_FIR * 2] __attribute__((aligned(16)));
int16_t raw[ROOM * 2] __attribute__((aligned(16)));
float input[ROOM * 2 + 8] __attribute__((aligned(16)));
float voice_out[AUDIO_BLOCK * 2] __attribute__((aligned(16)));

double bessel(double x) { double sum = 1, term = 1; for (int i = 1; i < 30; i++) { term *= x / (2 * i); sum += term * term; } return sum; }
void make_filter()
{
	// Seno cardinal con ventana de Kaiser. En la fase 0 es exactamente un uno: un clip a 48 kHz sale como entró.
	double t[PHASES + 1][TAPS_FIR];
	for (int p = 0; p <= PHASES; p++)
	{
		double sum = 0;
		for (int k = 0; k < TAPS_FIR; k++)
		{
			const double x = k - 3 - (double)p / PHASES, r = x / 4, px = 3.14159265358979323846 * x;
			t[p][k] = r <= -1 || r >= 1 ? 0 : (x == 0 ? 1 : sin(px) / px) * bessel(5 * sqrt(1 - r * r)) / bessel(5);
			sum += t[p][k];
		}
		for (int k = 0; k < TAPS_FIR; k++) t[p][k] /= sum;
	}
	for (int p = 0; p < PHASES; p++) for (int k = 0; k < TAPS_FIR; k++)
	{
		filter[p][0][2 * k] = filter[p][0][2 * k + 1] = (float)t[p][k];
		filter[p][1][2 * k] = filter[p][1][2 * k + 1] = (float)(t[p + 1][k] - t[p][k]);
	}
	for (int k = 0; k < TAPS_FIR; k++) if (k != 3) filter[0][0][2 * k] = filter[0][0][2 * k + 1] = 0;
	filter[0][0][6] = filter[0][0][7] = 1;
}

// Enteros a parejas de flotantes. raw va alineado y admite leer hasta el final de su último vector.
void to_pairs(uint32_t channels, uint32_t frames, float* to)
{
#ifdef __ALTIVEC__
	__vector float* o = (__vector float*)to;
	const __vector signed short* in = (const __vector signed short*)raw;
	for (uint32_t i = 0; i < frames * channels; i += 8)
	{
		const __vector signed short v = *in++;
		const __vector float a = vec_ctf(vec_unpackh(v), 15), b = vec_ctf(vec_unpackl(v), 15);
		if (channels == 2) { *o++ = a; *o++ = b; }
		else { *o++ = vec_mergeh(a, a); *o++ = vec_mergel(a, a); *o++ = vec_mergeh(b, b); *o++ = vec_mergel(b, b); }
	}
#else
	for (uint32_t i = 0; i < frames; i++) for (uint32_t c = 0; c < 2; c++) to[2 * i + c] = raw[i * channels + (channels == 2 ? c : 0)] * (1.0f / 32768);
#endif
}

// Muestras [from, from + n) contadas desde el principio de la primera vuelta. Lo que no hay sale en silencio; false si faltó
// algo que el descodificador debía haber dejado.
bool fetch(const Voice& v, int32_t from, uint32_t n, uint32_t end)
{
	const ClipData* d = v.clip;
	const uint32_t channels = d->channels;
	int16_t* to = raw;
	bool whole = true;
	while (n != 0)
	{
		uint32_t k = n;
		const int16_t* data = NULL;
		if (from < 0) k = (uint32_t)-from < n ? (uint32_t)-from : n;
		else if ((uint32_t)from >= end) {}
		else
		{
			const uint32_t at = (uint32_t)from;
			if (end - at < k) k = end - at;
			if (v.stream == NULL || at < v.stream->origin)
			{
				const uint32_t place = at % v.lap;
				if (v.lap - place < k) k = v.lap - place;
				if (v.stream != NULL && v.stream->origin - at < k) k = v.stream->origin - at;
				if (place + k <= d->pcm_frames) data = d->pcm + place * channels;
			}
			else
			{
				const uint32_t i = at - v.stream->origin, left = atomic_get(&v.stream->written) - i, place = i & (RING_FRAMES - 1);
				if ((int32_t)left <= 0 || left > RING_FRAMES) whole = false;
				else
				{
					if (left < k) k = left;
					if (RING_FRAMES - place < k) k = RING_FRAMES - place;
					data = v.stream->ring + place * channels;
				}
			}
		}
		if (data) memcpy(to, data, k * channels * 2); else memset(to, 0, k * channels * 2);
		to += k * channels; from += (int32_t)k; n -= k;
	}
	return whole;
}

inline V4 pair_load(const float* p)
{
#ifdef __ALTIVEC__
	return (V4)vec_perm(vec_ld(0, p), vec_ld(15, p), vec_lvsl(0, p));
#else
	V4 v; memcpy(&v, p, 16); return v;
#endif
}
#define SHUFFLE(a, b, i, j, k, l) __builtin_shuffle(a, b, (__attribute__((vector_size(16))) int32_t){ i, j, k, l })

// n muestras de la voz en voice_out, desde su posición y sin moverla.
bool render(const Voice& v, uint32_t n, uint32_t end, uint32_t whole_step, uint32_t part_step)
{
	uint32_t place[AUDIO_BLOCK], phase[AUDIO_BLOCK];
	int32_t part[AUDIO_BLOCK] __attribute__((aligned(16)));
	float between[AUDIO_BLOCK] __attribute__((aligned(16)));
	uint32_t at = 0, f = v.fraction;
	for (uint32_t i = 0; i < n; i++)
	{
		place[i] = at; phase[i] = f >> 26; part[i] = (int32_t)(f >> 2 & 0xFFFFFF);
		f += part_step; at += whole_step + (f < part_step);
	}
	const uint32_t need = place[n - 1] + TAPS_FIR;
	const bool ok = fetch(v, (int32_t)v.at - 3, need, end);
	to_pairs(v.clip->channels, need, input);
	if (v.fraction == 0 && whole_step == 1 && part_step == 0) { memcpy(voice_out, input + 6, n * 8); return ok; }
	for (uint32_t i = 0; i < n; i++) between[i] = (float)part[i] * (1.0f / 16777216);
	V4* out = (V4*)voice_out;
	for (uint32_t i = 0; i < n; i += 2)
	{
		V4 s[2];
		for (uint32_t j = 0; j < 2; j++)
		{
			const uint32_t k = i + j < n ? i + j : i;
			const V4 *c = (const V4*)filter[phase[k]][0], *d = (const V4*)filter[phase[k]][1], t = { between[k], between[k], between[k], between[k] };
			const float* p = input + 2 * place[k];
			s[j] = pair_load(p) * (c[0] + d[0] * t) + pair_load(p + 4) * (c[1] + d[1] * t) + pair_load(p + 8) * (c[2] + d[2] * t) + pair_load(p + 12) * (c[3] + d[3] * t);
		}
		*out++ = SHUFFLE(s[0], s[1], 0, 1, 4, 5) + SHUFFLE(s[0], s[1], 2, 3, 6, 7);
	}
	return ok;
}

void tap_write(uint32_t tap, const float* pairs, float left, float right)
{
	const uint32_t at = tap_count[tap] & (TAP_FRAMES - 1);
	float* to = tap_ring[tap] + 2 * at;                     // un bloque nunca cruza el final: 16384 es múltiplo de 256
	if (left == 1 && right == 1) memcpy(to, pairs, AUDIO_BLOCK * 8);
	else for (uint32_t i = 0; i < AUDIO_BLOCK; i++) { to[2 * i] = pairs[2 * i] * left; to[2 * i + 1] = pairs[2 * i + 1] * right; }
	atomic_put(&tap_count[tap], tap_count[tap] + AUDIO_BLOCK);
}

// Suma voice_out a la mezcla; la ganancia va de now a goal en línea recta para que ningún cambio dé un chasquido.
void add(float* out, float* now, const float* goal)
{
	const float a = now[0], b = now[1], da = (goal[0] - a) / AUDIO_BLOCK, db = (goal[1] - b) / AUDIO_BLOCK;
	V4 g = { a, b, a + da, b + db };
	const V4 step = { 2 * da, 2 * db, 2 * da, 2 * db };
	V4* o = (V4*)out;
	const V4* in = (const V4*)voice_out;
	for (uint32_t i = 0; i < AUDIO_BLOCK / 2; i++) { o[i] += in[i] * g; g += step; }
	now[0] = goal[0]; now[1] = goal[1];
}

// Energía que la voz manda al atenuador en este bloque.
float sent(float left, float right)
{
	const V4 g = { left, right, left, right };
	const V4* in = (const V4*)voice_out;
	V4 sum = { 0, 0, 0, 0 };
	for (uint32_t i = 0; i < AUDIO_BLOCK / 2; i++) { const V4 x = in[i] * g; sum += x * x; }
	return sum[0] + sum[1] + sum[2] + sum[3];
}
// Ganancia del atenuador para este bloque, con lo enviado en el anterior: esos 5 ms no se notan en un ataque de decenas, y a cambio
// da igual en qué orden se mezclen las voces. La bajada se suaviza en decibelios, y en reposo la ganancia es exactamente 1.
void duck_step()
{
	const float energy = duck_energy;
	duck_energy = 0;
	if (!atomic_get(&duck_on)) { duck_db = 0; duck_gain = 1; return; }
	float goal = 0;
	if (energy > 0)
	{
		const float over = 10 * log10f(energy * (1.0f / (2 * AUDIO_BLOCK))) - duck.threshold, half = duck.knee * 0.5f;
		if (over >= half) goal = duck.slope * over;
		else if (over > -half) goal = duck.slope * (over + half) * (over + half) / (2 * duck.knee);      // codo: parábola entre las dos rectas
	}
	duck_db += (goal - duck_db) * (goal < duck_db ? duck.attack : duck.release);
	if (fabsf(goal - duck_db) < 0.01f) duck_db = goal;       // sin esto no llegaría nunca
	const float total = duck_db + duck.makeup;
	duck_gain = total == 0 ? 1 : powf(10, total * 0.05f);
}

inline void mark(Voice& v, uint32_t block, float step)
{
	Mark& m = v.marks[block % AUDIO_MARKS];
	atomic_put(&m.block, 0xFFFFFFFFu);
	m.at = v.at; m.fraction = (float)(v.fraction >> 8) * (1.0f / 16777216); m.step = step;
	atomic_put(&m.block, block);
}

void play(Voice& v, float* out, uint32_t block, bool audible)
{
	const int32_t want = atomic_get(&v.want);
	const bool stopping = want == VOICE_STOP || v.dismissed;
	if (stopping && (v.fresh || v.held || v.replaces)) { mark(v, block, 0); v.end_block = block; atomic_put(&v.state, (int32_t)VOICE_ENDED); return; }
	if (want != VOICE_PAUSE) v.held = false;
	else if (v.held || v.fresh) { v.held = true; mark(v, block, 0); return; }
	uint32_t skip = 0;
	if (v.delay)
	{
		if (v.delay >= AUDIO_BLOCK) { v.delay -= AUDIO_BLOCK; mark(v, block, 0); return; }
		skip = v.delay; v.delay = 0;
	}
	float step = v.step;
	if (!(step >= 0)) step = 0;
	if (step > MAX_STEP) step = MAX_STEP;
	const uint32_t whole = (uint32_t)step, part = (uint32_t)((double)(step - (float)whole) * 4294967296.0), n = AUDIO_BLOCK - skip;
	const uint32_t end = v.loop ? 0x7FFFFFFFu : (v.at / v.lap + 1) * v.lap;
	mark(v, block, skip ? 0 : step);                         // sin esto, la posición volvería atrás en el bloque siguiente

	const bool hush = stopping || want == VOICE_PAUSE;
	const float level[2] = { hush ? 0 : v.gain[0], hush ? 0 : v.gain[1] }, lower = v.ducked ? duck_gain : 1;
	const float goal[2] = { level[0] * lower, level[1] * lower };
	bool ready = true;
	if (audible)
	{
		ready = render(v, n, end, whole, part);
		if (skip) { memmove(voice_out + 2 * skip, voice_out, n * 8); memset(voice_out, 0, skip * 8); }
	}
	else memset(voice_out, 0, sizeof(voice_out));
	Voice* old = v.replaces ? &voices[(v.replaces - 1) % AUDIO_SLOTS] : NULL;
	if (old != NULL)
	{
		// Mientras no tenga datos sigue sonando la anterior y esta avanza callada: al entrar lo hace donde le toca.
		const bool gone = old->serial != (v.replaces - 1) / AUDIO_SLOTS || atomic_get(&old->state) != VOICE_PLAYING;
		if (ready || gone) { if (!gone) old->dismissed = true; v.replaces = 0; v.now[0] = v.now[1] = 0; }
		else memset(voice_out, 0, sizeof(voice_out));
	}
	else if (v.fresh) { v.now[0] = goal[0]; v.now[1] = goal[1]; }
	if (!ready) mixer_stats.starved++;
	v.fresh = false;
	if (v.tap >= 0) tap_write((uint32_t)v.tap, voice_out, level[0], level[1]);     // el espectro de la fuente no lleva el atenuador
	if (audible && !hush)
	{
		const float left = v.send[0], right = v.send[1];
		if (left != 0 || right != 0) duck_energy += sent(left, right);
	}
	if (audible && (v.now[0] != 0 || v.now[1] != 0 || goal[0] != 0 || goal[1] != 0)) add(out, v.now, goal);
	else { v.now[0] = goal[0]; v.now[1] = goal[1]; }

	const uint64_t moved = (uint64_t)v.fraction + (uint64_t)part * n;
	v.fraction = (uint32_t)moved;
	v.at += whole * n + (uint32_t)(moved >> 32);
	if (v.stream) atomic_put(&v.stream->read, (int32_t)(v.at - 4 - v.stream->origin));
	if (want == VOICE_PAUSE) v.held = true;
	if (v.at >= end) v.at = end;
	if (stopping || v.at >= end) { v.end_block = block; atomic_put(&v.state, (int32_t)VOICE_ENDED); }
}
}

void mixer_open()
{
	make_filter();
	memset((void*)clock_marks, 0xFF, sizeof(clock_marks));
	clock_at = 0; master_now = master_goal = 0; master_paused = false;
	duck_on = false; duck_energy = duck_db = 0; duck_gain = 1;
	memset(&mixer_stats, 0, sizeof(mixer_stats));
	memset(tap_ring, 0, sizeof(tap_ring));
}
void mixer_control(bool paused, bool listener) { atomic_put(&master_paused, paused); atomic_put(&listener_present, listener); }
void mixer_duck(const Duck* d)
{
	if (d != NULL) duck = *d;
	atomic_put(&duck_on, d != NULL);
}

void mixer_block(float* out, uint32_t block)
{
	memset(out, 0, AUDIO_BLOCK * 8);
	mixer_stats.blocks++;
	const bool paused = atomic_get(&master_paused), frozen = paused && master_now == 0;
	Mark& m = clock_marks[block % AUDIO_MARKS];
	atomic_put(&m.block, 0xFFFFFFFFu);
	m.at = clock_at; m.fraction = 0; m.step = frozen ? 0 : 1;
	atomic_put(&m.block, block);
	uint32_t list[AUDIO_SLOTS], count = 0;
	for (uint32_t i = 0; i < AUDIO_SLOTS; i++)
	{
		Voice& v = voices[i];
		const int32_t state = atomic_get(&v.state);
		if (state == VOICE_START) { v.at = v.start; v.fraction = 0; v.held = v.dismissed = false; v.fresh = true; atomic_put(&v.state, (int32_t)VOICE_PLAYING); }
		else if (state != VOICE_PLAYING) continue;
		list[count++] = i;
	}
	if (frozen) { for (uint32_t i = 0; i < count; i++) mark(voices[list[i]], block, 0); tap_write(TAPS, out, 1, 1); return; }
	clock_at += AUDIO_BLOCK;
	duck_step();
	if (count > mixer_stats.most_voices) mixer_stats.most_voices = count;
	// Si hay más voces que las reales, suenan las de menor número de prioridad y, a igualdad, las más nuevas. El resto avanza.
	const uint32_t real = audio_config.real < 1 ? 1 : (uint32_t)audio_config.real;
	if (count > real)
	{
		for (uint32_t i = 1; i < count; i++)
		{
			const uint32_t k = list[i];
			uint32_t j = i;
			for (; j > 0; j--)
			{
				const Voice &a = voices[list[j - 1]], &b = voices[k];
				if (a.priority < b.priority || (a.priority == b.priority && a.order > b.order)) break;
				list[j] = list[j - 1];
			}
			list[j] = k;
		}
	}
	// Las que sustituyen a otra van antes que ella: así la anterior se despide en el mismo bloque en que entra la nueva.
	for (int pass = 0; pass < 2; pass++)
		for (uint32_t i = 0; i < count; i++) { Voice& v = voices[list[i]]; if ((v.replaces != 0) == (pass == 0) && v.turn != block + 1) { v.turn = block + 1; play(v, out, block, i < real); } }

	master_goal = paused || !atomic_get(&listener_present) ? 0 : 1;
	if (master_now != 1 || master_goal != 1)
	{
		const float d = (master_goal - master_now) / AUDIO_BLOCK;
		for (uint32_t i = 0; i < AUDIO_BLOCK; i++) { const float g = master_now + d * (float)i; out[2 * i] *= g; out[2 * i + 1] *= g; }
		master_now = master_goal;
	}
	const V4 top = { 1, 1, 1, 1 }, bottom = -top;
	V4* o = (V4*)out;
	for (uint32_t i = 0; i < AUDIO_BLOCK / 2; i++) { V4 x = o[i]; x = x > top ? top : x; o[i] = x < bottom ? bottom : x; }
	tap_write(TAPS, out, 1, 1);
}

// ---- Voces desde el principal
uint32_t voice_start(const VoiceSetup* s)
{
	voices_collect();
	Voice* v = NULL;
	for (uint32_t i = 0; i < AUDIO_SLOTS && v == NULL; i++) if (voices[i].state == VOICE_FREE) v = &voices[i];
	if (v == NULL) { muse_warn_once("sonido: mas voces de las que caben", NULL); return 0; }
	ClipData* d = s->clip;
	memset((void*)v, 0, sizeof(*v));
	memset((void*)v->marks, 0xFF, sizeof(v->marks));
	v->serial = ++serials; v->order = ++orders;
	v->owner = s->owner; v->clip_id = s->clip_id; v->one_shot = s->one_shot; v->one_shot_scale = s->scale; v->replaces = s->replaces;
	v->clip = d; clip_retain(d);
	v->start = s->start; v->delay = s->delay; v->lap = s->loop ? d->loop_frames : d->frames;
	if (v->start >= v->lap) v->lap = d->frames;
	v->gain[0] = s->gain[0]; v->gain[1] = s->gain[1]; v->send[0] = s->send[0]; v->send[1] = s->send[1]; v->ducked = s->ducked; v->step = s->step; v->loop = s->loop; v->priority = s->priority; v->tap = s->tap;
	if (d->kind != CLIP_WHOLE) v->stream = stream_new(d, v->start < d->pcm_frames ? d->pcm_frames : v->start, v->lap);
	v->want = s->paused ? VOICE_PAUSE : VOICE_RUN;
	atomic_put(&v->state, (int32_t)VOICE_START);
	return v->serial * AUDIO_SLOTS + (uint32_t)(v - voices) + 1;
}
Voice* voice_get(uint32_t reference)
{
	if (reference == 0) return NULL;
	Voice* v = &voices[(reference - 1) % AUDIO_SLOTS];
	return v->serial == (reference - 1) / AUDIO_SLOTS && atomic_get(&v->state) != VOICE_FREE && !voice_heard_out(v) ? v : NULL;
}
bool voice_heard_out(const Voice* v) { return atomic_get(&v->state) == VOICE_ENDED && output_played() > v->end_block + 1; }
void voices_collect()
{
	for (uint32_t i = 0; i < AUDIO_SLOTS; i++)
	{
		Voice* v = &voices[i];
		if (!voice_heard_out(v)) continue;
		stream_drop(v->stream); clip_release(v->clip);
		v->stream = NULL; v->clip = NULL;
		atomic_put(&v->state, (int32_t)VOICE_FREE);
	}
}

namespace
{
// Marca del bloque que está sonando; false si la voz aún no estaba en él.
bool mark_at(const Mark* marks, double clock, Mark* out, float* inside)
{
	const uint32_t block = (uint32_t)(clock * (1.0 / AUDIO_BLOCK));
	const Mark* m = &marks[block % AUDIO_MARKS];
	if (atomic_get(&m->block) != block) return false;
	*out = *m;
	__atomic_thread_fence(__ATOMIC_ACQUIRE);
	if (atomic_get(&m->block) != block) return false;
	*inside = (float)(clock - (double)block * AUDIO_BLOCK);
	return true;
}
}
double voice_position(const Voice* v)
{
	Mark m; float inside;
	if (!mark_at(v->marks, output_clock(), &m, &inside)) return atomic_get(&v->state) == VOICE_ENDED ? v->at % v->lap : v->start;
	const uint32_t lap = m.at / v->lap;
	double at = (double)(m.at - lap * v->lap) + m.fraction + inside * m.step;
	while (at >= v->lap) at = v->loop ? at - v->lap : v->lap - 1;
	return at;
}
double mixer_dsp_time(double clock)
{
	static double last;
	Mark m; float inside;
	if (mark_at(clock_marks, clock, &m, &inside)) { const double t = ((double)m.at + inside * m.step) / AUDIO_RATE; if (t > last) last = t; }
	return last;
}

// ---- Lo último mezclado
int32_t tap_of(MuseId owner)
{
	int32_t best = 0;
	for (int32_t i = 0; i < TAPS; i++) { if (tap_owner[i] == owner) { tap_used[i] = ++tap_turn; return i; } if (tap_used[i] < tap_used[best]) best = i; }
	for (uint32_t i = 0; i < AUDIO_SLOTS; i++) if (voices[i].tap == best) voices[i].tap = -1;
	tap_owner[best] = owner; tap_used[best] = ++tap_turn;
	memset(tap_ring[best], 0, sizeof(tap_ring[best]));
	return best;
}
void tap_read(int32_t tap, int32_t channel, float* to, uint32_t count)
{
	const uint32_t which = tap < 0 ? (uint32_t)TAPS : (uint32_t)tap, end = atomic_get(&tap_count[which]);
	for (uint32_t i = 0; i < count; i++) to[i] = tap_ring[which][((end - count + i) & (TAP_FRAMES - 1)) * 2 + (channel & 1)];
}
