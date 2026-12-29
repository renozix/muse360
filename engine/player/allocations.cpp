// Prueba (QUIEN=1 al enlazar): qué llamadas tienen pedida la memoria de malloc en cada momento, y cuánto ha crecido cada una desde la
// primera captura de una canción. El motor lleva sus propias cuentas; esto es para lo demás.
#include "player.h"
#include "muse_player.h"
#include <stdlib.h>

#ifdef MUSE_WHO
extern "C"
{
void* __real_malloc(size_t); void* __real_calloc(size_t, size_t); void* __real_realloc(void*, size_t); void* __real_memalign(size_t, size_t); void __real_free(void*);
void* __wrap_malloc(size_t); void* __wrap_calloc(size_t, size_t); void* __wrap_realloc(void*, size_t); void* __wrap_memalign(size_t, size_t); void __wrap_free(void*);
}
namespace
{
enum { BLOCKS = 1 << 20, SITES = 1 << 14, DEPTH = 6 };
struct Block { uintptr_t p; uint32_t size, site; };
struct Site { uint32_t at[DEPTH]; int32_t live, count, before; };
Block* table;
Site* sites;
volatile int lock;
uint32_t lost, order[SITES];

struct Hold { Hold() { while (__atomic_exchange_n(&lock, 1, __ATOMIC_ACQUIRE)) { } } ~Hold() { __atomic_store_n(&lock, 0, __ATOMIC_RELEASE); } };
void start()
{
	if (table != NULL) return;
	table = (Block*)__real_calloc(BLOCKS, sizeof(Block));
	sites = (Site*)__real_calloc(SITES, sizeof(Site));
}
__attribute__((noinline)) uint32_t site_of()
{
	uint32_t at[DEPTH] = { 0 }, h = 2166136261u;
	uintptr_t* frame = (uintptr_t*)__builtin_frame_address(0);
	frame = (uintptr_t*)frame[0];
	for (int i = 0; i < DEPTH && frame != NULL; i++)
	{
		uintptr_t* up = (uintptr_t*)frame[0];
		if (up <= frame || (uintptr_t)up - (uintptr_t)frame > 0x100000) break;
		at[i] = (uint32_t)up[1];
		frame = up;
	}
	for (int i = 0; i < DEPTH; i++) h = (h ^ at[i]) * 16777619u;
	for (uint32_t i = h % SITES, n = 1; n < SITES; i = (i + 1) % SITES, n++)
	{
		if (sites[i].at[0] == 0) memcpy(sites[i].at, at, sizeof(at));
		if (!memcmp(sites[i].at, at, sizeof(at))) return i;
	}
	return 0;
}
uint32_t slot(uintptr_t p) { return (uint32_t)(p >> 3) * 2654435761u >> 12; }
void add(void* p, size_t size)
{
	if (p == NULL) return;
	Hold hold;
	start();
	const uint32_t s = site_of();
	uint32_t i = slot((uintptr_t)p), n = 0;
	for (; n < 4096 && table[i].p != 0 && table[i].p != 1; i = (i + 1) % BLOCKS) n++;
	if (n == 4096) { lost++; return; }
	table[i].p = (uintptr_t)p; table[i].size = (uint32_t)size; table[i].site = s;
	sites[s].live += (int32_t)size; sites[s].count++;
}
void drop(void* p)
{
	if (p == NULL || table == NULL) return;
	Hold hold;
	for (uint32_t i = slot((uintptr_t)p), n = 0; n < 4096 && table[i].p != 0; i = (i + 1) % BLOCKS, n++)
		if (table[i].p == (uintptr_t)p) { sites[table[i].site].live -= (int32_t)table[i].size; sites[table[i].site].count--; table[i].p = 1; return; }
}
}
void* __wrap_malloc(size_t n) { void* p = __real_malloc(n); add(p, n); return p; }
void* __wrap_calloc(size_t a, size_t b) { void* p = __real_calloc(a, b); add(p, a * b); return p; }
void* __wrap_memalign(size_t a, size_t n) { void* p = __real_memalign(a, n); add(p, n); return p; }
void* __wrap_realloc(void* old, size_t n) { drop(old); void* p = __real_realloc(old, n); add(p, n); return p; }
void __wrap_free(void* p) { drop(p); __real_free(p); }

// mode 0, todo; 1, se apunta para comparar; 2, lo que creció desde entonces.
void muse_who(int mode)
{
	if (table == NULL) return;
	uint32_t n = 0, total = 0;
	for (uint32_t i = 0; i < SITES; i++)
	{
		if (sites[i].at[0] == 0) continue;
		total += (uint32_t)sites[i].live;
		if (mode == 1) sites[i].before = sites[i].live;
		else order[n++] = i;
	}
	MUSE_LOG("quien: %u KiB vivos, perdidos=%u", (unsigned)(total >> 10), (unsigned)lost);
	if (mode == 1) return;
	static int how;
	how = mode;
	qsort(order, n, 4, [](const void* a, const void* b) { const Site& x = sites[*(const uint32_t*)a], &y = sites[*(const uint32_t*)b]; const int32_t p = how == 2 ? x.live - x.before : x.live, q = how == 2 ? y.live - y.before : y.live; return p < q ? 1 : p > q ? -1 : 0; });
	for (uint32_t i = 0; i < n && i < 45; i++)
	{
		const Site& s = sites[order[i]];
		MUSE_LOG("quien %6d KiB, %+6d, %6d bloques: %08x %08x %08x %08x %08x %08x", (int)(s.live >> 10), (int)((s.live - s.before) >> 10), (int)s.count, (unsigned)s.at[0], (unsigned)s.at[1], (unsigned)s.at[2], (unsigned)s.at[3], (unsigned)s.at[4], (unsigned)s.at[5]);
	}
}
#else
void muse_who(int) { }
#endif
