#include "packgen.h"

#include <stdlib.h>
#include <string.h>

#include "../../runtime/core/muse_crc32.h"

namespace {

void put16(std::vector<u8>& out, u32 value)
{
    out.push_back((u8)(value >> 8));
    out.push_back((u8)value);
}

void put32(std::vector<u8>& out, u32 value)
{
    put16(out, value >> 16);
    put16(out, value & 0xFFFFu);
}

void put64(std::vector<u8>& out, u64 value)
{
    put32(out, (u32)(value >> 32));
    put32(out, (u32)value);
}

void pad_to(std::vector<u8>& out, size_t align)
{
    while (out.size() % align != 0) {
        out.push_back(0);
    }
}

void set32(std::vector<u8>& bytes, size_t at, u32 value)
{
    bytes[at] = (u8)(value >> 24);
    bytes[at + 1] = (u8)(value >> 16);
    bytes[at + 2] = (u8)(value >> 8);
    bytes[at + 3] = (u8)value;
}

u32 get32(const std::vector<u8>& bytes, size_t at)
{
    return ((u32)bytes[at] << 24) | ((u32)bytes[at + 1] << 16) | ((u32)bytes[at + 2] << 8)
           | (u32)bytes[at + 3];
}

u64 get64(const std::vector<u8>& bytes, size_t at)
{
    return ((u64)get32(bytes, at) << 32) | get32(bytes, at + 4);
}

int g_live = 0;

void* counted_alloc(u32 size)
{
    g_live += 1;
    return malloc(size != 0 ? size : 1u);
}

void counted_free(void* block)
{
    if (block != 0) {
        g_live -= 1;
        free(block);
    }
}

int memory_read(void* user, u64 offset, void* dst, u32 size)
{
    const std::vector<u8>* bytes = (const std::vector<u8>*)user;
    if (offset > bytes->size() || size > bytes->size() - offset) {
        return 0;
    }
    if (size != 0) {
        memcpy(dst, bytes->data() + (size_t)offset, size);
    }
    return 1;
}

}   // namespace

GenPack::GenPack()
    : bpm_milli(120000), audio_offset_us(0), frames(0), slot(2), cover_width(0), cover_height(0),
      cover_format(0), cover_flags(0)
{
    strings[0] = "Prueba";
    strings[1] = "Nadie";
    strings[2] = "Pruebas";
    strings[3] = "5";
    strings[4] = "prueba_map2";
    strings[5] = "escena_a";
    strings[6] = "00000000000000000000000000000000";
}

GenNote gen_note(s32 time_us, int type, int lane, u32 duration_us, int flags)
{
    GenNote note;
    note.time_us = time_us;
    note.duration_us = duration_us;
    note.lane = (u8)lane;
    note.type = (u8)type;
    note.flags = (u8)flags;
    note.speed = 1;
    note.perfect_early = 500;
    note.perfect_late = 500;
    note.great_early = 1300;
    note.great_late = 1300;
    note.src_type = 1;
    note.value = 100;
    return note;
}

MuseNote gen_core_note(const GenNote& note)
{
    MuseNote out;
    out.time_us = note.time_us;
    out.duration_us = note.duration_us;
    out.perfect_early_us = note.perfect_early * 100u;
    out.perfect_late_us = note.perfect_late * 100u;
    out.great_early_us = note.great_early * 100u;
    out.great_late_us = note.great_late * 100u;
    out.src_type = note.src_type;
    out.value = note.value;
    out.lane = note.lane;
    out.type = note.type;
    out.flags = note.flags;
    out.speed = note.speed;
    return out;
}

void gen_fill_pcm(GenPack& pack, u32 frames)
{
    pack.frames = frames;
    pack.pcm.clear();
    pack.pcm.reserve((size_t)frames * 4u);
    for (u32 i = 0; i < frames; ++i) {
        u32 left = (i * 7u) & 0xFFFFu;
        u32 right = (0x8000u + i * 13u) & 0xFFFFu;
        put16(pack.pcm, left);
        put16(pack.pcm, right);
    }
}

void gen_fill_cover(GenPack& pack, u16 side, bool swapped)
{
    pack.cover_width = side;
    pack.cover_height = side;
    pack.cover_format = 3;
    pack.cover_flags = swapped ? 1u : 0u;
    pack.cover_data.clear();
    u32 blocks = (u32)(side / 4) * (u32)(side / 4);
    for (u32 b = 0; b < blocks; ++b) {
        // Alfa opaco y un color liso por bloque (c0 = c1, índices 0).
        u16 color = (u16)(((b * 3u) & 31u) << 11 | ((b * 5u) & 63u) << 5 | ((b * 7u) & 31u));
        u8 block[16] = { 255, 255, 0, 0, 0, 0, 0, 0, (u8)color, (u8)(color >> 8), (u8)color,
                         (u8)(color >> 8), 0, 0, 0, 0 };
        for (int i = 0; i < 16; i += 2) {
            pack.cover_data.push_back(block[swapped ? i + 1 : i]);
            pack.cover_data.push_back(block[swapped ? i : i + 1]);
        }
    }
}

std::vector<GenNote> gen_all_types_chart()
{
    const s32 MS = 1000;
    std::vector<GenNote> notes;
    notes.push_back(gen_note(1000 * MS, MUSE_NOTE_TAP, 0));
    notes.push_back(gen_note(1250 * MS, MUSE_NOTE_TAP, 1, 0, MUSE_FLAG_BOSS));
    notes.push_back(gen_note(1500 * MS, MUSE_NOTE_TAP, 0, 0, MUSE_FLAG_DOUBLE));
    notes.push_back(gen_note(1500 * MS, MUSE_NOTE_TAP, 1, 0, MUSE_FLAG_DOUBLE));
    // Nota larga en el carril base con notas en el alto y un obstáculo que se deja pasar.
    notes.push_back(gen_note(2000 * MS, MUSE_NOTE_HOLD, 0, 1000 * MS));
    notes.push_back(gen_note(2250 * MS, MUSE_NOTE_TAP, 1));
    notes.push_back(gen_note(2400 * MS, MUSE_NOTE_TAP, 0));            // cubierta por la nota larga
    notes.push_back(gen_note(2500 * MS, MUSE_NOTE_TAP, 1));
    notes.push_back(gen_note(2620 * MS, MUSE_NOTE_AVOID, 1));
    notes.push_back(gen_note(2750 * MS, MUSE_NOTE_TAP, 1, 0, MUSE_FLAG_HEART));
    // Obstáculos: salto con nota a la vez, salto solo y uno que se deja pasar.
    notes.push_back(gen_note(3500 * MS, MUSE_NOTE_AVOID, 0));
    notes.push_back(gen_note(3500 * MS, MUSE_NOTE_TAP, 1));
    notes.push_back(gen_note(4000 * MS, MUSE_NOTE_AVOID, 0));
    notes.push_back(gen_note(4500 * MS, MUSE_NOTE_AVOID, 1));
    // Objetos que se recogen, con la ventana solo tardía que traen los datos medidos.
    for (int i = 0; i < 3; ++i) {
        GenNote pickup = gen_note((5000 + i * 200) * MS, MUSE_NOTE_PICKUP, i & 1,
                                  0, i == 2 ? MUSE_FLAG_HIDDEN : 0);
        pickup.perfect_early = 0;
        pickup.great_early = 0;
        pickup.perfect_late = 1600;
        pickup.great_late = 1600;
        notes.push_back(pickup);
    }
    // Ráfaga, ráfaga sin duración y nota de cualquier carril.
    notes.push_back(gen_note(6000 * MS, MUSE_NOTE_MASH, 2, 800 * MS));
    notes.push_back(gen_note(7200 * MS, MUSE_NOTE_MASH, 0));
    notes.push_back(gen_note(7500 * MS, MUSE_NOTE_TAP, 2));
    // Dos notas largas solapadas y una nota de cualquier carril cubierta por las dos.
    notes.push_back(gen_note(8000 * MS, MUSE_NOTE_HOLD, 1, 600 * MS));
    notes.push_back(gen_note(8200 * MS, MUSE_NOTE_HOLD, 0, 600 * MS));
    notes.push_back(gen_note(8400 * MS, MUSE_NOTE_TAP, 2));
    // Nota justo al final de una nota larga: pide su propia pulsación.
    notes.push_back(gen_note(9000 * MS, MUSE_NOTE_HOLD, 0, 500 * MS));
    notes.push_back(gen_note(9500 * MS, MUSE_NOTE_TAP, 0));
    notes.push_back(gen_note(10000 * MS, MUSE_NOTE_TAP, 1, 0, MUSE_FLAG_HIDDEN));
    for (size_t i = 0; i < notes.size(); ++i) {
        notes[i].speed = (u8)(1 + i % 3);
        notes[i].value = (u16)(100 + 50 * (i % 4));
    }
    return notes;
}

std::vector<u8> gen_build(const GenPack& pack)
{
    std::vector<u8> meta;
    put32(meta, pack.bpm_milli);
    put32(meta, (u32)pack.audio_offset_us);
    put32(meta, (u32)((u64)pack.frames * 1000000u / 48000u));
    put32(meta, 48000);
    put32(meta, pack.frames);
    put16(meta, 2);
    put16(meta, 16);
    put16(meta, pack.slot);
    put16(meta, 2);
    put32(meta, (u32)pack.notes.size());
    put32(meta, (u32)pack.events.size());
    put16(meta, 7);
    put16(meta, 0);
    for (int i = 0; i < 7; ++i) {
        put16(meta, (u32)pack.strings[i].size());
        meta.insert(meta.end(), pack.strings[i].begin(), pack.strings[i].end());
        pad_to(meta, 4);
    }

    std::vector<u8> notes;
    put32(notes, (u32)pack.notes.size());
    put32(notes, 24);
    for (size_t i = 0; i < pack.notes.size(); ++i) {
        const GenNote& n = pack.notes[i];
        put32(notes, (u32)n.time_us);
        put32(notes, n.duration_us);
        notes.push_back(n.lane);
        notes.push_back(n.type);
        notes.push_back(n.flags);
        notes.push_back(n.speed);
        put16(notes, n.perfect_early);
        put16(notes, n.perfect_late);
        put16(notes, n.great_early);
        put16(notes, n.great_late);
        put16(notes, n.src_type);
        put16(notes, n.value);
    }

    std::vector<u8> events;
    put32(events, (u32)pack.events.size());
    put32(events, 16);
    for (size_t i = 0; i < pack.events.size(); ++i) {
        const GenEvent& e = pack.events[i];
        put32(events, (u32)e.time_us);
        put32(events, e.duration_us);
        put16(events, e.kind);
        put16(events, (u16)e.arg);
        put16(events, e.src_type);
        put16(events, 0);
    }

    std::vector<u8> cover;
    put16(cover, pack.cover_width);
    put16(cover, pack.cover_height);
    put16(cover, pack.cover_format);
    put16(cover, pack.cover_format != 0 ? 1u : 0u);
    put32(cover, (u32)pack.cover_data.size());
    put32(cover, pack.cover_flags);
    cover.insert(cover.end(), pack.cover_data.begin(), pack.cover_data.end());

    const char* tags[5] = { "META", "NOTE", "EVNT", "COVR", "PCM0" };
    const std::vector<u8>* sections[5] = { &meta, &notes, &events, &cover, &pack.pcm };

    std::vector<u8> table;
    size_t offset = 2048;
    for (int i = 0; i < 5; ++i) {
        table.insert(table.end(), tags[i], tags[i] + 4);
        put32(table, 0);
        put64(table, offset);
        put64(table, sections[i]->size());
        put32(table, muse_crc32(0, sections[i]->data(), (u32)sections[i]->size()));
        put32(table, 0);
        offset += (sections[i]->size() + 2047u) / 2048u * 2048u;
    }

    std::vector<u8> out;
    static const char MAGIC[] = "MPK1";
    out.insert(out.end(), MAGIC, MAGIC + 4);
    put16(out, 1);
    put16(out, 0);
    put32(out, 5);
    put32(out, 32);
    put64(out, offset);
    put32(out, 0);
    put32(out, muse_crc32(0, table.data(), (u32)table.size()));
    out.insert(out.end(), table.begin(), table.end());
    pad_to(out, 2048);
    for (int i = 0; i < 5; ++i) {
        out.insert(out.end(), sections[i]->begin(), sections[i]->end());
        pad_to(out, 2048);
    }
    return out;
}

void gen_fix_crcs(std::vector<u8>& bytes)
{
    if (bytes.size() < 32) {
        return;
    }
    u32 count = get32(bytes, 8);
    u32 table = get32(bytes, 12);
    if (table > bytes.size() || (u64)count * 32u > bytes.size() - table) {
        return;   // cabecera rota: no hay tabla que recalcular
    }
    for (u32 i = 0; i < count; ++i) {
        size_t entry = table + (size_t)i * 32u;
        u64 offset = get64(bytes, entry + 8);
        u64 size = get64(bytes, entry + 16);
        if (offset <= bytes.size() && size <= bytes.size() - offset) {
            set32(bytes, entry + 24, muse_crc32(0, bytes.data() + (size_t)offset, (u32)size));
        }
    }
    set32(bytes, 28, muse_crc32(0, bytes.data() + table, count * 32u));
}

void gen_add_section(std::vector<u8>& bytes, const char* tag, const std::vector<u8>& data)
{
    u32 count = get32(bytes, 8);
    u32 table_at = get32(bytes, 12);
    std::vector<u8> table(bytes.begin() + table_at, bytes.begin() + table_at + (size_t)count * 32u);
    if (table_at != 32) {
        bytes.resize(table_at);   // la tabla ya estaba al final: se quita y se vuelve a poner
    }
    table.insert(table.end(), tag, tag + 4);
    put32(table, 0);
    put64(table, bytes.size());
    put64(table, data.size());
    put32(table, muse_crc32(0, data.data(), (u32)data.size()));
    put32(table, 0);
    bytes.insert(bytes.end(), data.begin(), data.end());
    pad_to(bytes, 2048);
    set32(bytes, 8, count + 1);
    set32(bytes, 12, (u32)bytes.size());
    bytes.insert(bytes.end(), table.begin(), table.end());
    pad_to(bytes, 2048);
    set32(bytes, 16, 0);
    set32(bytes, 20, (u32)bytes.size());
    set32(bytes, 28, muse_crc32(0, table.data(), (u32)table.size()));
}

bool gen_find(const std::vector<u8>& bytes, const char* tag, size_t* offset, size_t* size)
{
    u32 count = get32(bytes, 8);
    u32 table = get32(bytes, 12);
    for (u32 i = 0; i < count; ++i) {
        size_t entry = table + (size_t)i * 32u;
        if (memcmp(bytes.data() + entry, tag, 4) == 0) {
            *offset = (size_t)get64(bytes, entry + 8);
            *size = (size_t)get64(bytes, entry + 16);
            return true;
        }
    }
    return false;
}

MemorySource::MemorySource(const std::vector<u8>& data) : bytes(&data)
{
    source.read = memory_read;
    source.user = (void*)bytes;
    source.size = data.size();
    source.alloc = counted_alloc;
    source.free = counted_free;
}

int gen_live_allocations()
{
    return g_live;
}
