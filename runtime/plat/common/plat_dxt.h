// Decodificador DXT1 y DXT5 a RGBA de 8 bits, para backends sin GPU que lo haga.
#ifndef PLAT_DXT_H
#define PLAT_DXT_H

#include "../plat.h"

// Devuelve un bloque de width * height * 4 bytes (R, G, B, A) reservado con
// plat_mem_alloc, o 0 si el formato o el tamaño no cuadran.
u8* plat_dxt_decode(const PlatTextureDesc* desc);
// Copia los datos deshaciendo la inversión de palabras de 16 bits si la traen.
void plat_dxt_standard_order(const PlatTextureDesc* desc, u8* dst);

#endif
