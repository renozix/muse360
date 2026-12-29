// Archivos horneados: sueltos (d/<x>/<huella>.mub) o en un paquete único con índice (datos.mdp, lo hace engine/tools/pack_data.py).
#include "data.h"
#include "muse_player.h"
#include <fcntl.h>
#include <stdio.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

namespace
{
// xsdk da 32 descriptores para todo el programa, y una escena abre más de cien bundles: se reparten por uso reciente.
enum { MAX_OPEN = 12, READ_CHUNK = 256 << 10, PACK_HEADER = 16, PACK_ENTRY = 16 };
struct Entry { uint64_t hash; uint32_t size, at, uses, stamp; int fd; };
MuseArray<Entry> entries;
char root[256];
int pack_fd = -1;
uint8_t* pack_index;
uint32_t pack_count, stamp, open_count;
// Una sola cola para el disco: las lecturas van de una en una, y entre tramos puede pasar otro.
pthread_mutex_t disk = PTHREAD_MUTEX_INITIALIZER;

void loose_path(uint64_t hash, char* out, uint32_t size)
{
	if (hash == muse_hash64("tipos.mue", 9, true)) snprintf(out, size, "%s/tipos.mue", root);
	else snprintf(out, size, "%s/d/%x/%08x%08x.mub", root, (unsigned)(hash >> 60), (unsigned)(hash >> 32), (unsigned)hash);
}

bool read_full(int fd, uint32_t at, void* to, uint32_t size)
{
	while (size != 0)
	{
		const ssize_t n = pread(fd, to, size, (off_t)at);
		if (n <= 0) return false;
		at += (uint32_t)n; to = (char*)to + n; size -= (uint32_t)n;
	}
	return true;
}

int entry_fd(Entry& e)
{
	e.stamp = ++stamp;
	if (e.fd >= 0) return e.fd;
	if (open_count >= MAX_OPEN)
	{
		uint32_t oldest = MUSE_FILE_NONE;
		for (uint32_t i = 0; i < entries.count; i++)
			if (entries[i].fd >= 0 && (oldest == MUSE_FILE_NONE || entries[i].stamp < entries[oldest].stamp)) oldest = i;
		close(entries[oldest].fd); entries[oldest].fd = -1; open_count--;
	}
	char path[320];
	loose_path(e.hash, path, sizeof(path));
	e.fd = open(path, O_RDONLY);
	if (e.fd >= 0) open_count++;
	return e.fd;
}

bool pack_find(uint64_t hash, uint32_t* at, uint32_t* size)
{
	uint32_t a = 0, b = pack_count;
	while (a < b)
	{
		const uint32_t m = (a + b) / 2;
		const uint8_t* p = pack_index + m * PACK_ENTRY;
		const uint64_t h = mub_u64(p);
		if (h == hash) { *at = mub_u32(p + 8); *size = mub_u32(p + 12); return true; }
		if (h < hash) a = m + 1; else b = m;
	}
	return false;
}
}

bool muse_file_mount(const char* folder)
{
	DatosLock lock(&disk);
	snprintf(root, sizeof(root), "%s", folder ? folder : "");
	if (pack_fd >= 0) { close(pack_fd); pack_fd = -1; }
	muse_free(pack_index); pack_index = NULL; pack_count = 0;
	char path[320];
	struct stat info;
	snprintf(path, sizeof(path), "%s/datos.mdp", root);
	if (stat(path, &info) == 0)
	{
		uint8_t head[PACK_HEADER];
		const int fd = open(path, O_RDONLY);
		if (fd < 0 || !read_full(fd, 0, head, sizeof(head)) || memcmp(head, "MDP1", 4) != 0 || mub_u32(head + 4) != 1 || mub_u32(head + 12) != (uint32_t)info.st_size)
		{
			if (fd >= 0) close(fd);
			MUSE_LOG("datos: el paquete no vale o esta cortado");
			return false;
		}
		pack_count = mub_u32(head + 8);
		pack_index = (uint8_t*)muse_alloc(pack_count * PACK_ENTRY, MUSE_MEM_FILE);
		if (!read_full(fd, PACK_HEADER, pack_index, pack_count * PACK_ENTRY)) { close(fd); pack_count = 0; return false; }
		pack_fd = fd;
		return true;
	}
	snprintf(path, sizeof(path), "%s/tipos.mue", root);
	return stat(path, &info) == 0;
}

uint32_t muse_file_open(uint64_t hash)
{
	DatosLock lock(&disk);
	uint32_t hole = MUSE_FILE_NONE;
	for (uint32_t i = 0; i < entries.count; i++)
	{
		if (entries[i].uses == 0) { hole = i; continue; }
		if (entries[i].hash == hash) { entries[i].uses++; return i; }
	}
	Entry e;
	memset(&e, 0, sizeof(e));
	e.hash = hash; e.uses = 1; e.fd = -1;
	if (pack_fd >= 0)
	{
		if (!pack_find(hash, &e.at, &e.size)) return MUSE_FILE_NONE;
	}
	else
	{
		// xsdk anota cada apertura fallida; se pregunta antes para no llenar el registro.
		char path[320];
		struct stat info;
		loose_path(hash, path, sizeof(path));
		if (stat(path, &info) != 0) return MUSE_FILE_NONE;
		e.size = (uint32_t)info.st_size;
	}
	if (hole == MUSE_FILE_NONE) { hole = entries.count; entries.push(e, MUSE_MEM_FILE); }
	else entries[hole] = e;
	return hole;
}

uint32_t muse_file_size(uint32_t file)
{
	DatosLock lock(&disk);
	return file < entries.count && entries[file].uses ? entries[file].size : 0;
}

bool muse_file_read(uint32_t file, uint32_t at, void* to, uint32_t size)
{
	while (size != 0)
	{
		const uint32_t n = size < READ_CHUNK ? size : (uint32_t)READ_CHUNK;
		DatosLock lock(&disk);
		if (file >= entries.count || entries[file].uses == 0) return false;
		Entry& e = entries[file];
		if (at > e.size || n > e.size - at) return false;
		const int fd = pack_fd >= 0 ? pack_fd : entry_fd(e);
		if (fd < 0 || !read_full(fd, e.at + at, to, n)) return false;
		at += n; to = (char*)to + n; size -= n;
	}
	return true;
}

bool muse_file_keep(uint32_t file)
{
	DatosLock lock(&disk);
	if (file >= entries.count || entries[file].uses == 0) return false;
	entries[file].uses++;
	return true;
}

void muse_file_close(uint32_t file)
{
	DatosLock lock(&disk);
	if (file >= entries.count || entries[file].uses == 0 || --entries[file].uses != 0) return;
	if (entries[file].fd >= 0) { close(entries[file].fd); entries[file].fd = -1; open_count--; }
}

uint64_t muse_file_hash_of_path(const char* path)
{
	if (path == NULL) return 0;
	char clean[512];
	uint32_t n = 0;
	for (const char* p = path; *p && n + 1 < sizeof(clean); p++)
	{
		char c = *p == '\\' ? '/' : *p;
		if (c >= 'A' && c <= 'Z') c += 32;
		if (c == '/' && n != 0 && clean[n - 1] == '/') continue;
		if (c == '/' && n > 1 && clean[n - 1] == '.' && clean[n - 2] == '/') { n--; continue; }
		clean[n++] = c;
	}
	clean[n] = 0;
	// La carpeta de datos que ve C# la decide el jugador; dentro, los bundles van siempre bajo streamingassets.
	const char* from = clean;
	const char* mark = strstr(clean, "streamingassets/");
	const char* data = muse_path_data();
	if (mark != NULL) from = mark;
	else if (data != NULL && *data)
	{
		const uint32_t k = (uint32_t)strlen(data);
		if (strncasecmp(clean, data, k) == 0) from = clean + k;
	}
	while (*from == '/') from++;
	if (strncmp(from, "library/", 8) == 0)
	{
		char other[512];
		const int k = snprintf(other, sizeof(other), "resources/%s", from + 8);
		return muse_hash64(other, (uint32_t)k, true);
	}
	return muse_hash64(from, (uint32_t)strlen(from), true);
}

const MuseModule muse_module_file = { "file", datos_init, NULL, NULL, NULL, NULL };
