// Texturas y destinos. Las filas entran como en Unity, la de abajo primero, y así se quedan: v = 0 es la primera.
#include "xenos.h"

static Pool<Texture> textures;
Texture* texture_get(RTexture t) { return textures.get(t); }

struct Format { u8 xsdk, block, bytes; };       // lado del bloque y bytes por bloque
static bool format_of(int f, Format* o)
{
	switch (f) {
	case RFORMAT_RGBA8: *o = { XSDK_FORMAT_R8G8B8A8, 1, 4 }; return true;
	case RFORMAT_BGRA8: *o = { XSDK_FORMAT_B8G8R8A8, 1, 4 }; return true;
	case RFORMAT_ARGB8: *o = { XSDK_FORMAT_A8R8G8B8, 1, 4 }; return true;
	case RFORMAT_ARGB4: *o = { XSDK_FORMAT_A4R4G4B4, 1, 2 }; return true;
	case RFORMAT_RGB565: *o = { XSDK_FORMAT_R5G6B5, 1, 2 }; return true;
	case RFORMAT_A8: case RFORMAT_R8: *o = { XSDK_FORMAT_R8, 1, 1 }; return true;
	case RFORMAT_DXT1: *o = { XSDK_FORMAT_DXT1, 4, 8 }; return true;
	case RFORMAT_DXT5: *o = { XSDK_FORMAT_DXT5, 4, 16 }; return true;
	case RFORMAT_RGBA16F: *o = { XSDK_FORMAT_R16G16B16A16F, 1, 8 }; return true;
	case RFORMAT_R32F: *o = { XSDK_FORMAT_R32F, 1, 4 }; return true;
	}
	return false;
}

static void sampler_build(Texture* t)
{
	static const u8 wrap[] = { XSDK_ADDRESS_WRAP, XSDK_ADDRESS_CLAMP, XSDK_ADDRESS_MIRROR, XSDK_ADDRESS_MIRROR_ONCE };
	XsdkSampler s; memset(&s, 0, sizeof s);
	s.mag_filter = s.min_filter = t->desc.filter == RFILTER_POINT ? XSDK_FILTER_POINT : XSDK_FILTER_LINEAR; s.mip_filter = t->desc.filter == RFILTER_TRILINEAR ? XSDK_FILTER_LINEAR : XSDK_FILTER_POINT;
	s.address_u = wrap[t->desc.wrap_u & 3]; s.address_v = s.address_w = wrap[t->desc.wrap_v & 3];
	if (t->desc.anisotropy > 1 && t->desc.mips > 1 && t->desc.filter != RFILTER_POINT) s.max_anisotropy = t->desc.anisotropy > 16 ? 16 : (u32)t->desc.anisotropy;
	// El filtrado lineal de medias precisiones sale mal en la GPU real (medido en consola por xsdk).
	if (t->x.format == XSDK_FORMAT_R16G16B16A16F) { s.mag_filter = s.min_filter = s.mip_filter = XSDK_FILTER_POINT; s.max_anisotropy = 0; }
	xsdk_texture_sampler_state(&t->sampler, &s);
}

static bool texture_place(Texture* t)
{
	if (!gpu_block_alloc(&t->memory, t->x.size_bytes, 4096)) return false;
	// xsdk añade la dirección con un «o»: en la segunda vez hay que quitar antes la que había, o queda una mezcla de las dos.
	enum { FLAGS = 4095 }; t->x.fetch[1] &= FLAGS; t->x.fetch[5] &= FLAGS;
	xsdk_texture_attach(&t->x, t->memory.p); return true;
}

RTexture render_texture_create(const RTextureDesc* d)
{
	Format f; const RTexture h = format_of(d->format, &f) ? textures.create() : 0; Texture* t = textures.get(h); NTSTATUS s = STATUS_INVALID_PARAMETER;
	if (t) {
		t->desc = *d; if (!t->desc.mips) t->desc.mips = 1;
		if (!t->desc.depth) t->desc.depth = 1;
		if (d->kind == RTEXTURE_CUBE) s = xsdk_texture_init_cube(&t->x, f.xsdk, d->width, t->desc.mips);
		else if (d->kind == RTEXTURE_3D) s = xsdk_texture_init_3d(&t->x, f.xsdk, d->width, d->height, t->desc.depth);
		else if (d->kind == RTEXTURE_2D) s = xsdk_texture_init(&t->x, f.xsdk, d->width, d->height, t->desc.mips, !d->linear_layout || t->desc.mips > 1);
		if (NT_SUCCESS(s) && !d->on_demand && !texture_place(t)) s = STATUS_NO_MEMORY;
		t->touched = frame.number;
	}
	if (!NT_SUCCESS(s)) {
		XLOG("xenos: textura no admitida o sin memoria: clase %d formato %d %ux%ux%u niveles %u: 0x%08X", d->kind, d->format, (unsigned)d->width, (unsigned)d->height, (unsigned)d->depth, (unsigned)d->mips, (unsigned)s);
		textures.destroy(h); return 0;
	}
	static const uint32_t alpha[4] = { XSDK_CHANNEL_ZERO, XSDK_CHANNEL_ZERO, XSDK_CHANNEL_ZERO, XSDK_CHANNEL_RED };
	if (d->format == RFORMAT_A8) xsdk_texture_swizzle(&t->x, alpha);
	sampler_build(t); t->written = true; return h;
}

// Antes de cambiar una textura que un fotograma en cola puede estar leyendo.
static void texture_idle(Texture* t)
{
	if (!t->used_frame || frame.number - t->used_frame > 1) return;
	(void)xsdk_gpu_wait(xsdk_gpu_fence(), 5000); t->used_frame = 0; draw_state_reset();
}
static u32 level(u32 size, u32 mip) { return size >> mip ? size >> mip : 1; }
int render_texture_upload(RTexture h, uint32_t slice, uint32_t mip, const void* data, uint32_t pitch)
{
	Texture* t = textures.get(h); Format f; if (!t || t->target || !data || mip >= t->x.levels || slice >= t->x.depth || !format_of(t->desc.format, &f)) return 0;
	const u32 tight = (level(t->desc.width, mip) + f.block - 1) / f.block * f.bytes, rows = (level(t->desc.height, mip) + f.block - 1) / f.block;
	if (!t->memory.p) { if (!texture_place(t)) return 0; t->seen = false; }
	t->touched = frame.number;
	texture_idle(t); xsdk_texture_upload_slice_rows(&t->x, mip, slice, 0, rows, data, pitch ? pitch : tight);
	xsdk_gpu_invalidate(t->x.address, t->x.size_bytes); return 1;
}

int render_texture_update(RTexture h, uint32_t x, uint32_t y, uint32_t w, uint32_t height, const void* data, uint32_t pitch)
{
	Texture* t = textures.get(h); Format f; if (!t || t->target || !t->memory.p || !data || !w || !height || !format_of(t->desc.format, &f)) return 0;
	if (x + w > t->desc.width || y + height > t->desc.height || (x | y) % f.block) return 0;
	const u32 bx = x / f.block, by = y / f.block, bw = (w + f.block - 1) / f.block * f.bytes, rows = (height + f.block - 1) / f.block, full = (t->desc.width + f.block - 1) / f.block * f.bytes;
	if (!pitch) pitch = bw;
	const u8* from = (const u8*)data; texture_idle(t);
	if (bw == full) xsdk_texture_upload_rows(&t->x, 0, by, rows, from, pitch);
	else {
		// xsdk sube filas enteras: se leen, se cambia el trozo y se devuelven. En una lineal solo se toca la fila.
		const u32 stride = (full + 3) & ~3u; u8* row = (u8*)malloc(stride); if (!row) return 0;
		for (u32 i = 0; i < rows; i++) {
			xsdk_texture_download_rows(&t->x, 0, by + i, 1, row, stride); memcpy(row + bx * f.bytes, from + i * pitch, bw); xsdk_texture_upload_rows(&t->x, 0, by + i, 1, row, stride);
		}
		free(row);
	}
	xsdk_gpu_invalidate(t->x.address, t->x.size_bytes); return 1;
}

void render_texture_sampler(RTexture h, int filter, int u, int v, int anisotropy)
{
	Texture* t = textures.get(h); if (!t) return;
	t->desc.filter = filter; t->desc.wrap_u = u; t->desc.wrap_v = v; t->desc.anisotropy = anisotropy; sampler_build(t); draw_state_reset();
}
uint32_t render_texture_age(RTexture h) { const Texture* t = textures.get(h); return t ? frame.number - t->touched : 0; }
int render_texture_seen(RTexture h) { const Texture* t = textures.get(h); return t && t->seen; }
void render_textures_forget_age(void) { (void)xsdk_gpu_wait(xsdk_gpu_fence(), 5000); for (u32 i = 0; i < textures.top; i++) if (Texture* t = textures.at(i)) t->touched = frame.number - 100; }
int render_texture_drop(RTexture h)
{
	Texture* t = textures.get(h);
	if (!t || t->target || !t->desc.on_demand || !t->memory.p || frame.number - t->touched < 3) return 0;      // hay dos fotogramas en cola
	gpu_block_release(&t->memory); t->used_frame = t->retry = 0; return 1;
}
void render_texture_destroy(RTexture h) { Texture* t = textures.get(h); if (!t) return; if (target_wanted == h) target_set(0); gpu_block_free(&t->memory); textures.destroy(h); }
int render_texture_desc(RTexture h, RTextureDesc* d) { Texture* t = textures.get(h); if (t) *d = t->desc; return t != NULL; }

// ---- Las que Unity da por omisión
enum { SOLID_WHITE, SOLID_BLACK, SOLID_GREY, SOLID_BUMP, SOLID_RED, SOLIDS };
static RTexture solids[SOLIDS][3];
RTexture texture_builtin(RNameId name, int dim)
{
	static const char* const texts[SOLIDS] = { "white", "black", "grey", "bump", "red" }; static const u32 argb[SOLIDS] = { 0xFFFFFFFF, 0x00000000, 0x80808080, 0xFF8080FF, 0xFFFF0000 };
	const char* text = name_text(name); u32 k = SOLID_GREY; for (u32 i = 0; i < SOLIDS; i++) if (!strcmp(text, texts[i])) k = i;
	const u32 d = dim == RTEXTURE_CUBE ? 1 : dim == RTEXTURE_3D ? 2 : 0; if (textures.get(solids[k][d])) return solids[k][d];
	RTextureDesc desc; memset(&desc, 0, sizeof desc); desc.kind = d == 1 ? RTEXTURE_CUBE : d == 2 ? RTEXTURE_3D : RTEXTURE_2D; desc.format = RFORMAT_ARGB8; desc.width = desc.height = 8; desc.depth = d == 1 ? 6 : d == 2 ? 4 : 1; desc.mips = 1; desc.filter = RFILTER_BILINEAR;
	const RTexture h = render_texture_create(&desc); u32 texels[64]; for (u32 i = 0; i < 64; i++) texels[i] = argb[k];
	for (u32 s = 0; h && s < desc.depth; s++) render_texture_upload(h, s, 0, texels, 32);
	return solids[k][d] = h;
}
bool textures_open() { return texture_builtin(render_name_id("grey"), 2) != 0; }
void textures_close() { for (u32 i = 0; i < textures.top; i++) if (textures.at(i)) render_texture_destroy(textures.handle(i)); memset(solids, 0, sizeof solids); }

// ---- Destinos. La memoria de la textura se pide al resolver por primera vez.
static bool target_format(int f, u8* edram, u8* xsdk)
{
	switch (f) {
	case RFORMAT_RGBA16F: *edram = XSDK_TARGET_16_16_16_16_FLOAT; *xsdk = XSDK_FORMAT_R16G16B16A16F; return true;
	case RFORMAT_RGB10A2F: *edram = XSDK_TARGET_2_10_10_10_FLOAT; *xsdk = XSDK_FORMAT_R16G16B16A16F; return true;
	case RFORMAT_R32F: *edram = XSDK_TARGET_32_FLOAT; *xsdk = XSDK_FORMAT_R32F; return true;
	case RFORMAT_DXT1: case RFORMAT_DXT5: return false;
	}
	*edram = XSDK_TARGET_8_8_8_8; *xsdk = XSDK_FORMAT_A8R8G8B8; return true;      // los de menos bits se dibujan a 8 por canal
}

static u32 target_tiles(const Texture* t, u32 format, bool depth) { return xsdk_gpu_color_target_sample_tiles(t->desc.width, t->desc.height, format, t->samples) + (depth ? xsdk_gpu_target_sample_tiles(t->desc.width, t->desc.height, t->samples) : 0); }

RTexture render_target_create(const RTargetDesc* d)
{
	u8 edram, xsdk; const RTexture h = target_format(d->format, &edram, &xsdk) ? textures.create() : 0; Texture* t = textures.get(h); if (!t) { XLOG("xenos: destino no admitido: formato %d", d->format); return 0; }
	t->desc.kind = RTEXTURE_2D; t->desc.format = d->format; t->desc.width = d->width; t->desc.height = d->height; t->desc.depth = t->desc.mips = 1; t->desc.filter = d->filter; t->desc.wrap_u = t->desc.wrap_v = d->wrap;
	t->target = true; t->target_format = edram; t->depth = d->depth_bits > 0; t->samples = d->samples == 4 ? 4 : d->samples == 2 ? 2 : 1;
	// Los de 16F y 32F no admiten muestras. Lo que no cabe en los 10 MB de la eDRAM se rebaja por este orden: muestras, 16 bits por canal a 10, y profundidad.
	while (t->samples > 1 && (edram == XSDK_TARGET_16_16_16_16_FLOAT || edram == XSDK_TARGET_32_FLOAT || target_tiles(t, t->target_format, t->depth) > XSDK_EDRAM_TILES)) t->samples /= 2;
	if (t->target_format == XSDK_TARGET_16_16_16_16_FLOAT && target_tiles(t, t->target_format, t->depth) > XSDK_EDRAM_TILES) { t->target_format = XSDK_TARGET_2_10_10_10_FLOAT; XLOG_ONCE("xenos: un destino de 16F por canal no cabe en la eDRAM con su profundidad; pasa a 10F"); }
	if (t->depth && target_tiles(t, t->target_format, true) > XSDK_EDRAM_TILES) { t->depth = false; XLOG_ONCE("xenos: un destino de %ux%u no cabe con profundidad; se queda sin ella", (unsigned)d->width, (unsigned)d->height); }
	const NTSTATUS s = target_tiles(t, t->target_format, t->depth) > XSDK_EDRAM_TILES ? STATUS_INVALID_PARAMETER : xsdk_texture_init(&t->x, xsdk, d->width, d->height, 1, true);
	if (!NT_SUCCESS(s)) { XLOG("xenos: destino demasiado grande: %ux%u formato %d", (unsigned)d->width, (unsigned)d->height, d->format); textures.destroy(h); return 0; }
	xsdk_texture_base_at_corner(&t->x); sampler_build(t); return h;
}
bool target_memory(Texture* t) { return t->memory.p || texture_place(t); }

RTexture render_target_temporary(const RTargetDesc* d)
{
	for (u32 i = 0; i < textures.top; i++) {
		Texture* t = textures.at(i); if (!t || !t->temporary || t->busy || t->desc.width != d->width || t->desc.height != d->height || t->desc.format != d->format || (d->depth_bits > 0) > t->depth || (d->samples > 1 ? (u32)d->samples : 1u) < t->samples) continue;
		t->busy = true; t->used_frame = frame.number; if (t->desc.filter != d->filter || t->desc.wrap_u != d->wrap) render_texture_sampler(textures.handle(i), d->filter, d->wrap, d->wrap, 0);
		return textures.handle(i);
	}
	const RTexture h = render_target_create(d); Texture* t = textures.get(h); if (t) { t->temporary = t->busy = true; t->used_frame = frame.number; } return h;
}
void render_target_release_temporary(RTexture h) { Texture* t = textures.get(h); if (t && t->temporary) { t->busy = false; t->used_frame = frame.number; } }
void textures_age() { for (u32 i = 0; i < textures.top; i++) { Texture* t = textures.at(i); if (t && t->temporary && !t->busy && frame.number - t->used_frame > 15) render_texture_destroy(textures.handle(i)); } }

static u8 half_unorm(u16 h)
{
	const int e = h >> 10 & 31; const float m = (float)(h & 1023) / 1024.0f, v = h & 0x8000 ? 0.0f : e == 31 ? 1.0f : e ? ldexpf(1.0f + m, e - 15) : ldexpf(m, -14);
	return (u8)(v >= 1.0f ? 255 : (int)(v * 255.0f + 0.5f));
}
int render_target_read(RTexture h, uint32_t x, uint32_t y, uint32_t w, uint32_t height, RColor32* pixels)
{
	const bool screen = h == 0; RTexture own = h; target_flush(); const XsdkTexture* source = NULL; Texture* t;
	if (screen) source = screen_pixels(&own); else if ((t = textures.get(h)) && t->target && t->written && t->memory.p) source = &t->x;
	if (!source || x + w > source->width || y + height > source->height || source->format == XSDK_FORMAT_R32F) return 0;
	if (!NT_SUCCESS(xsdk_gpu_wait(xsdk_gpu_fence(), 5000))) return 0;
	const u32 bytes = source->format == XSDK_FORMAT_R16G16B16A16F ? 8 : 4, stride = source->width * bytes; u32* row = (u32*)malloc(stride); if (!row) return 0;
	for (u32 i = 0; i < height; i++) {
		xsdk_texture_download_rows(source, 0, screen ? source->height - 1 - (y + i) : y + i, 1, row, stride);
		for (u32 k = 0; k < w; k++) {
			RColor32& o = pixels[i * w + k]; const u32 a = row[(x + k) * bytes / 4];
			if (bytes == 8) { const u32 b = row[(x + k) * 2 + 1]; o.r = half_unorm((u16)(a >> 16)); o.g = half_unorm((u16)a); o.b = half_unorm((u16)(b >> 16)); o.a = half_unorm((u16)b); }
			else if (source->format == XSDK_FORMAT_A8R8G8B8) { o.r = (u8)(a >> 16); o.g = (u8)(a >> 8); o.b = (u8)a; o.a = (u8)(a >> 24); }
			else { o.b = (u8)(a >> 24); o.g = (u8)(a >> 16); o.r = (u8)(a >> 8); o.a = (u8)a; }      // el búfer de pantalla: bytes B, G, R, A
		}
	}
	free(row); return 1;
}
uint32_t render_memory_used(void) { return gpu_memory_used(); }
uint32_t render_texture_bytes(RTexture h) { const Texture* t = textures.get(h); return t && t->memory.p ? t->x.size_bytes : 0; }
