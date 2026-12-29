// CRC32 de zlib (polinomio 0xEDB88320), el que usa el pack.
#ifndef MUSE_CRC32_H
#define MUSE_CRC32_H

#include "muse_types.h"

// Empieza con crc = 0 y encadena llamadas para calcularlo por bloques.
u32 muse_crc32(u32 crc, const u8* data, u32 size);

#endif
