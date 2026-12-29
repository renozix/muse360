/* Lo que bdwgc pide a la plataforma: memoria, detener y reanudar los demás hilos y recorrer sus pilas.
 * Un hilo se detiene con NtSuspendThread y su pila se recorre entera, de límite a base. No se leen sus registros: se cuenta con que el
 * kernel los guarda en esa misma pila.
 *
 * GC_push_all_stacks sigue a la función del mismo nombre de pthread_stop_world.c de bdwgc, cambiada para usar los límites de pila de la
 * consola. Aviso de ese archivo:
 *
 * Copyright (c) 1994 by Xerox Corporation.  All rights reserved.
 * Copyright (c) 1996 by Silicon Graphics.  All rights reserved.
 * Copyright (c) 1998 by Fergus Henderson.  All rights reserved.
 * Copyright (c) 2000-2009 by Hewlett-Packard Development Company.
 * All rights reserved.
 *
 * THIS MATERIAL IS PROVIDED AS IS, WITH ABSOLUTELY NO WARRANTY EXPRESSED
 * OR IMPLIED.  ANY USE IS AT YOUR OWN RISK.
 *
 * Permission is hereby granted to use or copy this program
 * for any purpose,  provided the above notices are retained on all copies.
 * Permission to modify the code and to distribute modified code is granted,
 * provided the above notices are retained, and a notice that the code was
 * modified is included with the above copyright notice.
 */
#include "private/pthread_support.h"
#include <stdint.h>
#include <string.h>
#include <time.h>
#include "xsdk/thread.h"
#include "xsdk/log.h"
#include "xsdk/kernel.h"

/* xsdk no las declara; el kernel las exporta (imports.txt). */
NTSTATUS NtSuspendThread(HANDLE, uint32_t *);
NTSTATUS NtResumeThread(HANDLE, uint32_t *);

/* Pausa antes de detener los hilos, en microsegundos. Solo sirve en Xenia: ver GC_stop_world. */
#ifndef XENON_GC_GRACE_US
#define XENON_GC_GRACE_US 1000
#endif

#define MAX_THREADS 128
typedef struct { pthread_t id; ptr_t base, limit; int used, suspended; } StackRange;
static StackRange ranges[MAX_THREADS];
/* 0 en marcha, 1 deteniendo, 2 detenidos, 3 recorriendo pilas, 4 marcando, 5 reanudando, 6 en la pausa previa; +100 * hueco en 1 y 5. */
volatile int xenon_gc_phase;
unsigned xenon_gc_suspended, xenon_gc_suspend_errors, xenon_gc_unknown_threads;

/* KPCR (r13): base de la pila en +0x70 y límite en +0x74. */
static uint32_t pcr(int offset)
{
	uintptr_t p;
	__asm__("mr %0,13" : "=r"(p));
	return *(const volatile uint32_t *)(p + offset);
}

ptr_t xenon_get_stack_bottom(void) { return (ptr_t)(uintptr_t)pcr(0x70); }

/* El sitio importa: el recolector mira las pilas y las tablas con mezcla de datos palabra a palabra, y todo número que caiga dentro del
 * montón retiene lo que haya ahí. En direcciones bajas pasa con los enteros y con cada par de letras UTF-16; desde 0x40000000, con los
 * decimales corrientes. Desde 0x60000000 no hay casi nada que se parezca. Esa zona va en páginas de 64 KiB, que además ahorran fallos de la
 * tabla de traducción al marcar. Todo va en una sola reserva: NtFreeVirtualMemory no acepta devolver un tramo a caballo entre dos. */
#define XENON_GC_BASE 0x60000000u
#define XENON_GC_PAGES MEM_LARGE_PAGES
#define XENON_GC_RESERVE (192u << 20)
#define UNIT 0x10000u

/* Con los hilos detenidos no se escribe en el registro: uno de ellos puede tener su cerrojo. Se apunta y se cuenta al reanudarlos. */
static struct { NTSTATUS status; uint32_t kib, at; } held[8];
static int held_count;
static void tell(NTSTATUS status, uint32_t kib, uint32_t at)
{
	if (xenon_gc_phase != 0) {
		if (held_count < 8) { held[held_count].status = status; held[held_count].kib = kib; held[held_count].at = at; held_count++; }
		return;
	}
	if (status < 0) xsdk_log_write("recolector: sin memoria para %u KiB en %08X (0x%08X)", (unsigned)kib, (unsigned)at, (unsigned)status);
	else xsdk_log_write("recolector: %u KiB en %08X", (unsigned)kib, (unsigned)at);
}
static void tell_held(void)
{
	int i;
	for (i = 0; i < held_count; i++) tell(held[i].status, held[i].kib, held[i].at);
	held_count = 0;
}

/* Páginas del kernel y no malloc: la pila de marcado crece con los hilos detenidos, y uno de ellos puede tener el cerrojo de malloc. Llegan a
 * cero. Si no caben en la reserva, van donde el kernel quiera. */
void *platform_get_mem(size_t bytes)
{
	static uint32_t next, end;
	const uint32_t rounded = (uint32_t)((bytes + UNIT - 1) & ~(size_t)(UNIT - 1));
	void *base = (void *)(uintptr_t)XENON_GC_BASE;
	uint32_t size = XENON_GC_RESERVE;
	NTSTATUS status;
	if (next == 0) {
		status = NtAllocateVirtualMemory(&base, &size, MEM_RESERVE | XENON_GC_PAGES, PAGE_READWRITE, 0);
		next = end = 1;
		if (status >= 0) { next = (uint32_t)(uintptr_t)base; end = next + size; }
		else xsdk_log_write("recolector: sin reserva de direcciones (0x%08X)", (unsigned)status);
	}
	base = 0;
	size = rounded;
	if (end - next >= rounded) {
		base = (void *)(uintptr_t)next;
		status = NtAllocateVirtualMemory(&base, &size, MEM_COMMIT | XENON_GC_PAGES, PAGE_READWRITE, 0);
		if (status >= 0) next += rounded;
	} else status = NtAllocateVirtualMemory(&base, &size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE, 0);
	tell(status, rounded >> 10, (uint32_t)(uintptr_t)base);
	if (status < 0) return 0;
	return base;
}

#ifdef USE_MUNMAP
/* Páginas libres del montón: se devuelven al sistema y se vuelven a pedir en unidades de 64 KiB. Fuera de la reserva no se toca nada,
 * pero la cuenta se lleva igual, para que lo devuelto y lo recuperado cuadren siempre. */
unsigned xenon_gc_returned, xenon_gc_recovered;
static uint32_t up(ptr_t p) { return ((uint32_t)(uintptr_t)p + UNIT - 1) & ~(UNIT - 1); }
static uint32_t down(ptr_t p) { return (uint32_t)(uintptr_t)p & ~(UNIT - 1); }
static int reserved(uint32_t from, uint32_t to) { return from >= XENON_GC_BASE && to <= XENON_GC_BASE + XENON_GC_RESERVE; }
static void give_back(uint32_t from, uint32_t to)
{
	void *base = (void *)(uintptr_t)from;
	uint32_t size = to - from;
	NTSTATUS status;
	if (from >= to) return;
	GC_unmapped_bytes += to - from;
	xenon_gc_returned += (to - from) >> 10;
	if (!reserved(from, to)) return;
	status = NtFreeVirtualMemory(&base, &size, MEM_DECOMMIT, 0);
	if (status < 0) xsdk_log_write("recolector: no se devuelven %u KiB en %08X (0x%08X)", (unsigned)((to - from) >> 10), (unsigned)from, (unsigned)status);
}

GC_INNER void GC_unmap(ptr_t start, size_t bytes) { give_back(up(start), down(start + bytes)); }

/* FALSE si no hay memoria: no cambia nada y quien llama busca otro bloque, recoge o amplía. */
GC_INNER GC_bool GC_remap(ptr_t start, size_t bytes)
{
	const uint32_t from = up(start), to = down(start + bytes);
	void *base = (void *)(uintptr_t)from;
	uint32_t size = to - from;
	if (from >= to) return TRUE;
	if (reserved(from, to)) {
		const NTSTATUS status = NtAllocateVirtualMemory(&base, &size, MEM_COMMIT | XENON_GC_PAGES, PAGE_READWRITE, 0);
		if (status < 0) { tell(status, (to - from) >> 10, from); return FALSE; }
	}
	GC_unmapped_bytes -= to - from;
	xenon_gc_recovered += (to - from) >> 10;
	return TRUE;
}

/* Dos bloques seguidos ya devueltos que se van a unir: falta lo que quedó en medio por alineación. */
GC_INNER void GC_unmap_gap(ptr_t start1, size_t bytes1, ptr_t start2, size_t bytes2)
{
	const uint32_t to1 = down(start1 + bytes1), from2 = up(start2);
	const int whole1 = up(start1) < to1, whole2 = from2 < down(start2 + bytes2);
	give_back(whole1 ? to1 : up(start1), whole2 ? from2 : down(start2 + bytes2));
}
#endif

static StackRange *find(pthread_t id)
{
	int i;
	for (i = 0; i < MAX_THREADS; i++)
		if (ranges[i].used && THREAD_EQUAL(ranges[i].id, id)) return &ranges[i];
	return 0;
}

/* Anota los límites de la pila del hilo actual. La llama GarbageCollector::RegisterThread; la del hilo principal la anota GC_stop_init. */
void xenon_gc_note_thread(void)
{
	int i;
	StackRange *r;
	DCL_LOCK_STATE;
	LOCK();
	r = find(pthread_self());
	for (i = 0; r == 0 && i < MAX_THREADS; i++)
		if (!ranges[i].used) r = &ranges[i];
	if (r != 0) {
		r->id = pthread_self();
		r->base = (ptr_t)(uintptr_t)pcr(0x70);
		r->limit = (ptr_t)(uintptr_t)pcr(0x74);
		r->suspended = 0;
		r->used = 1;
	}
	UNLOCK();
}

void xenon_gc_forget_thread(void)
{
	StackRange *r;
	DCL_LOCK_STATE;
	LOCK();
	r = find(pthread_self());
	if (r != 0) r->used = 0;
	UNLOCK();
}

/* Se ejecuta en el hilo principal con el recolector a medio iniciar: sin cerrojo. */
GC_INNER void GC_stop_init(void)
{
	ranges[0].id = pthread_self();
	ranges[0].base = (ptr_t)(uintptr_t)pcr(0x70);
	ranges[0].limit = (ptr_t)(uintptr_t)pcr(0x74);
	ranges[0].used = 1;
}

/* Cuentas para saber si un tirón viene de aquí: veces que se detuvo el mundo y microsegundos parado. */
volatile unsigned xenon_gc_stops, xenon_gc_stopped_us;
volatile unsigned xenon_gc_by_growth, xenon_gc_by_finish;   /* de ellas, para no crecer y para cerrar una vuelta por partes */
volatile int xenon_gc_may_grow;           /* veces que el montón puede crecer sin recoger antes; lo pone el motor en cada fotograma */
volatile int xenon_gc_slices = 1 << 30;   /* cuota de marcado por partes; la repone el motor en cada fotograma */
volatile unsigned xenon_gc_slice_ticks;   /* lo gastado en ella, en pulsos del reloj (49,875 MHz) */
volatile int xenon_gc_grace = 1;          /* el motor la quita al ver una pantalla de verdad: solo hace falta en Xenia */
static struct timespec stopped_at;

/* bdwgc la llama con su cerrojo tomado. */
GC_INNER void GC_stop_world(void)
{
	pthread_t me = pthread_self();
	int i;
	clock_gettime(CLOCK_MONOTONIC, &stopped_at);
#if XENON_GC_GRACE_US
	if (xenon_gc_grace) {
		/* Solo para Xenia: detener un hilo que está dentro de una llamada al kernel congela el emulador entero. El que pide
		 * memoria queda esperando el cerrojo de bdwgc; esta pausa le da tiempo a llegar a esa espera. */
		struct timespec grace = { 0, XENON_GC_GRACE_US * 1000 };
		xenon_gc_phase = 6;
		nanosleep(&grace, 0);
	}
#endif
	for (i = 0; i < MAX_THREADS; i++) {
		StackRange *r = &ranges[i];
		if (!r->used || THREAD_EQUAL(r->id, me)) continue;
		xenon_gc_phase = 1 + 100 * i;
		r->suspended = NtSuspendThread(xsdk_pthread_handle(r->id), 0) >= 0;
		if (r->suspended) xenon_gc_suspended++; else xenon_gc_suspend_errors++;
	}
	xenon_gc_phase = 2;
}

GC_INNER void GC_start_world(void)
{
	int i;
	for (i = 0; i < MAX_THREADS; i++) {
		if (!ranges[i].used || !ranges[i].suspended) continue;
		xenon_gc_phase = 5 + 100 * i;
		NtResumeThread(xsdk_pthread_handle(ranges[i].id), 0);
		ranges[i].suspended = 0;
	}
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	xenon_gc_stops++;
	xenon_gc_stopped_us += (unsigned)((now.tv_sec - stopped_at.tv_sec) * 1000000 + (now.tv_nsec - stopped_at.tv_nsec) / 1000);
	xenon_gc_phase = 0;
	tell_held();
}

GC_INNER void GC_push_all_stacks(void)
{
	pthread_t me = pthread_self();
	int i;
	xenon_gc_phase = 3;
	for (i = 0; i < THREAD_TABLE_SZ; i++) {
		GC_thread p;
		for (p = GC_threads[i]; p != 0; p = p->next) {
			StackRange *r;
			if (p->flags & FINISHED) continue;
			r = find(p->id);
			if (r == 0) { xenon_gc_unknown_threads++; continue; }
			GC_push_all_stack_sections(THREAD_EQUAL(p->id, me) ? GC_approx_sp() : r->limit, r->base, p->traced_stack_sect);
		}
	}
	xenon_gc_phase = 4;
}
