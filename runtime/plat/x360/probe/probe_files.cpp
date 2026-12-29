// Velocidad de lectura de los packs que haya junto al programa.
//
// Solo lee. El dispositivo que se mide es aquel desde el que se lanzó el
// programa (USB o disco duro); el registro dice cuál fue.
#include "probe.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "xsdk/kernel.h"

enum {
    SMALL_BLOCK = 64 * 1024,
    LARGE_BLOCK = 1024 * 1024,
    SECTOR = 2048,
    JUMPS = 32,
    FILES_MAX = 4,
    NAME_MAX_BYTES = 64
};

static u8 g_buffer[LARGE_BLOCK] __attribute__((aligned(4096)));

static int has_pack_extension(const char* name)
{
    const size_t length = strlen(name);
    if (length < 5) {
        return 0;
    }
    const char* ext = name + length - 4;
    return ext[0] == '.' && (ext[1] == 'm' || ext[1] == 'M') && (ext[2] == 'p' || ext[2] == 'P')
        && (ext[3] == 'k' || ext[3] == 'K');
}

// Lee el archivo entero en trozos de `block` bytes. Devuelve los microsegundos, o 0 si falla.
static u64 read_whole(const char* name, u32 block, u64* bytes_out, u64* first_block_us)
{
    const u64 open_start = probe_time_us();
    const int fd = open(name, O_RDONLY);
    u64 total = 0;
    *bytes_out = 0;
    *first_block_us = 0;
    if (fd < 0) {
        probe_log("lectura: no se pudo abrir %s", name);
        return 0;
    }
    for (;;) {
        const ssize_t got = read(fd, g_buffer, block);
        if (got < 0) {
            probe_log("lectura: read fallo en %s tras %u bytes", name, (unsigned)total);
            close(fd);
            return 0;
        }
        if (got == 0) {
            break;
        }
        if (total == 0) {
            *first_block_us = probe_time_us() - open_start;
        }
        total += (u64)got;
    }
    close(fd);
    *bytes_out = total;
    return probe_time_us() - open_start;
}

static void sequential(const char* name, u32 block, u32 pass)
{
    u64 bytes = 0;
    u64 first_us = 0;
    const u64 us = read_whole(name, block, &bytes, &first_us);
    if (us == 0 || bytes == 0) {
        return;
    }
    probe_log("lectura: archivo=%s pasada=%u bloque=%u bytes=%u us=%u kib_por_s=%u abrir_y_primer_bloque_us=%u", name,
        (unsigned)pass, (unsigned)block, (unsigned)bytes, (unsigned)us, (unsigned)(bytes * 1000000 / 1024 / us),
        (unsigned)first_us);
}

// Lecturas sueltas de 64 KiB en posiciones salteadas, como al saltar dentro del audio.
static void jumps(const char* name, u64 size)
{
    static u32 times[JUMPS];
    ProbeSummary summary;
    u32 count = 0;
    u32 seed = 12345;
    const int fd = open(name, O_RDONLY);
    if (fd < 0 || size < (u64)SMALL_BLOCK * 2) {
        if (fd >= 0) {
            close(fd);
        }
        return;
    }
    const u32 sectors = (u32)((size - SMALL_BLOCK) / SECTOR);
    for (u32 i = 0; i < JUMPS; i++) {
        seed = seed * 1664525u + 1013904223u;
        const off_t offset = (off_t)((seed >> 8) % sectors) * SECTOR;
        const u64 start = probe_time_us();
        if (lseek(fd, offset, SEEK_SET) != offset || read(fd, g_buffer, SMALL_BLOCK) != SMALL_BLOCK) {
            probe_log("lectura: salto fallido en %s, posicion %u", name, (unsigned)offset);
            break;
        }
        times[count++] = (u32)(probe_time_us() - start);
    }
    close(fd);
    probe_summarize(times, count, &summary);
    probe_log("lectura: archivo=%s saltos de %u bytes", name, (unsigned)SMALL_BLOCK);
    probe_log_summary("lectura: salto", &summary, "us");
}

void probe_files_run(void)
{
    char names[FILES_MAX][NAME_MAX_BYTES];
    u32 count = 0;
    probe_log("fase: lectura");
    probe_log("lectura: programa=%s", ExLoadedImageName != 0 ? ExLoadedImageName : "?");
    DIR* dir = opendir(".");
    if (dir == 0) {
        probe_log("lectura: opendir fallo");
        probe_check("lectura: se puede listar la carpeta del programa", 0);
        return;
    }
    for (;;) {
        const struct dirent* entry = readdir(dir);
        if (entry == 0) {
            break;
        }
        if (has_pack_extension(entry->d_name) && strlen(entry->d_name) < NAME_MAX_BYTES && count < FILES_MAX) {
            strcpy(names[count++], entry->d_name);
        }
    }
    closedir(dir);
    probe_log("lectura: packs=%u", (unsigned)count);
    probe_check("lectura: hay al menos un pack junto al programa", count != 0);
    for (u32 i = 0; i < count; i++) {
        struct stat info;
        if (stat(names[i], &info) != 0) {
            probe_log("lectura: stat fallo en %s", names[i]);
            continue;
        }
        // La primera pasada es la única con el archivo sin leer antes.
        sequential(names[i], SMALL_BLOCK, 1);
        sequential(names[i], SMALL_BLOCK, 2);
        sequential(names[i], LARGE_BLOCK, 3);
        jumps(names[i], (u64)info.st_size);
    }
}
