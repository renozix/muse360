// Memoria y tipos tal cual, para NativeArray y las listas sin copia.
#include "player.h"
#include <malloc.h>

void* muse_UnsafeUtility_Malloc(int64_t size, int32_t alignment, int32_t)
{
	// VMX necesita 16. free vale para lo que da memalign, así que no hace falta cabecera propia.
	if (size < 0 || size > 0x40000000) return NULL;
	void* p = memalign(alignment > 16 ? alignment : 16, size > 0 ? (size_t)size : 1);
	if (p == NULL) muse_fatal("sin memoria: UnsafeUtility.Malloc de %u bytes", (unsigned)size);
	return p;
}
void muse_UnsafeUtility_Free(void* memory, int32_t) { free(memory); }
void muse_UnsafeUtility_MemCpy(void* destination, void* source, int64_t size) { if (size > 0) memcpy(destination, source, (size_t)size); }
void muse_UnsafeUtility_MemMove(void* destination, void* source, int64_t size) { if (size > 0) memmove(destination, source, (size_t)size); }
void muse_UnsafeUtility_MemSet(void* destination, uint8_t value, int64_t size) { if (size > 0) memset(destination, value, (size_t)size); }
int32_t muse_UnsafeUtility_MemCmp(void* ptr1, void* ptr2, int64_t size) { return size > 0 ? memcmp(ptr1, ptr2, (size_t)size) : 0; }
bool muse_UnsafeUtility_IsBlittable(Il2CppReflectionType* type) { return type != NULL && il2cpp_class_is_blittable(il2cpp_class_from_type(type->type)); }
int32_t muse_UnsafeUtility_SizeOf(Il2CppReflectionType* type)
{
	if (type == NULL) muse_throw_argument(NULL);
	uint32_t align;
	return il2cpp_class_value_size(il2cpp_class_from_type(type->type), &align);
}

// La matriz interior de una List<T>, sin copiarla.
Il2CppArray* muse_NoAllocHelpers_ExtractArrayFromList(Il2CppObject* list)
{
	if (list == NULL) muse_throw_null(NULL);
	return muse_get<muse_fields::List_1__items>(list);
}
