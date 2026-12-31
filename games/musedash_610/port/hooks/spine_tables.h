// Tablas de las animaciones de Spine que son iguales: se guarda una sola (edits/17-spine-tables.json).
// Cada línea de tiempo trae la suya de tiempos y la de curvas, con 19 números por paso aunque sea recto. En una canción con dos
// escenarios eran 235.000 tablas y 22 MB. Solo las escribe el lector del esqueleto; después únicamente se leen.
#pragma once
#include "il2cpp-api.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

namespace muse_spine
{
struct Pool { Il2CppArray** list; uint32_t mask, tables, shared, bytes; };
struct Shape { Il2CppClass* klass; FieldInfo* fields[4]; uint32_t count; };

// ExposedList<T>: Items y Count.
inline Il2CppArray* items(Il2CppObject* list, int32_t* count)
{
	*count = 0;
	if (list == NULL) return NULL;
	Il2CppClass* k = il2cpp_object_get_class(list);
	FieldInfo* data = il2cpp_class_get_field_from_name(k, "Items"); FieldInfo* used = il2cpp_class_get_field_from_name(k, "Count");
	Il2CppArray* a = NULL;
	if (data == NULL || used == NULL) return NULL;
	il2cpp_field_get_value(list, data, &a);
	il2cpp_field_get_value(list, used, count);
	if (a == NULL || *count < 0 || (uint32_t)*count > il2cpp_array_length(a)) { *count = 0; return NULL; }
	return a;
}
inline Il2CppObject* field(Il2CppObject* o, const char* name)
{
	FieldInfo* f = o ? il2cpp_class_get_field_from_name(il2cpp_object_get_class(o), name) : NULL;
	Il2CppObject* v = NULL;
	if (f != NULL) il2cpp_field_get_value(o, f, &v);
	return v;
}
inline const uint32_t* words(Il2CppArray* a) { return (const uint32_t*)((Il2CppArraySize*)a)->vector; }

// La primera igual que ya haya en el esqueleto, o ella misma.
inline Il2CppArray* same(Pool* p, Il2CppArray* a)
{
	const uint32_t n = (uint32_t)il2cpp_array_length(a); const uint32_t* w = words(a);
	uint32_t h = 2166136261u ^ n;
	for (uint32_t i = 0; i < n; i++) h = (h ^ w[i]) * 16777619u;
	h ^= h >> 15;
	for (uint32_t at = h & p->mask; ; at = (at + 1) & p->mask)
	{
		Il2CppArray* b = p->list[at];
		if (b == NULL) { p->list[at] = a; return a; }
		if (b == a) return a;
		if (il2cpp_array_length(b) == n && memcmp(words(b), w, n * 4) == 0) { p->shared++; p->bytes += n * 4 + 16; return b; }
	}
}

// Los campos float[] de una línea de tiempo, con los de sus clases base.
inline const Shape* shape_of(Il2CppClass* k)
{
	enum { SHAPES = 32 };
	static Shape shapes[SHAPES]; static uint32_t known;
	for (uint32_t i = 0; i < known; i++) if (shapes[i].klass == k) return &shapes[i];
	if (known == SHAPES) return NULL;
	Shape* s = &shapes[known];
	s->klass = k; s->count = 0;
	for (Il2CppClass* c = k; c != NULL; c = il2cpp_class_get_parent(c))
	{
		void* iterator = NULL;
		while (FieldInfo* f = il2cpp_class_get_fields(c, &iterator))
		{
			if (il2cpp_field_get_flags(f) & 0x10) continue;       // estático
			Il2CppClass* t = il2cpp_class_from_type(il2cpp_field_get_type(f));
			if (t == NULL || strcmp(il2cpp_class_get_name(t), "Single[]") || s->count == 4) continue;
			s->fields[s->count++] = f;
		}
	}
	known++;
	return s;
}

inline void share(Il2CppObject* skeleton)
{
	int32_t animations = 0;
	Il2CppArray* list = items(field(skeleton, "animations"), &animations);
	uint32_t room = 0;
	for (int32_t i = 0; i < animations; i++) { int32_t n = 0; items(field(((Il2CppObject**)words(list))[i], "timelines"), &n); room += (uint32_t)n * 4; }
	if (room == 0) return;
	Pool p; memset(&p, 0, sizeof p);
	uint32_t size = 64; while (size < room * 2) size *= 2;
	p.mask = size - 1;
	if ((p.list = (Il2CppArray**)calloc(size, sizeof(void*))) == NULL) return;      // sin sitio se queda como estaba
	// La tabla no la ve el recolector: no hace falta, cada una sigue en la línea de tiempo de la que salió.
	for (int32_t i = 0; i < animations; i++)
	{
		int32_t n = 0;
		Il2CppArray* lines = items(field(((Il2CppObject**)words(list))[i], "timelines"), &n);
		for (int32_t k = 0; k < n; k++)
		{
			Il2CppObject* line = ((Il2CppObject**)words(lines))[k];
			const Shape* s = line ? shape_of(il2cpp_object_get_class(line)) : NULL;
			for (uint32_t f = 0; s != NULL && f < s->count; f++)
			{
				Il2CppArray* a = NULL;
				il2cpp_field_get_value(line, s->fields[f], &a);
				if (a == NULL) continue;
				p.tables++;
				Il2CppArray* one = same(&p, a);
				if (one != a) il2cpp_field_set_value(line, s->fields[f], one);
			}
		}
	}
	free(p.list);
}
}
