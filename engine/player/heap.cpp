// Prueba (monton=1): qué objetos de C# siguen vivos después de una recolección completa, por clase y de más a menos bytes.
#include "muse_scene.h"
#include "player.h"
#include "muse_media.h"
#include "muse_script.h"
#include "il2cpp-class-internals.h"
#include "xsdk/kernel.h"
#include <stdlib.h>

extern "C"
{
typedef void (*GC_reachable_object_proc)(void* object, size_t bytes, void* data);
void GC_enumerate_reachable_objects_inner(GC_reachable_object_proc proc, void* data);
void* GC_call_with_alloc_lock(void* (*call)(void*), void* data);
size_t GC_get_free_bytes(void);
size_t GC_get_heap_size(void);
}

bool muse_heap_watch, muse_heap_holders, muse_heap_buttons;
char muse_heap_names[160];

namespace
{
enum { SLOTS = 8192, SHOWN = 45 };
struct Kind { const Il2CppClass* klass; uint32_t count, bytes; };
Kind* kinds;
uint32_t loose_count, loose_bytes, biggest;

const Il2CppClass* class_of(const void* object)
{
	const Il2CppClass* k = *(const Il2CppClass* const*)object;
	if (((uintptr_t)k & 3) != 0 || (uintptr_t)k < 0x10000 || !MmIsAddressValid(k) || !MmIsAddressValid(&k->klass)) return NULL;
	return k->klass == k ? k : NULL;
}

// Quién apunta a un objeto, en cualquier parte del montón: se mira palabra a palabra, como hace el recolector.
struct Holder { const void* wanted; void* found[4]; uint32_t size[4], at[4], count; };
void holds(void* object, size_t bytes, void* data)
{
	Holder* h = (Holder*)data;
	if (object == h->wanted || class_of(object) == NULL) return;
	for (uint32_t i = 1; i < bytes / 4 && h->count < 4; i++)
		if (((void**)object)[i] == h->wanted) { h->found[h->count] = object; h->size[h->count] = (uint32_t)bytes; h->at[h->count++] = i * 4; break; }
}
void trail(const void* object, int depth, const void* before)
{
	Holder h;
	memset(&h, 0, sizeof(h));
	h.wanted = object;
	GC_call_with_alloc_lock([](void* p) -> void* { GC_enumerate_reachable_objects_inner(holds, p); return NULL; }, &h);
	if (h.count == 0) MUSE_LOG("monton %*sningún objeto: raíz, pila o tabla del motor", 6 + depth * 2, "");
	for (uint32_t i = 0; i < h.count; i++)
	{
		if (h.found[i] == before) continue;
		const Il2CppClass* k = class_of(h.found[i]);
		MUSE_LOG("monton %*slo tiene %s.%s +%u (%u bytes)", 6 + depth * 2, "", k->declaringType ? k->declaringType->name : k->namespaze, k->name, (unsigned)h.at[i], (unsigned)h.size[i]);
		if (depth < 7 && (depth < 2 || i == 0)) trail(h.found[i], depth + 1, object);
	}
}

// Botones: cuántos siguen vivos en C# con el objeto del motor ya destruido, y quién los sostiene (monton=3).
enum { BUTTONS = 4096 };
void* buttons[BUTTONS];
uint32_t button_count;
const Il2CppClass* button_class;

void one(void* object, size_t bytes, void*)
{
	const Il2CppClass* k = class_of(object);
	if (k != NULL && button_class == NULL && !strcmp(k->name, "Button") && !strcmp(k->namespaze, "UnityEngine.UI")) button_class = k;
	if (k != NULL && k == button_class && button_count < BUTTONS) buttons[button_count++] = object;
	if (bytes > biggest) biggest = (uint32_t)bytes;
	if (k == NULL) { loose_count++; loose_bytes += (uint32_t)bytes; return; }
	for (uint32_t at = ((uint32_t)(uintptr_t)k >> 4) * 2654435761u % SLOTS, tries = 0; tries < SLOTS; tries++, at = (at + 1) % SLOTS)
	{
		if (kinds[at].klass != NULL && kinds[at].klass != k) continue;
		kinds[at].klass = k; kinds[at].count++; kinds[at].bytes += (uint32_t)bytes;
		return;
	}
}
}

static void button_report()
{
	struct Root { const char* name; uint32_t count; } roots[64];
	uint32_t root_count = 0, dead = 0, shown = 0;
	for (uint32_t i = 0; i < button_count; i++)
	{
		const MuseObject* n = muse_native((Il2CppObject*)buttons[i]);
		if (n == NULL) { dead++; continue; }
		const MuseGameObject* go = ((const MuseComponent*)n)->game_object;
		const MuseTransform* t = go ? go->transform : NULL;
		// El panel: el tercero desde la raíz, o lo que haya.
		const MuseTransform* up[3] = { t, t, t };
		for (; t != NULL; t = t->parent) { up[2] = up[1]; up[1] = up[0]; up[0] = t; }
		const char* name = up[2] && up[2]->game_object ? muse_object_name(up[2]->game_object) : "?";
		uint32_t r = 0;
		while (r < root_count && strcmp(roots[r].name, name)) r++;
		if (r == root_count) { if (r == 64) continue; roots[r].name = name; roots[r].count = 0; root_count++; }
		roots[r].count++;
	}
	MUSE_LOG("monton   botones=%u, sin objeto del motor=%u", (unsigned)button_count, (unsigned)dead);
	for (uint32_t r = 0; r < root_count; r++) MUSE_LOG("monton     %u en %s", (unsigned)roots[r].count, roots[r].name);
	for (uint32_t i = button_count; i-- > 0 && shown < 4;)
	{
		if (muse_native((Il2CppObject*)buttons[i]) != NULL || i % 7 != 0) continue;
		MUSE_LOG("monton   botón sin objeto %u:", (unsigned)i);
		trail(buttons[i], 0, NULL);
		shown++;
	}
}

// Camino más corto desde un objeto hasta quien lo mantiene vivo (quien=Clase,Clase): se sube por capas, con una pasada del montón por capa.
enum { NODES = 16384, MAX_DEPTH = 16 };
struct Node { const void* object; int32_t child; uint32_t at; bool held; };
struct Climb { Node* nodes; uint32_t count, first, last, *table; };
static uint32_t climb_slot(const Climb* c, const void* object)
{
	uint32_t at = ((uint32_t)(uintptr_t)object >> 3) * 2654435761u % (NODES * 4);
	while (c->table[at] != 0 && c->nodes[c->table[at] - 1].object != object) at = (at + 1) % (NODES * 4);
	return at;
}
static void climb_one(void* object, size_t bytes, void* data)
{
	Climb* c = (Climb*)data;
	if (object == (void*)c->nodes || object == (void*)c->table) return;
	int32_t child = -1;
	uint32_t where = 0;
	for (uint32_t i = 0; i < bytes / 4; i++)
	{
		const void* p = ((void**)object)[i];
		if (((uintptr_t)p & 7) != 0 || (uintptr_t)p < 0x10000) continue;
		const uint32_t n = c->table[climb_slot(c, p)];
		if (n == 0 || n - 1 < c->first || n - 1 >= c->last || p == object) continue;
		c->nodes[n - 1].held = true;
		if (child < 0) { child = (int32_t)(n - 1); where = i * 4; }
	}
	if (child < 0 || c->count >= NODES) return;
	const uint32_t slot = climb_slot(c, object);
	if (c->table[slot] != 0) return;
	Node* n = &c->nodes[c->count++];
	n->object = object; n->child = child; n->at = where; n->held = false;
	c->table[slot] = c->count;
}
static void climb(const void* object)
{
	Climb c;
	c.nodes = (Node*)muse_alloc(NODES * sizeof(Node), MUSE_MEM_MISC);
	c.table = (uint32_t*)muse_alloc(NODES * 4 * sizeof(uint32_t), MUSE_MEM_MISC);
	memset(c.table, 0, NODES * 4 * sizeof(uint32_t));
	c.nodes[0].object = object; c.nodes[0].child = -1; c.nodes[0].at = 0; c.nodes[0].held = false;
	c.table[climb_slot(&c, object)] = 1;
	c.first = 0; c.last = c.count = 1;
	uint32_t shown = 0;
	for (int depth = 0; depth < MAX_DEPTH && c.first < c.last && shown < 2; depth++)
	{
		GC_call_with_alloc_lock([](void* p) -> void* { GC_enumerate_reachable_objects_inner(climb_one, p); return NULL; }, &c);
		for (uint32_t i = c.first; i < c.last && shown < 2; i++)
		{
			if (c.nodes[i].held) continue;
			MUSE_LOG("monton     desde la raíz, %d pasos:", depth);
			shown++;
			for (int32_t at = (int32_t)i; at >= 0; at = c.nodes[at].child)
			{
				const Il2CppClass* k = class_of(c.nodes[at].object);
				MUSE_LOG("monton       %s.%s +%u", k == NULL ? "?" : k->declaringType ? k->declaringType->name : k->namespaze, k == NULL ? "sin clase" : k->name, (unsigned)c.nodes[at].at);
			}
		}
		c.first = c.last; c.last = c.count;
	}
	if (shown == 0) MUSE_LOG("monton     sin raíz a la vista, %u objetos por encima", (unsigned)c.count);
	muse_free(c.nodes); muse_free(c.table);
}
struct Pick { const char* name; size_t size; const void* found[3]; uint32_t total; };
static void pick_one(void* object, size_t, void* data)
{
	Pick* p = (Pick*)data;
	const Il2CppClass* k = class_of(object);
	if (k == NULL || strncmp(k->name, p->name, p->size) || k->name[p->size] != 0) return;
	// Uno del principio, otro de más adelante y el último: así salen de canciones distintas.
	if (p->total == 0) p->found[0] = object; else if (p->total % 97 == 41) p->found[1] = object;
	p->found[2] = object;
	p->total++;
}
static void named_report()
{
	for (const char* at = muse_heap_names; *at != 0;)
	{
		const char* end = strchr(at, ',');
		Pick p;
		memset(&p, 0, sizeof(p));
		p.name = at; p.size = end ? (size_t)(end - at) : strlen(at);
		GC_call_with_alloc_lock([](void* d) -> void* { GC_enumerate_reachable_objects_inner(pick_one, d); return NULL; }, &p);
		MUSE_LOG("monton   clase %.*s: %u", (int)p.size, at, (unsigned)p.total);
		for (int i = 0; i < 3; i++) if (p.found[i] != NULL && (i == 0 || p.found[i] != p.found[i - 1])) climb(p.found[i]);
		if (end == NULL) break;
		at = end + 1;
	}
}
// Objetos de Unity ya destruidos que C# conserva, por clase.
static void dead_report()
{
	static Il2CppClass* base;
	if (base == NULL) base = muse_script_find("UnityEngine.CoreModule", "UnityEngine", "Object");
	memset(kinds, 0, SLOTS * sizeof(Kind));
	GC_call_with_alloc_lock([](void* b) -> void* {
		GC_enumerate_reachable_objects_inner([](void* object, size_t bytes, void* b) {
			const Il2CppClass* k = class_of(object);
			if (k == NULL || !k->initialized || !il2cpp_class_is_subclass_of((Il2CppClass*)k, (Il2CppClass*)b, false) || muse_native((Il2CppObject*)object) != NULL) return;
			for (uint32_t at = ((uint32_t)(uintptr_t)k >> 4) * 2654435761u % SLOTS, tries = 0; tries < SLOTS; tries++, at = (at + 1) % SLOTS)
			{
				if (kinds[at].klass != NULL && kinds[at].klass != k) continue;
				kinds[at].klass = k; kinds[at].count++; kinds[at].bytes += (uint32_t)bytes;
				return;
			}
		}, b);
		return NULL;
	}, base);
	qsort(kinds, SLOTS, sizeof(Kind), [](const void* a, const void* b) { const uint32_t x = ((const Kind*)a)->count, y = ((const Kind*)b)->count; return x < y ? 1 : x > y ? -1 : 0; });
	for (int i = 0; i < 60 && kinds[i].count != 0; i++) MUSE_LOG("monton   destruido %5u  %s.%s", (unsigned)kinds[i].count, kinds[i].klass->namespaze, kinds[i].klass->name);
}

void muse_heap_census(const char* when)
{
	if (!muse_heap_watch) return;
	if (kinds == NULL) kinds = (Kind*)muse_alloc(SLOTS * sizeof(Kind), MUSE_MEM_MISC);
	memset(kinds, 0, SLOTS * sizeof(Kind));
	loose_count = loose_bytes = biggest = button_count = 0;
	il2cpp_gc_collect(2);
	GC_call_with_alloc_lock([](void*) -> void* { GC_enumerate_reachable_objects_inner(one, NULL); return NULL; }, NULL);
	qsort(kinds, SLOTS, sizeof(Kind), [](const void* a, const void* b) { const uint32_t x = ((const Kind*)a)->bytes, y = ((const Kind*)b)->bytes; return x < y ? 1 : x > y ? -1 : 0; });
	uint32_t total = loose_bytes;
	for (int i = 0; i < SLOTS; i++) total += kinds[i].bytes;
	MUSE_LOG("monton %s: vivo=%u KiB, sin clase=%u KiB en %u, mayor=%u KiB; pedido=%u KiB, libre=%u KiB", when, (unsigned)(total >> 10), (unsigned)(loose_bytes >> 10), (unsigned)loose_count,
		(unsigned)(biggest >> 10), (unsigned)(GC_get_heap_size() >> 10), (unsigned)(GC_get_free_bytes() >> 10));
	// Los sonidos grandes y qué los sostiene.
	uint32_t clips = 0, shown = 0;
	muse_object_each(83, [](MuseObject* o, void* user) { ++*(uint32_t*)user; (void)o; return true; }, &clips);
	MUSE_LOG("monton   sonidos cargados: %u", (unsigned)clips);
	muse_object_each(83, [](MuseObject* o, void* user) {
		const uint32_t bytes = muse_audio_clip_bytes(o);
		if (bytes < 300000 || ++*(uint32_t*)user > 12) return true;
		Il2CppObject* m = muse_managed(o);
		MUSE_LOG("monton   sonido %s: %u KiB, id %d", muse_object_name(o), (unsigned)(bytes >> 10), (int)o->id);
		if (m != NULL && muse_heap_holders) trail(m, 0, NULL);
		return true;
	}, &shown);
	for (int i = 0; i < SHOWN && kinds[i].bytes != 0; i++)
	{
		const Il2CppClass* k = kinds[i].klass;
		MUSE_LOG("monton   %6u KiB %7u  %s.%s", (unsigned)(kinds[i].bytes >> 10), (unsigned)kinds[i].count, k->declaringType ? k->declaringType->name : k->namespaze, k->name);
	}
	if (muse_heap_buttons) button_report();
	if (muse_heap_names[0] != 0) { dead_report(); named_report(); }
}
