// Perfil de los tirones (perfil=1): un hilo levanta una marca cada pocos milisegundos y el principal, la próxima vez que pide
// memoria, anota su propia pila. No hace falta parar a nadie. Si un fotograma sale largo, sus muestras van al registro y
// En el PC se suman por función. __wrap_GC_malloc solo entra si se enlaza con PERFIL=1.
#include "player.h"
#include "xsdk/thread.h"
#include <pthread.h>

volatile bool muse_sample_due;

namespace
{
enum { EVERY_MS = 3, DEPTH = 40, SAMPLES = 1200 };
struct Sample { uint32_t ms, depth, pc[DEPTH]; };
Sample* samples;
uint32_t taken;
int64_t last;
pthread_t timer;

void* timer_main(void*) { for (;;) { xsdk_thread_sleep(EVERY_MS); muse_sample_due = true; } return NULL; }
}

void muse_sample()
{
	if (samples == NULL || !muse_is_main_thread()) return;
	muse_sample_due = false;
	if (taken >= SAMPLES) return;
	Sample& s = samples[taken++];
	const int64_t now = muse_time_us();
	s.ms = (uint32_t)((now - last) / 1000);
	last = now;
	s.depth = 0;
	for (uint32_t* frame = *(uint32_t**)__builtin_frame_address(0); s.depth < DEPTH && ((uintptr_t)frame & 3) == 0 && (uintptr_t)frame >= 0x10000 && frame[0] > (uint32_t)(uintptr_t)frame; frame = (uint32_t*)(uintptr_t)frame[0])
		s.pc[s.depth++] = frame[1];
}

bool MuseSpan::muse_profiling;
namespace
{
struct Row { const void* klass; int32_t message; uint32_t us, count; };
Row rows[256];
int64_t inside;                                             // lo ya contado dentro del mensaje en curso
}
void MuseSpan::begin() { if (!muse_is_main_thread()) return; outer = inside; inside = 0; from = muse_time_us(); }
void MuseSpan::end()
{
	const int64_t whole = muse_time_us() - from, own = whole - inside;
	inside = outer + whole;
	for (uint32_t i = (uint32_t)((uintptr_t)klass >> 4) + (uint32_t)message * 31, k = 0; k < 256; i++, k++)
	{
		Row& r = rows[i & 255];
		if (r.count == 0) { r.klass = klass; r.message = message; }
		if (r.klass != klass || r.message != message) continue;
		r.us += (uint32_t)own; r.count++;
		return;
	}
}
namespace
{
void rows_write()
{
	for (int n = 0; n < 14; n++)
	{
		Row* best = NULL;
		for (uint32_t i = 0; i < 256; i++) if (rows[i].us != 0 && (best == NULL || rows[i].us > best->us)) best = &rows[i];
		if (best == NULL || best->us < 300) break;
		MUSE_LOG("guion: %u us en %u de %s, mensaje %d", (unsigned)best->us, (unsigned)best->count, il2cpp_class_get_name((Il2CppClass*)best->klass), (int)best->message);
		best->us = 0;
	}
}
}

void muse_profile_start()
{
	MuseSpan::muse_profiling = true;
	samples = (Sample*)muse_alloc(SAMPLES * sizeof(Sample), MUSE_MEM_MISC);
	last = muse_time_us();
	pthread_create(&timer, NULL, timer_main, NULL);
}

// ---- Cronómetro de funciones sueltas: tiempo total y propio de cada una dentro de un tirón.
struct MuseCrono { const char* name; int64_t from, inner; MuseCrono* outer; MuseCrono(const char* n); ~MuseCrono(); };
namespace
{
struct Timed { const char* name; uint32_t whole, own, count; };
Timed timed[64];
MuseCrono* running;
}
MuseCrono::MuseCrono(const char* n) : name(muse_is_main_thread() ? n : NULL), from(0), inner(0), outer(NULL) { if (name) { outer = running; running = this; from = muse_time_us(); } }
MuseCrono::~MuseCrono()
{
	if (name == NULL) return;
	const int64_t us = muse_time_us() - from;
	running = outer;
	if (outer) outer->inner += us;
	for (Timed& t : timed)
	{
		if (t.name != NULL && t.name != name) continue;
		t.name = name; t.whole += (uint32_t)us; t.own += (uint32_t)(us - inner); t.count++;
		return;
	}
}
static void timed_write(bool slow)
{
	for (Timed& t : timed)
	{
		if (slow && t.whole >= 2000) MUSE_LOG("crono: %s total=%u propio=%u veces=%u", t.name, (unsigned)t.whole, (unsigned)t.own, (unsigned)t.count);
		t.whole = t.own = t.count = 0;
	}
}

void muse_profile_frame(bool slow)
{
	timed_write(slow);
	if (samples == NULL) return;
	if (slow)
	{
		if (muse_sample_due) muse_sample();
		rows_write();
		for (uint32_t i = 0; i < taken; i++)
		{
			char line[16 + DEPTH * 9];
			int n = snprintf(line, sizeof(line), "muestra: %u", (unsigned)samples[i].ms);
			for (uint32_t k = 0; k < samples[i].depth; k++) n += snprintf(line + n, sizeof(line) - n, " %x", (unsigned)samples[i].pc[k]);
			MUSE_LOG("%s", line);
		}
	}
	memset(rows, 0, sizeof(rows)); inside = 0;
	taken = 0;
	last = muse_time_us();
}

extern "C" void* __real_GC_malloc(size_t bytes);
extern "C" void* __wrap_GC_malloc(size_t bytes);
extern "C" void* __wrap_GC_malloc(size_t bytes)
{
	if (muse_sample_due) muse_sample();
	return __real_GC_malloc(bytes);
}

// Prueba de la comparación rápida de textos (MUSE_FAST_CHECK): cuenta y enseña las que no coinciden.
void muse_fast_checked(int quick, int slow, const uint16_t* text, int n, const uint16_t* part, int m);
void muse_fast_checked(int quick, int slow, const uint16_t* text, int n, const uint16_t* part, int m)
{
	static uint32_t done, wrong;
	done++;
	if ((quick != 0) != (slow != 0) && wrong++ < 20)
	{
		char a[120], b[120];
		int i = 0;
		for (; i < n && i < 119; i++) a[i] = text[i] < 127 ? (char)text[i] : '?';
		a[i] = 0;
		for (i = 0; i < m && i < 119; i++) b[i] = part[i] < 127 ? (char)part[i] : '?';
		b[i] = 0;
		MUSE_LOG("comparacion distinta: rapida=%d lenta=%d '%s' '%s'", quick, slow, a, b);
	}
	if (done % 20000 == 0) MUSE_LOG("comparaciones: %u hechas, %u distintas", (unsigned)done, (unsigned)wrong);
}
