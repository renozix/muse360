// Anota los fallos del procesador antes de que la consola cierre el programa: código, dirección, registros y pila.
// Lo que se sabe de cómo los entrega la consola está en ~/xsdk/docs/HARDWARE.md, "How the kernel hands a title its faults".
// Todo va también a un archivo aparte, sin caché: lo último que se escribe en el registro normal puede perderse en un cierre.
#include "muse_player.h"
#include "xsdk/kernel.h"
#include "xsdk/thread.h"
#include <stdarg.h>
#include <stdio.h>

namespace
{
enum { SET_HANDLER = 0x36D, WRITE_THROUGH = 2, MAX_REPORTS = 12, FRAMES = 40, STACK_HIGH = 0x70, STACK_LOW = 0x74 };
enum { AT_IAR = 0x008, AT_LR = 0x00C, AT_CTR = 0x010, AT_R0 = 0x018, AT_CR = 0x118, AT_XER = 0x11C };
HANDLE file;
uint32_t reports, inside[6], last_place;

uint32_t word(uint32_t address) { return *(volatile const uint32_t*)(uintptr_t)address; }
bool on_stack(uint32_t address, uint32_t bytes)
{
	uint32_t pcr;
	__asm__("mr %0, 13" : "=r"(pcr));
	const uint32_t high = word(pcr + STACK_HIGH), low = word(pcr + STACK_LOW);
	return (address & 3) == 0 && address >= low && address < high && bytes <= high - address;
}

void write_line(const char* format, ...) __attribute__((format(printf, 1, 2)));
void write_line(const char* format, ...)
{
	char line[508];
	va_list a;
	va_start(a, format);
	int n = vsnprintf(line, sizeof(line) - 1, format, a);
	va_end(a);
	if (n < 0) return;
	if (n > (int)sizeof(line) - 2) n = sizeof(line) - 2;
	if (muse_log_running()) muse_log_note(line, (uint32_t)n);
	else if (file)
	{
		line[n] = '\n';
		IO_STATUS_BLOCK io;
		(void)NtWriteFile(file, 0, NULL, NULL, &io, line, (uint32_t)n + 1, NULL);
		(void)NtFlushBuffersFile(file, &io);
	}
	line[n] = 0;
	MUSE_LOG("%s", line);
}

// Devuelve siempre 0, "no es mío": las bibliotecas de la consola provocan fallos que ellas mismas atienden después.
int32_t on_fault(uint32_t pointers)
{
	uint32_t* busy = &inside[xsdk_thread_hardware_thread() % 6];
	if (!on_stack(pointers, 8) || !on_stack(word(pointers), 0x20)) return 0;
	// Un bucle que escribe donde no debe falla en cada vuelta: con un informe por sitio basta.
	const uint32_t place = word(word(pointers) + 12) & ~63u;
	if (__atomic_exchange_n(&last_place, place, __ATOMIC_ACQ_REL) == place) return 0;
	if (__atomic_fetch_add(&reports, 1u, __ATOMIC_ACQ_REL) >= MAX_REPORTS) return 0;
	if (__atomic_exchange_n(busy, 1u, __ATOMIC_ACQUIRE)) return 0;                 // un fallo dentro de este informe
	const uint32_t record = word(pointers), context = word(pointers + 4);
	if (on_stack(record, 0x20) && on_stack(context, 0x120))
	{
		write_line("FALLO %08x en %08x, datos %u: %08x %08x; hilo de la consola %u, fotograma %u", (unsigned)word(record), (unsigned)word(record + 12),
			(unsigned)word(record + 16), (unsigned)word(record + 20), (unsigned)word(record + 24), (unsigned)xsdk_thread_hardware_thread(), (unsigned)muse_clock.frame);
		write_line("FALLO iar=%08x lr=%08x ctr=%08x cr=%08x xer=%08x", (unsigned)word(context + AT_IAR), (unsigned)word(context + AT_LR),
			(unsigned)word(context + AT_CTR + 4), (unsigned)word(context + AT_CR), (unsigned)word(context + AT_XER));
		for (uint32_t i = 0; i < 32; i += 8)
		{
			uint32_t r[8];
			for (uint32_t k = 0; k < 8; k++) r[k] = word(context + AT_R0 + (i + k) * 8 + 4);
			write_line("FALLO r%u: %08x %08x %08x %08x %08x %08x %08x %08x", (unsigned)i, (unsigned)r[0], (unsigned)r[1], (unsigned)r[2], (unsigned)r[3], (unsigned)r[4], (unsigned)r[5], (unsigned)r[6], (unsigned)r[7]);
		}
		// La vuelta está 4 bytes dentro del marco siguiente en el código propio y 8 antes de él en el de la consola.
		uint32_t frame = word(context + AT_R0 + 8 + 4);
		for (uint32_t i = 0; i < FRAMES && on_stack(frame, 4); i++)
		{
			const uint32_t next = word(frame);
			if (next <= frame || !on_stack(next - 8, 16)) break;
			write_line("FALLO pila %08x %08x", (unsigned)word(next + 4), (unsigned)word(next - 8));
			frame = next;
		}
	}
	else write_line("FALLO sin datos legibles, hilo de la consola %u", (unsigned)xsdk_thread_hardware_thread());
	muse_log_flush();                                      // la consola puede cerrar el programa en cuanto se vuelva
	__atomic_store_n(busy, 0u, __ATOMIC_RELEASE);
	return 0;
}
}

void muse_fault_note(const char* text) { write_line("%s", text); }

void muse_fault_open(const char* path)
{
	const uint16_t length = (uint16_t)strlen(path);
	const ANSI_STRING name = { length, (uint16_t)(length + 1), path };
	OBJECT_ATTRIBUTES a;
	memset(&a, 0, sizeof(a));
	a.root_directory = OB_DOS_DEVICES;
	a.name = &name;
	IO_STATUS_BLOCK io;
	const NTSTATUS s = NtCreateFile(&file, GENERIC_WRITE | SYNCHRONIZE, &a, &io, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OVERWRITE_IF,
		FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE | WRITE_THROUGH);
	if (!NT_SUCCESS(s)) { file = 0; MUSE_LOG("fallos: no se puede escribir (0x%08X)", (unsigned)s); }
	muse_log_start(file);
	HANDLE kernel = 0;
	void* set = NULL;
	if (XexGetModuleHandle("xboxkrnl.exe", &kernel) != 0 || XexGetProcedureAddress(kernel, SET_HANDLER, &set) < 0 || set == NULL) { write_line("fallos: la consola no da la funcion"); return; }
	const uint32_t f = (uint32_t)(uintptr_t)&on_fault;
	((uint32_t (*)(uint32_t, uint32_t))set)(f, f);       // en las pruebas de xsdk se pasó dos veces y así funciona
	write_line("fallos: se anotan");
}
