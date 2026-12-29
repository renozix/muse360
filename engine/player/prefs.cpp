// PlayerPrefs, donde el juego guarda la partida. Todo vive en memoria; Save saca una copia y la escribe un hilo propio en el
// sistema de partidas de la consola (partida.h). Solo si no hay ningún dispositivo de guardado va a un archivo suelto: uno
// temporal que luego sustituye al bueno. En los dos casos un corte de corriente deja siempre una versión entera.
#include "player.h"
#include "save.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

namespace
{
struct Entry { char *key, *value; };                     // value lleva delante su tipo: s, i o f
MuseArray<Entry> entries;
bool opened, dirty, in_package;
// Se lee al arrancar la partida que la consola tenga más a mano, para que el juego empiece con sus ajustes, pero el lugar se elige
// en la bienvenida. Hasta entonces no se escribe nada, y al elegir se compara lo leído con lo que haya allí.
bool held;
uint64_t loaded;                                         // suma de lo que se leyó; 0 sin partida
struct Second { pthread_t thread; bool running; volatile bool done; bool ok, damaged; MuseArray<uint8_t> bytes; } second;

// Archivo: "MPF1", número de entradas, y por cada una dos longitudes y sus bytes; al final, FNV-1a de 64 bits de lo anterior.
MuseArray<uint8_t> waiting;                              // copia por escribir; data NULL si no hay
bool writing, closing, failed_once, thread_running;
pthread_t writer;
pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t wake = PTHREAD_COND_INITIALIZER, idle = PTHREAD_COND_INITIALIZER;

void put_u32(MuseArray<uint8_t>& out, uint32_t v)
{
	const uint32_t at = out.count;
	out.resize(at + 4, MUSE_MEM_FILE);
	for (int i = 0; i < 4; i++) out[at + i] = (uint8_t)(v >> (24 - 8 * i));
}
void put_text(MuseArray<uint8_t>& out, const char* text, uint32_t n)
{
	const uint32_t at = out.count;
	if (at + n > out.capacity) out.reserve((at + n) * 2, MUSE_MEM_FILE);
	out.resize(at + n, MUSE_MEM_FILE);
	memcpy(out.data + at, text, n);
}

uint32_t find(const char* key)
{
	for (uint32_t i = 0; i < entries.count; i++) if (!strcmp(entries[i].key, key)) return i;
	return entries.count;
}

bool parse(const uint8_t* data, uint32_t size)
{
	if (size < 16 || memcmp(data, "MPF1", 4) != 0) return false;
	const uint32_t body = size - 8, count = mub_u32(data + 4);
	if (muse_hash64((const char*)data, body, false) != mub_u64(data + body)) return false;
	loaded = mub_u64(data + body);
	uint32_t at = 8;
	for (uint32_t i = 0; i < count; i++)
	{
		if (body - at < 8) return false;
		const uint32_t nk = mub_u32(data + at), nv = mub_u32(data + at + 4);
		at += 8;
		if (nk > body - at || nv > body - at - nk || nv == 0) return false;
		Entry e = { (char*)muse_alloc(nk + 1, MUSE_MEM_FILE), (char*)muse_alloc(nv + 1, MUSE_MEM_FILE) };
		memcpy(e.key, data + at, nk);
		memcpy(e.value, data + at + nk, nv);
		at += nk + nv;
		entries.push(e, MUSE_MEM_FILE);
	}
	return at == body;
}

void path_of(char* out, uint32_t size, const char* suffix) { snprintf(out, size, "%s/prefs.dat%s", muse_path_persistent(), suffix); }

void forget()
{
	for (uint32_t i = 0; i < entries.count; i++) { muse_free(entries[i].key); muse_free(entries[i].value); }
	entries.count = 0;
	loaded = 0;
}

void open_prefs()
{
	if (opened) return;
	opened = true;
	in_package = muse_save_open(muse_save_package, &muse_game != NULL && muse_game.title != NULL ? muse_game.title : "muse360");
	if (in_package)
	{
		MuseArray<uint8_t> saved = { NULL, 0, 0 };
		bool damaged;
		if (muse_save_read(&saved, &damaged) && !parse(saved.data, saved.count)) { forget(); damaged = true; }
		if (damaged) muse_warn_once("partida dañada", "se empieza de cero");
		else MUSE_LOG("partida: entradas=%u bytes=%u", (unsigned)entries.count, (unsigned)saved.count);
		saved.clear();
		return;
	}
	char path[80];
	path_of(path, sizeof(path), "");
	FILE* f = fopen(path, "rb");
	if (f == NULL) return;
	fseek(f, 0, SEEK_END);
	const long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t* data = size > 0 && size < (8 << 20) ? (uint8_t*)muse_alloc((size_t)size, MUSE_MEM_FILE) : NULL;
	const bool ok = data != NULL && fread(data, 1, (size_t)size, f) == (size_t)size && parse(data, (uint32_t)size);
	fclose(f);
	muse_free(data);
	if (ok) { MUSE_LOG("preferencias: entradas=%u bytes=%ld", entries.count, size); return; }
	// Se aparta en vez de pisarlo, por si se puede rescatar a mano.
	forget();
	char kept[80];
	path_of(kept, sizeof(kept), ".malo");
	rename(path, kept);
	muse_warn_once("preferencias dañadas", "se empieza de cero");
}

bool write_file(const uint8_t* data, uint32_t size)
{
	if (in_package) return muse_save_write(data, size);
	char path[80], temporary[80];
	path_of(path, sizeof(path), "");
	path_of(temporary, sizeof(temporary), ".nuevo");
	FILE* f = fopen(temporary, "wb");
	if (f == NULL) return false;
	bool ok = fwrite(data, 1, size, f) == size && fflush(f) == 0;
	ok = fsync(fileno(f)) == 0 && ok;
	ok = fclose(f) == 0 && ok;
	return ok && rename(temporary, path) == 0;
}

void* writer_main(void*)
{
	pthread_mutex_lock(&lock);
	for (;;)
	{
		while (waiting.data == NULL && !closing) pthread_cond_wait(&wake, &lock);
		if (waiting.data == NULL) break;
		MuseArray<uint8_t> now = waiting;
		memset((void*)&waiting, 0, sizeof(waiting));
		writing = true;
		pthread_mutex_unlock(&lock);
		const bool ok = write_file(now.data, now.count);
		now.clear();
		pthread_mutex_lock(&lock);
		writing = false;
		if (!ok) failed_once = true;
		pthread_cond_broadcast(&idle);
	}
	pthread_mutex_unlock(&lock);
	return NULL;
}
}

bool muse_prefs_has(const char* key) { open_prefs(); return find(key) < entries.count; }
const char* muse_prefs_get(const char* key)
{
	open_prefs();
	const uint32_t i = find(key);
	return i < entries.count ? entries[i].value : NULL;
}

void muse_prefs_set(const char* key, char type, const char* value)
{
	open_prefs();
	const uint32_t i = find(key);
	const size_t n = strlen(value);
	if (i < entries.count && entries[i].value[0] == type && !strcmp(entries[i].value + 1, value)) return;
	char* text = (char*)muse_alloc(n + 2, MUSE_MEM_FILE);
	text[0] = type;
	memcpy(text + 1, value, n);
	if (i < entries.count) { muse_free(entries[i].value); entries[i].value = text; }
	else { const Entry e = { muse_strdup(key, MUSE_MEM_FILE), text }; entries.push(e, MUSE_MEM_FILE); }
	dirty = true;
}

void muse_prefs_delete(const char* key)
{
	open_prefs();
	if (key == NULL) { dirty |= entries.count != 0; forget(); return; }
	const uint32_t i = find(key);
	if (i >= entries.count) return;
	muse_free(entries[i].key); muse_free(entries[i].value);
	entries.remove_swap(i);
	dirty = true;
}

void muse_prefs_save()
{
	if (!opened || !dirty || held) return;
	dirty = false;
	MuseArray<uint8_t> out = { NULL, 0, 0 };
	put_text(out, "MPF1", 4);
	put_u32(out, entries.count);
	for (uint32_t i = 0; i < entries.count; i++)
	{
		const uint32_t nk = (uint32_t)strlen(entries[i].key), nv = (uint32_t)strlen(entries[i].value);
		put_u32(out, nk); put_u32(out, nv);
		put_text(out, entries[i].key, nk); put_text(out, entries[i].value, nv);
	}
	const uint64_t sum = muse_hash64((const char*)out.data, out.count, false);
	put_u32(out, (uint32_t)(sum >> 32)); put_u32(out, (uint32_t)sum);

	pthread_mutex_lock(&lock);
	// Si la anterior sigue esperando, la nueva la sustituye.
	MuseArray<uint8_t> old = waiting;
	waiting = out;
	if (!thread_running) thread_running = pthread_create(&writer, NULL, writer_main, NULL) == 0;
	const bool threaded = thread_running;
	pthread_cond_signal(&wake);
	pthread_mutex_unlock(&lock);
	old.clear();
	if (threaded) return;
	if (!write_file(out.data, out.count)) failed_once = true;
	memset((void*)&waiting, 0, sizeof(waiting));
	out.clear();
}

void prefs_hold(bool on) { held = on; }
// Ya se eligió perfil y lugar: lee en otro hilo lo que haya allí. Montar un paquete en la memoria USB tarda.
void prefs_second_look()
{
	if (second.running) return;
	second.running = true;
	second.done = false;
	void* (*read)(void*) = [](void*) -> void* {
		second.ok = muse_save_read(&second.bytes, &second.damaged);
		__sync_synchronize();
		second.done = true;
		return NULL;
	};
	if (pthread_create(&second.thread, NULL, read, NULL) == 0) { pthread_detach(second.thread); return; }
	read(NULL);
}
// false mientras se lee. changed: lo que hay donde se eligió no es lo que leyó el juego, y tiene que volver a cargarlo.
bool prefs_second_done(bool* changed)
{
	if (!second.running) { *changed = false; return true; }
	if (!second.done) return false;
	second.running = false;
	in_package = opened = true;
	held = false;
	const uint64_t before = loaded;
	const uint64_t now = second.ok && second.bytes.count >= 16 ? mub_u64(second.bytes.data + second.bytes.count - 8) : 0;
	*changed = now != before || muse_save_reread;
	if (*changed)
	{
		forget();
		if (second.ok && !parse(second.bytes.data, second.bytes.count)) { forget(); second.damaged = true; }
		dirty = false;
	}
	if (second.damaged) muse_warn_once("partida dañada", "se empieza de cero");
	MUSE_LOG("partida: donde se eligio hay %u bytes; %s", (unsigned)second.bytes.count, *changed ? "no es la que se leyo al arrancar" : "es la misma");
	second.bytes.clear();
	muse_prefs_save();                                    // lo que el juego quiso guardar mientras tanto
	return true;
}

// importar.sav, junto al programa, se hace en el PC con el progreso del juego de PC: "MPI1", a qué perfil
// va (0, a cualquiera) y las mismas entradas que una partida. Así lo escribe la consola en su paquete, que en el PC no se puede firmar.
// Lo que hubiera se conserva con «antes_» delante, y una marca evita traerlo dos veces.
bool prefs_import()
{
	FILE* f = fopen("importar.sav", "rb");
	if (f == NULL) return false;
	fseek(f, 0, SEEK_END);
	const long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t* data = size >= 28 && size < (1 << 20) ? (uint8_t*)muse_alloc((size_t)size, MUSE_MEM_FILE) : NULL;
	const bool ok = data != NULL && fread(data, 1, (size_t)size, f) == (size_t)size && memcmp(data, "MPI1", 4) == 0;
	fclose(f);
	bool changed = false;
	if (!ok) MUSE_LOG("importar: el archivo no vale");
	else if (mub_u64(data + 4) != 0 && !muse_save_profile_is(mub_u64(data + 4))) MUSE_LOG("importar: es para otro perfil");
	else
	{
		static const char mark[] = "muse_importada";
		char id[20];
		snprintf(id, sizeof(id), "%016llX", (unsigned long long)mub_u64(data + size - 8));
		const char* before = muse_prefs_get(mark);
		if (before != NULL && !strcmp(before + 1, id)) MUSE_LOG("importar: ya estaba hecho");
		else
		{
			// Se leen aparte, con las comprobaciones de siempre, y se pasan una a una.
			MuseArray<Entry> mine = entries;
			const uint64_t sum = loaded;
			memset((void*)&entries, 0, sizeof(entries));
			const bool good = parse(data + 12, (uint32_t)size - 12);
			MuseArray<Entry> news = entries;
			entries = mine;
			loaded = sum;
			for (uint32_t i = 0; i < news.count; i++)
			{
				if (good)
				{
					char kept[80];
					snprintf(kept, sizeof(kept), "antes_%s", news[i].key);
					const char* old = muse_prefs_get(news[i].key);
					if (old != NULL && !muse_prefs_has(kept)) { char* copy = muse_strdup(old, MUSE_MEM_FILE); muse_prefs_set(kept, copy[0], copy + 1); muse_free(copy); }
					muse_prefs_set(news[i].key, news[i].value[0], news[i].value + 1);
				}
				muse_free(news[i].key); muse_free(news[i].value);
			}
			if (good) { muse_prefs_set(mark, 's', id); changed = true; }
			MUSE_LOG("importar: %s, entradas=%u", good ? "hecho" : "el archivo está dañado", (unsigned)news.count);
			news.clear();
		}
	}
	muse_free(data);
	if (changed) muse_prefs_save();
	return changed;
}

void prefs_close()
{
	muse_prefs_save();
	if (thread_running)
	{
		pthread_mutex_lock(&lock);
		while (waiting.data != NULL || writing) pthread_cond_wait(&idle, &lock);
		closing = true;
		pthread_cond_signal(&wake);
		pthread_mutex_unlock(&lock);
		pthread_join(writer, NULL);
		thread_running = closing = false;
	}
	if (failed_once) MUSE_LOG("error: alguna escritura de preferencias falló");
}

// ---- Llamadas internas
namespace
{
struct Key
{
	char small[128];
	char* text;
	explicit Key(Il2CppString* s) : text(small) { if (muse_string_utf8(s, small, sizeof(small)) >= sizeof(small)) text = muse_string_dup(s, MUSE_MEM_FILE); }
	~Key() { if (text != small) muse_free(text); }
};
}
bool muse_PlayerPrefs_HasKey(Il2CppString* key) { ONLY_MAIN(); const Key k(key); return muse_prefs_has(k.text); }
void muse_PlayerPrefs_DeleteKey(Il2CppString* key) { ONLY_MAIN(); const Key k(key); muse_prefs_delete(k.text); }
void muse_PlayerPrefs_DeleteAll() { ONLY_MAIN(); muse_prefs_delete(NULL); }
void muse_PlayerPrefs_Save() { ONLY_MAIN(); muse_prefs_save(); }

int32_t muse_PlayerPrefs_GetInt(Il2CppString* key, int32_t defaultValue)
{
	ONLY_MAIN();
	const Key k(key);
	const char* v = muse_prefs_get(k.text);
	return v != NULL && v[0] == 'i' ? (int32_t)strtol(v + 1, NULL, 10) : defaultValue;
}
float muse_PlayerPrefs_GetFloat(Il2CppString* key, float defaultValue)
{
	ONLY_MAIN();
	const Key k(key);
	const char* v = muse_prefs_get(k.text);
	return v != NULL && v[0] == 'f' ? strtof(v + 1, NULL) : defaultValue;
}
Il2CppString* muse_PlayerPrefs_GetString(Il2CppString* key, Il2CppString* defaultValue)
{
	ONLY_MAIN();
	const char* v;
	{ const Key k(key); v = muse_prefs_get(k.text); }
	return v != NULL && v[0] == 's' ? muse_string_new(v + 1) : defaultValue;
}
bool muse_PlayerPrefs_TrySetInt(Il2CppString* key, int32_t value)
{
	ONLY_MAIN();
	char text[16];
	snprintf(text, sizeof(text), "%d", (int)value);
	const Key k(key);
	muse_prefs_set(k.text, 'i', text);
	return true;
}
bool muse_PlayerPrefs_TrySetFloat(Il2CppString* key, float value)
{
	ONLY_MAIN();
	char text[32];
	snprintf(text, sizeof(text), "%.9g", value);
	const Key k(key);
	muse_prefs_set(k.text, 'f', text);
	return true;
}
bool muse_PlayerPrefs_TrySetSetString(Il2CppString* key, Il2CppString* value)
{
	ONLY_MAIN();
	const Key k(key);
	char* text = muse_string_dup(value, MUSE_MEM_FILE);
	muse_prefs_set(k.text, 's', text);
	muse_free(text);
	return true;
}
