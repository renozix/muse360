// El núcleo del runtime, sin cambios, en la consola: orden de bytes, cargador del
// pack, juicio y autoplay. El procesador de la consola es big-endian y eso solo
// se prueba de verdad allí.
#include "probe.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../../../core/muse_autoplay.h"
#include "../../../core/muse_bytes.h"
#include "../../../core/muse_crc32.h"
#include "../../../core/muse_judge.h"
#include "../../../core/muse_pack.h"
#include "../../common/plat_dxt.h"
#include "../../plat.h"

enum {
    STEP_US = 16667,
    EVENTS_MAX = 16
};

// Lectura directa, sin el búfer de 1 KiB de stdio: cada petición del cargador es
// una sola lectura del sistema, y se cuenta el tiempo que pasa en ellas.
struct PackFile {
    int fd;
    u64 read_us;
    u32 reads;
};

static int read_at(void* user, u64 offset, void* dst, u32 size)
{
    PackFile* file = (PackFile*)user;
    u32 done = 0;
    const u64 start = probe_time_us();
    while (done < size) {
        const ssize_t got = pread(file->fd, (u8*)dst + done, size - done, (off_t)(offset + done));
        if (got <= 0) {
            break;
        }
        done += (u32)got;
    }
    file->read_us += probe_time_us() - start;
    file->reads++;
    return done == size;
}

static void* pack_alloc(u32 size)
{
    return malloc(size != 0 ? size : 1u);
}

static void pack_free(void* block)
{
    free(block);
}

static void check_basics(void)
{
    static const u8 bytes[8] = { 0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0xF0 };
    static const u8 digits[9] = { '1', '2', '3', '4', '5', '6', '7', '8', '9' };
    const u32 one = 1;
    u8 first;
    memcpy(&first, &one, 1);
    probe_log("nucleo: orden_de_bytes=%s puntero_bytes=%u", first == 0 ? "big-endian" : "little-endian",
        (unsigned)sizeof(void*));
    probe_check("nucleo: los enteros del pack se leen igual en cualquier maquina",
        muse_be16(bytes) == 0x1234 && muse_be32(bytes) == 0x12345678u && muse_be64(bytes) == 0x123456789ABCDEF0ull
            && muse_be32(bytes + 1) == 0x3456789Au && muse_be16s(bytes + 4) == (s16)0x9ABC);
    probe_check("nucleo: el CRC32 da el valor de referencia", muse_crc32(0, digits, 9) == 0xCBF43926u);
}

// Recorre el chart con el autoplay pulsando botones, como hacen las pruebas de PC.
static void check_autoplay(const MusePack* pack)
{
    MuseJudge judge;
    MuseAutoplay bot;
    MuseNoteState* states = (MuseNoteState*)calloc((size_t)pack->note_count + 1, sizeof(MuseNoteState));
    s64 end = 0;
    u32 frames = 0;
    if (states == 0) {
        probe_check("nucleo: hay memoria para el estado de las notas", 0);
        return;
    }
    muse_judge_init(&judge, pack->notes, states, pack->note_count);
    muse_autoplay_init(&bot, pack->notes, pack->note_count);
    for (u32 i = 0; i < pack->note_count; i++) {
        const s64 last = (s64)pack->notes[i].time_us + pack->notes[i].duration_us + 1000000;
        if (last > end) {
            end = last;
        }
    }
    s64 time = pack->note_count != 0 ? (s64)pack->notes[0].time_us - 500000 : 0;
    const u64 start = probe_time_us();
    for (;;) {
        MuseButtonEvent events[EVENTS_MAX];
        u32 count;
        do {
            count = muse_autoplay_step(&bot, (s32)time, events, EVENTS_MAX);
            for (u32 k = 0; k < count; k++) {
                muse_judge_advance(&judge, events[k].time_us);
                if (events[k].down) {
                    muse_judge_press(&judge, events[k].time_us, events[k].lane);
                } else {
                    muse_judge_release(&judge, events[k].time_us, events[k].lane);
                }
            }
        } while (count != 0);
        muse_judge_advance(&judge, (s32)time);
        frames++;
        if (time > end) {
            break;
        }
        time += STEP_US;
    }
    const u64 elapsed = probe_time_us() - start;
    probe_log("nucleo: notas=%u perfectas=%u bien=%u fallos=%u puntos=%u combo_maximo=%u desvio_maximo_us=%d",
        (unsigned)judge.count, (unsigned)judge.perfect, (unsigned)judge.great, (unsigned)judge.miss,
        (unsigned)judge.score, (unsigned)judge.max_combo, (int)judge.max_abs_delta_us);
    probe_log("nucleo: juicio fotogramas=%u en_us=%u por_fotograma_ns=%u", (unsigned)frames, (unsigned)elapsed,
        frames != 0 ? (unsigned)(elapsed * 1000 / frames) : 0u);
    probe_check("nucleo: el autoplay saca todas las notas perfectas",
        judge.count != 0 && judge.perfect == judge.count && judge.great == 0 && judge.miss == 0
            && muse_autoplay_done(&bot) && muse_judge_finished(&judge));
    free(states);
}

static void check_audio(const MusePack* pack)
{
    u32 peak = 0;
    u64 sum = 0;
    const u32 samples = pack->pcm_frames * 2;
    for (u32 i = 0; i < samples; i++) {
        const s32 value = muse_be16s(pack->pcm + (size_t)i * 2);
        const u32 magnitude = (u32)(value < 0 ? -value : value);
        if (magnitude > peak) {
            peak = magnitude;
        }
        sum += magnitude;
    }
    probe_log("nucleo: audio frames=%u pico=%u media=%u", (unsigned)pack->pcm_frames, (unsigned)peak,
        samples != 0 ? (unsigned)(sum / samples) : 0u);
    probe_check("nucleo: el audio del pack trae senal", pack->pcm_frames != 0 && peak > 256);
}

static void check_cover(const MusePack* pack)
{
    PlatTextureDesc desc;
    u8* swapped = 0;
    const u8* console_order = pack->cover.data;
    if (pack->cover.format == 0) {
        probe_log("nucleo: portada omitido=el_pack_no_trae");
        return;
    }
    desc.width = pack->cover.width;
    desc.height = pack->cover.height;
    desc.format = pack->cover.format == MUSE_COVER_DXT5 ? PLAT_TEXTURE_DXT5 : PLAT_TEXTURE_DXT1;
    desc.flags = (pack->cover.flags & 1) ? PLAT_TEXTURE_SWAP16 : 0;
    desc.data = pack->cover.data;
    desc.size = pack->cover.size;
    probe_log("nucleo: portada=%ux%u formato=%s palabras_invertidas=%u bytes=%u", (unsigned)desc.width,
        (unsigned)desc.height, desc.format == PLAT_TEXTURE_DXT5 ? "DXT5" : "DXT1", (unsigned)(pack->cover.flags & 1),
        (unsigned)desc.size);
    if ((pack->cover.flags & 1) == 0) {
        // La GPU de la consola quiere cada par de bytes invertido respecto a un DDS.
        swapped = (u8*)malloc(desc.size != 0 ? desc.size : 1u);
        if (swapped == 0) {
            probe_check("nucleo: hay memoria para la portada", 0);
            return;
        }
        for (u32 i = 0; i + 1 < desc.size; i += 2) {
            swapped[i] = pack->cover.data[i + 1];
            swapped[i + 1] = pack->cover.data[i];
        }
        console_order = swapped;
    }
    const int created = probe_gfx_cover_create(desc.width, desc.height, desc.format == PLAT_TEXTURE_DXT5,
        console_order, desc.size);
    free(swapped);
    probe_check("gfx: la portada del pack se sube a la GPU", created);
    if (!created) {
        return;
    }
    u8* rgba = plat_dxt_decode(&desc);
    if (rgba == 0) {
        probe_check("gfx: la portada del pack se decodifica por software", 0);
        return;
    }
    const int wrong = probe_gfx_cover_compare(desc.width, desc.height, rgba);
    plat_mem_free(rgba);
    probe_log("gfx: portada pixeles_distintos=%d de 256", wrong);
    probe_check("gfx: la portada se dibuja como la decodifica el PC", wrong == 0);
}

void probe_core_run(void)
{
    MusePack pack;
    MusePackSource source;
    PackFile file;
    struct stat info;
    probe_log("fase: nucleo");
    check_basics();
    file.read_us = 0;
    file.reads = 0;
    file.fd = open(PROBE_DEMO_PACK, O_RDONLY);
    if (file.fd < 0) {
        probe_log("nucleo: no se pudo abrir %s", PROBE_DEMO_PACK);
        probe_check("nucleo: el pack de demostracion esta junto al programa", 0);
        return;
    }
    if (fstat(file.fd, &info) != 0 || info.st_size <= 0) {
        close(file.fd);
        probe_check("nucleo: el pack de demostracion tiene tamano", 0);
        return;
    }
    const u64 size = (u64)info.st_size;
    source.read = read_at;
    source.user = &file;
    source.size = size;
    source.alloc = pack_alloc;
    source.free = pack_free;
    const u64 start = probe_time_us();
    const int code = muse_pack_load(&pack, &source, MUSE_PACK_LOAD_AUDIO);
    const u64 elapsed = probe_time_us() - start;
    close(file.fd);
    // La fase de lectura ya leyó este archivo: el tiempo de lectura no es el del
    // dispositivo en frío. carga_us menos lectura_us es CRC y análisis en la CPU.
    probe_log("nucleo: pack bytes=%u carga_us=%u lectura_us=%u lecturas=%u archivo_ya_leido=1 resultado=%d (%s)",
        (unsigned)size, (unsigned)elapsed, (unsigned)file.read_us, (unsigned)file.reads, code,
        muse_pack_error_text(code));
    probe_check("nucleo: el pack de demostracion carga y pasa sus CRC", code == MUSE_PACK_OK);
    if (code != MUSE_PACK_OK) {
        return;
    }
    probe_log("nucleo: version=%u.%u notas=%u desconocidas=%u eventos=%u bpm_milli=%u duracion_us=%u",
        (unsigned)pack.version_major, (unsigned)pack.version_minor, (unsigned)pack.note_count,
        (unsigned)pack.unknown_notes, (unsigned)pack.event_count, (unsigned)pack.meta.bpm_milli,
        (unsigned)pack.meta.duration_us);
    check_autoplay(&pack);
    check_audio(&pack);
    check_cover(&pack);
    muse_pack_free(&pack, &source);
}
