// Prueba larga del recolector: 40 000 raíces del motor que cambian sin parar, cuatro hilos de C# reservando a la vez, un hilo
// del motor sin registrar que encola trabajo, recolección a trozos y entera, y la parada del mundo de la limpieza de recursos.
#include "common.h"
#include <pthread.h>
#include <time.h>

extern "C" unsigned xenon_gc_suspended, xenon_gc_suspend_errors, xenon_gc_unknown_threads;
extern "C" volatile int xenon_gc_phase;
extern "C" void GC_set_on_collection_event(void (*)(int));       // de bdwgc; el suceso 6 es el de antes de detener el mundo

namespace
{
enum { ROOTS = 40000, WORKERS = 4, LENGTH = 6, ALONE_SECONDS = 20, THREAD_SECONDS = 8, SETTLE_MS = 8 };
volatile int go, stop, done, rounds, worker_rounds[WORKERS], worker_bad[WORKERS], deferred, sent;
uint32_t roots[ROOTS];
uint32_t serial[ROOTS];
Il2CppClass *integer, *objects;

void sleep_ms(int ms) { struct timespec t = { ms / 1000, (ms % 1000) * 1000000 }; nanosleep(&t, NULL); }

// Un objeto que solo sostiene su raíz: matriz de dos, con otra matriz de números dentro que delata si se recogió o se pisó.
Il2CppObject* make(uint32_t value)
{
	Il2CppArray* inside = il2cpp_array_new(integer, LENGTH);
	for (int i = 0; i < LENGTH; i++) muse_items<uint32_t>(inside)[i] = value + i * 0x01000193u;
	Il2CppArray* out = il2cpp_array_new(objects, 2);
	il2cpp_gc_wbarrier_set_field((Il2CppObject*)out, (void**)&muse_items<Il2CppObject*>(out)[1], inside);
	return (Il2CppObject*)out;
}
bool good(Il2CppObject* o, uint32_t value)
{
	if (o == NULL || il2cpp_array_length((Il2CppArray*)o) != 2) return false;
	Il2CppArray* inside = (Il2CppArray*)muse_items<Il2CppObject*>((Il2CppArray*)o)[1];
	if (inside == NULL || il2cpp_array_length(inside) != LENGTH) return false;
	for (int i = 0; i < LENGTH; i++) if (muse_items<uint32_t>(inside)[i] != value + i * 0x01000193u) return false;
	return true;
}

void* worker(void* index)
{
	const int id = (int)(intptr_t)index;
	// Salida común: en Xenia, detener al hilo principal dentro de pthread_create congela el emulador.
	while (!go) sleep_ms(2);
	Il2CppThread* self = il2cpp_thread_attach(il2cpp_domain_get());
	Il2CppObject* volatile kept[32];
	uint32_t n = id * 1000003u;
	while (!stop)
	{
		const uint32_t from = n;
		for (int i = 0; i < 32; i++) kept[i] = make(n++);
		for (int i = 0; i < 400; i++) il2cpp_array_new(objects, i & 31);
		for (int i = 0; i < 32; i++) if (!good(kept[i], from + i)) worker_bad[id]++;
		worker_rounds[id]++;           // sin dormir: Xenia se congela si se detiene un hilo que entra o sale del kernel
	}
	for (int i = 0; i < 32; i++) kept[i] = NULL;
	il2cpp_thread_detach(self);
	return NULL;
}

void* native_worker(void*)
{
	while (!go) sleep_ms(2);
	while (!stop) { __atomic_fetch_add(&sent, 1, __ATOMIC_RELAXED); muse_defer([](void*) { deferred++; }, NULL); sleep_ms(3); }
	return NULL;
}

void* watchdog(void*)
{
	for (int tick = 0, last = -1, still = 0; !done; tick++)
	{
		sleep_ms(100);
		if (tick % 50 == 49) MUSE_LOG("recolector: vueltas=%d hilos=%d %d %d %d fase=%d detenidos=%u", rounds, worker_rounds[0], worker_rounds[1], worker_rounds[2], worker_rounds[3], xenon_gc_phase, xenon_gc_suspended);
		still = rounds == last ? still + 1 : 0;
		last = rounds;
		if (still == 200) { MUSE_LOG("PRUEBA recolector FALLO: parado 20 s en la vuelta %d, fase %d", rounds, xenon_gc_phase); MUSE_LOG("exit: status 4 (vigia)"); }
	}
	return NULL;
}
}

int main()
{
	if (!begin()) return 2;
	integer = il2cpp_class_from_name(il2cpp_get_corlib(), "System", "Int32");
	objects = il2cpp_defaults.object_class;
	const uint32_t base = muse_root_count();
	pthread_t threads[WORKERS + 2];
	pthread_create(&threads[WORKERS], NULL, watchdog, NULL);
	sleep_ms(50);
	MUSE_LOG("recolector: raices");
	uint32_t next = 1, seed = 99;
	for (int i = 0; i < ROOTS; i++) { serial[i] = next++; roots[i] = muse_root_new(make(serial[i])); }
	CHECK(muse_root_count() == base + ROOTS);
	unsigned bad = 0, full = 0, cleaned = 0, made = 0;
	const int64_t from = muse_time_us();
	int64_t longest_step = 0, longest_full = 0, longest_clean = 0;
	Il2CppClass* game_object = core("GameObject");
	bool threaded = false;
	while (muse_time_us() - from < (int64_t)(ALONE_SECONDS + THREAD_SECONDS) * 1000000)
	{
		if (!threaded && muse_time_us() - from >= (int64_t)ALONE_SECONDS * 1000000)
		{
			threaded = true;
			MUSE_LOG("recolector: sin hilos, vueltas=%d enteras=%u limpiezas=%u malas=%u", rounds, full, cleaned, bad);
			// Solo por el emulador, que se congela al detener un hilo que está entrando en el kernel: antes de detenerlos se da
			// tiempo a que todos lleguen a esperar el cerrojo del recolector. En la consola no hace falta.
			GC_set_on_collection_event([](int event) { if (event == 6) sleep_ms(SETTLE_MS); });
			pthread_create(&threads[WORKERS + 1], NULL, native_worker, NULL);
			for (int i = 0; i < WORKERS; i++) pthread_create(&threads[i], NULL, worker, (void*)(intptr_t)i);
			sleep_ms(200);
			go = 1;
			MUSE_LOG("recolector: en marcha");
		}
		// Un fotograma: cambian unas raíces, otras se sueltan y se vuelven a pedir, y nacen y mueren objetos del motor.
		for (int i = 0; i < 400; i++)
		{
			seed = seed * 1664525 + 1013904223;
			const uint32_t k = (seed >> 8) % ROOTS;
			serial[k] = next++;
			if (i & 1) muse_root_set(roots[k], make(serial[k]));
			else { muse_root_free(roots[k]); roots[k] = muse_root_new(make(serial[k])); }
		}
		MuseGameObject* go_ = muse_game_object_new("uno", 0);
		if (muse_managed(go_) == NULL || il2cpp_object_get_class(muse_managed(go_)) != game_object) bad++;
		made++;
		muse_object_destroy_now(go_, false);
		muse_defer_run();
		int64_t t = muse_time_us();
		il2cpp_gc_collect_a_little();
		t = muse_time_us() - t; if (t > longest_step) longest_step = t;
		if (rounds % 25 == 24)
		{
			t = muse_time_us();
			il2cpp_gc_collect(2);
			full++;
			t = muse_time_us() - t; if (t > longest_full) longest_full = t;
		}
		if (!threaded && rounds % 40 == 39)
		{
			t = muse_time_us();
			muse_object_unload_unused();
			cleaned++;
			t = muse_time_us() - t; if (t > longest_clean) longest_clean = t;
		}
		// Un tramo distinto en cada vuelta; todas, cada veinte.
		for (int i = rounds % 20; i < ROOTS; i += rounds % 20 == 0 ? 1 : 20) bad += !good(muse_root_get(roots[i]), serial[i]);
		rounds++;
	}
	// Una sola limpieza con los hilos en marcha: detiene el mundo por otro camino, sin el suceso que da tiempo al emulador.
	MUSE_LOG("recolector: con hilos, vueltas=%d hilos=%d %d %d %d malas=%u detenidos=%u", rounds, worker_rounds[0], worker_rounds[1], worker_rounds[2], worker_rounds[3], bad, xenon_gc_suspended);
	muse_object_unload_unused();
	stop = 1;
	for (int i = 0; i < WORKERS; i++) pthread_join(threads[i], NULL);
	pthread_join(threads[WORKERS + 1], NULL);
	muse_defer_run();
	for (int i = 0; i < ROOTS; i++) bad += !good(muse_root_get(roots[i]), serial[i]);
	for (int i = 0; i < WORKERS; i++) CHECK(worker_bad[i] == 0 && worker_rounds[i] > 0);
	CHECK(bad == 0);
	CHECK(deferred == sent);
	CHECK(xenon_gc_suspended > 0 && xenon_gc_suspend_errors == 0 && xenon_gc_unknown_threads == 0);
	CHECK(muse_root_count() == base + ROOTS);
	MUSE_LOG("recolector: vueltas=%d enteras=%u limpiezas=%u objetos=%u cambios=%u malas=%u; hilos detenidos=%u errores=%u sin limites=%u", rounds, full, cleaned, made, next - 1 - ROOTS, bad,
		xenon_gc_suspended, xenon_gc_suspend_errors, xenon_gc_unknown_threads);
	MUSE_LOG("recolector: mas largo: trozo=%d us entera=%d us limpieza=%d us (en el emulador)", (int)longest_step, (int)longest_full, (int)longest_clean);

	// Lo soltado se recoge: la memoria baja al vaciar la tabla. El recolector es conservador; se admite que quede algo.
	il2cpp_gc_collect(2);
	const uint32_t before = (uint32_t)(il2cpp_gc_get_used_size() >> 10);
	for (int i = 0; i < ROOTS; i++) muse_root_free(roots[i]);
	for (int i = 0; i < 3; i++) il2cpp_gc_collect(2);
	const uint32_t after = (uint32_t)(il2cpp_gc_get_used_size() >> 10);
	MUSE_LOG("recolector: usado con raices=%u KiB y sin ellas=%u KiB; monton=%u KiB", before, after, (unsigned)(il2cpp_gc_get_heap_size() >> 10));
	CHECK(muse_root_count() == base && after + 2500 < before);
	done = 1;
	pthread_join(threads[WORKERS], NULL);
	return finish("recolector");
}
