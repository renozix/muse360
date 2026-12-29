#include "plat_dxt.h"

void plat_dxt_standard_order(const PlatTextureDesc* desc, u8* dst)
{
    u32 i;
    if ((desc->flags & PLAT_TEXTURE_SWAP16) != 0) {
        for (i = 0; i + 1 < desc->size; i += 2) {
            dst[i] = desc->data[i + 1];
            dst[i + 1] = desc->data[i];
        }
        if ((desc->size & 1u) != 0) {
            dst[desc->size - 1] = desc->data[desc->size - 1];
        }
    } else {
        for (i = 0; i < desc->size; ++i) {
            dst[i] = desc->data[i];
        }
    }
}

static void color565(u32 value, u8* rgb)
{
    u32 r = (value >> 11) & 31u;
    u32 g = (value >> 5) & 63u;
    u32 b = value & 31u;
    rgb[0] = (u8)((r << 3) | (r >> 2));
    rgb[1] = (u8)((g << 2) | (g >> 4));
    rgb[2] = (u8)((b << 3) | (b >> 2));
}

// Bloque de color de 8 bytes. `four_colors` fuerza el modo de cuatro colores (DXT5).
static void color_block(const u8* block, int four_colors, u8 out[16][4])
{
    u8 palette[4][4];
    u32 c0 = (u32)block[0] | ((u32)block[1] << 8);
    u32 c1 = (u32)block[2] | ((u32)block[3] << 8);
    u32 bits = (u32)block[4] | ((u32)block[5] << 8) | ((u32)block[6] << 16) | ((u32)block[7] << 24);
    int i;
    int k;
    color565(c0, palette[0]);
    color565(c1, palette[1]);
    palette[0][3] = 255;
    palette[1][3] = 255;
    palette[2][3] = 255;
    palette[3][3] = 255;
    for (k = 0; k < 3; ++k) {
        if (four_colors || c0 > c1) {
            palette[2][k] = (u8)((2u * palette[0][k] + palette[1][k]) / 3u);
            palette[3][k] = (u8)((palette[0][k] + 2u * palette[1][k]) / 3u);
        } else {
            palette[2][k] = (u8)((palette[0][k] + palette[1][k]) / 2u);
            palette[3][k] = 0;
        }
    }
    if (!four_colors && c0 <= c1) {
        palette[3][3] = 0;
    }
    for (i = 0; i < 16; ++i) {
        u32 index = (bits >> (2 * i)) & 3u;
        for (k = 0; k < 4; ++k) {
            out[i][k] = palette[index][k];
        }
    }
}

static void alpha_block(const u8* block, u8 out[16])
{
    u32 a0 = block[0];
    u32 a1 = block[1];
    u32 table[8];
    u64 bits = 0;
    int i;
    table[0] = a0;
    table[1] = a1;
    if (a0 > a1) {
        for (i = 1; i < 7; ++i) {
            table[i + 1] = ((7u - (u32)i) * a0 + (u32)i * a1) / 7u;
        }
    } else {
        for (i = 1; i < 5; ++i) {
            table[i + 1] = ((5u - (u32)i) * a0 + (u32)i * a1) / 5u;
        }
        table[6] = 0;
        table[7] = 255;
    }
    for (i = 0; i < 6; ++i) {
        bits |= (u64)block[2 + i] << (8 * i);
    }
    for (i = 0; i < 16; ++i) {
        out[i] = (u8)table[(u32)(bits >> (3 * i)) & 7u];
    }
}

u8* plat_dxt_decode(const PlatTextureDesc* desc)
{
    u32 block_bytes = desc->format == PLAT_TEXTURE_DXT5 ? 16u : 8u;
    u32 blocks_x = desc->width / 4u;
    u32 blocks_y = desc->height / 4u;
    u8* ordered;
    u8* pixels;
    u32 bx;
    u32 by;
    if ((desc->format != PLAT_TEXTURE_DXT1 && desc->format != PLAT_TEXTURE_DXT5)
        || (desc->width & 3u) != 0 || (desc->height & 3u) != 0 || blocks_x == 0 || blocks_y == 0
        || desc->size != blocks_x * blocks_y * block_bytes) {
        return 0;
    }
    ordered = (u8*)plat_mem_alloc(desc->size);
    pixels = (u8*)plat_mem_alloc((u32)desc->width * desc->height * 4u);
    if (ordered == 0 || pixels == 0) {
        plat_mem_free(ordered);
        plat_mem_free(pixels);
        return 0;
    }
    plat_dxt_standard_order(desc, ordered);
    for (by = 0; by < blocks_y; ++by) {
        for (bx = 0; bx < blocks_x; ++bx) {
            const u8* block = ordered + (size_t)(by * blocks_x + bx) * block_bytes;
            u8 colors[16][4];
            u8 alphas[16];
            int i;
            if (desc->format == PLAT_TEXTURE_DXT5) {
                alpha_block(block, alphas);
                color_block(block + 8, 1, colors);
            } else {
                color_block(block, 0, colors);
                for (i = 0; i < 16; ++i) {
                    alphas[i] = colors[i][3];
                }
            }
            for (i = 0; i < 16; ++i) {
                u32 px = bx * 4u + (u32)(i & 3);
                u32 py = by * 4u + (u32)(i >> 2);
                u8* dst = pixels + ((size_t)py * desc->width + px) * 4u;
                dst[0] = colors[i][0];
                dst[1] = colors[i][1];
                dst[2] = colors[i][2];
                dst[3] = alphas[i];
            }
        }
    }
    plat_mem_free(ordered);
    return pixels;
}
