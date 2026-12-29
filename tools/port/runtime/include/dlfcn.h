/* xsdk no trae dlfcn.h ni carga dinámica. Declaraciones; el cuerpo (que siempre falla) está en xenon_os.cpp. */
#ifndef XENON_DLFCN_H
#define XENON_DLFCN_H
#define RTLD_LAZY 1
#define RTLD_NOW 2
#define RTLD_LOCAL 0
#define RTLD_GLOBAL 4
typedef struct { const char* dli_fname; void* dli_fbase; const char* dli_sname; void* dli_saddr; } Dl_info;
#ifdef __cplusplus
extern "C" {
#endif
void* dlopen(const char* name, int flags);
void* dlsym(void* handle, const char* name);
int dlclose(void* handle);
char* dlerror(void);
int dladdr(const void* address, Dl_info* info);
#ifdef __cplusplus
}
#endif
#endif
