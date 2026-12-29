#include "muse_bridge.h"
#include "muse_icalls.gen.h"
#include "il2cpp-class-internals.h"
#include "xsdk/log.h"
#include <string.h>

static unsigned uses[MUSE_ICALL_COUNT];

extern "C" void muse_icall_miss(unsigned id)
{
	if (__atomic_fetch_add(&uses[id], 1u, __ATOMIC_RELAXED) == 0) xsdk_log_write("motor: sin implementar %s", muse_icalls[id].name);
}

unsigned muse_icall_uses(unsigned id) { return uses[id]; }

void muse_icalls_register(bool stubs)
{
	for (unsigned i = 0; i < MUSE_ICALL_COUNT; i++)
		if (stubs || muse_icalls[i].current != muse_icalls[i].stub) il2cpp_add_internal_call(muse_icalls[i].name, muse_icalls[i].current);
}

unsigned muse_icalls_implemented()
{
	unsigned n = 0;
	for (unsigned i = 0; i < MUSE_ICALL_COUNT; i++) n += muse_icalls[i].current != muse_icalls[i].stub;
	return n;
}

Il2CppMethodPointer muse_icall_find(const char* name)
{
	unsigned lo = 0, hi = MUSE_ICALL_COUNT;
	while (lo < hi)
	{
		unsigned mid = (lo + hi) / 2;
		int c = strcmp(name, muse_icalls[mid].name);
		if (c == 0) return muse_icalls[mid].current;
		if (c < 0) hi = mid; else lo = mid + 1;
	}
	return NULL;
}

void muse_icalls_report()
{
	unsigned total = 0, bound = 0xFFFFFFFFu, shown = 0;
	for (unsigned i = 0; i < MUSE_ICALL_COUNT; i++) total += uses[i] != 0;
	xsdk_log_write("motor: implementadas=%u de %u; usadas sin implementar=%u", muse_icalls_implemented(), (unsigned)MUSE_ICALL_COUNT, total);
	// Selección por valores decrecientes: es un informe de cierre y no reserva memoria.
	while (shown < total)
	{
		unsigned best = 0;
		for (unsigned i = 0; i < MUSE_ICALL_COUNT; i++) if (uses[i] < bound && uses[i] > best) best = uses[i];
		if (best == 0) break;
		for (unsigned i = 0; i < MUSE_ICALL_COUNT; i++) if (uses[i] == best) { xsdk_log_write("  %u %s", best, muse_icalls[i].name); shown++; }
		bound = best;
	}
}

static Il2CppClass* class_of(const char* image, const char* space, const char* type)
{
	const Il2CppAssembly* a = il2cpp_domain_assembly_open(il2cpp_domain_get(), image);
	return a ? il2cpp_class_from_name(il2cpp_assembly_get_image(a), space, type) : NULL;
}

static bool same_params(const MethodInfo* m, const char* params)
{
	for (unsigned i = 0; i < il2cpp_method_get_param_count(m); i++)
	{
		char* name = il2cpp_type_get_name(il2cpp_method_get_param(m, i));
		size_t n = strlen(name);
		bool ok = strncmp(name, params, n) == 0 && (params[n] == 0 || params[n] == ',');
		il2cpp_free(name);
		if (!ok) return false;
		params += n + (params[n] == ',');
	}
	return true;
}

static const MethodInfo* find_call(const MuseCall& c)
{
	Il2CppClass* k = class_of(c.image, c.space, c.type);
	if (k == NULL) return NULL;
	const MethodInfo* only = NULL;
	int found = 0;
	void* it = NULL;
	while (const MethodInfo* m = il2cpp_class_get_methods(k, &it))
	{
		if (strcmp(il2cpp_method_get_name(m), c.method) || (int)il2cpp_method_get_param_count(m) != c.argc) continue;
		if (same_params(m, c.params)) return m;
		only = m;
		found++;
	}
	return found == 1 ? only : NULL;
}

Il2CppMethodPointer muse_call_resolve(unsigned id, Il2CppObject* self, const MethodInfo** method)
{
	const MuseCall& c = muse_calls[id];
	const MethodInfo* m = muse_call_state[id].method;
	if (m == NULL)
	{
		m = find_call(c);
		if (m == NULL) il2cpp_raise_exception(il2cpp_exception_from_name_msg(il2cpp_get_corlib(), "System", "MissingMethodException", c.method));
		// El código generado inicia la clase en quien llama a un método estático, no dentro del método.
		if (c.is_static) il2cpp_runtime_class_init(m->klass);
		muse_call_state[id].method = m;
	}
	if (self != NULL) m = il2cpp_object_get_virtual_method(self, m);
	*method = m;
	return m->methodPointer;
}

unsigned muse_calls_missing()
{
	unsigned n = 0;
	for (unsigned i = 0; i < muse_call_total; i++) n += find_call(muse_calls[i]) == NULL;
	return n;
}

// La de verdad está en objects/script.cpp. Esta solo sirve a los programas que no enlazan ese paquete.
__attribute__((weak)) void muse_report_exception(const char* what, Il2CppException* e)
{
	for (; e != NULL; e = e->inner_ex) xsdk_log_write("motor: excepcion en %s: %s", what, il2cpp_class_get_name(il2cpp_object_get_class((Il2CppObject*)e)));
}

unsigned muse_fields_check()
{
	unsigned bad = 0, skipped = 0;
	for (unsigned i = 0; i < muse_field_total; i++)
	{
		const MuseField& f = muse_field_table[i];
		Il2CppClass* k = class_of(f.image, f.space, f.type);
		// La definición abierta de un genérico no tiene desplazamientos; se comprueba en compilación con List<object>.
		if (k != NULL && il2cpp_class_is_generic(k)) { skipped++; continue; }
		FieldInfo* info = k ? il2cpp_class_get_field_from_name(k, f.field) : NULL;
		int got = info ? (int)il2cpp_field_get_offset(info) : -1;
		if (got != f.offset) { bad++; xsdk_log_write("motor: campo %s.%s esperado=%d real=%d", f.type, f.field, f.offset, got); }
	}
	xsdk_log_write("motor: campos comprobados=%u distintos=%u genericos sin comprobar=%u", muse_field_total - skipped, bad, skipped);
	return bad;
}
