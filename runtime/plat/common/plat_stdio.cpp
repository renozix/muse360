// Archivos, memoria y registro con la biblioteca estándar de C.
// Lo comparten los backends que corren sobre un sistema de escritorio.
//
// Tamaño de los archivos: un pack no pasa de 2 147 483 647 bytes (docs/PACK_FORMAT.md,
// "Límites"), y quien lo rechaza si es mayor es el cargador, con MUSE_PACK_ERR_LIMIT. Para
// que pueda hacerlo, aquí el tamaño y las posiciones se manejan en 64 bits y un archivo
// de 2 GiB o más se abre y se mide bien. Con `fseek` y `ftell` no se podría: trabajan
// con `long`, que en Windows mide 32 bits, y el archivo parecería imposible de abrir.
#if !defined(_MSC_VER) && !defined(_FILE_OFFSET_BITS)
#define _FILE_OFFSET_BITS 64   // antes de cualquier cabecera: posiciones de 64 bits en POSIX
#endif

#include "../plat.h"

#include <stdio.h>
#include <stdlib.h>

// Las dos funciones de posición de 64 bits que hay en `stdio.h`, con el nombre de cada
// biblioteca. `position` devuelve un valor negativo si falla.
#if defined(_MSC_VER)
static int seek_to(FILE* handle, s64 offset, int origin)
{
    return _fseeki64(handle, offset, origin);
}

static s64 position(FILE* handle)
{
    return _ftelli64(handle);
}
#else
// Si `off_t` midiera menos, las dos funciones recortarían la posición: que no compile.
typedef char plat_off_t_has_64_bits[sizeof(off_t) >= 8 ? 1 : -1];

static int seek_to(FILE* handle, s64 offset, int origin)
{
    return fseeko(handle, (off_t)offset, origin);
}

static s64 position(FILE* handle)
{
    return (s64)ftello(handle);
}
#endif

struct PlatFile {
    FILE* handle;
    u64 size;
};

void plat_log(const char* text)
{
    fputs(text, stdout);
    fputc('\n', stdout);
    fflush(stdout);
}

void* plat_mem_alloc(u32 size)
{
    return malloc(size != 0 ? size : 1u);
}

void plat_mem_free(void* block)
{
    free(block);
}

PlatFile* plat_fs_open(const char* path)
{
    PlatFile* file;
    s64 size;
    FILE* handle = fopen(path, "rb");
    if (handle == 0) {
        return 0;
    }
    // El tamaño real, pase o no del límite de un pack: no se recorta.
    if (seek_to(handle, 0, SEEK_END) != 0 || (size = position(handle)) < 0) {
        fclose(handle);
        return 0;
    }
    file = (PlatFile*)malloc(sizeof(PlatFile));
    if (file == 0) {
        fclose(handle);
        return 0;
    }
    file->handle = handle;
    file->size = (u64)size;
    return file;
}

u64 plat_fs_size(PlatFile* file)
{
    return file->size;
}

int plat_fs_read(PlatFile* file, u64 offset, void* dst, u32 size)
{
    if (offset > file->size || size > file->size - offset) {
        return 0;
    }
    // `offset` no pasa del tamaño, que salió de una posición de 64 bits con signo.
    if (seek_to(file->handle, (s64)offset, SEEK_SET) != 0) {
        return 0;
    }
    return fread(dst, 1, size, file->handle) == size;
}

void plat_fs_close(PlatFile* file)
{
    if (file != 0) {
        fclose(file->handle);
        free(file);
    }
}

int plat_fs_write_all(const char* path, const void* data, u32 size)
{
    FILE* handle = fopen(path, "wb");
    int ok;
    if (handle == 0) {
        return 0;
    }
    ok = fwrite(data, 1, size, handle) == size;
    return fclose(handle) == 0 && ok;
}
