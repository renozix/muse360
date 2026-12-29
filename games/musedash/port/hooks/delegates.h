// Delegados que sustituyen a los de DynamicMethod en el C++ generado: il2cpp no compila IL en marcha (edits/03-reflection-access.json).
// Un delegado cerrado lleva como destino el campo, la propiedad o el método de reflexión, y como código una de estas funciones, así que
// no hace falta ningún tipo nuevo en los metadatos.
#pragma once
#include "muse_names.gen.h"
#include "il2cpp-api.h"
#include "il2cpp-tabledefs.h"

struct FieldInfo_t;
struct PropertyInfo_t;
IL2CPP_EXTERN_C IL2CPP_METHOD_ATTR void MUSE_NAME(FieldInfo_SetValue) (FieldInfo_t*, RuntimeObject*, RuntimeObject*, const RuntimeMethod*);
IL2CPP_EXTERN_C IL2CPP_METHOD_ATTR RuntimeObject* MUSE_NAME(PropertyInfo_GetValue) (PropertyInfo_t*, RuntimeObject*, const RuntimeMethod*);
IL2CPP_EXTERN_C IL2CPP_METHOD_ATTR void MUSE_NAME(PropertyInfo_SetValue) (PropertyInfo_t*, RuntimeObject*, RuntimeObject*, const RuntimeMethod*);

namespace muse_emit
{
inline FieldInfo* field_of(void* target, RuntimeObject* instance)
{
	FieldInfo* field = ((Il2CppReflectionField*)target)->field;
	NullCheck(instance);
	Castclass(instance, field->parent);
	return field;
}
inline RuntimeObject* field_get(void* target, RuntimeObject** instance, const RuntimeMethod*) { return il2cpp_field_get_value_object(field_of(target, *instance), *instance); }
inline intptr_t field_get_pointer(void* target, RuntimeObject** instance, const RuntimeMethod*)
{
	intptr_t value = 0;
	il2cpp_field_get_value(*instance, field_of(target, *instance), &value);
	return value;
}
inline void field_set(void* target, RuntimeObject** instance, RuntimeObject* value, const RuntimeMethod*) { MUSE_NAME(FieldInfo_SetValue)((FieldInfo_t*)target, *instance, value, NULL); }
inline RuntimeObject* property_get(void* target, RuntimeObject** instance, const RuntimeMethod*) { return MUSE_NAME(PropertyInfo_GetValue)((PropertyInfo_t*)target, *instance, NULL); }
inline void property_set(void* target, RuntimeObject** instance, RuntimeObject* value, const RuntimeMethod*) { MUSE_NAME(PropertyInfo_SetValue)((PropertyInfo_t*)target, *instance, value, NULL); }

// Llamada a un método sin resultado sobre "ref T". En una estructura se trabaja en su sitio: su código espera la dirección de una
// caja, que está justo una cabecera antes de los datos.
inline const MethodInfo* method_of(void* target, void* instance, void** self)
{
	const MethodInfo* m = ((Il2CppReflectionMethod*)target)->method;
	if (il2cpp_class_is_valuetype(m->klass)) { *self = (Il2CppObject*)instance - 1; return m; }
	RuntimeObject* o = *(RuntimeObject**)instance;
	NullCheck(o);
	*self = Castclass(o, m->klass);
	return il2cpp_object_get_virtual_method(o, m);
}
inline void method_call(void* target, void* instance, const RuntimeMethod*)
{
	void* self;
	const MethodInfo* m = method_of(target, instance, &self);
	((void (*)(void*, const MethodInfo*))m->methodPointer)(self, m);
}
template <typename A> void method_call_with(void* target, void* instance, A argument, const RuntimeMethod*)
{
	void* self;
	const MethodInfo* m = method_of(target, instance, &self);
	((void (*)(void*, A, const MethodInfo*))m->methodPointer)(self, argument, m);
}

// "method" describe la función a quien pregunte por el delegado: es el Invoke de su tipo, no virtual y con este código.
template <typename Code> RuntimeObject* closed(RuntimeClass* type, void* target, Code code, MethodInfo* method)
{
	Il2CppObject* self = (Il2CppObject*)target;
	// Se escribe cada vez, y siempre lo mismo: así dos hilos no se estorban.
	MethodInfo m = *il2cpp_class_get_method_from_name(type, "Invoke", -1);
	m.methodPointer = (Il2CppMethodPointer)code; m.klass = self->klass; m.flags &= ~METHOD_ATTRIBUTE_VIRTUAL;
	*method = m;
	Il2CppDelegate* d = (Il2CppDelegate*)il2cpp_codegen_object_new(type);
	d->method_ptr = (Il2CppMethodPointer)code;
	d->method = method;
	il2cpp_gc_wbarrier_set_field(&d->object, (void**)&d->target, self);
	return &d->object;
}
}
