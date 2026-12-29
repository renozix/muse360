// Lo que la capa Posix de libil2cpp pide y xsdk no da. No hay terminal, carga dinámica, tuberías ni nombre de equipo: fallan con su código de error.
#include "il2cpp-config.h"
#include <dlfcn.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/times.h>
#include <time.h>
#include <unistd.h>
#include "os/Console.h"
#include "os/Image.h"
#include "os/StackTrace.h"

extern "C" {
void* dlopen(const char*, int) { return 0; }
void* dlsym(void*, const char*) { return 0; }
int dlclose(void*) { return 0; }
char* dlerror(void) { static char text[] = "sin carga dinamica"; return text; }
int dladdr(const void*, Dl_info*) { return 0; }
// clock() de newlib llama a times(), que xsdk no define; bdwgc mide con clock(). Aquí: tiempo transcurrido, no tiempo de CPU.
clock_t times(struct tms* t)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	clock_t ticks = (clock_t)(now.tv_sec * CLK_TCK + now.tv_nsec / (1000000000 / CLK_TCK));
	t->tms_utime = ticks; t->tms_stime = 0; t->tms_cutime = 0; t->tms_cstime = 0;
	return ticks;
}
int pipe(int*) { errno = ENOSYS; return -1; }
int gethostname(char*, size_t) { errno = ENOSYS; return -1; }
int lstat(const char* path, struct stat* st) { return stat(path, st); }
}

namespace il2cpp
{
namespace os
{
namespace Console
{
	int32_t InternalKeyAvailable(int32_t) { return 0; }
	bool SetBreak(bool) { return false; }
	bool SetEcho(bool) { return false; }
	bool TtySetup(const std::string&, const std::string&, uint8_t*, int32_t**) { return false; }
}
namespace Image
{
	void Initialize() {}
	void* GetImageBase() { return 0; }
}
	void StackTrace::WalkStackNative(WalkStackCallback, void*, WalkOrder) {}
	const void* StackTrace::GetStackPointer() { return 0; }
}
}
