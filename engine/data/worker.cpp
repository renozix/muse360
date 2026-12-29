// Hilos de carga. Dos iguales que toman trabajos de una cola por prioridad: mientras uno espera al disco, el otro suelta.
#include "data.h"
#include "xsdk/thread.h"

namespace
{
enum { WORKERS = 2, STACK = 128 << 10 };
struct Job { void (*work)(void*); void* argument; int priority; uint32_t arrival; };
MuseArray<Job> jobs;
pthread_t threads[WORKERS];
uint32_t started, arrival;
bool stopping;
pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t wake = PTHREAD_COND_INITIALIZER;

void* run(void* argument)
{
	// Los hilos de hardware 0 y 1 son del juego y del dibujo; aquí se usan el 3 y el 5.
	xsdk_thread_move(argument != NULL ? 5 : 3);
	for (;;)
	{
		pthread_mutex_lock(&lock);
		while (jobs.count == 0 && !stopping) pthread_cond_wait(&wake, &lock);
		if (stopping) { pthread_mutex_unlock(&lock); return NULL; }
		uint32_t best = 0;
		for (uint32_t i = 1; i < jobs.count; i++)
			if (jobs[i].priority > jobs[best].priority || (jobs[i].priority == jobs[best].priority && jobs[i].arrival < jobs[best].arrival)) best = i;
		const Job job = jobs[best];
		jobs.remove_swap(best);
		pthread_mutex_unlock(&lock);
		job.work(job.argument);
	}
}
}

void muse_worker_start()
{
	DatosLock hold(&lock);
	if (started != 0) return;
	stopping = false;
	pthread_attr_t a;
	pthread_attr_init(&a);
	pthread_attr_setstacksize(&a, STACK);
	for (; started < WORKERS; started++) if (pthread_create(&threads[started], &a, run, started ? &threads[1] : NULL) != 0) break;
	pthread_attr_destroy(&a);
	if (started == 0) muse_fatal("no hay hilos de carga");
}

void muse_worker_stop()
{
	{
		DatosLock hold(&lock);
		stopping = true;
		pthread_cond_broadcast(&wake);
	}
	for (uint32_t i = 0; i < started; i++) pthread_join(threads[i], NULL);
	started = 0;
	jobs.clear();
}

void muse_worker_push(void (*work)(void*), void* argument, int priority)
{
	if (started == 0) muse_worker_start();
	DatosLock hold(&lock);
	Job j = { work, argument, priority, ++arrival };
	jobs.push(j, MUSE_MEM_MISC);
	pthread_cond_signal(&wake);
}

bool worker_cancel(void (*work)(void*), void* argument)
{
	DatosLock hold(&lock);
	for (uint32_t i = 0; i < jobs.count; i++) if (jobs[i].work == work && jobs[i].argument == argument) { jobs.remove_swap(i); return true; }
	return false;
}
