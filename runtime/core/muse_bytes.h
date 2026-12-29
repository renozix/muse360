// Lectura de enteros big-endian byte a byte.
//
// Todo dato de archivo pasa por estas funciones. No dependen del orden de bytes
// de la máquina ni hacen lecturas sin alinear, que en la consola provocan un fallo.
#ifndef MUSE_BYTES_H
#define MUSE_BYTES_H

#include "muse_types.h"

inline u16 muse_be16(const u8* p)
{
    return (u16)(((u32)p[0] << 8) | (u32)p[1]);
}

inline u32 muse_be32(const u8* p)
{
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3];
}

inline u64 muse_be64(const u8* p)
{
    return ((u64)muse_be32(p) << 32) | (u64)muse_be32(p + 4);
}

inline s16 muse_be16s(const u8* p)
{
    return (s16)muse_be16(p);
}

inline s32 muse_be32s(const u8* p)
{
    return (s32)muse_be32(p);
}

#endif
