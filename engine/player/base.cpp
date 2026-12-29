// Lo común a todos los módulos: avisos, errores, hilos, memoria y cadenas.
#include "muse_player.h"
#include "muse_base.h"
#include "engine_render.h"
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/thread.h"
#include <malloc.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

extern "C" { void* GC_call_with_alloc_lock(void* (*call)(void*), void* data); void GC_free_profile(unsigned* kib, unsigned* count); extern unsigned xenon_gc_returned, xenon_gc_recovered; }

namespace
{
struct Lock
{
	pthread_mutex_t* mutex;
	explicit Lock(pthread_mutex_t* m) : mutex(m) { pthread_mutex_lock(m); }
	~Lock() { pthread_mutex_unlock(mutex); }
};

// r13 lleva el KPCR de cada hilo; la base de la pila (+0x70) lo identifica sin llamar al kernel.
inline uint32_t stack_base()
{
	uintptr_t p;
	__asm__("mr %0,13" : "=r"(p));
	return *(const volatile uint32_t*)(p + 0x70);
}

// Los constructores estáticos corren en el hilo principal.
const uint32_t main_stack = stack_base();
}

// ---- Avisos
void muse_step(int step, const char* text)
{
	static uint32_t seen[4];
	if (step < 0 || step >= 128 || (seen[step >> 5] >> (step & 31) & 1)) return;
	seen[step >> 5] |= 1u << (step & 31);
	MUSE_LOG("PASO %d %s", step, text ? text : "");
}

namespace
{
struct Warning { uint64_t key; uint32_t count; char text[84]; };
enum { WARNINGS = 512 };
Warning warnings[WARNINGS];
uint32_t warning_count, warning_lost;
pthread_mutex_t warning_lock = PTHREAD_MUTEX_INITIALIZER;
}

void muse_warn_once(const char* what, const char* detail)
{
	if (what == NULL) what = "";
	if (detail == NULL) detail = "";
	uint64_t key = muse_hash64(what, (uint32_t)strlen(what), false) * 31 ^ muse_hash64(detail, (uint32_t)strlen(detail), false);
	if (key == 0) key = 1;
	uint32_t at = (uint32_t)(key ^ key >> 32) % WARNINGS;
	char text[sizeof(warnings[0].text)];
	{
		Lock lock(&warning_lock);
		while (warnings[at].key != 0 && warnings[at].key != key) at = (at + 1) % WARNINGS;
		Warning& w = warnings[at];
		if (w.key == key) { w.count++; return; }
		if (warning_count >= WARNINGS - 1) { warning_lost++; return; }
		warning_count++;
		w.key = key;
		w.count = 1;
		snprintf(w.text, sizeof(w.text), "%s%s%s", what, *detail ? ": " : "", detail);
		memcpy(text, w.text, sizeof(text));
	}
	MUSE_LOG("aviso: %s", text);
}

void muse_warn_report()
{
	MUSE_LOG("avisos: distintos=%u sin sitio=%u", warning_count, warning_lost);
	for (uint32_t i = 0; i < WARNINGS; i++)
		if (warnings[i].key != 0 && warnings[i].count > 1) MUSE_LOG("  %u veces: %s", warnings[i].count, warnings[i].text);
}

// ---- Errores
void muse_throw(const char* space, const char* type, const char* text)
{
	const Il2CppImage* image = il2cpp_get_corlib();
	if (il2cpp_class_from_name(image, space, type) == NULL)
	{
		const Il2CppAssembly* core = il2cpp_domain_assembly_open(il2cpp_domain_get(), "UnityEngine.CoreModule");
		if (core != NULL && il2cpp_class_from_name(il2cpp_assembly_get_image(core), space, type) != NULL) image = il2cpp_assembly_get_image(core);
		else { muse_warn_once("excepcion sin clase", type); space = "System"; type = "Exception"; }
	}
	il2cpp_raise_exception(il2cpp_exception_from_name_msg(image, space, type, text ? text : ""));
	abort();
}

void muse_throw_null(const char* what) { muse_throw("System", "NullReferenceException", what ? what : "Object reference not set to an instance of an object"); }
void muse_throw_argument(const char* what) { muse_throw("System", "ArgumentException", what ? what : "Value does not fall within the expected range."); }

static bool fatal_pending, leaving;
void muse_fatal(const char* format, ...)
{
	static int entered;
	char text[400];
	va_list args;
	va_start(args, format);
	vsnprintf(text, sizeof(text), format, args);
	va_end(args);
	MUSE_LOG("FATAL: %s", text);
	// Un segundo fallo, aquí dentro o en otro hilo, no repite el informe.
	const bool first = __atomic_exchange_n(&entered, 1, __ATOMIC_ACQ_REL) == 0;
	if (first) { muse_memory_report("fatal"); muse_warn_report(); }
	// La salida la hace el hilo principal: cierra la pantalla, y con una ventana de la consola abierta hay que seguir presentando.
	if (muse_is_main_thread()) { if (!__atomic_exchange_n(&leaving, true, __ATOMIC_ACQ_REL)) { muse_log_flush(); render_wait_system_ui(); } _exit(3); }
	__atomic_store_n(&fatal_pending, true, __ATOMIC_RELEASE);
	xsdk_thread_sleep(2000);
	while (__atomic_load_n(&leaving, __ATOMIC_ACQUIRE)) xsdk_thread_sleep(100);       // el principal ya está saliendo
	_exit(3);
}
void muse_fatal_check() { if (__atomic_load_n(&fatal_pending, __ATOMIC_ACQUIRE) && !__atomic_exchange_n(&leaving, true, __ATOMIC_ACQ_REL)) { muse_log_flush(); render_wait_system_ui(); _exit(3); } }

// ---- Hilos
bool muse_is_main_thread() { return stack_base() == main_stack; }

int64_t muse_time_us()
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

namespace
{
struct Deferred { void (*call)(void*); void* argument; };
MuseArray<Deferred> deferred;
pthread_mutex_t deferred_lock = PTHREAD_MUTEX_INITIALIZER;
}

void muse_defer(void (*call)(void*), void* argument)
{
	Deferred d = { call, argument };
	Lock lock(&deferred_lock);
	deferred.push(d, MUSE_MEM_MISC);
}

void muse_defer_run()
{
	// Lo encolado mientras se vacía queda para la vez siguiente: así no se alarga sin fin.
	MuseArray<Deferred> batch;
	{
		Lock lock(&deferred_lock);
		if (deferred.count == 0) return;
		batch = deferred;
		memset((void*)&deferred, 0, sizeof(deferred));
	}
	for (uint32_t i = 0; i < batch.count; i++)
	{
		const Deferred d = batch[i];
		muse_guard("muse_defer", [&] { d.call(d.argument); });
	}
	// No se guarda de repuesto: su tamaño dependería de cuántos objetos suelte de golpe el finalizador.
	batch.clear();
}

// ---- Memoria. Delante de cada bloque van su tamaño, su uso y cuánto se adelantó para alinearlo.
namespace
{
struct Head { uint32_t size; uint8_t use, shift; uint16_t mark; };
static_assert(sizeof(Head) == 8, "la cabecera ocupa lo que malloc garantiza de alineado");
enum { HEAD_MARK = 0x4D42, HEAD_FREED = 0xDEAD, RESERVE = 8 << 20, CHECK_EVERY = 256 << 10 };
size_t used[MUSE_MEM_COUNT];
size_t limit;
// Desde este tamaño cada bloque va en páginas propias y al soltarlo vuelven al sistema. xsdk trae 256 KiB; con menos quedan menos huecos en
// el montón después de cada carga.
enum { APART = 64 << 10 };
__attribute__((constructor)) void set_threshold() { mallopt(M_MMAP_THRESHOLD, APART); }
uint32_t blocks[MUSE_MEM_COUNT];
uint32_t since_check;
const char* const use_names[MUSE_MEM_COUNT] = { "objetos", "datos", "archivos", "texturas", "mallas", "interfaz", "fuentes", "sonido", "animacion", "otros" };

// malloc alinea a 8: con 16 bytes de más caben siempre la cabecera y el ajuste.
void* allocate(size_t bytes, int use, bool zero)
{
	if (bytes > 0x40000000u) return NULL;
	if (__builtin_expect(muse_sample_due, 0)) muse_sample();
	char* raw = (char*)(zero ? calloc(1, bytes + 16) : malloc(bytes + 16));
	if (raw == NULL) return NULL;
	char* user = (char*)(((uintptr_t)raw + sizeof(Head) + 15) & ~(uintptr_t)15);
	Head* h = (Head*)user - 1;
	h->size = (uint32_t)bytes; h->use = (uint8_t)use; h->shift = (uint8_t)(user - raw); h->mark = HEAD_MARK;
	__atomic_fetch_add(&used[use], bytes, __ATOMIC_RELAXED);
	__atomic_fetch_add(&blocks[use], 1u, __ATOMIC_RELAXED);
	return user;
}

Head* head_of(void* memory)
{
	Head* h = (Head*)memory - 1;
	if (h->mark != HEAD_MARK) muse_fatal("bloque de memoria %s: %p", h->mark == HEAD_FREED ? "liberado dos veces" : "ajeno o pisado", memory);
	return h;
}
}

void* muse_alloc(size_t bytes, int use)
{
	void* p = allocate(bytes, use, true);
	if (p == NULL) muse_fatal("sin memoria: %u bytes para %s", (unsigned)bytes, use_names[use]);
	return p;
}

void* muse_try_alloc(size_t bytes, int use)
{
	// Preguntar al kernel en cada bloque pequeño costaría más que reservarlo.
	uint32_t pending = __atomic_add_fetch(&since_check, (uint32_t)bytes, __ATOMIC_RELAXED);
	if (bytes >= 65536 || pending >= CHECK_EVERY)
	{
		__atomic_store_n(&since_check, 0u, __ATOMIC_RELAXED);
		if (muse_memory_free() < (uint64_t)bytes + RESERVE) return NULL;
	}
	return allocate(bytes, use, true);
}

void* muse_try_alloc_keep(size_t bytes, int use, size_t keep)
{
	return muse_memory_free() < (uint64_t)bytes + keep ? NULL : allocate(bytes, use, true);
}

void* muse_realloc(void* memory, size_t bytes, int use)
{
	if (memory == NULL) return muse_alloc(bytes, use);
	const uint32_t old = head_of(memory)->size;
	void* p = allocate(bytes, use, false);
	if (p == NULL) muse_fatal("sin memoria: %u bytes para %s", (unsigned)bytes, use_names[use]);
	memcpy(p, memory, old < bytes ? old : bytes);
	if (bytes > old) memset((char*)p + old, 0, bytes - old);
	muse_free(memory);
	return p;
}

void muse_free(void* memory)
{
	if (memory == NULL) return;
	Head* h = head_of(memory);
	__atomic_fetch_sub(&used[h->use], (size_t)h->size, __ATOMIC_RELAXED);
	__atomic_fetch_sub(&blocks[h->use], 1u, __ATOMIC_RELAXED);
	h->mark = HEAD_FREED;
	free((char*)memory - h->shift);
}

size_t muse_memory_used(int use) { return use >= 0 && use < MUSE_MEM_COUNT ? __atomic_load_n(&used[use], __ATOMIC_RELAXED) : 0; }

void muse_memory_limit(size_t bytes) { limit = bytes; }

size_t muse_memory_free()
{
	if (limit != 0)
	{
		const struct mallinfo m = mallinfo();
		const size_t taken = render_memory_used() + il2cpp_gc_get_heap_size() + m.arena + m.hblkhd;
		return taken < limit ? limit - taken : 0;
	}
	MM_QUERY_STATISTICS_RESULT s;
	memset(&s, 0, sizeof(s));
	s.size = sizeof(s);
	return MmQueryStatistics(&s) >= 0 ? (size_t)s.title.available_pages * 4096 : 0;
}

// Reparto de la consola, en KiB. Lo que falte hasta el total es del propio sistema o de lo que él cuenta aparte. En Xenia casi todo es cero.
const char* muse_memory_line(char* line, size_t size)
{
	MM_QUERY_STATISTICS_RESULT s;
	memset(&s, 0, sizeof(s));
	s.size = sizeof(s);
	if (MmQueryStatistics(&s) < 0) { snprintf(line, size, "sin datos"); return line; }
	const struct mallinfo m = mallinfo();
	size_t engine = 0;
	for (int i = 0; i < MUSE_MEM_COUNT; i++) engine += used[i];
	snprintf(line, size, "libre=%u fisica=%u virtual=%u monton=%u pilas=%u imagen=%u reserva=%u tablas=%u cache=%u sistema=%u | gpu=%u cs=%u malloc=%u aparte=%u motor=%u",
		(unsigned)s.title.available_pages * 4, (unsigned)s.title.physical_pages * 4, (unsigned)s.title.virtual_pages * 4, (unsigned)s.title.heap_pages * 4, (unsigned)s.title.stack_pages * 4,
		(unsigned)s.title.image_pages * 4, (unsigned)s.title.pool_pages * 4, (unsigned)s.title.page_table_pages * 4, (unsigned)s.title.cache_pages * 4, (unsigned)s.kernel_pages * 4,
		(unsigned)(render_memory_used() >> 10), (unsigned)(il2cpp_gc_get_heap_size() >> 10), (unsigned)m.arena >> 10, (unsigned)m.hblkhd >> 10, (unsigned)(engine >> 10));
	return line;
}

void muse_memory_report(const char* when)
{
	const struct mallinfo m = mallinfo();
	char line[320];
	MUSE_LOG("memoria %s: %s", when, muse_memory_line(line, sizeof(line)));
	MUSE_LOG("memoria %s: libre=%u KiB; malloc usado=%u pedido=%u KiB; recolector usado=%u pedido=%u KiB", when, (unsigned)(muse_memory_free() >> 10),
		(unsigned)m.uordblks >> 10, (unsigned)m.arena >> 10, (unsigned)(il2cpp_gc_get_used_size() >> 10), (unsigned)(il2cpp_gc_get_heap_size() >> 10));
	// En un error fatal no se mira: el hilo que falla puede tener ya el cerrojo del recolector.
	struct Profile { unsigned kib[6], count[6]; } profile;
	const unsigned* kib = profile.kib;
	const unsigned* count = profile.count;
	if (strcmp(when, "fatal") != 0) GC_call_with_alloc_lock([](void* p) -> void* { GC_free_profile(((Profile*)p)->kib, ((Profile*)p)->count); return NULL; }, &profile);
	else memset(&profile, 0, sizeof(profile));
	MUSE_LOG("memoria %s: huecos de C# sin devolver, por tamaño (<16, <32, <64, <128, <256 y más): %u en %u, %u en %u, %u en %u, %u en %u, %u en %u, %u en %u; devuelto=%u recuperado=%u KiB", when,
		kib[0], count[0], kib[1], count[1], kib[2], count[2], kib[3], count[3], kib[4], count[4], kib[5], count[5], xenon_gc_returned, xenon_gc_recovered);
	for (int i = 0; i < MUSE_MEM_COUNT; i++)
		if (used[i] != 0) MUSE_LOG("  %s: %u KiB en %u bloques", use_names[i], (unsigned)((used[i] + 1023) >> 10), blocks[i]);
}

// ---- Cadenas
char* muse_strdup(const char* text, int use)
{
	if (text == NULL) text = "";
	const size_t n = strlen(text);
	char* p = (char*)muse_alloc(n + 1, use);
	memcpy(p, text, n);
	return p;
}

Il2CppString* muse_string_new(const char* utf8) { return il2cpp_string_new(utf8 ? utf8 : ""); }

uint32_t muse_string_utf8(Il2CppString* text, char* buffer, uint32_t size)
{
	const Il2CppChar* c = text ? il2cpp_string_chars(text) : NULL;
	const int32_t n = text ? il2cpp_string_length(text) : 0;
	uint32_t need = 0, at = 0;
	bool cut = size == 0;
	for (int32_t i = 0; i < n; i++)
	{
		uint32_t u = c[i];
		if (u >= 0xD800 && u < 0xE000)
		{
			if (u < 0xDC00 && i + 1 < n && c[i + 1] >= 0xDC00 && c[i + 1] < 0xE000) u = 0x10000 + ((u - 0xD800) << 10) + (c[++i] - 0xDC00u);
			else u = 0xFFFD;
		}
		const uint32_t bytes = u < 0x80 ? 1 : u < 0x800 ? 2 : u < 0x10000 ? 3 : 4;
		need += bytes;
		if (cut || at + bytes >= size) { cut = true; continue; }
		if (bytes == 1) { buffer[at++] = (char)u; continue; }
		static const uint8_t lead[5] = { 0, 0, 0xC0, 0xE0, 0xF0 };
		buffer[at++] = (char)(lead[bytes] | u >> (6 * (bytes - 1)));
		for (uint32_t k = bytes - 1; k-- > 0;) buffer[at++] = (char)(0x80 | (u >> (6 * k) & 0x3F));
	}
	if (size != 0) buffer[at] = 0;
	return need;
}

char* muse_string_dup(Il2CppString* text, int use)
{
	const uint32_t n = muse_string_utf8(text, NULL, 0);
	char* p = (char*)muse_alloc(n + 1, use);
	muse_string_utf8(text, p, n + 1);
	return p;
}

namespace
{
template<class T> T fnv(const char* text, uint32_t length, bool lower, T h, T prime)
{
	for (uint32_t i = 0; i < length; i++)
	{
		uint8_t c = (uint8_t)text[i];
		if (lower && c >= 'A' && c <= 'Z') c += 32;
		h = (h ^ c) * prime;
	}
	return h;
}
}
uint64_t muse_hash64(const char* text, uint32_t length, bool lower) { return fnv<uint64_t>(text, length, lower, 0xcbf29ce484222325ull, 0x100000001b3ull); }
uint32_t muse_hash32(const char* text, uint32_t length, bool lower) { return fnv<uint32_t>(text, length, lower, 0x811c9dc5u, 0x01000193u); }
