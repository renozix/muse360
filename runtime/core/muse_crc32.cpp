#include "muse_crc32.h"

// Tabla por nibbles: 16 entradas constantes. No necesita inicialización en
// tiempo de ejecución, así que se puede usar desde cualquier hilo.
static const u32 MUSE_CRC_NIBBLE[16] = {
    0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu,
    0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
    0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu,
    0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu
};

u32 muse_crc32(u32 crc, const u8* data, u32 size)
{
    u32 i;
    crc = ~crc;
    for (i = 0; i < size; ++i) {
        crc ^= data[i];
        crc = MUSE_CRC_NIBBLE[crc & 15u] ^ (crc >> 4);
        crc = MUSE_CRC_NIBBLE[crc & 15u] ^ (crc >> 4);
    }
    return ~crc;
}
