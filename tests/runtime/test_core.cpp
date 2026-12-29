// Bytes, CRC, texto, reloj, tipo de letra y decodificador DXT.
#include <stdio.h>
#include <string.h>
#include <vector>

#include "../../runtime/core/muse_bytes.h"
#include "../../runtime/core/muse_clock.h"
#include "../../runtime/core/muse_crc32.h"
#include "../../runtime/core/muse_draw.h"
#include "../../runtime/core/muse_text.h"
#include "../../runtime/plat/common/plat_dxt.h"
#include "muse_test.h"

MUSE_TEST(bytes_big_endian)
{
    const u8 raw[9] = { 0xFF, 0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0xF0 };
    CHECK_EQ(muse_be16(raw + 1), 0x1234);
    CHECK_EQ(muse_be32(raw + 1), 0x12345678);
    CHECK(muse_be64(raw + 1) == 0x123456789ABCDEF0ull);
    CHECK_EQ(muse_be16s(raw), -238);            // 0xFF12
    const u8 minus[4] = { 0xFF, 0xFF, 0xFF, 0xFE };
    CHECK_EQ(muse_be32s(minus), -2);
}

MUSE_TEST(crc32_matches_reference)
{
    const u8* text = (const u8*)"123456789";
    CHECK_EQ(muse_crc32(0, text, 9), 0xCBF43926u);
    CHECK_EQ(muse_crc32(0, text, 0), 0u);
    // Por partes da lo mismo que de una vez.
    u32 partial = muse_crc32(0, text, 4);
    CHECK_EQ(muse_crc32(partial, text + 4, 5), 0xCBF43926u);
}

MUSE_TEST(text_builders)
{
    char small[8];
    muse_text_copy(small, sizeof(small), "abcdefghijk");
    CHECK(strcmp(small, "abcdefg") == 0);
    muse_text_append(small, sizeof(small), "xyz");
    CHECK(strcmp(small, "abcdefg") == 0);

    char line[64];
    muse_text_copy(line, sizeof(line), "v=");
    muse_text_append_int(line, sizeof(line), -1234);
    CHECK(strcmp(line, "v=-1234") == 0);
    line[0] = 0;
    muse_text_append_int(line, sizeof(line), (s64)(-9223372036854775807ll - 1));
    CHECK(strcmp(line, "-9223372036854775808") == 0);
    line[0] = 0;
    muse_text_append_padded(line, sizeof(line), 7, 3);
    CHECK(strcmp(line, "007") == 0);
    line[0] = 0;
    muse_text_append_fixed(line, sizeof(line), 12345, 2);
    CHECK(strcmp(line, "123.45") == 0);
    line[0] = 0;
    muse_text_append_fixed(line, sizeof(line), 10005, 2);
    CHECK(strcmp(line, "100.05") == 0);
    CHECK(muse_text_equal("abc", "abc"));
    CHECK(!muse_text_equal("abc", "abd"));
    CHECK(!muse_text_equal("abc", "ab"));
    CHECK_EQ(muse_text_length("hola"), 4);
}

MUSE_TEST(text_parse_int)
{
    s32 value = 99;
    CHECK(muse_text_parse_int("0", &value) && value == 0);
    CHECK(muse_text_parse_int("-250", &value) && value == -250);
    CHECK(muse_text_parse_int("+17", &value) && value == 17);
    CHECK(muse_text_parse_int("2147483647", &value) && value == 2147483647);
    CHECK(!muse_text_parse_int("2147483648", &value));
    CHECK(!muse_text_parse_int("", &value));
    CHECK(!muse_text_parse_int("-", &value));
    CHECK(!muse_text_parse_int("12a", &value));
    CHECK(!muse_text_parse_int(" 12", &value));
    CHECK(!muse_text_parse_int("99999999999999999999", &value));
}

MUSE_TEST(utf8_strict)
{
    u32 cp = 0;
    const u8 ascii[1] = { 'A' };
    CHECK_EQ(muse_utf8_decode(ascii, 1, &cp), 1);
    CHECK_EQ(cp, 'A');
    const u8 enye[2] = { 0xC3, 0xB1 };
    CHECK_EQ(muse_utf8_decode(enye, 2, &cp), 2);
    CHECK_EQ(cp, 0xF1);
    const u8 kana[3] = { 0xE3, 0x81, 0x82 };
    CHECK_EQ(muse_utf8_decode(kana, 3, &cp), 3);
    CHECK_EQ(cp, 0x3042);
    const u8 astral[4] = { 0xF0, 0x9F, 0x8E, 0xB5 };
    CHECK_EQ(muse_utf8_decode(astral, 4, &cp), 4);
    CHECK_EQ(cp, 0x1F3B5);
    const u8 overlong[2] = { 0xC0, 0x80 };
    CHECK_EQ(muse_utf8_decode(overlong, 2, &cp), 0);
    const u8 surrogate[3] = { 0xED, 0xA0, 0x80 };
    CHECK_EQ(muse_utf8_decode(surrogate, 3, &cp), 0);
    const u8 too_big[4] = { 0xF4, 0x90, 0x80, 0x80 };
    CHECK_EQ(muse_utf8_decode(too_big, 4, &cp), 0);
    CHECK_EQ(muse_utf8_decode(kana, 2, &cp), 0);            // cortado
    const u8 stray[1] = { 0x80 };
    CHECK_EQ(muse_utf8_decode(stray, 1, &cp), 0);
    const u8 bad_tail[2] = { 0xC3, 0x41 };
    CHECK_EQ(muse_utf8_decode(bad_tail, 2, &cp), 0);
    CHECK(muse_utf8_valid(kana, 3));
    CHECK(!muse_utf8_valid(kana, 2));
    CHECK(muse_utf8_valid(kana, 0));
}

MUSE_TEST(clock_frames_to_us_is_exact)
{
    CHECK_EQ(muse_clock_frames_to_us(48000, 0), 0);
    CHECK_EQ(muse_clock_frames_to_us(48000, 48000), 1000000);
    CHECK_EQ(muse_clock_frames_to_us(48000, 1), 20);          // 20,83 hacia abajo
    CHECK_EQ(muse_clock_frames_to_us(48000, 256), 5333);
    // Diez horas de audio no desbordan.
    CHECK_EQ(muse_clock_frames_to_us(48000, (u64)48000 * 36000 + 24000), 36000500000ll);
}

// Dispositivo simulado: publica el contador a saltos de `block` frames.
static u64 device_frames(u64 elapsed_us, u32 block)
{
    return elapsed_us * 48000u / 1000000u / block * block;
}

static void check_clock(u32 block, u32 frame_us)
{
    MuseClock clock;
    const u64 start = 5000000;
    const s64 block_us = (s64)block * 1000000 / 48000;
    s64 previous = 0;
    s64 worst = 0;
    s64 settled_high = 0;
    s64 roughest = 0;
    muse_clock_reset(&clock, 48000);
    CHECK_EQ(muse_clock_audio_us(&clock, start), 0);          // parado devuelve 0
    for (u32 frame = 1; frame < 4000; ++frame) {
        u64 wall = start + (u64)frame * frame_us;
        muse_clock_observe(&clock, wall, device_frames(wall - start, block));
        if (!clock.running) {
            continue;
        }
        s64 audio = muse_clock_audio_us(&clock, wall);
        s64 error = (s64)(wall - start) - audio;
        s64 uneven = (audio - previous) - (s64)frame_us;
        CHECK(audio >= previous);                           // nunca retrocede
        previous = audio;
        // La estimación nunca se adelanta al audio real más que el redondeo a frames.
        CHECK(error >= -21);
        if (error > worst) {
            worst = error;
        }
        if (frame > 200) {
            if (error > settled_high) {
                settled_high = error;
            }
            if (uneven < 0) {
                uneven = -uneven;
            }
            if (uneven > roughest) {
                roughest = uneven;
            }
        }
    }
    // El error nunca pasa de un bloque del dispositivo.
    CHECK(worst <= block_us + 21);
    // Una vez asentado queda un sesgo pequeño (menor que un bloque y que un fotograma),
    // que absorbe el ajuste de desfase, y el tiempo avanza a ritmo constante: cada
    // fotograma dura lo mismo en tiempo de canción, sin saltos ni parones.
    if (settled_high > 1700 || roughest > 60) {
        printf("  bloque %u, fotograma %u us: error estable %lld us, irregularidad %lld us\n", block,
               frame_us, (long long)settled_high, (long long)roughest);
    }
    CHECK(settled_high <= 1700);
    CHECK(roughest <= 60);
}

MUSE_TEST(clock_tracks_block_device)
{
    check_clock(256, 16667);
    check_clock(256, 33333);
    check_clock(256, 6944);
    check_clock(480, 16667);
    check_clock(480, 8333);
    check_clock(1024, 16667);
}

// Dispositivo que se queda sin datos: a los `stall_at` microsegundos deja de
// reproducir durante `stall` y después sigue por donde iba.
static u64 stalled_audio_us(u64 elapsed_us, u64 stall_at, u64 stall)
{
    if (elapsed_us <= stall_at) {
        return elapsed_us;
    }
    return elapsed_us < stall_at + stall ? stall_at : elapsed_us - stall;
}

static void check_stall(u32 block, u32 frame_us, u32 stall_us)
{
    MuseClock clock;
    const u64 start = 5000000;
    const u64 stall_at = 5000000;
    const s64 block_us = (s64)block * 1000000 / 48000;
    s64 previous = 0;
    u32 ahead_frames = 0;
    s64 late_worst = 0;
    muse_clock_reset(&clock, 48000);
    for (u32 frame = 1; (u64)frame * frame_us < 9000000; ++frame) {
        u64 wall = start + (u64)frame * frame_us;
        u64 elapsed = wall - start;
        u64 real = stalled_audio_us(elapsed, stall_at, stall_us);
        muse_clock_observe(&clock, wall, real * 48000u / 1000000u / block * block);
        s64 audio = muse_clock_audio_us(&clock, wall);
        s64 ahead = audio - (s64)real;                      // positivo: el reloj va por delante
        CHECK(audio >= previous);
        previous = audio;
        if (elapsed <= stall_at) {
            CHECK(ahead <= 21);
        } else if (elapsed >= stall_at + stall_us && ahead > 5000) {
            ahead_frames += 1;
        }
        if (elapsed > stall_at + stall_us + 1500000) {
            // Pasado el parón el reloj vuelve a seguir al audio como al principio.
            CHECK(ahead <= 21);
            if (-ahead > late_worst) {
                late_worst = -ahead;
            }
        }
    }
    // Tras el parón el reloj va por delante lo que duró el parón. Tiene que darse
    // cuenta con unas pocas lecturas, no cuando se vacíe la ventana entera (más de 1 s).
    if ((u64)ahead_frames * frame_us > (u64)stall_us + 250000u) {
        printf("  bloque %u, fotograma %u us, paron %u us: %u fotogramas por delante del audio\n",
               block, frame_us, stall_us, ahead_frames);
    }
    CHECK((u64)ahead_frames * frame_us <= (u64)stall_us + 250000u);
    CHECK(late_worst <= block_us + 21);
}

MUSE_TEST(clock_recovers_from_a_device_stall)
{
    check_stall(480, 16667, 150000);
    check_stall(480, 16667, 60000);
    check_stall(480, 16667, 200000);
    check_stall(256, 16667, 60000);
    check_stall(1024, 16667, 150000);
    check_stall(480, 6944, 150000);
}

MUSE_TEST(clock_stays_steady_with_large_device_blocks)
{
    // Con bloques de 43 y 85 ms el contador da saltos mayores que MUSE_CLOCK_SNAP_US.
    // Eso no es un parón: el tiempo de canción tiene que seguir avanzando a ritmo constante.
    // A 24 fotogramas por segundo el periodo del fotograma casi coincide con el del
    // bloque de 2048 y muchas lecturas seguidas llegan tarde: tampoco es un parón.
    const u32 blocks[2] = { 2048, 4096 };
    const u32 frame_us[2] = { 16667, 41667 };
    for (int b = 0; b < 2; ++b) {
        for (int f = 0; f < 2; ++f) {
            MuseClock clock;
            const u64 start = 5000000;
            s64 previous = 0;
            s64 roughest = 0;
            muse_clock_reset(&clock, 48000);
            for (u32 frame = 1; frame < 20000; ++frame) {
                u64 wall = start + (u64)frame * frame_us[f];
                muse_clock_observe(&clock, wall, device_frames(wall - start, blocks[b]));
                s64 audio = muse_clock_audio_us(&clock, wall);
                s64 uneven = (audio - previous) - (s64)frame_us[f];
                CHECK(audio - (s64)(wall - start) <= 21);
                previous = audio;
                if (frame > 400) {
                    if (uneven < 0) {
                        uneven = -uneven;
                    }
                    if (uneven > roughest) {
                        roughest = uneven;
                    }
                }
            }
            if (roughest > 700) {
                printf("  bloque %u, fotograma %u us: irregularidad %lld us\n", blocks[b], frame_us[f],
                    (long long)roughest);
            }
            CHECK(roughest <= 700);
        }
    }
}

MUSE_TEST(clock_discards_a_late_reading)
{
    // El bucle lee primero el contador y después el reloj de pared. Si el hilo se
    // retrasa 15 ms entre las dos llamadas, la lectura llega tarde: su desfase es
    // menor que el real y el reloj la descarta sin moverse.
    MuseClock clock;
    const u64 start = 5000000;
    s64 previous = 0;
    muse_clock_reset(&clock, 48000);
    for (u32 frame = 1; frame < 1200; ++frame) {
        u64 counter_at = start + (u64)frame * 16667;
        u64 wall = counter_at + (frame == 300 ? 15000u : 0u);
        muse_clock_observe(&clock, wall, device_frames(counter_at - start, 480));
        s64 audio = muse_clock_audio_us(&clock, wall);
        s64 error = (s64)(wall - start) - audio;            // positivo: el reloj va por detrás
        CHECK(audio >= previous);
        previous = audio;
        CHECK(error >= -21);
        if (frame > 200) {
            CHECK(error <= 1700);
        }
    }
}

MUSE_TEST(clock_follows_device_drift)
{
    // Un dispositivo 300 ppm más lento que el reloj de pared: la estimación lo sigue
    // en vez de alejarse durante toda la canción.
    MuseClock clock;
    muse_clock_reset(&clock, 48000);
    s64 worst = 0;
    for (u32 frame = 1; frame < 18000; ++frame) {           // cinco minutos
        u64 wall = (u64)frame * 16667;
        u64 device_us = wall - wall * 3 / 10000;
        muse_clock_observe(&clock, wall, device_frames(device_us, 256));
        s64 error = (s64)device_us - muse_clock_audio_us(&clock, wall);
        if (frame > 200 && (error < 0 ? -error : error) > worst) {
            worst = error < 0 ? -error : error;
        }
    }
    CHECK(worst <= 2000);
}

MUSE_TEST(clock_maps_past_input_stamps)
{
    MuseClock clock;
    muse_clock_reset(&clock, 48000);
    CHECK_EQ(muse_clock_audio_us_at(&clock, 123), 0);
    for (u32 frame = 1; frame < 200; ++frame) {
        u64 wall = 1000000 + (u64)frame * 16667;
        muse_clock_observe(&clock, wall, device_frames(wall - 1000000, 256));
        muse_clock_audio_us(&clock, wall);
    }
    // Una marca de hace 10 ms se traduce a 10 ms antes, aunque el reloj ya haya pasado.
    u64 now = 1000000 + 199ull * 16667;
    s64 at_now = muse_clock_audio_us_at(&clock, now);
    CHECK_EQ(at_now - muse_clock_audio_us_at(&clock, now - 10000), 10000);
    CHECK_EQ(muse_clock_audio_us_at(&clock, 0), 0);           // antes del inicio no hay negativos
}

MUSE_TEST(draw_list_and_font)
{
    PlatRect storage[64];
    MuseDrawList list;
    muse_draw_init(&list, storage, 64);
    muse_draw_rect(&list, 1.0f, 2.0f, 3.0f, 4.0f, 0x11223344u);
    CHECK_EQ(list.count, 1);
    CHECK_EQ(storage[0].rgba, 0x11223344u);
    CHECK_EQ(storage[0].texture, 0);
    muse_draw_rect(&list, 0.0f, 0.0f, 0.0f, 5.0f, 0xFFFFFFFFu);     // vacío: no se añade
    CHECK_EQ(list.count, 1);
    muse_draw_image(&list, 0.0f, 0.0f, 8.0f, 8.0f, 3);
    CHECK_EQ(storage[1].texture, 3);
    muse_draw_reset(&list);
    CHECK_EQ(list.count, 0);

    // "I" son tres tramos: barra, cinco puntos del palo y barra.
    float width = muse_draw_text(&list, 10.0f, 20.0f, 2.0f, 0xFFFFFFFFu, "I");
    CHECK_EQ(list.count, 7);
    CHECK(width == 12.0f);
    CHECK(storage[0].x == 12.0f && storage[0].y == 20.0f && storage[0].w == 6.0f);
    CHECK(muse_draw_text_width("AB", 2.0f) == 22.0f);
    CHECK(muse_draw_text_width("", 2.0f) == 0.0f);
    // Minúsculas y acentos usan la letra base; lo desconocido es un recuadro.
    CHECK_EQ(muse_draw_text_drawable("Canci\xC3\xB3n 1"), 8);
    CHECK_EQ(muse_draw_text_drawable("\xE3\x81\x82\xE3\x81\x84"), 0);
    CHECK_EQ(muse_draw_text_drawable("\xFF\xFE"), 0);
    CHECK(muse_draw_text_width("\xE3\x81\x82", 1.0f) == 5.0f);     // un carácter, no tres

    // Texto con ancho máximo: lo que cabe sale igual; lo que no, se corta y acaba en "...".
    muse_draw_reset(&list);
    CHECK(muse_draw_text_fit(&list, 0.0f, 0.0f, 2.0f, 0xFFFFFFFFu, "I", 100.0f) == 12.0f);
    CHECK_EQ(list.count, 7);
    muse_draw_reset(&list);
    CHECK(muse_draw_text_fit(&list, 0.0f, 0.0f, 2.0f, 0xFFFFFFFFu, "III", 34.0f) == 36.0f);
    CHECK_EQ(list.count, 21);                                     // 34 puntos: caben justo los tres
    muse_draw_reset(&list);
    // En 46 puntos caben cuatro caracteres: uno del texto y los tres puntos (dos tramos cada uno).
    float cut = muse_draw_text_fit(&list, 10.0f, 0.0f, 2.0f, 0xFFFFFFFFu, "IIIIIIII", 46.0f);
    CHECK(cut == 48.0f);
    CHECK_EQ(list.count, 7 + 3 * 2);
    float right = 0.0f;
    for (u32 i = 0; i < list.count; ++i) {
        if (storage[i].x + storage[i].w > right) {
            right = storage[i].x + storage[i].w;
        }
    }
    CHECK(right <= 10.0f + 46.0f);
    muse_draw_reset(&list);
    // Un carácter de varios bytes cuenta como uno y no se parte por la mitad.
    muse_draw_text_fit(&list, 0.0f, 0.0f, 1.0f, 0xFFFFFFFFu, "\xC3\x91\xC3\x91\xC3\x91\xC3\x91\xC3\x91", 23.0f);
    u32 tildes = 0;
    for (u32 i = 0; i < list.count; ++i) {
        tildes += storage[i].y < 0.0f ? 1u : 0u;
    }
    CHECK_EQ(tildes, 1);                                          // una eñe y "..."
    muse_draw_reset(&list);
    CHECK(muse_draw_text_fit(&list, 0.0f, 0.0f, 2.0f, 0xFFFFFFFFu, "IIII", 0.0f) == 0.0f);
    CHECK(muse_draw_text_fit(&list, 0.0f, 0.0f, 2.0f, 0xFFFFFFFFu, "IIII", 11.0f) == 12.0f);
    CHECK_EQ(list.count, 2);                                      // solo cabe un punto

    // La lista llena descarta y lo cuenta, sin escribir fuera.
    muse_draw_reset(&list);
    for (int i = 0; i < 70; ++i) {
        muse_draw_rect(&list, 0.0f, 0.0f, 1.0f, 1.0f, 0xFFu);
    }
    CHECK_EQ(list.count, 64);
    CHECK_EQ(list.dropped, 6);
    CHECK_EQ(muse_color_alpha(0x11223344u, 0x80u), 0x11223380u);
}

MUSE_TEST(dxt_decoder)
{
    // DXT1, un bloque: c0 rojo puro, c1 azul puro, índices 0,1,2,3 en la primera fila.
    const u8 dxt1[8] = { 0x00, 0xF8, 0x1F, 0x00, 0xE4, 0x00, 0x00, 0x00 };
    PlatTextureDesc desc;
    desc.width = 4;
    desc.height = 4;
    desc.format = PLAT_TEXTURE_DXT1;
    desc.flags = 0;
    desc.data = dxt1;
    desc.size = 8;
    u8* pixels = plat_dxt_decode(&desc);
    CHECK(pixels != 0);
    if (pixels != 0) {
        CHECK(pixels[0] == 255 && pixels[1] == 0 && pixels[2] == 0 && pixels[3] == 255);
        CHECK(pixels[4] == 0 && pixels[5] == 0 && pixels[6] == 255);
        CHECK(pixels[8] == 170 && pixels[10] == 85);        // 2/3 rojo + 1/3 azul
        CHECK(pixels[12] == 85 && pixels[14] == 170);
        CHECK(pixels[16] == 255 && pixels[18] == 0);        // segunda fila: índice 0
        plat_mem_free(pixels);
    }
    // DXT5: alfa 255 y 0 con índices 0 y 1, color blanco.
    const u8 dxt5[16] = { 0xFF, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00,
                          0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00 };
    desc.format = PLAT_TEXTURE_DXT5;
    desc.data = dxt5;
    desc.size = 16;
    pixels = plat_dxt_decode(&desc);
    CHECK(pixels != 0);
    if (pixels != 0) {
        CHECK(pixels[0] == 255 && pixels[3] == 255);
        CHECK_EQ(pixels[7], 0);                             // segundo píxel: índice 1 = alfa 0
        CHECK_EQ(pixels[11], 255);
        plat_mem_free(pixels);
    }
    // Con las palabras de 16 bits invertidas sale la misma imagen.
    u8 swapped[16];
    for (int i = 0; i < 16; i += 2) {
        swapped[i] = dxt5[i + 1];
        swapped[i + 1] = dxt5[i];
    }
    desc.data = swapped;
    desc.flags = PLAT_TEXTURE_SWAP16;
    pixels = plat_dxt_decode(&desc);
    CHECK(pixels != 0);
    if (pixels != 0) {
        CHECK(pixels[0] == 255 && pixels[3] == 255 && pixels[7] == 0);
        plat_mem_free(pixels);
    }
    // Tamaño que no cuadra con el formato: se rechaza.
    desc.size = 15;
    CHECK(plat_dxt_decode(&desc) == 0);
    desc.size = 16;
    desc.width = 6;
    CHECK(plat_dxt_decode(&desc) == 0);
}
