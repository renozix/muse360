// Prueba de la apertura de un .mub sin su tabla de precarga. El archivo se inventa aquí, con las tablas en el orden de FORMAT.md.
// No necesita ningún otro módulo ni datos: solo mub.h, así que vale igual en la consola y en el PC. Con rutas de .mub como argumentos
// comprueba además que cada uno da lo mismo leído entero y sin la precarga.
#include "mub.h"
#include <stdio.h>
#include <stdlib.h>

static int bad;
#define CHECK(x) do { if (!(x)) { if (bad++ < 40) printf("FALLO linea %d: %s\n", __LINE__, #x); } } while (0)

static void put(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

enum { OBJECTS = 3, ENTRIES = 1 };
static const char words[] = "\0Uno\0uno\0dos.asset";       // la posición 0 es la cadena vacía
enum { SERIES_AT = MUB_HEADER, OBJECTS_AT = SERIES_AT + MUB_SERIES, TYPES_AT = OBJECTS_AT + OBJECTS * MUB_OBJECT, ENTRIES_AT = TYPES_AT + MUB_TYPE, PRELOAD_AT = ENTRIES_AT + ENTRIES * MUB_CONTAINER };

static uint32_t build(uint8_t* f, uint32_t preloads)
{
	const uint32_t strings = PRELOAD_AT + preloads * MUB_PRELOAD, meta = strings + sizeof(words);
	memset(f, 0, meta);
	memcpy(f, "MUB1", 4);
	put(f + 4, 1); put(f + 8, meta); put(f + 12, meta);
	put(f + 40, SERIES_AT); put(f + 44, 1);
	put(f + 48, PRELOAD_AT); put(f + 56, PRELOAD_AT);         // sin bloques ni recursos
	put(f + 64, ENTRIES_AT); put(f + 68, ENTRIES);
	put(f + 72, PRELOAD_AT); put(f + 76, preloads);
	put(f + 80, strings); put(f + 84, sizeof(words));
	uint8_t* s = f + SERIES_AT;
	put(s, 1); put(s + 4, 5); put(s + 12, OBJECTS_AT); put(s + 16, OBJECTS); put(s + 20, TYPES_AT); put(s + 24, 1);
	for (uint32_t i = 0; i < OBJECTS; i++) { put(f + OBJECTS_AT + i * MUB_OBJECT + 4, 10 * (i + 1)); put(f + OBJECTS_AT + i * MUB_OBJECT + 8, 8 * i); }
	put(f + ENTRIES_AT, 9);
	memset(f + PRELOAD_AT, 0xEE, preloads * MUB_PRELOAD);
	memcpy(f + strings, words, sizeof(words));
	return meta;
}

// Lo mismo que hace el motor al abrir. Devuelve los metadatos recortados, o NULL si no había nada que quitar.
static uint8_t* cut_out(const uint8_t* f, uint32_t* kept)
{
	uint32_t at;
	const uint32_t meta = mub_u32(f + 12), spare = mub_preload(f, &at);
	if (spare == 0) return NULL;
	*kept = meta - spare;
	uint8_t* p = (uint8_t*)malloc(*kept);
	memcpy(p, f, at);
	memcpy(p + at, f + at + spare, *kept - at);
	mub_drop_preload(p, at, spare);
	return p;
}

static void compare(const uint8_t* f, uint32_t size)
{
	MubFile a, b;
	uint32_t kept = 0;
	if (!mub_open(&a, f, size)) { CHECK(!"no abre"); return; }
	uint8_t* p = cut_out(f, &kept);
	if (p == NULL) { CHECK(mub_head(&a, 76) == 0); return; }
	if (!mub_open(&b, p, kept)) { CHECK(!"no abre sin la precarga"); free(p); return; }
	CHECK(b.meta_size == kept && b.file_size == a.file_size && mub_head(&b, 76) == 0);
	CHECK(kept + mub_head(&a, 76) * MUB_PRELOAD == a.meta_size);
	CHECK(memcmp(mub_string(&a, 0), mub_string(&b, 0), mub_head(&a, 84)) == 0);
	// Todo lo anterior a la precarga queda igual, salvo los tres campos de la cabecera.
	for (uint32_t i = 0; i < mub_head(&a, 72); i++) if (f[i] != p[i] && !(i >= 12 && i < 16) && !(i >= 76 && i < 84)) { CHECK(!"byte distinto"); break; }
	// Y ninguna tabla de las series cae más allá.
	for (uint32_t i = 0; i < mub_head(&a, 44); i++)
	{
		const uint8_t* s = mub_series(&b, i);
		CHECK((uint64_t)mub_u32(s + 12) + (uint64_t)mub_u32(s + 16) * MUB_OBJECT <= mub_head(&b, 80));
		CHECK((uint64_t)mub_u32(s + 20) + (uint64_t)mub_u32(s + 24) * MUB_TYPE <= mub_head(&b, 80));
		CHECK((uint64_t)mub_u32(s + 28) + (uint64_t)mub_u32(s + 32) * MUB_EXTERNAL <= mub_head(&b, 80));
	}
	free(p);
}

int main(int count, char** paths)
{
	static uint8_t f[4096];
	uint32_t at, kept = 0;
	uint32_t meta = build(f, 5);
	CHECK(mub_preload(f, &at) == 5 * MUB_PRELOAD && at == PRELOAD_AT);
	compare(f, meta);
	uint8_t* p = cut_out(f, &kept);
	MubFile m;
	const bool open = p != NULL && mub_open(&m, p, kept);
	CHECK(open);
	if (open)
	{
		const uint8_t* s = mub_series(&m, 0);
		CHECK(strcmp(mub_string(&m, mub_u32(s)), "Uno") == 0 && strcmp(mub_string(&m, mub_u32(s + 4)), "uno") == 0);
		CHECK(mub_find(&m, s, 20) == 1 && mub_find(&m, s, 25) == -1 && mub_object(&m, s, 2).offset == 16);
		CHECK(strcmp(mub_string(&m, mub_u32(m.meta + mub_head(&m, 64))), "dos.asset") == 0);
	}
	free(p);
	// Sin precarga no hay nada que quitar.
	meta = build(f, 0);
	CHECK(mub_preload(f, &at) == 0);
	compare(f, meta);
	// Con números que no cuadran no se recorta: se lee entero, y lo que se salga lo rechaza mub_open.
	build(f, 5); put(f + 72, PRELOAD_AT - 8); CHECK(mub_preload(f, &at) == 0);
	build(f, 5); put(f + 72, 8); CHECK(mub_preload(f, &at) == 0);
	build(f, 5); put(f + 80, mub_u32(f + 80) + 4); CHECK(mub_preload(f, &at) == 0);
	build(f, 5); put(f + 84, 1); CHECK(mub_preload(f, &at) == 0);
	meta = build(f, 5); put(f + 76, 0x10000005); CHECK(mub_preload(f, &at) == 0 && !mub_open(&m, f, meta));      // 16 por esa cuenta da la vuelta en 32 bits

	uint32_t files = 0;
	uint64_t before = 0, after = 0;
	for (int i = 1; i < count; i++)
	{
		uint8_t head[MUB_HEADER];
		FILE* in = fopen(paths[i], "rb");
		if (in == NULL || fread(head, 1, sizeof(head), in) != sizeof(head) || memcmp(head, "MUB1", 4) != 0) { printf("no se lee %s\n", paths[i]); bad++; if (in) fclose(in); continue; }
		const uint32_t size = mub_u32(head + 12);
		uint8_t* all = (uint8_t*)malloc(size);
		rewind(in);
		if (fread(all, 1, size, in) == size) { compare(all, size); files++; before += size; after += size - mub_preload(all, &at); }
		else bad++;
		fclose(in); free(all);
	}
	if (count > 1) printf("archivos: %u, metadatos %u KiB, sin precarga %u KiB\n", (unsigned)files, (unsigned)(before >> 10), (unsigned)(after >> 10));
	printf(bad ? "pack_test: %d fallos\n" : "pack_test: bien\n", bad);
	return bad != 0;
}
