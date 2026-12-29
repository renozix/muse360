// El registro en un hilo aparte. En la memoria USB de la consola cada escritura cuesta hasta decenas de milisegundos, tenga el
// tamaño que tenga: escribir línea a línea alargaba las entradas a los menús, y anotar el árbol de una foto paraba el juego
// minutos. Aquí el que anota solo copia la línea, y un hilo escribe de una vez todo lo que haya.
// Se enlaza con --wrap=xsdk_log_write, así que también pasan por aquí las líneas de las bibliotecas.
#include "muse_player.h"
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/thread.h"
#include <stdarg.h>
#include <stdio.h>

extern "C" void __wrap_xsdk_log_write(const char* format, ...) __attribute__((format(printf, 1, 2)));
extern "C" void __real_xsdk_log_write(const char* format, ...) __attribute__((format(printf, 1, 2)));

namespace
{
enum { ROOM = 128 << 10, NOTES = 8 << 10, LINE = 512, STACK = 32 << 10, HARDWARE_THREAD = 4, IDLE_MS = 20, FULL_MS = 3000 };
struct Queue { char* data; uint32_t room, written, sent; };   // written y sent crecen siempre; la diferencia es lo pendiente
char log_room[ROOM], note_room[NOTES];
Queue lines = { log_room, ROOM, 0, 0 }, notes = { note_room, NOTES, 0, 0 };
RTL_CRITICAL_SECTION lock;
HANDLE thread, note_file;
FILE* file;
bool open;                                               // la cola está en marcha; antes escribe xsdk
volatile bool stopping, ended;
uint32_t lost;

bool put(Queue* q, const char* text, uint32_t n)
{
	RtlEnterCriticalSection(&lock);
	const bool fits = q->room - (q->written - q->sent) >= n;
	if (fits)
	{
		const uint32_t at = q->written % q->room, first = q->room - at < n ? q->room - at : n;
		memcpy(q->data + at, text, first);
		memcpy(q->data, text + first, n - first);
		q->written += n;
	}
	RtlLeaveCriticalSection(&lock);
	return fits;
}
void push(Queue* q, const char* text, uint32_t n)
{
	for (int i = 0; i < FULL_MS && !ended; i++) { if (put(q, text, n)) return; xsdk_thread_sleep(1); }
	__atomic_fetch_add(&lost, 1u, __ATOMIC_RELAXED);
}
// Escribe el tramo seguido más largo. Sin cerrojo: lo pendiente no lo toca nadie más.
bool drain(Queue* q, bool note)
{
	RtlEnterCriticalSection(&lock);
	const uint32_t pending = q->written - q->sent;
	RtlLeaveCriticalSection(&lock);
	if (pending == 0) return false;
	const uint32_t at = q->sent % q->room, n = q->room - at < pending ? q->room - at : pending;
	if (!note) { if (file) { fwrite(q->data + at, 1, n, file); fflush(file); } }
	else if (note_file)
	{
		IO_STATUS_BLOCK io;
		(void)NtWriteFile(note_file, 0, NULL, NULL, &io, q->data + at, n, NULL);
		(void)NtFlushBuffersFile(note_file, &io);
	}
	RtlEnterCriticalSection(&lock);
	q->sent += n;
	RtlLeaveCriticalSection(&lock);
	return true;
}
uint32_t run(void*)
{
	for (;;)
	{
		const bool last = stopping;
		const bool some = drain(&notes, true) | drain(&lines, false);
		if (!some && last) break;
		if (!some) xsdk_thread_sleep(IDLE_MS);
	}
	ended = true;
	return 0;
}
}

// Desde aquí el registro sigue en el mismo archivo, pero lo escribe el hilo. notes_to: el archivo de los fallos, o 0.
void muse_log_start(uint32_t notes_to)
{
	const char* path = xsdk_log_path();
	if (open || path == NULL) return;
	char name[160];
	snprintf(name, sizeof(name), "%s", path);
	for (char* c = name; *c; c++) if (*c == '\\') *c = '/';
	xsdk_log_close();
	file = fopen(name, "ab");
	const char* bare = strrchr(name, '/');
	if (file == NULL && bare != NULL) file = fopen(bare + 1, "ab");
	if (file) setvbuf(file, NULL, _IONBF, 0);
	note_file = notes_to;
	RtlInitializeCriticalSection(&lock);
	if (!NT_SUCCESS(xsdk_thread_create_on(&thread, STACK, run, NULL, HARDWARE_THREAD))) { ended = true; return; }
	open = true;
	if (file == NULL) muse_log_note("registro: no se puede seguir en su archivo", 42);
}
bool muse_log_running() { return open && !ended; }
void muse_log_note(const char* line, uint32_t bytes)
{
	char text[LINE];
	if (bytes > LINE - 1) bytes = LINE - 1;
	memcpy(text, line, bytes);
	text[bytes] = '\n';
	push(&notes, text, bytes + 1);
}
// Espera a que lo anotado hasta ahora esté en los archivos. Con tope: puede llamarse con el programa ya roto.
void muse_log_flush()
{
	if (!muse_log_running()) return;
	const uint32_t a = lines.written, b = notes.written;
	for (int i = 0; i < FULL_MS && !ended && ((int32_t)(a - lines.sent) > 0 || (int32_t)(b - notes.sent) > 0); i++) xsdk_thread_sleep(1);
}
void muse_log_stop()
{
	if (!muse_log_running()) return;
	if (lost) MUSE_LOG("registro: lineas perdidas=%u", (unsigned)lost);
	stopping = true;
	for (int i = 0; i < 2 * FULL_MS && !ended; i++) xsdk_thread_sleep(1);
}

extern "C" void __wrap_xsdk_log_write(const char* format, ...)
{
	char line[LINE];
	va_list a;
	va_start(a, format);
	int n = vsnprintf(line, sizeof(line) - 1, format, a);
	va_end(a);
	if (n < 0) return;
	if (n > (int)sizeof(line) - 2) n = sizeof(line) - 2;
	line[n] = 0;
	if (!open) { __real_xsdk_log_write("%s", line); return; }
	line[n] = '\n';
	if (!ended) push(&lines, line, (uint32_t)n + 1);
	else if (file) { fwrite(line, 1, (size_t)n + 1, file); fflush(file); }
}
