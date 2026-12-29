// Prueba de base.cpp: memoria, cadenas, avisos, cola diferida y errores.
#include "muse_base.h"
#include "muse_icalls.gen.h"
#include <pthread.h>

static int bad, ran;
#define CHECK(x) do { if (!(x)) { bad++; MUSE_LOG("FALLO linea %d: %s", __LINE__, #x); } } while (0)

static void* from_thread(void* ok) { *(bool*)ok = !muse_is_main_thread(); muse_defer([](void* p) { ran += (int)(intptr_t)p; }, (void*)5); return NULL; }

int main()
{
	il2cpp_set_data_dir("Data");
	il2cpp_set_config_dir("Data/etc");
	if (!il2cpp_init("muse360")) return 2;
	muse_icalls_register(true);
	void* list[200];
	const size_t before = muse_memory_used(MUSE_MEM_MISC);
	for (int i = 0; i < 200; i++)
	{
		list[i] = muse_alloc(i * 37 + 1, MUSE_MEM_MISC);
		CHECK(((uintptr_t)list[i] & 15) == 0);
		for (int k = 0; k < i * 37 + 1; k++) if (((char*)list[i])[k]) { CHECK(!"sin poner a cero"); break; }
		memset(list[i], i, i * 37 + 1);
	}
	for (int i = 0; i < 200; i++)
	{
		uint8_t* p = (uint8_t*)muse_realloc(list[i], i * 90 + 8, MUSE_MEM_MISC);
		CHECK(p[0] == (uint8_t)i && p[i * 37] == (uint8_t)i && p[i * 90 + 7] == 0);
		muse_free(p);
	}
	CHECK(muse_memory_used(MUSE_MEM_MISC) == before);
	const size_t free_before = muse_memory_free();
	void* big = muse_try_alloc(20 << 20, MUSE_MEM_TEXTURE);
	CHECK(big != NULL && muse_try_alloc(600u << 20, MUSE_MEM_TEXTURE) == NULL);
	muse_free(big);
	MUSE_LOG("libre: %u KiB antes y %u KiB despues", (unsigned)(free_before >> 10), (unsigned)(muse_memory_free() >> 10));

	const char* text = "a\xC3\xB1\xE4\xB8\xAD\xF0\x9F\x8E\xB5z";
	Il2CppString* s = muse_string_new(text);
	char out[32];
	CHECK(muse_string_utf8(s, out, sizeof(out)) == strlen(text) && !strcmp(out, text));
	CHECK(muse_string_utf8(s, out, 6) == strlen(text) && !strcmp(out, "a\xC3\xB1"));
	CHECK(muse_string_utf8(NULL, out, 6) == 0 && out[0] == 0);
	CHECK(muse_hash64("a", 1, false) == 0xaf63dc4c8601ec8cull && muse_hash64("A", 1, true) == 0xaf63dc4c8601ec8cull && muse_hash32("a", 1, false) == 0xe40c292cu);

	bool other = false;
	pthread_t t;
	pthread_create(&t, NULL, from_thread, &other);
	pthread_join(t, NULL);
	muse_defer([](void*) { ran *= 2; }, NULL);
	CHECK(ran == 0);
	muse_defer_run();
	CHECK(other && muse_is_main_thread() && ran == 10);

	muse_step(1, "uno"); muse_step(1, "repetido");
	muse_warn_once("prueba", "x"); muse_warn_once("prueba", "x"); muse_warn_once("prueba", "y");
	muse_warn_report();
	CHECK(!muse_guard("nulo", [] { muse_throw_null(NULL); }));
	CHECK(!muse_guard("unity", [] { muse_throw("UnityEngine", "UnityException", "x"); }));
	muse_memory_report("prueba");
	MUSE_LOG("PRUEBA jugador/base %s", bad ? "FALLO" : "correcto");
	return bad != 0;
}
