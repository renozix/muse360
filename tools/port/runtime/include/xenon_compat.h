/* Se incluye a la fuerza (-include). Completa declaraciones que newlib o xsdk no dan y que libil2cpp usa. */
#ifndef XENON_COMPAT_H
#define XENON_COMPAT_H
#ifndef __ASSEMBLER__
#include <sys/types.h>
#include <sys/stat.h>
#include <limits.h>
#include <time.h>
#include <sys/time.h>
#ifndef PATH_MAX
#define PATH_MAX 1024
#endif
#ifdef __cplusplus
extern "C" {
#endif
int lstat(const char* path, struct stat* st);
#ifdef __cplusplus
}
/* La capa atómica __atomic_* de libil2cpp (UNITY_ATOMIC_USE_GCC_ATOMICS) usa esta macro de Unity y no la define. */
#define CompileTimeAssert(expression, message) static_assert(expression, message)
#endif
#endif
#endif
