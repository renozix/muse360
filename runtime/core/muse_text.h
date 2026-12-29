// Texto sin biblioteca de formato: copiar, añadir y escribir números.
//
// Todas las funciones terminan la cadena en cero y nunca escriben fuera de
// `capacity`. Si no cabe, el texto se corta.
#ifndef MUSE_TEXT_H
#define MUSE_TEXT_H

#include "muse_types.h"

u32 muse_text_length(const char* text);
int muse_text_equal(const char* a, const char* b);
void muse_text_copy(char* dst, u32 capacity, const char* src);
void muse_text_append(char* dst, u32 capacity, const char* src);
void muse_text_append_int(char* dst, u32 capacity, s64 value);
// Entero con ceros a la izquierda hasta `digits` cifras.
void muse_text_append_padded(char* dst, u32 capacity, u32 value, u32 digits);
// value / 10^decimals con `decimals` cifras decimales. Por ejemplo (12345, 2) da "123.45".
void muse_text_append_fixed(char* dst, u32 capacity, s64 value, u32 decimals);
// Lee un entero decimal con signo opcional. Devuelve 0 si el texto no es un entero.
int muse_text_parse_int(const char* text, s32* out);

// Decodifica un carácter UTF-8 de `data`. Devuelve los bytes que ocupa y deja el
// código en `codepoint`, o devuelve 0 si la secuencia no es UTF-8 válido.
u32 muse_utf8_decode(const u8* data, u32 size, u32* codepoint);
// 1 si los `size` bytes son UTF-8 válido.
int muse_utf8_valid(const u8* data, u32 size);

#endif
