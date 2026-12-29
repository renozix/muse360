// Los seis localizadores de formateadores que UnityLinker dejó sin métodos: la biblioteca los crea por reflexión y el recortador no lo
// ve. Sin ellos, las listas fijas, los delegados, los tipos y las colecciones propias caen en el formateador por reflexión y salen
// vacíos. Lo llama el cambio edits/06-formatter-locators.json; el orden es el de sus prioridades (-50, -60, -70, -80, -100 y -110),
// detrás de los que registra el juego (0).
#pragma once
#include "muse_names.gen.h"
#include "il2cpp-api.h"

struct Type_t;
IL2CPP_EXTERN_C IL2CPP_METHOD_ATTR RuntimeObject* MUSE_NAME(Activator_CreateInstance) (Type_t*, const RuntimeMethod*);
IL2CPP_EXTERN_C IL2CPP_METHOD_ATTR bool MUSE_NAME(FormatterUtilities_IsPrimitiveArrayType) (Type_t*, const RuntimeMethod*);
IL2CPP_EXTERN_C IL2CPP_METHOD_ATTR bool MUSE_NAME(GenericCollectionFormatter_CanFormat) (Type_t*, Type_t**, const RuntimeMethod*);

namespace muse_emit
{
inline RuntimeObject* formatter(const Il2CppImage* library, const char* name, Type_t* first = NULL, Type_t* second = NULL)
{
	Il2CppClass* k = il2cpp_class_from_name(library, "Sirenix.Serialization", name);
	if (k == NULL) il2cpp_raise_exception(il2cpp_exception_from_name_msg(il2cpp_get_corlib(), "System", "TypeLoadException", name));
	RuntimeObject* type = il2cpp_type_get_object(il2cpp_class_get_type(k));
	if (first)
	{
		Il2CppClass* element = il2cpp_class_from_name(il2cpp_get_corlib(), "System", "Type");
		Il2CppArray* arguments = il2cpp_array_new(element, second ? 2 : 1);
		void** at = (void**)((Il2CppArraySize*)arguments)->vector;
		il2cpp_gc_wbarrier_set_field((Il2CppObject*)arguments, at, first);
		if (second) il2cpp_gc_wbarrier_set_field((Il2CppObject*)arguments, at + 1, second);
		void* parameters[1] = { arguments };
		Il2CppException* raised = NULL;
		type = il2cpp_runtime_invoke(il2cpp_object_get_virtual_method(type, il2cpp_class_get_method_from_name(element, "MakeGenericType", 1)), type, parameters, &raised);
		if (raised) il2cpp_raise_exception(raised);
	}
	return MUSE_NAME(Activator_CreateInstance)((Type_t*)type, NULL);
}

// late: segunda vuelta, detrás de los formateadores registrados. owner da la biblioteca.
inline RuntimeObject* locate(Il2CppClass* owner, Type_t* type, bool late)
{
	Il2CppClass* k = il2cpp_class_from_type(((Il2CppReflectionType*)type)->type);
	const Il2CppImage *core = il2cpp_get_corlib(), *library = il2cpp_class_get_image(owner);
	if (il2cpp_class_is_assignable_from(il2cpp_class_from_name(core, "System", "Delegate"), k)) return formatter(library, "DelegateFormatter`1", type);
	if (il2cpp_class_is_assignable_from(il2cpp_class_from_name(library, "Sirenix.Serialization", "ISelfFormatter"), k))
	{
		Il2CppCustomAttrInfo* marks = late ? NULL : il2cpp_custom_attrs_from_class(k);
		if (late || (marks && il2cpp_custom_attrs_has_attr(marks, il2cpp_class_from_name(library, "Sirenix.Serialization", "AlwaysFormatsSelfAttribute")))) return formatter(library, "SelfFormatterFormatter`1", type);
	}
	if (il2cpp_class_is_assignable_from(il2cpp_class_from_name(core, "System", "Type"), k)) return formatter(library, "TypeFormatter");
	if (const int rank = il2cpp_class_get_rank(k))
	{
		Type_t* element = (Type_t*)il2cpp_type_get_object(il2cpp_class_get_type(il2cpp_class_get_element_class(k)));
		if (rank > 1) return formatter(library, "MultiDimensionalArrayFormatter`2", type, element);
		return formatter(library, MUSE_NAME(FormatterUtilities_IsPrimitiveArrayType)(element, NULL) ? "PrimitiveArrayFormatter`1" : "ArrayFormatter`1", element);
	}
	if (!late) return NULL;
	Type_t* element = NULL;
	if (MUSE_NAME(GenericCollectionFormatter_CanFormat)(type, &element, NULL)) return formatter(library, "GenericCollectionFormatter`2", type, element);
	if (il2cpp_class_is_assignable_from(il2cpp_class_from_name(core, "System.Runtime.Serialization", "ISerializable"), k)) return formatter(library, "SerializableFormatter`1", type);
	return NULL;
}
}
