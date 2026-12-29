// Escritor de packs MPK1 solo para pruebas, hecho a partir de docs/PACK_FORMAT.md
// y sin compartir código con el cargador. Todo el contenido es sintético.
#ifndef PACKGEN_H
#define PACKGEN_H

#include <string>
#include <vector>

#include "../../runtime/core/muse_pack.h"

struct GenNote {
    s32 time_us;
    u32 duration_us;
    u8 lane;
    u8 type;
    u8 flags;
    u8 speed;
    u16 perfect_early;   // unidades de 100 µs
    u16 perfect_late;
    u16 great_early;
    u16 great_late;
    u16 src_type;
    u16 value;
};

struct GenEvent {
    s32 time_us;
    u32 duration_us;
    u16 kind;
    s16 arg;
    u16 src_type;
};

struct GenPack {
    u32 bpm_milli;
    s32 audio_offset_us;
    u32 frames;
    u16 slot;
    std::string strings[7];   // título, artista, autor del chart, nivel, id, escena, md5
    std::vector<GenNote> notes;
    std::vector<GenEvent> events;
    u16 cover_width;
    u16 cover_height;
    u16 cover_format;
    u32 cover_flags;
    std::vector<u8> cover_data;
    std::vector<u8> pcm;      // frames * 4 bytes
    GenPack();
};

GenNote gen_note(s32 time_us, int type, int lane, u32 duration_us = 0, int flags = 0);
// Nota del núcleo equivalente, para las pruebas que no pasan por el archivo.
MuseNote gen_core_note(const GenNote& note);
// PCM de prueba: un diente de sierra distinto por canal.
void gen_fill_pcm(GenPack& pack, u32 frames);
// Portada DXT5 de prueba de `side` x `side`, con las palabras de 16 bits invertidas si se pide.
void gen_fill_cover(GenPack& pack, u16 side, bool swapped);
// Chart de prueba con todos los tipos de nota, carriles y banderas (unos 11 s).
std::vector<GenNote> gen_all_types_chart();
std::vector<u8> gen_build(const GenPack& pack);
// Vuelve a calcular los CRC de secciones y tabla tras tocar bytes a mano.
void gen_fix_crcs(std::vector<u8>& bytes);
// Añade una sección al final de un pack construido. La tabla pasa al final del archivo,
// que es un sitio válido para ella, y los CRC quedan recalculados.
void gen_add_section(std::vector<u8>& bytes, const char* tag, const std::vector<u8>& data);
// Posición y tamaño de una sección dentro de un pack construido.
bool gen_find(const std::vector<u8>& bytes, const char* tag, size_t* offset, size_t* size);

// Origen de pack que lee de memoria y cuenta las reservas vivas.
struct MemorySource {
    const std::vector<u8>* bytes;
    MusePackSource source;
    explicit MemorySource(const std::vector<u8>& data);
};
int gen_live_allocations();

#endif
