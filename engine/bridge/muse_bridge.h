// Apoyo escrito a mano de la frontera nativa: registro de llamadas internas, llamadas a código gestionado y campos.
#pragma once
#include "il2cpp-config.h"
#include "il2cpp-api.h"
#include "il2cpp-object-internals.h"
#include <type_traits>

// ---- Llamadas internas (motor implementado aquí, lo llama el C#)
struct MuseIcall { const char* name; Il2CppMethodPointer current, stub; };
extern const MuseIcall muse_icalls[];
extern "C" void muse_icall_miss(unsigned id);
// Registra las implementadas. Con stubs también los sustitutos; sin ellos, una llamada sin implementar lanza MissingMethodException.
void muse_icalls_register(bool stubs);
unsigned muse_icalls_implemented();
unsigned muse_icall_uses(unsigned id);
// Búsqueda binaria por nombre completo, sin reservar memoria. NULL si no es una llamada de UnityEngine.
Il2CppMethodPointer muse_icall_find(const char* name);
// Anota las usadas sin implementar, de la más llamada a la menos llamada.
void muse_icalls_report();

// ---- Métodos gestionados (los llama el motor)
struct MuseCall { const char *image, *space, *type, *method, *params; int argc, is_static; };
struct MuseCallState { const MethodInfo* method; };
extern const MuseCall muse_calls[];
extern MuseCallState muse_call_state[];
extern const unsigned muse_call_total;
// Lanza MissingMethodException si el enlazador quitó el método. En los virtuales, self elige la redefinición.
Il2CppMethodPointer muse_call_resolve(unsigned id, Il2CppObject* self, const MethodInfo** method);
// Cuántos de la tabla no están en los metadatos cargados.
unsigned muse_calls_missing();
void muse_report_exception(const char* what, Il2CppException* e);
template<class F> bool muse_guard(const char* what, F call)
{
	try { call(); return true; }
	catch (Il2CppExceptionWrapper& e) { muse_report_exception(what, e.ex); return false; }
}

// ---- Campos compartidos por disposición
struct MuseField { const char *image, *space, *type, *field; int offset; };
extern const MuseField muse_field_table[];
extern const unsigned muse_field_total;
// Compara la tabla con il2cpp_field_get_offset; devuelve las diferencias.
unsigned muse_fields_check();
template<class F> inline typename F::type& muse_ref(Il2CppObject* o) { return *(typename F::type*)((char*)o + F::offset); }
template<class F> inline typename F::type muse_get(Il2CppObject* o) { return muse_ref<F>(o); }
template<class F> inline void muse_set(Il2CppObject* o, typename F::type v)
{
	static_assert(!std::is_pointer<typename F::type>::value, "una referencia se escribe con muse_set_ref");
	muse_ref<F>(o) = v;
}
template<class F> inline void muse_set_ref(Il2CppObject* o, typename F::type v)
{
	static_assert(std::is_pointer<typename F::type>::value, "muse_set_ref es para referencias");
	il2cpp_gc_wbarrier_set_field(o, (void**)&muse_ref<F>(o), (void*)v);
}

// ---- Matrices
template<class T> inline T* muse_items(Il2CppArray* a) { return (T*)((char*)a + kIl2CppSizeOfArray); }
