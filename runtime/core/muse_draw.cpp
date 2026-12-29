#include "muse_draw.h"

#include "muse_text.h"

enum {
    GLYPH_ROWS = 7,
    GLYPH_COLUMNS = 5,
    GLYPH_ADVANCE = 6,
    FIRST_GLYPH = 32,
    LAST_GLYPH = 95
};

// Tipo de letra de matriz de 5x7. Cada fila es un byte; el bit 4 es la columna izquierda.
static const u8 GLYPHS[LAST_GLYPH - FIRST_GLYPH + 1][GLYPH_ROWS] = {
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },   // espacio
    { 0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04 },   // !
    { 0x0A, 0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00 },   // "
    { 0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A },   // #
    { 0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04 },   // $
    { 0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03 },   // %
    { 0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D },   // &
    { 0x04, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00 },   // '
    { 0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02 },   // (
    { 0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08 },   // )
    { 0x00, 0x04, 0x15, 0x0E, 0x15, 0x04, 0x00 },   // *
    { 0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00 },   // +
    { 0x00, 0x00, 0x00, 0x00, 0x0C, 0x04, 0x08 },   // ,
    { 0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00 },   // -
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C },   // .
    { 0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x00 },   // /
    { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E },   // 0
    { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E },   // 1
    { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F },   // 2
    { 0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E },   // 3
    { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 },   // 4
    { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E },   // 5
    { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E },   // 6
    { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 },   // 7
    { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E },   // 8
    { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C },   // 9
    { 0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00 },   // :
    { 0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x04, 0x08 },   // ;
    { 0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02 },   // <
    { 0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00 },   // =
    { 0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08 },   // >
    { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04 },   // ?
    { 0x0E, 0x11, 0x01, 0x0D, 0x15, 0x15, 0x0E },   // @
    { 0x0E, 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11 },   // A
    { 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E },   // B
    { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E },   // C
    { 0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C },   // D
    { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F },   // E
    { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 },   // F
    { 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F },   // G
    { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 },   // H
    { 0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E },   // I
    { 0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C },   // J
    { 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11 },   // K
    { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F },   // L
    { 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 },   // M
    { 0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11 },   // N
    { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E },   // O
    { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 },   // P
    { 0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D },   // Q
    { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 },   // R
    { 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E },   // S
    { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 },   // T
    { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E },   // U
    { 0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04 },   // V
    { 0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A },   // W
    { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 },   // X
    { 0x11, 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04 },   // Y
    { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F },   // Z
    { 0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E },   // [
    { 0x00, 0x10, 0x08, 0x04, 0x02, 0x01, 0x00 },   // barra inversa
    { 0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E },   // ]
    { 0x04, 0x0A, 0x11, 0x00, 0x00, 0x00, 0x00 },   // ^
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F }    // _
};

// Carácter sin glifo: un recuadro.
static const u8 GLYPH_BOX[GLYPH_ROWS] = { 0x1F, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1F };

enum {
    MARK_NONE = 0,
    MARK_FLIP = 1,    // glifo dado la vuelta (signos de apertura)
    MARK_TILDE = 2    // virgulilla encima (eñe)
};

// Traduce un código Unicode a un glifo ASCII de la tabla y una marca opcional.
static const u8* glyph_for(u32 codepoint, int* mark)
{
    u32 ascii = 0;
    *mark = MARK_NONE;
    if (codepoint >= 'a' && codepoint <= 'z') {
        ascii = codepoint - 'a' + 'A';
    } else if (codepoint >= FIRST_GLYPH && codepoint <= LAST_GLYPH) {
        ascii = codepoint;
    } else if (codepoint == '{') {
        ascii = '(';
    } else if (codepoint == '}') {
        ascii = ')';
    } else if (codepoint == '|') {
        ascii = 'I';
    } else if (codepoint == '~') {
        ascii = '-';
    } else if (codepoint == '`') {
        ascii = '\'';
    } else if (codepoint == 0xA1u) {
        ascii = '!';
        *mark = MARK_FLIP;
    } else if (codepoint == 0xBFu) {
        ascii = '?';
        *mark = MARK_FLIP;
    } else if (codepoint == 0xD1u || codepoint == 0xF1u) {
        ascii = 'N';
        *mark = MARK_TILDE;
    } else if (codepoint >= 0xC0u && codepoint <= 0xFFu) {
        // Letras latinas con acento: se dibuja la letra base.
        static const char BASE[65] =
            "AAAAAAACEEEEIIIIDNOOOOO*OUUUUYPSAAAAAAACEEEEIIIIDNOOOOO/OUUUUYPY";
        ascii = (u32)BASE[codepoint - 0xC0u];
    }
    if (ascii == 0) {
        return GLYPH_BOX;
    }
    return GLYPHS[ascii - FIRST_GLYPH];
}

void muse_draw_init(MuseDrawList* list, PlatRect* storage, u32 capacity)
{
    list->rects = storage;
    list->capacity = capacity;
    list->count = 0;
    list->dropped = 0;
}

void muse_draw_reset(MuseDrawList* list)
{
    list->count = 0;
    list->dropped = 0;
}

static void push(MuseDrawList* list, float x, float y, float w, float h, u32 rgba, u32 texture)
{
    PlatRect* rect;
    if (w <= 0.0f || h <= 0.0f) {
        return;
    }
    if (list->count >= list->capacity) {
        list->dropped += 1;
        return;
    }
    rect = &list->rects[list->count++];
    rect->x = x;
    rect->y = y;
    rect->w = w;
    rect->h = h;
    rect->rgba = rgba;
    rect->texture = texture;
}

void muse_draw_rect(MuseDrawList* list, float x, float y, float w, float h, u32 rgba)
{
    push(list, x, y, w, h, rgba, 0);
}

void muse_draw_frame(MuseDrawList* list, float x, float y, float w, float h, float t, u32 rgba)
{
    push(list, x, y, w, t, rgba, 0);
    push(list, x, y + h - t, w, t, rgba, 0);
    push(list, x, y + t, t, h - 2.0f * t, rgba, 0);
    push(list, x + w - t, y + t, t, h - 2.0f * t, rgba, 0);
}

void muse_draw_image(MuseDrawList* list, float x, float y, float w, float h, u32 texture)
{
    push(list, x, y, w, h, 0xFFFFFFFFu, texture);
}

// Caracteres del texto; un byte que no es UTF-8 válido cuenta como uno.
static u32 count_glyphs(const char* text)
{
    const u8* bytes = (const u8*)text;
    u32 size = muse_text_length(text);
    u32 pos = 0;
    u32 glyphs = 0;
    while (pos < size) {
        u32 codepoint = 0;
        u32 step = muse_utf8_decode(bytes + pos, size - pos, &codepoint);
        pos += step != 0 ? step : 1u;
        glyphs += 1;
    }
    return glyphs;
}

float muse_draw_text_width(const char* text, float scale)
{
    u32 glyphs = count_glyphs(text);
    if (glyphs == 0) {
        return 0.0f;
    }
    return (float)(glyphs * GLYPH_ADVANCE - 1) * scale;
}

u32 muse_draw_text_drawable(const char* text)
{
    const u8* bytes = (const u8*)text;
    u32 size = muse_text_length(text);
    u32 pos = 0;
    u32 drawable = 0;
    while (pos < size) {
        u32 codepoint = 0xFFFDu;
        int mark = MARK_NONE;
        u32 step = muse_utf8_decode(bytes + pos, size - pos, &codepoint);
        if (step == 0) {
            step = 1;
            codepoint = 0xFFFDu;
        }
        pos += step;
        if (codepoint != ' ' && glyph_for(codepoint, &mark) != GLYPH_BOX) {
            drawable += 1;
        }
    }
    return drawable;
}

// Dibuja como mucho `max_glyphs` caracteres. Devuelve el avance de la pluma.
static float draw_glyphs(MuseDrawList* list, float x, float y, float scale, u32 rgba, const char* text,
                         u32 max_glyphs)
{
    const u8* bytes = (const u8*)text;
    u32 size = muse_text_length(text);
    u32 pos = 0;
    u32 drawn = 0;
    float pen = x;
    while (pos < size && drawn < max_glyphs) {
        u32 codepoint = 0xFFFDu;
        u32 step = muse_utf8_decode(bytes + pos, size - pos, &codepoint);
        const u8* glyph;
        int mark = MARK_NONE;
        int row;
        if (step == 0) {
            step = 1;
            codepoint = 0xFFFDu;
        }
        pos += step;
        glyph = glyph_for(codepoint, &mark);
        for (row = 0; row < GLYPH_ROWS; ++row) {
            u32 bits = glyph[mark == MARK_FLIP ? GLYPH_ROWS - 1 - row : row];
            int column = 0;
            // Los puntos seguidos de una fila salen como un solo rectángulo.
            while (column < GLYPH_COLUMNS) {
                int start;
                while (column < GLYPH_COLUMNS && (bits & (0x10u >> column)) == 0) {
                    ++column;
                }
                start = column;
                while (column < GLYPH_COLUMNS && (bits & (0x10u >> column)) != 0) {
                    ++column;
                }
                if (column > start) {
                    push(list, pen + (float)start * scale, y + (float)row * scale,
                         (float)(column - start) * scale, scale, rgba, 0);
                }
            }
        }
        if (mark == MARK_TILDE) {
            push(list, pen + scale, y - 2.0f * scale, 3.0f * scale, scale, rgba, 0);
        }
        pen += (float)GLYPH_ADVANCE * scale;
        drawn += 1;
    }
    return pen - x;
}

float muse_draw_text(MuseDrawList* list, float x, float y, float scale, u32 rgba, const char* text)
{
    return draw_glyphs(list, x, y, scale, rgba, text, 0xFFFFFFFFu);
}

float muse_draw_text_fit(MuseDrawList* list, float x, float y, float scale, u32 rgba, const char* text,
                       float max_width)
{
    u32 glyphs = count_glyphs(text);
    u32 room = 0;
    u32 kept;
    float pen;
    // Caben n caracteres si (n * avance - 1) puntos no pasan del ancho.
    if (scale > 0.0f && max_width > 0.0f) {
        float fits = (max_width / scale + 1.0f) / (float)GLYPH_ADVANCE;
        room = fits < 100000.0f ? (u32)fits : 100000u;
    }
    if (glyphs <= room) {
        return draw_glyphs(list, x, y, scale, rgba, text, glyphs);
    }
    // No cabe: los tres últimos huecos son para los puntos suspensivos.
    kept = room > 3 ? room - 3 : 0;
    pen = draw_glyphs(list, x, y, scale, rgba, text, kept);
    pen += draw_glyphs(list, x + pen, y, scale, rgba, "...", room < 3 ? room : 3u);
    return pen;
}

void muse_draw_text_centered(MuseDrawList* list, float cx, float y, float scale, u32 rgba,
                           const char* text)
{
    muse_draw_text(list, cx - muse_draw_text_width(text, scale) * 0.5f, y, scale, rgba, text);
}

u32 muse_color_alpha(u32 rgba, u32 alpha)
{
    return (rgba & 0xFFFFFF00u) | (alpha & 0xFFu);
}
