#include "muse_pack.h"

#include "muse_bytes.h"
#include "muse_crc32.h"
#include "muse_text.h"

enum {
    HEADER_SIZE = 32,
    ENTRY_SIZE = 32,
    META_FIXED_SIZE = 40,
    LIST_HEAD_SIZE = 8,
    NOTE_RECORD_SIZE = 24,
    EVENT_RECORD_SIZE = 16,
    COVER_HEAD_SIZE = 16,
    COVER_MAX_SIDE = 512,
    READ_BLOCK = 262144,          // lecturas grandes: 128 sectores de 2048
    META_STRING_COUNT = 7,
    WINDOW_UNIT_US = 100
};

enum {
    SECTION_META = 0,
    SECTION_NOTE = 1,
    SECTION_EVNT = 2,
    SECTION_COVR = 3,
    SECTION_PCM0 = 4,
    SECTION_COUNT = 5
};

struct SectionEntry {
    u64 offset;
    u64 size;
    u32 crc;
    int present;
};

static const char SECTION_TAGS[SECTION_COUNT][5] = { "META", "NOTE", "EVNT", "COVR", "PCM0" };

static void zero_bytes(void* dst, u32 size)
{
    u8* bytes = (u8*)dst;
    u32 i;
    for (i = 0; i < size; ++i) {
        bytes[i] = 0;
    }
}

// Lee una sección entera a un bloque nuevo y comprueba su CRC.
static int load_section(const MusePackSource* source, const SectionEntry* entry, void** block)
{
    u8* data;
    u32 size = (u32)entry->size;
    u32 done = 0;
    u32 crc = 0;
    *block = 0;
    data = (u8*)source->alloc(size != 0 ? size : 1u);
    if (data == 0) {
        return MUSE_PACK_ERR_MEMORY;
    }
    while (done < size) {
        u32 step = size - done;
        if (step > READ_BLOCK) {
            step = READ_BLOCK;
        }
        if (!source->read(source->user, entry->offset + done, data + done, step)) {
            source->free(data);
            return MUSE_PACK_ERR_READ;
        }
        crc = muse_crc32(crc, data + done, step);
        done += step;
    }
    if (crc != entry->crc) {
        source->free(data);
        return MUSE_PACK_ERR_CRC;
    }
    *block = data;
    return MUSE_PACK_OK;
}

// Copia una cadena del pack a un campo de tamaño fijo, cortando entre caracteres.
static void copy_string(char* dst, const u8* text, u32 length)
{
    u32 pos = 0;
    while (pos < length) {
        u32 codepoint = 0;
        u32 step = muse_utf8_decode(text + pos, length - pos, &codepoint);
        if (step == 0 || codepoint == 0 || pos + step > MUSE_PACK_TEXT_MAX - 1) {
            break;
        }
        pos += step;
    }
    {
        u32 i;
        for (i = 0; i < pos; ++i) {
            dst[i] = (char)text[i];
        }
        dst[pos] = 0;
    }
}

static int parse_meta(MusePack* pack, const u8* raw, u32 size, u32* note_count, u32* event_count)
{
    MuseMeta* meta = &pack->meta;
    char* fields[META_STRING_COUNT];
    u32 string_count;
    u32 pos = META_FIXED_SIZE;
    u32 i;
    if (size < META_FIXED_SIZE) {
        return MUSE_PACK_ERR_META;
    }
    meta->bpm_milli = muse_be32(raw + 0);
    meta->audio_offset_us = muse_be32s(raw + 4);
    meta->duration_us = muse_be32(raw + 8);
    meta->sample_rate = muse_be32(raw + 12);
    meta->frames = muse_be32(raw + 16);
    meta->channels = muse_be16(raw + 20);
    meta->bits = muse_be16(raw + 22);
    meta->difficulty_slot = muse_be16(raw + 24);
    meta->lanes = muse_be16(raw + 26);
    *note_count = muse_be32(raw + 28);
    *event_count = muse_be32(raw + 32);
    string_count = muse_be16(raw + 36);
    fields[0] = meta->title;
    fields[1] = meta->artist;
    fields[2] = meta->charter;
    fields[3] = meta->level;
    fields[4] = meta->source_id;
    fields[5] = meta->scene;
    fields[6] = meta->source_md5;
    for (i = 0; i < string_count; ++i) {
        u32 length;
        if (pos + 2 > size) {
            return MUSE_PACK_ERR_META;
        }
        length = muse_be16(raw + pos);
        if (pos + 2 + length > size || !muse_utf8_valid(raw + pos + 2, length)) {
            return MUSE_PACK_ERR_META;
        }
        if (i < META_STRING_COUNT) {
            copy_string(fields[i], raw + pos + 2, length);
        }
        pos += (2 + length + 3) & ~3u;   // la longitud y el texto, rellenados a múltiplo de 4
    }
    // El runtime solo reproduce el formato de audio que escribe el conversor.
    if (meta->sample_rate != MUSE_PACK_SAMPLE_RATE || meta->channels != 2 || meta->bits != 16
        || meta->lanes != 2) {
        return MUSE_PACK_ERR_META;
    }
    // La duración sale de los frames. El juego la usa como final de la canción, así que
    // un valor que no cuadra no se acepta.
    if ((u64)meta->duration_us != (u64)meta->frames * 1000000u / MUSE_PACK_SAMPLE_RATE) {
        return MUSE_PACK_ERR_META;
    }
    // El silencio inicial compensa como mucho MUSE_PACK_LEAD_MAX_US de desfase.
    if (meta->audio_offset_us < -MUSE_PACK_LEAD_MAX_US || meta->audio_offset_us > MUSE_PACK_LEAD_MAX_US) {
        return MUSE_PACK_ERR_META;
    }
    return MUSE_PACK_OK;
}

// Comprueba la cabecera de NOTE o EVNT. Devuelve 1 si la sección mide lo que declara.
static int list_head(const u8* raw, u32 size, u32 expected_count, u32 minimum_record,
                     u32* record_size)
{
    u32 count;
    if (size < LIST_HEAD_SIZE) {
        return 0;
    }
    count = muse_be32(raw);
    *record_size = muse_be32(raw + 4);
    if (count != expected_count || *record_size < minimum_record) {
        return 0;
    }
    return (u64)LIST_HEAD_SIZE + (u64)count * (u64)*record_size == (u64)size;
}

static int parse_notes(MusePack* pack, const MusePackSource* source, const u8* raw, u32 size,
                       u32 expected_count)
{
    u32 record_size = 0;
    u32 kept = 0;
    u32 i;
    s32 last_time = 0;
    if (!list_head(raw, size, expected_count, NOTE_RECORD_SIZE, &record_size)) {
        return MUSE_PACK_ERR_NOTES;
    }
    pack->notes = (MuseNote*)source->alloc((expected_count != 0 ? expected_count : 1u) * (u32)sizeof(MuseNote));
    if (pack->notes == 0) {
        return MUSE_PACK_ERR_MEMORY;
    }
    for (i = 0; i < expected_count; ++i) {
        const u8* rec = raw + LIST_HEAD_SIZE + (size_t)i * record_size;
        MuseNote* note = &pack->notes[kept];
        note->time_us = muse_be32s(rec + 0);
        note->duration_us = muse_be32(rec + 4);
        note->lane = rec[8];
        note->type = rec[9];
        note->flags = rec[10];
        note->speed = rec[11];
        note->perfect_early_us = (u32)muse_be16(rec + 12) * WINDOW_UNIT_US;
        note->perfect_late_us = (u32)muse_be16(rec + 14) * WINDOW_UNIT_US;
        note->great_early_us = (u32)muse_be16(rec + 16) * WINDOW_UNIT_US;
        note->great_late_us = (u32)muse_be16(rec + 18) * WINDOW_UNIT_US;
        note->src_type = muse_be16(rec + 20);
        note->value = muse_be16(rec + 22);
        // El juicio recorre las notas en orden: un pack desordenado no se puede jugar.
        if (i != 0 && note->time_us < last_time) {
            return MUSE_PACK_ERR_NOTES;
        }
        last_time = note->time_us;
        // El juego mide el tiempo de canción en s32. Una nota que acaba demasiado cerca del
        // límite no llega a resolverse, y una anterior al silencio inicial más largo ya ha
        // pasado cuando empieza la canción. Vale para todos los registros, se jueguen o no.
        if ((s64)note->time_us + (s64)note->duration_us > (s64)MUSE_PACK_NOTE_END_MAX_US
            || (s64)note->time_us + (s64)pack->meta.audio_offset_us < -(s64)MUSE_PACK_LEAD_MAX_US) {
            return MUSE_PACK_ERR_NOTES;
        }
        if (note->type < MUSE_NOTE_TAP || note->type > MUSE_NOTE_PICKUP || note->lane > MUSE_LANE_ANY) {
            // Tipo o carril de una versión menor posterior: se omite y se cuenta.
            pack->unknown_notes += 1;
            continue;
        }
        kept += 1;
    }
    pack->note_count = kept;
    return MUSE_PACK_OK;
}

static int parse_events(MusePack* pack, const MusePackSource* source, const u8* raw, u32 size,
                        u32 expected_count)
{
    u32 record_size = 0;
    u32 i;
    if (!list_head(raw, size, expected_count, EVENT_RECORD_SIZE, &record_size)) {
        return MUSE_PACK_ERR_EVENTS;
    }
    pack->events = (MuseEvent*)source->alloc((expected_count != 0 ? expected_count : 1u) * (u32)sizeof(MuseEvent));
    if (pack->events == 0) {
        return MUSE_PACK_ERR_MEMORY;
    }
    for (i = 0; i < expected_count; ++i) {
        const u8* rec = raw + LIST_HEAD_SIZE + (size_t)i * record_size;
        MuseEvent* event = &pack->events[i];
        event->time_us = muse_be32s(rec + 0);
        event->duration_us = muse_be32(rec + 4);
        event->kind = muse_be16(rec + 8);
        event->arg = muse_be16s(rec + 10);
        event->src_type = muse_be16(rec + 12);
        event->reserved = 0;
        if (i != 0 && event->time_us < pack->events[i - 1].time_us) {
            return MUSE_PACK_ERR_EVENTS;
        }
    }
    pack->event_count = expected_count;
    return MUSE_PACK_OK;
}

static int parse_cover(MusePack* pack, const u8* raw, u32 size)
{
    MuseCover* cover = &pack->cover;
    u32 data_size;
    u32 block_bytes;
    if (size < COVER_HEAD_SIZE) {
        return MUSE_PACK_ERR_COVER;
    }
    data_size = muse_be32(raw + 8);
    if (data_size == 0) {
        return MUSE_PACK_OK;   // sin portada
    }
    cover->width = muse_be16(raw + 0);
    cover->height = muse_be16(raw + 2);
    cover->format = muse_be16(raw + 4);
    cover->mips = muse_be16(raw + 6);
    cover->size = data_size;
    cover->flags = muse_be32(raw + 12);
    if (cover->format == MUSE_COVER_DXT1) {
        block_bytes = 8;
    } else if (cover->format == MUSE_COVER_DXT5) {
        block_bytes = 16;
    } else {
        return MUSE_PACK_ERR_COVER;
    }
    if (cover->width < 4 || cover->height < 4 || cover->width > COVER_MAX_SIDE
        || cover->height > COVER_MAX_SIDE || (cover->width & 3) != 0 || (cover->height & 3) != 0
        || cover->mips != 1) {
        return MUSE_PACK_ERR_COVER;
    }
    if (data_size != (u32)(cover->width / 4) * (u32)(cover->height / 4) * block_bytes
        || (u64)COVER_HEAD_SIZE + data_size > size) {
        return MUSE_PACK_ERR_COVER;
    }
    cover->data = raw + COVER_HEAD_SIZE;
    return MUSE_PACK_OK;
}

static int read_table(const MusePackSource* source, SectionEntry* sections, MusePack* pack)
{
    u8 header[HEADER_SIZE];
    u8 table[ENTRY_SIZE * MUSE_PACK_MAX_SECTIONS];
    u32 count;
    u32 table_offset;
    u32 i;
    u32 j;
    int s;
    // Un pack no pasa de MUSE_PACK_FILE_MAX bytes. Se mira antes de leer: a partir de aquí
    // todo offset y todo tamaño del archivo caben en 31 bits.
    if (source->size > (u64)MUSE_PACK_FILE_MAX) {
        return MUSE_PACK_ERR_LIMIT;
    }
    if (source->size < HEADER_SIZE || !source->read(source->user, 0, header, HEADER_SIZE)) {
        return source->size < HEADER_SIZE ? MUSE_PACK_ERR_HEADER : MUSE_PACK_ERR_READ;
    }
    if (header[0] != 'M' || header[1] != 'P' || header[2] != 'K' || header[3] != '1') {
        return MUSE_PACK_ERR_HEADER;
    }
    pack->version_major = muse_be16(header + 4);
    pack->version_minor = muse_be16(header + 6);
    if (pack->version_major != 1 || muse_be64(header + 16) != source->size) {
        return MUSE_PACK_ERR_HEADER;
    }
    count = muse_be32(header + 8);
    table_offset = muse_be32(header + 12);
    if (count > MUSE_PACK_MAX_SECTIONS) {
        return MUSE_PACK_ERR_LIMIT;
    }
    if (table_offset < HEADER_SIZE || (table_offset & 7u) != 0
        || (u64)table_offset + (u64)count * ENTRY_SIZE > source->size) {
        return MUSE_PACK_ERR_TABLE;
    }
    if (count != 0 && !source->read(source->user, table_offset, table, count * ENTRY_SIZE)) {
        return MUSE_PACK_ERR_READ;
    }
    if (muse_crc32(0, table, count * ENTRY_SIZE) != muse_be32(header + 28)) {
        return MUSE_PACK_ERR_TABLE;
    }
    for (s = 0; s < SECTION_COUNT; ++s) {
        sections[s].present = 0;
    }
    for (i = 0; i < count; ++i) {
        const u8* entry = table + i * ENTRY_SIZE;
        u64 offset = muse_be64(entry + 8);
        u64 size = muse_be64(entry + 16);
        // Toda sección declarada debe estar alineada y dentro del archivo, se use o no.
        if ((offset % MUSE_PACK_ALIGN) != 0 || offset > source->size || size > source->size - offset) {
            return MUSE_PACK_ERR_SECTION;
        }
        // Una etiqueta no se repite, tampoco las que esta versión no conoce.
        for (j = 0; j < i; ++j) {
            const u8* other = table + j * ENTRY_SIZE;
            if (entry[0] == other[0] && entry[1] == other[1] && entry[2] == other[2]
                && entry[3] == other[3]) {
                return MUSE_PACK_ERR_SECTION;
            }
        }
        for (s = 0; s < SECTION_COUNT; ++s) {
            if (entry[0] == (u8)SECTION_TAGS[s][0] && entry[1] == (u8)SECTION_TAGS[s][1]
                && entry[2] == (u8)SECTION_TAGS[s][2] && entry[3] == (u8)SECTION_TAGS[s][3]) {
                sections[s].offset = offset;
                sections[s].size = size;
                sections[s].crc = muse_be32(entry + 24);
                sections[s].present = 1;
            }
        }
    }
    for (s = 0; s < SECTION_COUNT; ++s) {
        if (!sections[s].present) {
            return MUSE_PACK_ERR_SECTION;
        }
    }
    // Las secciones pequeñas tienen su tope. PCM0 y las desconocidas no tienen otro que
    // el del archivo, que ya cumplen porque caben en él; a PCM0 lo acota además META.
    for (s = 0; s < SECTION_COUNT; ++s) {
        if (s != SECTION_PCM0 && sections[s].size > (u64)MUSE_PACK_SMALL_SECTION_MAX) {
            return MUSE_PACK_ERR_LIMIT;
        }
    }
    return MUSE_PACK_OK;
}

static int load_all(MusePack* pack, const MusePackSource* source, u32 options)
{
    SectionEntry sections[SECTION_COUNT];
    void* block = 0;
    u32 note_count = 0;
    u32 event_count = 0;
    int code = read_table(source, sections, pack);
    if (code != MUSE_PACK_OK) {
        return code;
    }

    code = load_section(source, &sections[SECTION_META], &block);
    if (code != MUSE_PACK_OK) {
        return code;
    }
    code = parse_meta(pack, (const u8*)block, (u32)sections[SECTION_META].size, &note_count,
                      &event_count);
    source->free(block);
    if (code != MUSE_PACK_OK) {
        return code;
    }

    code = load_section(source, &sections[SECTION_NOTE], &block);
    if (code != MUSE_PACK_OK) {
        return code;
    }
    code = parse_notes(pack, source, (const u8*)block, (u32)sections[SECTION_NOTE].size, note_count);
    source->free(block);
    if (code != MUSE_PACK_OK) {
        return code;
    }

    code = load_section(source, &sections[SECTION_EVNT], &block);
    if (code != MUSE_PACK_OK) {
        return code;
    }
    code = parse_events(pack, source, (const u8*)block, (u32)sections[SECTION_EVNT].size,
                        event_count);
    source->free(block);
    if (code != MUSE_PACK_OK) {
        return code;
    }

    code = load_section(source, &sections[SECTION_COVR], &pack->cover_block);
    if (code != MUSE_PACK_OK) {
        return code;
    }
    code = parse_cover(pack, (const u8*)pack->cover_block, (u32)sections[SECTION_COVR].size);
    if (code != MUSE_PACK_OK) {
        return code;
    }

    if (sections[SECTION_PCM0].size != (u64)pack->meta.frames * 4u) {
        return MUSE_PACK_ERR_AUDIO;
    }
    if ((options & MUSE_PACK_LOAD_AUDIO) != 0) {
        code = load_section(source, &sections[SECTION_PCM0], &pack->pcm_block);
        if (code != MUSE_PACK_OK) {
            return code;
        }
        pack->pcm = (const u8*)pack->pcm_block;
        pack->pcm_frames = pack->meta.frames;
    }
    return MUSE_PACK_OK;
}

int muse_pack_load(MusePack* pack, const MusePackSource* source, u32 options)
{
    int code;
    zero_bytes(pack, (u32)sizeof(MusePack));
    code = load_all(pack, source, options);
    if (code != MUSE_PACK_OK) {
        muse_pack_free(pack, source);
    }
    return code;
}

void muse_pack_free(MusePack* pack, const MusePackSource* source)
{
    if (pack->notes != 0) {
        source->free(pack->notes);
    }
    if (pack->events != 0) {
        source->free(pack->events);
    }
    if (pack->cover_block != 0) {
        source->free(pack->cover_block);
    }
    if (pack->pcm_block != 0) {
        source->free(pack->pcm_block);
    }
    zero_bytes(pack, (u32)sizeof(MusePack));
}

const char* muse_pack_error_text(int code)
{
    switch (code) {
    case MUSE_PACK_OK: return "correcto";
    case MUSE_PACK_ERR_READ: return "no se pudo leer el archivo";
    case MUSE_PACK_ERR_MEMORY: return "no hay memoria para cargar el pack";
    case MUSE_PACK_ERR_HEADER: return "no es un pack MPK1 de una versión conocida o el tamaño no coincide";
    case MUSE_PACK_ERR_TABLE: return "la tabla de secciones está dañada";
    case MUSE_PACK_ERR_SECTION: return "falta una sección, está repetida, sin alinear o queda fuera del archivo";
    case MUSE_PACK_ERR_CRC: return "una sección está dañada (CRC)";
    case MUSE_PACK_ERR_META:
        return "la sección META no es válida: cadenas, formato de audio, duración o desfase";
    case MUSE_PACK_ERR_NOTES:
        return "la sección NOTE no es válida, no está ordenada o trae notas fuera del tiempo jugable";
    case MUSE_PACK_ERR_EVENTS: return "la sección EVNT no es válida o no está ordenada";
    case MUSE_PACK_ERR_COVER: return "la portada no es válida";
    case MUSE_PACK_ERR_AUDIO: return "el audio no mide lo que declara META";
    case MUSE_PACK_ERR_LIMIT:
        return "el archivo mide 2 GiB o más, la tabla tiene más de 64 secciones o una sección supera "
               "el tamaño que admite el formato";
    }
    return "error desconocido";
}
