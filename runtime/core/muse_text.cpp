#include "muse_text.h"

u32 muse_text_length(const char* text)
{
    u32 n = 0;
    while (text[n] != 0) {
        ++n;
    }
    return n;
}

int muse_text_equal(const char* a, const char* b)
{
    u32 i = 0;
    while (a[i] != 0 && a[i] == b[i]) {
        ++i;
    }
    return a[i] == b[i];
}

void muse_text_copy(char* dst, u32 capacity, const char* src)
{
    if (capacity == 0) {
        return;
    }
    dst[0] = 0;
    muse_text_append(dst, capacity, src);
}

void muse_text_append(char* dst, u32 capacity, const char* src)
{
    u32 n;
    u32 i = 0;
    if (capacity == 0) {
        return;
    }
    n = muse_text_length(dst);
    while (src[i] != 0 && n + 1 < capacity) {
        dst[n++] = src[i++];
    }
    dst[n] = 0;
}

static void append_digits(char* dst, u32 capacity, u64 value, u32 min_digits)
{
    char digits[24];
    char out[24];
    u32 count = 0;
    u32 i;
    do {
        digits[count++] = (char)('0' + (char)(value % 10u));
        value /= 10u;
    } while (value != 0 && count < 20);
    while (count < min_digits && count < 20) {
        digits[count++] = '0';
    }
    for (i = 0; i < count; ++i) {
        out[i] = digits[count - 1 - i];
    }
    out[count] = 0;
    muse_text_append(dst, capacity, out);
}

void muse_text_append_int(char* dst, u32 capacity, s64 value)
{
    u64 magnitude;
    if (value < 0) {
        muse_text_append(dst, capacity, "-");
        magnitude = (u64)(-(value + 1)) + 1u;
    } else {
        magnitude = (u64)value;
    }
    append_digits(dst, capacity, magnitude, 1);
}

void muse_text_append_padded(char* dst, u32 capacity, u32 value, u32 digits)
{
    append_digits(dst, capacity, value, digits);
}

void muse_text_append_fixed(char* dst, u32 capacity, s64 value, u32 decimals)
{
    u64 magnitude;
    u64 scale = 1;
    u32 i;
    if (value < 0) {
        muse_text_append(dst, capacity, "-");
        magnitude = (u64)(-(value + 1)) + 1u;
    } else {
        magnitude = (u64)value;
    }
    for (i = 0; i < decimals; ++i) {
        scale *= 10u;
    }
    append_digits(dst, capacity, magnitude / scale, 1);
    if (decimals != 0) {
        muse_text_append(dst, capacity, ".");
        append_digits(dst, capacity, magnitude % scale, decimals);
    }
}

int muse_text_parse_int(const char* text, s32* out)
{
    s64 value = 0;
    int negative = 0;
    u32 i = 0;
    if (text[0] == '-' || text[0] == '+') {
        negative = text[0] == '-';
        i = 1;
    }
    if (text[i] == 0) {
        return 0;
    }
    for (; text[i] != 0; ++i) {
        if (text[i] < '0' || text[i] > '9') {
            return 0;
        }
        value = value * 10 + (text[i] - '0');
        if (value > 2147483647) {
            return 0;
        }
    }
    *out = (s32)(negative ? -value : value);
    return 1;
}

u32 muse_utf8_decode(const u8* data, u32 size, u32* codepoint)
{
    u32 first;
    u32 need;
    u32 value;
    u32 minimum;
    u32 i;
    if (size == 0) {
        return 0;
    }
    first = data[0];
    if (first < 0x80u) {
        *codepoint = first;
        return 1;
    }
    if ((first & 0xE0u) == 0xC0u) {
        need = 1;
        value = first & 0x1Fu;
        minimum = 0x80u;
    } else if ((first & 0xF0u) == 0xE0u) {
        need = 2;
        value = first & 0x0Fu;
        minimum = 0x800u;
    } else if ((first & 0xF8u) == 0xF0u) {
        need = 3;
        value = first & 0x07u;
        minimum = 0x10000u;
    } else {
        return 0;
    }
    if (size < need + 1) {
        return 0;
    }
    for (i = 1; i <= need; ++i) {
        if ((data[i] & 0xC0u) != 0x80u) {
            return 0;
        }
        value = (value << 6) | (data[i] & 0x3Fu);
    }
    // Se rechazan las formas largas, los sustitutos y lo que pasa de U+10FFFF.
    if (value < minimum || value > 0x10FFFFu || (value >= 0xD800u && value <= 0xDFFFu)) {
        return 0;
    }
    *codepoint = value;
    return need + 1;
}

int muse_utf8_valid(const u8* data, u32 size)
{
    u32 pos = 0;
    u32 codepoint = 0;
    while (pos < size) {
        u32 step = muse_utf8_decode(data + pos, size - pos, &codepoint);
        if (step == 0) {
            return 0;
        }
        pos += step;
    }
    return 1;
}
