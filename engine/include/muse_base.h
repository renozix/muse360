// Lo común a todos los módulos del motor: hilos, memoria, errores, avisos y alta de módulos. Dueño: jugador.
// Reglas de todo el motor (detalle en docs/ENGINE.md):
// - C++11 sin RTTI. El motor no lanza excepciones propias: muse_throw levanta una excepción gestionada y solo se usa dentro
//   de una llamada interna, cuando todavía no se ha tomado ningún cerrojo ni se ha dejado nada a medias.
// - Una excepción gestionada puede cruzar el motor: no se llama a código gestionado con un cerrojo tomado ni con memoria
//   que solo conozca una variable local.
// - Ninguna variable del motor guarda un Il2CppObject*. El recolector solo ve la pila y muse_root_*.
#pragma once
#include "muse_bridge.h"
#include "muse_types.gen.h"
#include "muse_calls.gen.h"
#include "muse_fields.gen.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef int32_t MuseId;        // InstanceID: positivo si viene de datos, negativo si se creó en marcha, 0 nulo

// ---- Avisos
extern "C" void xsdk_log_write(const char* format, ...);
#define MUSE_LOG xsdk_log_write
// Hito de la cadena de arranque: escribe "PASO <n> <texto>" una sola vez por número. Es lo que comprueban las pruebas.
void muse_step(int step, const char* text);
// Anota la primera vez de cada par (qué, detalle) y cuenta las demás. No escribe textos del juego: solo nombres de API o índices.
void muse_warn_once(const char* what, const char* detail);
void muse_warn_report();

// ---- Errores hacia el código gestionado (solo desde una llamada interna)
void muse_throw(const char* space, const char* type, const char* text) __attribute__((noreturn));
void muse_throw_null(const char* what) __attribute__((noreturn));      // NullReferenceException
void muse_throw_argument(const char* what) __attribute__((noreturn));  // ArgumentException
// Error interno sin salida (memoria agotada, datos corruptos): anota, vuelca el registro y termina el programa.
void muse_fatal(const char* format, ...) __attribute__((noreturn, format(printf, 1, 2)));
void muse_fatal_check();                                              // el hilo principal, cada vuelta: sale si otro hilo no puede seguir

// ---- Hilos
// Solo el hilo principal toca il2cpp y los objetos publicados. Los del motor no se registran nunca en el recolector.
bool muse_is_main_thread();
// Encola trabajo para el hilo principal; se vacía al empezar el fotograma y en el punto de espera de muse_async.h. Vale
// desde cualquier hilo, también desde el de los finalizadores (Coroutine, AsyncOperation, AnimationCurve...).
void muse_defer(void (*call)(void*), void* argument);
void muse_defer_run();
int64_t muse_time_us();                                                // reloj monótono

// ---- Memoria nativa, con cuenta por uso
enum MuseMemory { MUSE_MEM_OBJECT, MUSE_MEM_SERIAL, MUSE_MEM_FILE, MUSE_MEM_TEXTURE, MUSE_MEM_MESH, MUSE_MEM_UI, MUSE_MEM_FONT, MUSE_MEM_AUDIO, MUSE_MEM_ANIMATION, MUSE_MEM_MISC, MUSE_MEM_COUNT };
void* muse_alloc(size_t bytes, int use);                               // a cero y alineada a 16; si no hay, muse_fatal
void* muse_try_alloc(size_t bytes, int use);                           // NULL si dejaría menos de la reserva de seguridad
void* muse_try_alloc_keep(size_t bytes, int use, size_t keep);   // igual, pero la reserva la dice quien llama
void* muse_realloc(void* memory, size_t bytes, int use);
void muse_free(void* memory);
size_t muse_memory_used(int use);
size_t muse_memory_free();                                             // física libre en la consola
void muse_memory_limit(size_t bytes);                                  // para probar en Xenia, que tiene de más: lo libre se cuenta contra esto
void muse_memory_report(const char* when);
const char* muse_memory_line(char* line, size_t size);   // una línea con todo el reparto

// Matriz de elementos que se copian con memcpy. No tiene constructor ni destructor: se libera con clear.
template<class T> struct MuseArray
{
	T* data;
	uint32_t count, capacity;
	T& operator[](uint32_t i) { return data[i]; }
	const T& operator[](uint32_t i) const { return data[i]; }
	void reserve(uint32_t n, int use) { if (n > capacity) { data = (T*)muse_realloc(data, n * sizeof(T), use); capacity = n; } }
	void resize(uint32_t n, int use) { reserve(n, use); if (n > count) memset((void*)(data + count), 0, (n - count) * sizeof(T)); count = n; }
	T* push(const T& value, int use) { T copy = value; if (count == capacity) reserve(capacity ? capacity * 2 : 4, use); data[count] = copy; return &data[count++]; }
	void remove(uint32_t i) { memmove((void*)(data + i), (void*)(data + i + 1), (--count - i) * sizeof(T)); }
	void remove_swap(uint32_t i) { data[i] = data[--count]; }
	void clear() { muse_free(data); data = NULL; count = capacity = 0; }
};

// ---- Cadenas. Las del motor son UTF-8.
char* muse_strdup(const char* text, int use);
Il2CppString* muse_string_new(const char* utf8);
// Copia en buffer; si no cabe, corta en un carácter completo. Devuelve los bytes que hacían falta. text NULL da "".
uint32_t muse_string_utf8(Il2CppString* text, char* buffer, uint32_t size);
char* muse_string_dup(Il2CppString* text, int use);
uint64_t muse_hash64(const char* text, uint32_t length, bool lower);   // FNV-1a, el del nombre de los .mub
uint32_t muse_hash32(const char* text, uint32_t length, bool lower);   // FNV-1a, el del contenedor

// ---- Módulos. Cada paquete define los suyos; el jugador los recorre en este orden. Como el símbolo es débil, un módulo sin
// escribir vale NULL y se salta.
struct MuseModule
{
	const char* name;
	bool (*init)();                    // il2cpp ya iniciado, sin datos: registrar tipos (muse_type_register)
	bool (*settings)();                // globalgamemanagers ya leído
	void (*phase)(int phase);          // MusePhase de muse_player.h
	void (*report)();                  // al cerrar y en los volcados de memoria
	void (*shutdown)();
};
#define MUSE_MODULES(X) X(object) X(script) X(scene) X(physics) X(file) X(serial) X(bundle) X(async) X(value) X(input) X(render) X(texture) X(sprite) X(ui) X(font) X(animation) X(particle) X(audio)
#define X(name) extern const MuseModule muse_module_##name __attribute__((weak));
MUSE_MODULES(X)
#undef X
