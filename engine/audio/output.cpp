// Salida: el hilo que mezcla y entrega bloques a la consola, y el reloj de lo que ya sonó.
// Latencia: una orden entra en el siguiente bloque que se mezcla, con AUDIO_AHEAD en cola: de 32 a 37 ms hasta que la consola lo
// recoge. Lo que tarde después el aparato no se conoce desde aquí. El reloj descuenta la cola, no el aparato.
#include "audio.h"
#include "xsdk/audio.h"
#include "xsdk/thread.h"

double output_idle;
void (*output_tap)(uint32_t block, const float* frame);

namespace
{
enum { STACK = 64 << 10, WAIT_MS = 50, HARDWARE_THREAD = 2 };
const double BLOCK_US = AUDIO_BLOCK * 1e6 / AUDIO_RATE;
HANDLE thread;
bool device, stopping, stuck;
// Instante en que habría empezado el bloque 0. Un solo double alineado: el procesador lo lee y lo escribe de una vez.
double zero_us;
bool zero_known;
uint32_t taken;                                             // sin consola: bloques que da por recogidos el hilo
pthread_mutex_t clock_lock = PTHREAD_MUTEX_INITIALIZER;
double last_clock;
float pairs[AUDIO_BLOCK * 2] __attribute__((aligned(16)));

uint32_t device_played()
{
	if (!device) return atomic_get(&taken);
	XsdkAudioStats s;
	xsdk_audio_stats(&s);
	return s.played;
}
void deliver(uint32_t block, float* frame)
{
	const int64_t start = muse_time_us();
	mixer_block(pairs, block);
	if (frame)
	{
		for (uint32_t i = 0; i < AUDIO_BLOCK; i++) { frame[i] = pairs[2 * i]; frame[AUDIO_BLOCK + i] = pairs[2 * i + 1]; }
		memset(frame + 2 * AUDIO_BLOCK, 0, (XSDK_AUDIO_FRAME_FLOATS - 2 * AUDIO_BLOCK) * sizeof(float));
		if (output_tap) output_tap(block, frame);
	}
	const uint32_t us = (uint32_t)(muse_time_us() - start);
	mixer_stats.busy_us += us;
	if (us > mixer_stats.longest_us) mixer_stats.longest_us = us;
}
// Al despertar, la consola acaba de recoger un bloque. El hilo puede llegar tarde, nunca pronto: vale la medida más temprana, y
// la referencia se deja llevar despacio hacia las tardías por si el reloj del sonido va más lento que el de la CPU.
void anchor()
{
	const uint32_t played = device_played();
	if (played == 0) return;
	const double now = (double)muse_time_us() - (played - 1) * BLOCK_US, d = now - zero_us;
	if (!zero_known || d < 0 || d > 2 * BLOCK_US) zero_us = now; else zero_us += d * (1.0 / 64);
	atomic_put(&zero_known, true);
}

uint32_t feed(void*)
{
	uint32_t block = 0, seen = 0;
	while (!atomic_get(&stopping))
	{
		float* frame;
		const NTSTATUS status = xsdk_audio_next_frame(WAIT_MS, &frame);
		if (status == STATUS_IO_TIMEOUT) continue;
		if (status != STATUS_SUCCESS) break;
		if (device_played() != seen) { seen = device_played(); anchor(); }
		deliver(block++, frame);
		xsdk_audio_queue_frame();
	}
	return 0;
}
// Sin salida de la consola el juego sigue necesitando que el tiempo de la música avance.
uint32_t pace(void*)
{
	const int64_t start = muse_time_us();
	uint32_t block = 0;
	while (!atomic_get(&stopping))
	{
		const uint32_t played = 1 + (uint32_t)((double)(muse_time_us() - start) / BLOCK_US);
		if (played != taken && block >= played) { atomic_put(&taken, played); anchor(); }
		if (block < played + AUDIO_AHEAD) deliver(block++, NULL); else xsdk_thread_sleep(1);
	}
	return 0;
}
}

uint32_t output_played() { return thread ? device_played() : (uint32_t)(output_idle * (1.0 / AUDIO_BLOCK)) + 1; }
double output_clock()
{
	if (!thread) return output_idle;
	pthread_mutex_lock(&clock_lock);
	const uint32_t played = device_played();
	double t = 0;
	if (played != 0 && atomic_get(&zero_known))
	{
		// Entre dos bloques manda la CPU, sin salirse del que está sonando.
		t = ((double)muse_time_us() - zero_us) * (AUDIO_RATE * 1e-6);
		const double first = (double)(played - 1) * AUDIO_BLOCK, end = first + AUDIO_BLOCK;
		if (t < first) t = first;
		if (t > end) t = end;
	}
	if (t < last_clock) t = last_clock; else last_clock = t;
	pthread_mutex_unlock(&clock_lock);
	return t;
}

void output_open()
{
	if (thread || stuck) return;
	stopping = false; zero_known = false; last_clock = 0; taken = 0;
	NTSTATUS status = xsdk_audio_open(AUDIO_AHEAD);
	device = status == STATUS_SUCCESS;
	if (!device) MUSE_LOG("sonido: xsdk_audio_open 0x%08X; la mezcla sigue sin salida", (unsigned)status);
	HANDLE h = 0;
	status = xsdk_thread_create_on(&h, STACK, device ? feed : pace, NULL, HARDWARE_THREAD);
	if (status == STATUS_SUCCESS) { thread = h; return; }
	MUSE_LOG("sonido: sin hilo de mezcla 0x%08X", (unsigned)status);
	if (device) xsdk_audio_close();
	device = false;
}
void output_close()
{
	if (!thread) return;
	atomic_put(&stopping, true);
	XsdkAudioStats s;
	xsdk_audio_stats(&s);
	if (device) MUSE_LOG("sonido: recogidos=%u silencios=%u menos_en_cola=%u hueco_us=%u", (unsigned)s.played, (unsigned)s.silent, (unsigned)s.fewest_queued, (unsigned)s.longest_wait_us);
	output_idle = output_clock();
	if (device) xsdk_audio_close();
	// Se sondea en vez de bloquearse: un hilo esperando a otro detiene el sonido del sistema.
	const int64_t now = 0;
	NTSTATUS status = STATUS_TIMEOUT;
	for (int i = 0; i < 2000 && (status = NtWaitForSingleObjectEx(thread, USER_MODE, 0, &now)) == STATUS_TIMEOUT; i++) xsdk_thread_sleep(1);
	NtClose(thread);
	thread = 0; device = false;
	if (status != STATUS_SUCCESS) { stuck = true; MUSE_LOG("sonido: el hilo de mezcla no termino"); }
}
