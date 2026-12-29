// Cargador del pack MPK1 (ver docs/PACK_FORMAT.md).
#ifndef MUSE_PACK_H
#define MUSE_PACK_H

#include "muse_types.h"

enum {
    MUSE_NOTE_TAP = 1,
    MUSE_NOTE_HOLD = 2,
    MUSE_NOTE_MASH = 3,
    MUSE_NOTE_AVOID = 4,
    MUSE_NOTE_PICKUP = 5
};

enum {
    MUSE_FLAG_DOUBLE = 1,
    MUSE_FLAG_BOSS = 2,
    MUSE_FLAG_HIDDEN = 4,
    MUSE_FLAG_HEART = 8
};

enum {
    MUSE_LANE_BASE = 0,
    MUSE_LANE_HIGH = 1,
    MUSE_LANE_ANY = 2
};

enum {
    MUSE_EVENT_OTHER = 0,
    MUSE_EVENT_BOSS = 1,
    MUSE_EVENT_SCENE = 2,
    MUSE_EVENT_EFFECT = 3,
    MUSE_EVENT_BPM = 4
};

enum {
    MUSE_COVER_DXT1 = 1,
    MUSE_COVER_DXT5 = 3
};

enum {
    MUSE_PACK_ALIGN = 2048,
    MUSE_PACK_TEXT_MAX = 128,
    MUSE_PACK_SAMPLE_RATE = 48000
};

// Límites del formato (docs/PACK_FORMAT.md, "Límites"). Un pack que los pasa se rechaza.
enum {
    MUSE_PACK_FILE_MAX = 0x7FFFFFFF,          // el archivo entero: 2 GiB menos un byte
    MUSE_PACK_MAX_SECTIONS = 64,              // entradas de la tabla de secciones
    MUSE_PACK_SMALL_SECTION_MAX = 16777216,   // META, NOTE, EVNT y COVR: 16 MiB cada una
    MUSE_PACK_NOTE_END_MAX_US = 2139000000,   // una nota acaba (time_us + duration_us) como muy tarde aquí
    MUSE_PACK_LEAD_MAX_US = 600000000         // desfase del audio y antelación de la primera nota: 600 s
};

// Resultado de muse_pack_load. MUSE_PACK_OK es 0.
enum {
    MUSE_PACK_OK = 0,
    MUSE_PACK_ERR_READ,        // el archivo no se pudo leer
    MUSE_PACK_ERR_MEMORY,      // no hay memoria para el pack
    MUSE_PACK_ERR_HEADER,      // magia, versión o tamaño declarado
    MUSE_PACK_ERR_TABLE,       // tabla de secciones fuera de sitio o con CRC incorrecto
    MUSE_PACK_ERR_SECTION,     // sección sin alinear, fuera del archivo, repetida o ausente
    MUSE_PACK_ERR_CRC,         // CRC de una sección
    MUSE_PACK_ERR_META,        // forma, formato de audio, duración o desfase
    MUSE_PACK_ERR_NOTES,       // forma, orden o tiempos fuera de los límites
    MUSE_PACK_ERR_EVENTS,
    MUSE_PACK_ERR_COVER,
    MUSE_PACK_ERR_AUDIO,
    MUSE_PACK_ERR_LIMIT        // archivo de 2 GiB o más, más entradas en la tabla o una sección
                             // mayor de lo que admite el formato
};

struct MuseNote {
    s32 time_us;
    u32 duration_us;
    u32 perfect_early_us;
    u32 perfect_late_us;
    u32 great_early_us;
    u32 great_late_us;
    u16 src_type;
    u16 value;
    u8 lane;
    u8 type;
    u8 flags;
    u8 speed;
};

struct MuseEvent {
    s32 time_us;
    u32 duration_us;
    u16 kind;
    s16 arg;
    u16 src_type;
    u16 reserved;
};

struct MuseMeta {
    u32 bpm_milli;
    s32 audio_offset_us;
    u32 duration_us;
    u32 sample_rate;
    u32 frames;
    u16 channels;
    u16 bits;
    u16 difficulty_slot;
    u16 lanes;
    char title[MUSE_PACK_TEXT_MAX];
    char artist[MUSE_PACK_TEXT_MAX];
    char charter[MUSE_PACK_TEXT_MAX];
    char level[MUSE_PACK_TEXT_MAX];
    char source_id[MUSE_PACK_TEXT_MAX];
    char scene[MUSE_PACK_TEXT_MAX];
    char source_md5[MUSE_PACK_TEXT_MAX];
};

struct MuseCover {
    u16 width;
    u16 height;
    u16 format;     // MUSE_COVER_*; 0 si no hay portada
    u16 mips;
    u32 flags;      // bit 0: palabras de 16 bits invertidas
    u32 size;
    const u8* data; // bloques DXT tal como vienen en el pack
};

struct MusePack {
    u16 version_major;
    u16 version_minor;
    MuseMeta meta;
    MuseNote* notes;
    u32 note_count;
    u32 unknown_notes;   // registros con un tipo o carril que esta versión no conoce; se omiten
    MuseEvent* events;
    u32 event_count;
    MuseCover cover;
    const u8* pcm;       // 16 bits con signo, big-endian, estéreo intercalado
    u32 pcm_frames;
    void* cover_block;
    void* pcm_block;
};

// Origen de los bytes del pack. `read` devuelve 1 solo si leyó todo lo pedido.
// `size` es el tamaño real del archivo, sin recortar: si pasa de MUSE_PACK_FILE_MAX, el
// cargador lo rechaza sin leer nada.
typedef int (*MusePackRead)(void* user, u64 offset, void* dst, u32 size);
typedef void* (*MusePackAlloc)(u32 size);
typedef void (*MusePackFree)(void* block);

struct MusePackSource {
    MusePackRead read;
    void* user;
    u64 size;
    MusePackAlloc alloc;
    MusePackFree free;
};

enum {
    MUSE_PACK_LOAD_AUDIO = 1   // cargar también la sección PCM0
};

// Carga y valida un pack. Si falla, no deja nada reservado.
// Aplica las reglas de docs/PACK_FORMAT.md ("Qué comprueba el lector"), las mismas que el
// lector del conversor. No lee las secciones que no conoce ni, sin MUSE_PACK_LOAD_AUDIO,
// PCM0: el CRC de lo que no lee queda sin comprobar.
int muse_pack_load(MusePack* pack, const MusePackSource* source, u32 options);
void muse_pack_free(MusePack* pack, const MusePackSource* source);
// Texto corto en español para un código de error.
const char* muse_pack_error_text(int code);

#endif
