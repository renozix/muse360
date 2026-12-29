// Cargador de packs: lectura correcta y rechazo de archivos dañados.
#include <string.h>
#include <vector>

#include "../../runtime/core/muse_pack.h"
#include "../../runtime/plat/plat.h"
#include "packgen.h"
#include "muse_test.h"

static GenPack sample_pack()
{
    GenPack pack;
    pack.bpm_milli = 128500;
    pack.audio_offset_us = -1500;
    pack.strings[0] = "Canci\xC3\xB3n de prueba";
    pack.notes.push_back(gen_note(-250000, MUSE_NOTE_TAP, 0));
    pack.notes.push_back(gen_note(1000000, MUSE_NOTE_HOLD, 1, 750000, MUSE_FLAG_BOSS));
    GenNote burst = gen_note(2000000, MUSE_NOTE_MASH, 2, 500000, MUSE_FLAG_DOUBLE | MUSE_FLAG_HEART);
    burst.speed = 3;
    burst.perfect_early = 123;
    burst.perfect_late = 456;
    burst.great_early = 789;
    burst.great_late = 1011;
    burst.src_type = 8;
    burst.value = 450;
    pack.notes.push_back(burst);
    pack.notes.push_back(gen_note(2000000, MUSE_NOTE_AVOID, 0));
    pack.notes.push_back(gen_note(3000000, MUSE_NOTE_PICKUP, 1, 0, MUSE_FLAG_HIDDEN));
    GenEvent event = { 500000, 250000, MUSE_EVENT_SCENE, -7, 9 };
    pack.events.push_back(event);
    gen_fill_pcm(pack, 4800);
    gen_fill_cover(pack, 8, true);
    return pack;
}

static int load(const std::vector<u8>& bytes, u32 options = MUSE_PACK_LOAD_AUDIO)
{
    MemorySource memory(bytes);
    MusePack pack;
    int before = gen_live_allocations();
    int code = muse_pack_load(&pack, &memory.source, options);
    if (code == MUSE_PACK_OK) {
        muse_pack_free(&pack, &memory.source);
    }
    // Falle o no, no puede quedar memoria reservada.
    CHECK_EQ(gen_live_allocations(), before);
    return code;
}

MUSE_TEST(pack_loads_every_field)
{
    std::vector<u8> bytes = gen_build(sample_pack());
    MemorySource memory(bytes);
    MusePack pack;
    CHECK_EQ(muse_pack_load(&pack, &memory.source, MUSE_PACK_LOAD_AUDIO), MUSE_PACK_OK);
    CHECK_EQ(pack.version_major, 1);
    CHECK_EQ(pack.meta.bpm_milli, 128500);
    CHECK_EQ(pack.meta.audio_offset_us, -1500);
    CHECK_EQ(pack.meta.duration_us, 100000);
    CHECK_EQ(pack.meta.sample_rate, 48000);
    CHECK_EQ(pack.meta.frames, 4800);
    CHECK_EQ(pack.meta.difficulty_slot, 2);
    CHECK(strcmp(pack.meta.title, "Canci\xC3\xB3n de prueba") == 0);
    CHECK(strcmp(pack.meta.artist, "Nadie") == 0);
    CHECK(strcmp(pack.meta.level, "5") == 0);
    CHECK(strcmp(pack.meta.source_id, "prueba_map2") == 0);
    CHECK(strcmp(pack.meta.scene, "escena_a") == 0);
    CHECK_EQ(pack.note_count, 5);
    CHECK_EQ(pack.unknown_notes, 0);
    CHECK_EQ(pack.notes[0].time_us, -250000);
    CHECK_EQ(pack.notes[0].type, MUSE_NOTE_TAP);
    CHECK_EQ(pack.notes[0].perfect_early_us, 50000);
    CHECK_EQ(pack.notes[0].great_late_us, 130000);
    CHECK_EQ(pack.notes[1].duration_us, 750000);
    CHECK_EQ(pack.notes[1].lane, 1);
    CHECK_EQ(pack.notes[1].flags, MUSE_FLAG_BOSS);
    CHECK_EQ(pack.notes[2].lane, MUSE_LANE_ANY);
    CHECK_EQ(pack.notes[2].speed, 3);
    CHECK_EQ(pack.notes[2].perfect_early_us, 12300);
    CHECK_EQ(pack.notes[2].perfect_late_us, 45600);
    CHECK_EQ(pack.notes[2].great_early_us, 78900);
    CHECK_EQ(pack.notes[2].great_late_us, 101100);
    CHECK_EQ(pack.notes[2].src_type, 8);
    CHECK_EQ(pack.notes[2].value, 450);
    CHECK_EQ(pack.notes[4].flags, MUSE_FLAG_HIDDEN);
    CHECK_EQ(pack.event_count, 1);
    CHECK_EQ(pack.events[0].time_us, 500000);
    CHECK_EQ(pack.events[0].duration_us, 250000);
    CHECK_EQ(pack.events[0].kind, MUSE_EVENT_SCENE);
    CHECK_EQ(pack.events[0].arg, -7);
    CHECK_EQ(pack.cover.width, 8);
    CHECK_EQ(pack.cover.height, 8);
    CHECK_EQ(pack.cover.format, MUSE_COVER_DXT5);
    CHECK_EQ(pack.cover.flags, 1);
    CHECK_EQ(pack.cover.size, 64);
    CHECK(pack.cover.data != 0 && pack.cover.data[1] == 255);     // palabras invertidas
    CHECK_EQ(pack.pcm_frames, 4800);
    CHECK(pack.pcm != 0);
    if (pack.pcm != 0) {
        // Frame 3: izquierda 21, derecha 0x8000 + 39, en big-endian.
        CHECK(pack.pcm[12] == 0 && pack.pcm[13] == 21 && pack.pcm[14] == 0x80 && pack.pcm[15] == 39);
    }
    muse_pack_free(&pack, &memory.source);
    CHECK_EQ(gen_live_allocations(), 0);
}

MUSE_TEST(pack_without_audio_or_cover)
{
    GenPack plain = sample_pack();
    std::vector<u8> bytes = gen_build(plain);
    MemorySource memory(bytes);
    MusePack pack;
    CHECK_EQ(muse_pack_load(&pack, &memory.source, 0), MUSE_PACK_OK);
    CHECK(pack.pcm == 0);
    CHECK_EQ(pack.note_count, 5);
    muse_pack_free(&pack, &memory.source);

    plain.cover_width = 0;
    plain.cover_height = 0;
    plain.cover_format = 0;
    plain.cover_flags = 0;
    plain.cover_data.clear();
    gen_fill_pcm(plain, 0);
    plain.notes.clear();
    plain.events.clear();
    bytes = gen_build(plain);
    MemorySource empty(bytes);
    CHECK_EQ(muse_pack_load(&pack, &empty.source, MUSE_PACK_LOAD_AUDIO), MUSE_PACK_OK);
    CHECK_EQ(pack.cover.format, 0);
    CHECK_EQ(pack.note_count, 0);
    CHECK_EQ(pack.pcm_frames, 0);
    muse_pack_free(&pack, &empty.source);
    CHECK_EQ(gen_live_allocations(), 0);
}

MUSE_TEST(pack_accepts_newer_minor_and_skips_unknown_notes)
{
    GenPack source = sample_pack();
    source.notes[2].type = 9;              // tipo de una versión menor posterior
    source.notes[4].flags = 0x90;          // bits de bandera desconocidos: no impiden leer
    std::vector<u8> bytes = gen_build(source);
    bytes[7] = 7;                          // versión menor 7
    MemorySource memory(bytes);
    MusePack pack;
    CHECK_EQ(muse_pack_load(&pack, &memory.source, MUSE_PACK_LOAD_AUDIO), MUSE_PACK_OK);
    CHECK_EQ(pack.version_minor, 7);
    CHECK_EQ(pack.note_count, 4);
    CHECK_EQ(pack.unknown_notes, 1);
    CHECK_EQ(pack.notes[2].type, MUSE_NOTE_AVOID);
    muse_pack_free(&pack, &memory.source);
    CHECK_EQ(gen_live_allocations(), 0);
}

MUSE_TEST(pack_rejects_bad_header_and_table)
{
    const std::vector<u8> good = gen_build(sample_pack());
    CHECK_EQ(load(good), MUSE_PACK_OK);

    std::vector<u8> bytes = good;
    bytes[0] = 'X';
    CHECK_EQ(load(bytes), MUSE_PACK_ERR_HEADER);
    bytes = good;
    bytes[5] = 2;                          // versión mayor 2
    CHECK_EQ(load(bytes), MUSE_PACK_ERR_HEADER);
    bytes = good;
    bytes[23] ^= 1;                        // tamaño declarado
    CHECK_EQ(load(bytes), MUSE_PACK_ERR_HEADER);
    bytes = good;
    bytes.resize(bytes.size() - 2048);     // archivo cortado
    CHECK(load(bytes) != MUSE_PACK_OK);
    bytes = good;
    bytes.resize(20);
    CHECK(load(bytes) != MUSE_PACK_OK);
    bytes.clear();
    CHECK(load(bytes) != MUSE_PACK_OK);

    bytes = good;
    bytes[40] ^= 0x10;                     // un byte de la tabla: CRC de tabla
    CHECK_EQ(load(bytes), MUSE_PACK_ERR_TABLE);
    bytes = good;
    bytes[15] = 36;                        // tabla en un desplazamiento que no es múltiplo de 8
    CHECK_EQ(load(bytes), MUSE_PACK_ERR_TABLE);
    bytes = good;
    bytes[11] = 200;                       // demasiadas secciones
    CHECK(load(bytes) != MUSE_PACK_OK);
    bytes = good;
    bytes[11] = 0;
    CHECK(load(bytes) != MUSE_PACK_OK);
}

MUSE_TEST(pack_rejects_bad_sections)
{
    const std::vector<u8> good = gen_build(sample_pack());
    const char* tags[5] = { "META", "NOTE", "EVNT", "COVR", "PCM0" };
    for (int i = 0; i < 5; ++i) {
        size_t offset = 0;
        size_t size = 0;
        CHECK(gen_find(good, tags[i], &offset, &size));
        // Un bit cambiado dentro de la sección: falla su CRC.
        std::vector<u8> bytes = good;
        bytes[offset + size - 1] ^= 0x01;
        CHECK_EQ(load(bytes), MUSE_PACK_ERR_CRC);
        // Sección ausente (la etiqueta pasa a ser una desconocida).
        bytes = good;
        memcpy(&bytes[32 + i * 32], "ZZZZ", 4);
        gen_fix_crcs(bytes);
        CHECK_EQ(load(bytes), MUSE_PACK_ERR_SECTION);
        // Sección sin alinear.
        bytes = good;
        bytes[32 + i * 32 + 15] += 4;
        gen_fix_crcs(bytes);
        CHECK_EQ(load(bytes), MUSE_PACK_ERR_SECTION);
        // Sección que se sale del archivo.
        bytes = good;
        bytes[32 + i * 32 + 18] = 0x7F;
        gen_fix_crcs(bytes);
        CHECK_EQ(load(bytes), MUSE_PACK_ERR_SECTION);
    }
    // Etiqueta repetida.
    std::vector<u8> bytes = good;
    memcpy(&bytes[32 + 2 * 32], "NOTE", 4);
    gen_fix_crcs(bytes);
    CHECK_EQ(load(bytes), MUSE_PACK_ERR_SECTION);
    // Sin audio pedido, un PCM0 dañado no se lee.
    size_t offset = 0;
    size_t size = 0;
    gen_find(good, "PCM0", &offset, &size);
    bytes = good;
    bytes[offset] ^= 0xFF;
    CHECK_EQ(load(bytes, 0), MUSE_PACK_OK);
}

// Cambia un byte de una sección y recalcula los CRC, para llegar a la validación de contenido.
static int load_patched(const std::vector<u8>& good, const char* tag, size_t at, u8 value)
{
    std::vector<u8> bytes = good;
    size_t offset = 0;
    size_t size = 0;
    gen_find(bytes, tag, &offset, &size);
    bytes[offset + at] = value;
    gen_fix_crcs(bytes);
    return load(bytes);
}

MUSE_TEST(pack_rejects_bad_content)
{
    const std::vector<u8> good = gen_build(sample_pack());
    CHECK_EQ(load_patched(good, "META", 14, 0xAC), MUSE_PACK_ERR_META);    // 44 100 Hz
    CHECK_EQ(load_patched(good, "META", 21, 1), MUSE_PACK_ERR_META);       // un canal
    CHECK_EQ(load_patched(good, "META", 23, 8), MUSE_PACK_ERR_META);       // 8 bits
    CHECK_EQ(load_patched(good, "META", 27, 3), MUSE_PACK_ERR_META);       // tres carriles
    CHECK_EQ(load_patched(good, "META", 45, 0xFF), MUSE_PACK_ERR_META);    // título: UTF-8 roto
    CHECK_EQ(load_patched(good, "META", 40, 0x7F), MUSE_PACK_ERR_META);    // cadena que se sale
    CHECK_EQ(load_patched(good, "META", 31, 9), MUSE_PACK_ERR_NOTES);      // cuenta de notas distinta
    CHECK_EQ(load_patched(good, "META", 35, 9), MUSE_PACK_ERR_EVENTS);
    CHECK_EQ(load_patched(good, "META", 19, 1), MUSE_PACK_ERR_META);       // frames sin su duración
    {
        // Frames y duración de acuerdo entre sí, pero no con lo que mide PCM0.
        std::vector<u8> bytes = good;
        size_t offset = 0;
        size_t size = 0;
        gen_find(bytes, "META", &offset, &size);
        bytes[offset + 19] = 0xC1;                                       // 4801 frames
        bytes[offset + 11] = 0xB4;                                       // 100 020 µs
        gen_fix_crcs(bytes);
        CHECK_EQ(load(bytes), MUSE_PACK_ERR_AUDIO);
    }
    CHECK_EQ(load_patched(good, "NOTE", 7, 20), MUSE_PACK_ERR_NOTES);      // registro de 20 bytes
    CHECK_EQ(load_patched(good, "NOTE", 3, 4), MUSE_PACK_ERR_NOTES);       // menos notas que bytes
    CHECK_EQ(load_patched(good, "NOTE", 8 + 24, 0x7F), MUSE_PACK_ERR_NOTES);   // tiempos desordenados
    CHECK_EQ(load_patched(good, "EVNT", 7, 12), MUSE_PACK_ERR_EVENTS);
    CHECK_EQ(load_patched(good, "COVR", 1, 6), MUSE_PACK_ERR_COVER);       // ancho que no es múltiplo de 4
    CHECK_EQ(load_patched(good, "COVR", 5, 2), MUSE_PACK_ERR_COVER);       // formato desconocido
    CHECK_EQ(load_patched(good, "COVR", 7, 2), MUSE_PACK_ERR_COVER);       // dos niveles de mipmap
    CHECK_EQ(load_patched(good, "COVR", 11, 60), MUSE_PACK_ERR_COVER);     // tamaño de datos distinto
    CHECK_EQ(load_patched(good, "COVR", 0, 4), MUSE_PACK_ERR_COVER);       // 1032 de ancho
    for (int code = MUSE_PACK_OK; code <= MUSE_PACK_ERR_LIMIT; ++code) {
        CHECK(muse_pack_error_text(code) != 0 && muse_pack_error_text(code)[0] != 0);
        // Cada código tiene su texto: ninguno cae en el genérico.
        CHECK(strcmp(muse_pack_error_text(code), muse_pack_error_text(-1)) != 0);
    }
}

// Pack mínimo con las notas dadas, para probar los límites de tiempo.
static int load_notes(const GenNote* notes, int count, s32 audio_offset_us = 0)
{
    GenPack pack;
    pack.audio_offset_us = audio_offset_us;
    for (int i = 0; i < count; ++i) {
        pack.notes.push_back(notes[i]);
    }
    gen_fill_pcm(pack, 480);
    return load(gen_build(pack));
}

MUSE_TEST(pack_rejects_notes_the_game_cannot_time)
{
    // Límites de docs/PACK_FORMAT.md, escritos aquí como literales.
    const s32 END_MAX = 2139000000;
    const s32 LEAD_MAX = 600000000;
    GenNote one[1];
    // Una nota en el último microsegundo de i32 no se puede resolver: el tiempo de
    // canción no pasa de ahí y su ventana tardía nunca vence.
    one[0] = gen_note(0x7FFFFFFF, MUSE_NOTE_TAP, 0);
    CHECK_EQ(load_notes(one, 1), MUSE_PACK_ERR_NOTES);
    one[0] = gen_note(0x7FFFFFFF, MUSE_NOTE_MASH, 0, 0xFFFFFFFFu);
    CHECK_EQ(load_notes(one, 1), MUSE_PACK_ERR_NOTES);
    // Una nota larga cuyo final pasa de i32 acabaría antes de empezar.
    one[0] = gen_note(1000000, MUSE_NOTE_HOLD, 0, 0xFFFFFFFFu);
    CHECK_EQ(load_notes(one, 1), MUSE_PACK_ERR_NOTES);
    // El límite exacto: el final de la nota, no solo su inicio.
    one[0] = gen_note(END_MAX, MUSE_NOTE_TAP, 0);
    CHECK_EQ(load_notes(one, 1), MUSE_PACK_OK);
    one[0] = gen_note(END_MAX + 1, MUSE_NOTE_TAP, 0);
    CHECK_EQ(load_notes(one, 1), MUSE_PACK_ERR_NOTES);
    one[0] = gen_note(END_MAX - 500000, MUSE_NOTE_HOLD, 1, 500000);
    CHECK_EQ(load_notes(one, 1), MUSE_PACK_OK);
    one[0] = gen_note(END_MAX - 500000, MUSE_NOTE_HOLD, 1, 500001);
    CHECK_EQ(load_notes(one, 1), MUSE_PACK_ERR_NOTES);
    // Un registro de un tipo desconocido se omite, pero cumple los mismos límites.
    one[0] = gen_note(END_MAX + 1, 9, 0);
    CHECK_EQ(load_notes(one, 1), MUSE_PACK_ERR_NOTES);

    // Por abajo: el silencio inicial cubre como mucho 600 s antes del audio.
    one[0] = gen_note((s32)0x80000000u, MUSE_NOTE_TAP, 0);
    CHECK_EQ(load_notes(one, 1), MUSE_PACK_ERR_NOTES);
    one[0] = gen_note(-LEAD_MAX, MUSE_NOTE_TAP, 0);
    CHECK_EQ(load_notes(one, 1), MUSE_PACK_OK);
    one[0] = gen_note(-LEAD_MAX - 1, MUSE_NOTE_TAP, 0);
    CHECK_EQ(load_notes(one, 1), MUSE_PACK_ERR_NOTES);
    // Cuenta el instante de audio: tiempo del chart más el desfase del pack.
    one[0] = gen_note(-LEAD_MAX, MUSE_NOTE_TAP, 0);
    CHECK_EQ(load_notes(one, 1, -1), MUSE_PACK_ERR_NOTES);
    one[0] = gen_note(-LEAD_MAX - 100, MUSE_NOTE_TAP, 0);
    CHECK_EQ(load_notes(one, 1, 100), MUSE_PACK_OK);
    one[0] = gen_note(0, MUSE_NOTE_TAP, 0);
    CHECK_EQ(load_notes(one, 1, -LEAD_MAX), MUSE_PACK_OK);
    one[0] = gen_note(-1, MUSE_NOTE_TAP, 0);
    CHECK_EQ(load_notes(one, 1, -LEAD_MAX), MUSE_PACK_ERR_NOTES);
}

// Escribe un u32 en META y recalcula los CRC.
static int load_meta32(const std::vector<u8>& good, size_t at, u32 value)
{
    std::vector<u8> bytes = good;
    size_t offset = 0;
    size_t size = 0;
    gen_find(bytes, "META", &offset, &size);
    bytes[offset + at] = (u8)(value >> 24);
    bytes[offset + at + 1] = (u8)(value >> 16);
    bytes[offset + at + 2] = (u8)(value >> 8);
    bytes[offset + at + 3] = (u8)value;
    gen_fix_crcs(bytes);
    return load(bytes);
}

MUSE_TEST(pack_rejects_meta_that_contradicts_the_audio)
{
    GenPack source = sample_pack();
    source.notes.erase(source.notes.begin());   // sin la nota de tiempo negativo
    const std::vector<u8> good = gen_build(source);
    // 4800 frames a 48 000 Hz son 100 000 µs, ni uno más ni uno menos.
    CHECK_EQ(load_meta32(good, 8, 100000), MUSE_PACK_OK);
    CHECK_EQ(load_meta32(good, 8, 100001), MUSE_PACK_ERR_META);
    CHECK_EQ(load_meta32(good, 8, 99999), MUSE_PACK_ERR_META);
    CHECK_EQ(load_meta32(good, 8, 0), MUSE_PACK_ERR_META);
    CHECK_EQ(load_meta32(good, 8, 0xFFFFFFFFu), MUSE_PACK_ERR_META);
    // La duración se trunca: 4801 frames son 100 020,83 µs.
    GenPack odd = source;
    gen_fill_pcm(odd, 4801);
    const std::vector<u8> truncated = gen_build(odd);
    CHECK_EQ(load_meta32(truncated, 8, 100020), MUSE_PACK_OK);
    CHECK_EQ(load_meta32(truncated, 8, 100021), MUSE_PACK_ERR_META);
    // El desfase del audio no pasa de 600 s en ningún sentido.
    CHECK_EQ(load_meta32(good, 4, 600000000u), MUSE_PACK_OK);
    CHECK_EQ(load_meta32(good, 4, 600000001u), MUSE_PACK_ERR_META);
    CHECK_EQ(load_meta32(good, 4, (u32)-600000000), MUSE_PACK_OK);
    CHECK_EQ(load_meta32(good, 4, (u32)-600000001), MUSE_PACK_ERR_META);
    CHECK_EQ(load_meta32(good, 4, 0x80000000u), MUSE_PACK_ERR_META);
    CHECK_EQ(load_meta32(good, 4, 0x7FFFFFFFu), MUSE_PACK_ERR_META);
}

MUSE_TEST(pack_checks_unknown_sections_without_reading_them)
{
    const std::vector<u8> extra(100, 0x5A);
    std::vector<u8> bytes = gen_build(sample_pack());
    gen_add_section(bytes, "ZZZZ", extra);
    CHECK_EQ(load(bytes), MUSE_PACK_OK);
    size_t offset = 0;
    size_t size = 0;
    CHECK(gen_find(bytes, "ZZZZ", &offset, &size));
    CHECK_EQ(size, 100);
    // El runtime no lee lo que no conoce: un daño ahí no impide jugar el pack.
    std::vector<u8> damaged = bytes;
    damaged[offset] ^= 0xFF;
    CHECK_EQ(load(damaged), MUSE_PACK_OK);
    // Pero su entrada sí se comprueba: alineada, dentro del archivo y sin repetir.
    gen_add_section(bytes, "YYYY", extra);
    CHECK_EQ(load(bytes), MUSE_PACK_OK);
    gen_add_section(bytes, "ZZZZ", extra);
    CHECK_EQ(load(bytes), MUSE_PACK_ERR_SECTION);
}

static void set64(std::vector<u8>& bytes, size_t at, u64 value)
{
    for (int i = 0; i < 8; ++i) {
        bytes[at + i] = (u8)(value >> (56 - 8 * i));
    }
}

// Carga un pack cuyo origen declara `total` bytes sin tenerlos en memoria. La cabecera
// dice lo mismo, y el cargador no lee más allá de las secciones que conoce.
static int load_declaring(std::vector<u8> bytes, u64 total, u32 options = MUSE_PACK_LOAD_AUDIO)
{
    set64(bytes, 16, total);               // la cabecera no entra en ningún CRC
    MemorySource memory(bytes);
    MusePack pack;
    int before = gen_live_allocations();
    memory.source.size = total;
    int code = muse_pack_load(&pack, &memory.source, options);
    if (code == MUSE_PACK_OK) {
        muse_pack_free(&pack, &memory.source);
    }
    CHECK_EQ(gen_live_allocations(), before);
    return code;
}

// Pack de muestra con una sección desconocida que llega desde el final de los datos
// reales hasta `total`.
static int load_with_unknown_tail(u64 total)
{
    std::vector<u8> bytes = gen_build(sample_pack());
    gen_add_section(bytes, "BIGG", std::vector<u8>());
    const u64 real_size = bytes.size();
    const size_t entry = (size_t)real_size - 2048 + 5 * 32;   // la tabla ocupa el último bloque
    CHECK(memcmp(&bytes[entry], "BIGG", 4) == 0);
    set64(bytes, entry + 8, real_size);
    set64(bytes, entry + 16, total - real_size);
    gen_fix_crcs(bytes);
    return load_declaring(bytes, total);
}

static int g_refused_reads = 0;

static int refuse_read(void*, u64, void*, u32)
{
    g_refused_reads += 1;
    return 0;
}

MUSE_TEST(pack_file_holds_less_than_2_gib)
{
    // Límite de docs/PACK_FORMAT.md, escrito aquí como literal: 2 GiB menos un byte.
    const u64 FILE_MAX = 2147483647u;
    const std::vector<u8> good = gen_build(sample_pack());
    CHECK_EQ(load_declaring(good, FILE_MAX), MUSE_PACK_OK);
    CHECK_EQ(load_declaring(good, FILE_MAX + 1), MUSE_PACK_ERR_LIMIT);
    CHECK_EQ(load_declaring(good, FILE_MAX + 1, 0), MUSE_PACK_ERR_LIMIT);      // tampoco sin el audio
    CHECK_EQ(load_declaring(good, (u64)1 << 32), MUSE_PACK_ERR_LIMIT);
    // Un tamaño que, recortado a 32 bits, sería el del archivo de muestra.
    CHECK_EQ(load_declaring(good, ((u64)1 << 32) + good.size()), MUSE_PACK_ERR_LIMIT);
    CHECK_EQ(load_declaring(good, ~(u64)0), MUSE_PACK_ERR_LIMIT);

    // Una sección desconocida no se lee y puede pasar de los 16 MiB de las pequeñas, pero
    // cabe en el archivo como las demás: el límite del archivo es también el suyo.
    CHECK_EQ(load_with_unknown_tail(64u * 1024u * 1024u), MUSE_PACK_OK);
    CHECK_EQ(load_with_unknown_tail(FILE_MAX), MUSE_PACK_OK);
    CHECK_EQ(load_with_unknown_tail(FILE_MAX + 1), MUSE_PACK_ERR_LIMIT);
    CHECK_EQ(load_with_unknown_tail((u64)3 << 30), MUSE_PACK_ERR_LIMIT);

    // Un archivo mayor se rechaza por su tamaño, sin leer nada de él.
    {
        MemorySource memory(good);
        MusePack pack;
        memory.source.read = refuse_read;
        memory.source.size = FILE_MAX + 1;
        g_refused_reads = 0;
        CHECK_EQ(muse_pack_load(&pack, &memory.source, MUSE_PACK_LOAD_AUDIO), MUSE_PACK_ERR_LIMIT);
        CHECK_EQ(g_refused_reads, 0);
        CHECK_EQ(gen_live_allocations(), 0);
    }
    // El texto del error nombra el tamaño del archivo.
    CHECK(strstr(muse_pack_error_text(MUSE_PACK_ERR_LIMIT), "2 GiB") != 0);
}

// Pack de muestra cuyo META declara `frames` y `duration_us`, con un PCM0 de frames × 4
// bytes que no está en memoria: se carga sin audio.
static int load_long_audio(u32 frames, u32 duration_us)
{
    std::vector<u8> bytes = gen_build(sample_pack());
    size_t meta = 0;
    size_t pcm = 0;
    size_t size = 0;
    gen_find(bytes, "META", &meta, &size);
    gen_find(bytes, "PCM0", &pcm, &size);
    const u8 word[8] = { (u8)(duration_us >> 24), (u8)(duration_us >> 16), (u8)(duration_us >> 8),
                         (u8)duration_us, (u8)(frames >> 24), (u8)(frames >> 16), (u8)(frames >> 8),
                         (u8)frames };
    memcpy(&bytes[meta + 8], word, 4);
    memcpy(&bytes[meta + 16], word + 4, 4);
    const u64 pcm_size = (u64)frames * 4u;
    CHECK(memcmp(&bytes[32 + 4 * 32], "PCM0", 4) == 0);
    set64(bytes, 32 + 4 * 32 + 16, pcm_size);
    gen_fix_crcs(bytes);
    return load_declaring(bytes, (pcm + pcm_size + 2047u) / 2048u * 2048u, 0);
}

MUSE_TEST(pack_audio_lasts_what_meta_duration_can_say)
{
    // docs/PACK_FORMAT.md: la duración es un u32 en microsegundos, así que el audio llega
    // a 206 158 430 frames (71 min 34 s). Las notas acaban mucho antes (35 min 39 s).
    CHECK_EQ(load_long_audio(206158430u, 4294967291u), MUSE_PACK_OK);
    CHECK_EQ(load_long_audio(206158430u, 4294967292u), MUSE_PACK_ERR_META);
    // Un frame más ya no tiene duración que lo diga.
    CHECK_EQ(load_long_audio(206158431u, 4294967295u), MUSE_PACK_ERR_META);
    CHECK_EQ(load_long_audio(206158431u, 16u), MUSE_PACK_ERR_META);            // el valor recortado a u32
    // Audio de 36 minutos: pasa del último tiempo de canción (35 min 47 s) y es válido.
    CHECK_EQ(load_long_audio(103680000u, 2160000000u), MUSE_PACK_OK);
}

MUSE_TEST(pack_file_layer_measures_and_reads_by_offset)
{
    // La capa de archivos que usa el juego en PC: tamaño real y lecturas por posición.
    const char* name = "muse_test_plat_fs.tmp";
    std::vector<u8> data(5000);
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = (u8)(i * 7u + (i >> 8));
    }
    CHECK(plat_fs_write_all(name, data.data(), (u32)data.size()));
    PlatFile* file = plat_fs_open(name);
    CHECK(file != 0);
    if (file != 0) {
        u8 got[16];
        CHECK_EQ(plat_fs_size(file), 5000);
        CHECK(plat_fs_read(file, 4990, got, 10) && memcmp(got, &data[4990], 10) == 0);
        CHECK(plat_fs_read(file, 0, got, 16) && memcmp(got, &data[0], 16) == 0);
        CHECK(plat_fs_read(file, 5000, got, 0));
        // Nada de lecturas parciales ni de posiciones que den la vuelta en 32 bits.
        CHECK(!plat_fs_read(file, 4990, got, 11));
        CHECK(!plat_fs_read(file, 5001, got, 0));
        CHECK(!plat_fs_read(file, (u64)1 << 32, got, 16));
        CHECK(!plat_fs_read(file, ((u64)1 << 32) + 4990, got, 10));
        plat_fs_close(file);
    }
    remove(name);
    CHECK(plat_fs_open(name) == 0);
}

MUSE_TEST(pack_limits_have_their_own_error)
{
    const std::vector<u8> none;
    std::vector<u8> bytes = gen_build(sample_pack());
    char tag[5] = "U000";
    // La tabla admite 64 entradas: las cinco conocidas y 59 más.
    for (int i = 5; i < 64; ++i) {
        tag[2] = (char)('0' + i / 10);
        tag[3] = (char)('0' + i % 10);
        gen_add_section(bytes, tag, none);
    }
    CHECK_EQ(load(bytes), MUSE_PACK_OK);
    gen_add_section(bytes, "U064", none);
    CHECK_EQ(load(bytes), MUSE_PACK_ERR_LIMIT);

    // NOTE no pasa de 16 MiB: 699 050 registros de 24 bytes caben y uno más no.
    GenPack big;
    gen_fill_pcm(big, 480);
    big.notes.assign(699050, gen_note(1000000, MUSE_NOTE_TAP, 0));
    CHECK_EQ(load(gen_build(big)), MUSE_PACK_OK);
    big.notes.push_back(gen_note(1000000, MUSE_NOTE_TAP, 0));
    CHECK_EQ(load(gen_build(big)), MUSE_PACK_ERR_LIMIT);
    // Lo mismo para EVNT: 1 048 575 registros de 16 bytes.
    GenPack busy;
    GenEvent event = { 0, 0, MUSE_EVENT_OTHER, 0, 0 };
    gen_fill_pcm(busy, 480);
    busy.events.assign(1048575, event);
    CHECK_EQ(load(gen_build(busy)), MUSE_PACK_OK);
    busy.events.push_back(event);
    CHECK_EQ(load(gen_build(busy)), MUSE_PACK_ERR_LIMIT);
    // El mensaje habla del límite, no de una sección ausente ni de una tabla dañada.
    CHECK(strcmp(muse_pack_error_text(MUSE_PACK_ERR_LIMIT), muse_pack_error_text(MUSE_PACK_ERR_SECTION)) != 0);
    CHECK(strcmp(muse_pack_error_text(MUSE_PACK_ERR_LIMIT), muse_pack_error_text(MUSE_PACK_ERR_TABLE)) != 0);
}

MUSE_TEST(pack_survives_random_damage)
{
    // Bytes al azar con los CRC recalculados: el cargador puede rechazar el pack,
    // pero no puede leer fuera de sus datos ni dejar memoria reservada.
    const std::vector<u8> good = gen_build(sample_pack());
    u32 seed = 12345;
    size_t meta = 0;
    size_t size = 0;
    gen_find(good, "META", &meta, &size);
    size_t limit = meta + 5 * 2048;
    for (int round = 0; round < 3000; ++round) {
        std::vector<u8> bytes = good;
        int changes = 1 + round % 3;
        for (int c = 0; c < changes; ++c) {
            seed = seed * 1664525u + 1013904223u;
            size_t at = (seed >> 8) % limit;
            seed = seed * 1664525u + 1013904223u;
            bytes[at] = (u8)(seed >> 16);
        }
        if (round % 2 == 0) {
            gen_fix_crcs(bytes);
        }
        load(bytes);
    }
    CHECK_EQ(gen_live_allocations(), 0);
}
