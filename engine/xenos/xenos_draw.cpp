// Apertura, eDRAM y destinos, envío de dibujos a la GPU, Blit, presentación y captura.
#include "xenos.h"
#include "xsdk/present.h"
#include "xsdk/thread.h"
#include "xsdk/xam.h"
#include <fcntl.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

Frame frame; DrawState draw_state; u32 image_stamp; RTexture target_wanted;
enum { WAIT_MS = 15000, RING_ALIGN = 128, WHOLE = 0 };

u64 time_us() { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (u64)t.tv_sec * 1000000u + (u64)t.tv_nsec / 1000u; }

// ---- Anillo
static struct { volatile u32* memory[2]; u32 address[2], used, fence[2]; bool pending[2]; } ring;
static Vec<GpuBlock> extra[2]; static u32 extra_bytes;      // lo que no cupo en el anillo de cada hueco, y cuánto suma en este fotograma
static void extra_drop(u32 slot) { for (u32 i = 0; i < extra[slot].count; i++) gpu_block_release(&extra[slot][i]); extra[slot].count = 0; }
volatile u32* ring_alloc(u32 bytes, u32* address)
{
	if (ring.used + bytes > frame.config.dynamic_bytes) {
		XLOG_ONCE("xenos: el anillo del fotograma se llenó con %u bytes; se sigue con bloques sueltos", (unsigned)ring.used);
		GpuBlock b; if (!gpu_block_alloc(&b, bytes, RING_ALIGN)) return NULL;
		if (!extra[frame.slot].push(b)) { gpu_block_release(&b); return NULL; }
		extra_bytes += b.size; *address = xsdk_gpu_address(b.p); xsdk_gpu_invalidate(*address, b.size); return b.p;
	}
	volatile u32* p = ring.memory[frame.slot] + ring.used / 4; *address = ring.address[frame.slot] + ring.used; ring.used = (ring.used + bytes + RING_ALIGN - 1) & ~(u32)(RING_ALIGN - 1);
	return p;
}

// ---- Lo que tiene puesto la GPU. Un resolve lo deshace casi todo.
static struct { const XsdkShader* vertex; const XsdkShader* pixel; XsdkBlendState blend; XsdkDepthStencilState depth; XsdkRasterState raster; bool states, streams; u32 address; RTexture textures[32]; } gpu;
static u32 uploaded[2];                                // las constantes sobreviven a un resolve
static GpuBlock missing_channels;                      // blanco y cero, para los canales que una malla no trae
void draw_state_reset() { memset(&gpu, 0, sizeof gpu); }

// ---- Destinos: uno a la vez en la eDRAM, profundidad primero y color después.
// far: la profundidad está borrada y nadie la ha escrito desde entonces.
static struct { RTexture bound, shown; bool live, dirty, kept, depth, nothing, screen_used, far; } edram;
// Descarte jerárquico (Hi-Z): lo único que evita calcular píxeles tapados, y solo funciona si la profundidad la borró un volcado entero.
// El que cierra el fotograma la borra de paso para el primer destino del siguiente, si mide lo mismo y la Guía no ha dibujado en medio.
static struct { u32 width, height, system; bool valid; } swept;
static u32 system_draws() { XsdkGpuStats s; xsdk_gpu_stats(&s); return s.system_draws; }
int render_hiz = 1;
static void sweep_begin() { const Texture* t = texture_get(edram.bound); swept.valid = render_hiz && edram.live && edram.depth && t && t->samples == 1; if (!swept.valid) return; swept.width = t->desc.width; swept.height = t->desc.height; xsdk_gpu_set_depth_clear(0.0f, 0); xsdk_gpu_set_resolve_clears(false, true); }
static bool sweep_take(const Texture* t) { const bool ok = swept.valid && t->depth && t->samples == 1 && t->desc.width == swept.width && t->desc.height == swept.height && system_draws() == swept.system; swept.valid = false; return ok; }
static struct { RRect viewport, scissor; bool has_viewport, has_scissor, stale; } window;
static struct { RTexture texture; bool failed, guide, begun; u32 address; XsdkTexture front; u64 next_us; u32 buffers, sent; } screen;

RTexture screen_texture() { return screen.texture; }
static RTexture real_target(RTexture t) { return t ? t : screen.texture; }
bool target_flipped() { return target_wanted != 0 && target_wanted != screen.texture; }
void target_size(u32* w, u32* h) { const Texture* t = texture_get(real_target(target_wanted)); *w = t ? t->desc.width : frame.width; *h = t ? t->desc.height : frame.height; }
void target_set(RTexture t) { target_wanted = texture_get(real_target(t)) ? t : 0; window.has_viewport = window.has_scissor = false; window.stale = true; }
void target_viewport(const RRect* p) { window.has_viewport = p != NULL; if (p) window.viewport = *p; window.stale = true; }
void target_scissor(const RRect* p) { window.has_scissor = p != NULL; if (p) window.scissor = *p; window.stale = true; }

void target_flush()
{
	if (!edram.live || !edram.dirty) return;
	Texture* t = texture_get(edram.bound); static const float black[4] = { 0, 0, 0, 0 };
	if (t && target_memory(t)) { xsdk_gpu_resolve_target(0, &t->x, black); t->written = true; frame.stats.resolves++; if (edram.bound == screen.texture) edram.screen_used = true; edram.kept = true; }
	if (tracing == 2 && t) XLOG("    vuelco: destino %u de %ux%u%s", (unsigned)edram.bound, (unsigned)t->desc.width, (unsigned)t->desc.height, edram.bound == screen.texture ? " (pantalla)" : "");
	edram.live = edram.dirty = false; draw_state_reset();
}

// Filas de la memoria: en una textura de destino la 0 es la de abajo de la imagen, y en la pantalla la de arriba.
static void pixel_rows(const RRect& r, u32 height, float* top) { *top = target_flipped() ? r.y : (float)height - r.y - r.h; }
static int clamp_int(float v, int most) { const int i = (int)floorf(v + 0.5f); return i < 0 ? 0 : i > most ? most : i; }
static void window_apply()
{
	u32 w, h; target_size(&w, &h); const RRect all = { 0, 0, (float)w, (float)h }; const RRect& v = window.has_viewport ? window.viewport : all; float top; pixel_rows(v, h, &top);
	// D3D9 pone el centro de los píxeles en los enteros; D3D11, para el que son los sombreadores, a medio píxel.
	xsdk_gpu_set_viewport(v.x - 0.5f, top - 0.5f, v.w, v.h, 0.0f, 1.0f);
	int x0 = clamp_int(v.x, (int)w), x1 = clamp_int(v.x + v.w, (int)w), y0 = clamp_int(top, (int)h), y1 = clamp_int(top + v.h, (int)h);
	if (window.has_scissor) {
		const RRect& s = window.scissor; pixel_rows(s, h, &top); const int sx0 = clamp_int(s.x, (int)w), sx1 = clamp_int(s.x + s.w, (int)w), sy0 = clamp_int(top, (int)h), sy1 = clamp_int(top + s.h, (int)h);
		if (sx0 > x0) x0 = sx0;
		if (sx1 < x1) x1 = sx1;
		if (sy0 > y0) y0 = sy0;
		if (sy1 < y1) y1 = sy1;
	}
	edram.nothing = x1 <= x0 || y1 <= y0; if (!edram.nothing) xsdk_gpu_set_scissor((u32)x0, (u32)y0, (u32)(x1 - x0), (u32)(y1 - y0));
	window.stale = false;
}

static void states_set(const XsdkBlendState& b, const XsdkDepthStencilState& d, const XsdkRasterState& r)
{
	if (!gpu.states || memcmp(&gpu.blend, &b, sizeof b)) { xsdk_gpu_set_blend(&b); gpu.blend = b; }
	XsdkDepthStencilState off; if (!edram.depth) { memset(&off, 0, sizeof off); XsdkDepthStencil none; memset(&none, 0, sizeof none); none.depth_compare = XSDK_COMPARE_ALWAYS; xsdk_gpu_depth_stencil_state(&off, &none); }
	const XsdkDepthStencilState& use = edram.depth ? d : off;
	if (!gpu.states || memcmp(&gpu.depth, &use, sizeof use)) { xsdk_gpu_set_depth_stencil(&use); gpu.depth = use; }
	if (!gpu.states || memcmp(&gpu.raster, &r, sizeof r)) { xsdk_gpu_set_raster(&r); gpu.raster = r; }
	gpu.states = true;
}
static void shaders_set(const Program* v, const XsdkShader* vertex, Program* p)
{
	if (gpu.vertex == vertex && gpu.pixel == &p->shader) return;
	xsdk_gpu_set_shaders(vertex, &p->shader); gpu.vertex = vertex; gpu.pixel = &p->shader; frame.stats.program_changes++;
	const Program* both[2] = { v, p };
	for (u32 k = 0; k < 2; k++) { const u32* l; const u32 n = program_loops(both[k], &l); for (u32 i = 0; i < n; i++) { const uint32_t c = xsdk_gpu_loop_constant(l[i * 2 + 1], 0, 1); xsdk_gpu_set_loop_constants(l[i * 2], &c, 1); } }
}
static void constants_set(u32 stage, const float* image, u32 count, u32 stamp)
{
	if (!count || (stamp && uploaded[stage] == stamp)) return;
	uploaded[stage] = stamp; frame.stats.constant_vec4 += count; stage ? xsdk_gpu_set_pixel_constants(0, image, count) : xsdk_gpu_set_vertex_constants(0, image, count);
}
static void streams_set(u32 address, u32 bytes)
{
	if (!gpu.streams) { xsdk_gpu_set_vertices(1, xsdk_gpu_address(missing_channels.p), 32); gpu.streams = true; gpu.address = 0; }
	if (gpu.address != address) { xsdk_gpu_set_vertices(0, address, bytes); gpu.address = address; }
}

// Un rectángulo en coordenadas de recorte con los programas propios: borrar, o devolver a la eDRAM lo que había.
static void raw_quad(bool copy, const float* rgba, bool color, bool depth, float z, const Texture* source)
{
	static Pass* passes[2]; if (!passes[copy]) { Shader* s = shader_get(render_shader_find(copy ? "Hidden/muse360/Copy" : "Hidden/muse360/Clear")); if (!s || !s->pass_count) return; passes[copy] = s->passes; }
	Program* v = passes[copy]->vertex[0].program; Program* p = passes[copy]->pixel[0].program; const XsdkShader* vs = program_vertex(v, LAYOUT_SPRITE); u32 address; volatile u32* o = vs && program_load(p) ? ring_alloc(6 * 24, &address) : NULL; if (!o) return;
	static const s8_pair corners[6] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 0, 1 }, { 1, 0 }, { 1, 1 } };
	for (u32 i = 0; i < 6; i++, o += 6) { const float x = corners[i].x, y = corners[i].y; o[0] = float_word(x * 2 - 1); o[1] = float_word(1 - y * 2); o[2] = float_word(z); o[3] = 0xFFFFFFFF; o[4] = float_word(x); o[5] = float_word(y); }
	XsdkBlend b; memset(&b, 0, sizeof b); b.color_source = b.alpha_source = XSDK_BLEND_ONE; b.write_mask = color ? XSDK_WRITE_ALL : 0; XsdkBlendState bs; xsdk_gpu_blend_state(&bs, &b);
	XsdkDepthStencil d; memset(&d, 0, sizeof d); d.depth_test = d.depth_write = d.stencil_test = depth; d.depth_compare = d.stencil_compare = XSDK_COMPARE_ALWAYS; d.stencil_pass = XSDK_STENCIL_REPLACE; d.stencil_read_mask = d.stencil_write_mask = 255; XsdkDepthStencilState ds; xsdk_gpu_depth_stencil_state(&ds, &d);
	XsdkRaster r; memset(&r, 0, sizeof r); r.front_clockwise = true; XsdkRasterState rs; xsdk_gpu_raster_state(&rs, &r);
	states_set(bs, ds, rs); shaders_set(v, vs, p); float image[2][16 * 4]; const Material none = Material();
	for (u32 k = 0; k < 2; k++) constants_build(k ? p : v, &none, NULL, NULL, image[k], NULL);
	if (copy) { memset(image[0], 0, 32 * 4); for (u32 k = 0; k < 8; k++) image[0][k * 4 + (k & 3)] = 1.0f; }
	else memcpy(image[1], rgba, 16);
	constants_set(0, image[0], program_registers(v), 0); constants_set(1, image[1], program_registers(p), 0);
	if (copy) { XsdkSampler s; memset(&s, 0, sizeof s); s.address_u = s.address_v = s.address_w = XSDK_ADDRESS_CLAMP; XsdkSamplerState ss; xsdk_texture_sampler_state(&ss, &s); xsdk_gpu_set_texture(0, &source->x, &ss); gpu.textures[0] = 0; }
	streams_set(address, 6 * 24); xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_LIST, 6); frame.stats.draws++;
}

// Deja en la eDRAM el destino pedido. `fresh`: lo que sigue borra el color entero y no hace falta recuperarlo.
static bool target_begin(bool fresh)
{
	const RTexture want = real_target(target_wanted); if (edram.live && edram.bound == want) { if (window.stale) window_apply(); return true; }
	target_flush(); Texture* t = texture_get(want); if (!t || !frame.open) return false;
	const bool kept = edram.kept && edram.bound == want; const u32 depth_tiles = t->depth ? xsdk_gpu_target_sample_tiles(t->desc.width, t->desc.height, t->samples) : 0; const XsdkColorTarget color = { t->target_format, depth_tiles };
	xsdk_gpu_set_targets_samples(t->desc.width, t->desc.height, t->samples, &color, 1, 0); draw_state_reset();
	edram.bound = want; edram.live = true; edram.dirty = edram.kept = false; edram.depth = t->depth;
	if (!kept) {
		static const float black[4] = { 0, 0, 0, 0 }; const auto saved = window; window.has_viewport = window.has_scissor = false; window_apply();
		const bool load = !fresh && (want == screen.texture ? edram.screen_used : t->written) && t->memory.p;
		const bool clean = sweep_take(t);
		if (load) raw_quad(true, black, true, false, 0.0f, t);
		if (tracing == 2) XLOG("    destino %u de %ux%u muestras=%u%s", (unsigned)want, (unsigned)t->desc.width, (unsigned)t->desc.height, (unsigned)t->samples, load ? ", se recupera lo que había" : "");
		if ((!load && !fresh) || (t->depth && !clean)) raw_quad(false, black, !load && !fresh, t->depth && !clean, 0.0f, NULL);
		edram.far = t->depth; window = saved;
	}
	window_apply(); return true;
}

void target_clear(const RRect* pixels, const float* rgba, bool depth, float value)
{
	const bool whole = !pixels && !window.has_viewport && !window.has_scissor; if (!rgba && !depth) return;
	if (!target_begin(whole && rgba)) return;
	const bool had = window.has_scissor; const RRect old = window.scissor; if (pixels) { target_scissor(pixels); window_apply(); }
	static const float none[4] = { 0, 0, 0, 0 };
	// El rectángulo de borrado cubre la ventana: con D3D11 invertido, lejos es 0.
	const bool deep = depth && edram.depth && !(edram.far && value == 1.0f);      // volver a borrarla con un rectángulo apagaría el Hi-Z
	if (!edram.nothing) { if (rgba || deep) raw_quad(false, rgba ? rgba : none, rgba != NULL, deep, 1.0f - value, NULL); if (deep) edram.far = false; edram.dirty = true; }
	if (pixels) { window.scissor = old; window.has_scissor = had; window_apply(); }
}

// La textura del destino acaba de recibir lo dibujado y no cambia hasta el siguiente resolve: sirve de copia de pantalla.
void target_grab(RNameId name)
{
	if (!target_begin(false)) return;
	edram.dirty = true; target_flush(); render_global_set_texture(name ? name : render_name_id("_GrabTexture"), edram.bound);
}

// Como en Unity, la profundidad de lo opaco: se llama entre lo opaco y lo transparente. La textura lee el mismo valor que hay en la
// eDRAM, con 1 cerca y 0 lejos, que es lo que esperan los sombreadores.
void target_depth_grab()
{
	static RTexture copy; if (!target_begin(false) || !edram.depth) return;
	const Texture* from = texture_get(edram.bound); Texture* t = texture_get(copy); if (!from || from->samples > 1) return;
	if (t && (t->desc.width != from->desc.width || t->desc.height != from->desc.height)) { render_texture_destroy(copy); copy = 0; t = NULL; }
	if (!t) {
		const RTargetDesc d = { from->desc.width, from->desc.height, RFORMAT_RGBA8, 0, 1, RFILTER_POINT, RWRAP_CLAMP }; copy = render_target_create(&d); t = texture_get(copy); if (!t) return;
		if (!NT_SUCCESS(xsdk_texture_init(&t->x, XSDK_FORMAT_D24S8, d.width, d.height, 1, true))) { render_texture_destroy(copy); copy = 0; return; }
		xsdk_texture_base_at_corner(&t->x);
	}
	if (!target_memory(t)) return;
	xsdk_gpu_resolve_depth_texture(&t->x); t->written = true; frame.stats.resolves++; render_global_set_texture(render_name_id("_CameraDepthTexture"), copy);
	// El resolve deshace el estado de la GPU, pero lo dibujado sigue en la eDRAM.
	const bool dirty = edram.dirty; edram.live = edram.dirty = false; edram.kept = true; draw_state_reset(); if (target_begin(false)) edram.dirty = dirty;
}

// ---- Valores de cada dibujo
void draw_value(DrawValue which, const float* v, u32 n) { if (memcmp(draw_state.values[which], v, n * 4)) { memcpy(draw_state.values[which], v, n * 4); draw_state.changed[which] = ++draw_state.version; } }
void draw_textures(RTexture main, RTexture alpha) { if (draw_state.main_texture != main) { draw_state.main_texture = main; draw_state.changed[DRAW_VALUES] = ++draw_state.version; } draw_state.alpha_texture = alpha; }
static bool draw_newer(u32 mask, u32 than) { for (u32 i = 0; mask; i++, mask >>= 1) if ((mask & 1) && (s32)(draw_state.changed[i] - than) > 0) return true; return false; }
void draw_object(const RMatrix* m)
{
	static const RMatrix identity = { { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 } }; if (!m) m = &identity;
	if (!memcmp(draw_state.values[DRAW_OBJECT_TO_WORLD], m, sizeof *m)) return;
	RMatrix inverse; matrix_inverse(&inverse, m); draw_state.mirrored = matrix_determinant3(m) < 0.0f; const float params[4] = { 0, 0, 0, draw_state.mirrored ? -1.0f : 1.0f };
	draw_value(DRAW_OBJECT_TO_WORLD, m->m, 16); draw_value(DRAW_WORLD_TO_OBJECT, inverse.m, 16); draw_value(DRAW_TRANSFORM_PARAMS, params, 4);
}
void draw_values_reset()
{
	static const float one[4] = { 1, 1, 1, 1 }, zero[4] = { 0, 0, 0, 0 }, wide[4] = { -1e6f, -1e6f, 1e6f, 1e6f };
	draw_value(DRAW_RENDERER_COLOR, one, 4); draw_value(DRAW_FLIP, one, 4); draw_value(DRAW_CLIP_RECT, wide, 4); draw_value(DRAW_SOFTNESS_X, zero, 1); draw_value(DRAW_SOFTNESS_Y, zero, 1);
	draw_value(DRAW_SAMPLE_ADD, zero, 4); draw_value(DRAW_EXTERNAL_ALPHA, zero, 1); draw_textures(0, 0); draw_state.block = NULL; draw_object(NULL);
}
// Lo mismo que draw_values_reset y después los valores de un lote de lienzo, sin pasar por la identidad.
void draw_values_canvas(const RMatrix* object, RTexture main, RTexture alpha, const float* clip, const RVec2& softness, bool letters)
{
	static const float one[4] = { 1, 1, 1, 1 }, zero[4] = { 0, 0, 0, 0 }, wide[4] = { -1e6f, -1e6f, 1e6f, 1e6f }, white[4] = { 1, 1, 1, 0 }; const float external = alpha ? 1.0f : 0.0f;
	draw_value(DRAW_RENDERER_COLOR, one, 4); draw_value(DRAW_FLIP, one, 4); draw_value(DRAW_CLIP_RECT, clip ? clip : wide, 4);
	draw_value(DRAW_SOFTNESS_X, clip ? &softness.x : zero, 1); draw_value(DRAW_SOFTNESS_Y, clip ? &softness.y : zero, 1);
	draw_value(DRAW_SAMPLE_ADD, letters ? white : zero, 4); draw_value(DRAW_EXTERNAL_ALPHA, &external, 1);
	draw_textures(main, alpha); draw_state.block = NULL; draw_object(object);
}

static struct { u32 missing, ring; } health;            // dibujadas en gris por falta de memoria, y el máximo del anillo
void render_health(uint32_t* missing, uint32_t* ring) { *missing = health.missing; *ring = health.ring; }

static void texture_set(u32 slot, RTexture h, const TextureUse& use)
{
	Texture* t = texture_get(h);
	if (t && !t->target) {
		t->touched = frame.number; t->seen = true;
		if (!t->memory.p && callbacks.texture_needed && frame.number >= t->retry) { t->retry = frame.number + 60; callbacks.texture_needed(t->desc.owner); t = texture_get(h); }
	}
	if (!t || (t->target && !t->written) || !t->memory.p || (use.dim == RTEXTURE_CUBE) != (t->desc.kind == RTEXTURE_CUBE)) { static RNameId black, grey; if (!black) { black = render_name_id("black"); grey = render_name_id("grey"); } if (t && !t->target && !t->memory.p) health.missing++; h = texture_builtin(t && t->target ? black : grey, use.dim); t = texture_get(h); if (!t) return; }
	if (gpu.textures[slot] == h) return;
	xsdk_gpu_set_texture(slot, &t->x, &t->sampler); gpu.textures[slot] = h; t->used_frame = frame.number; frame.stats.texture_changes++;
}

// La GPU no mezcla en los destinos de 16 y 32 bits en coma flotante: da valores enormes o NaN (medido en consola por xsdk).
static const XsdkBlendState& blend_for_target(const XsdkBlendState& asked)
{
	const Texture* to = texture_get(edram.bound); static XsdkBlendState changed, opaque; static bool ready;
	if (!to || (to->target_format != XSDK_TARGET_16_16_16_16_FLOAT && to->target_format != XSDK_TARGET_32_FLOAT)) return asked;
	if (!ready) { XsdkBlend b; memset(&b, 0, sizeof b); b.color_source = b.alpha_source = XSDK_BLEND_ONE; b.write_mask = XSDK_WRITE_ALL; xsdk_gpu_blend_state(&opaque, &b); ready = true; }
	if (asked.blend_control == opaque.blend_control) return asked;
	XLOG_ONCE("xenos: mezcla sobre un destino en coma flotante; se dibuja sin ella"); changed = asked; changed.blend_control = opaque.blend_control; return changed;
}
// ---- Desglose del relleno (render_trace): cuántas pantallas pinta cada dibujo, con qué, y cuántos texeles salta por píxel.
static RMatrix trace_matrix; static float trace_total;
static float clipped_area(const float (*in)[2], const float* box)      // área de un triángulo recortado a un rectángulo
{
	float a[12][2], b[12][2]; u32 n = 3; memcpy(a, in, 24);
	for (u32 side = 0; side < 4 && n; side++) {
		const u32 axis = side & 1; const float limit = box[side], sign = side < 2 ? 1.0f : -1.0f; u32 m = 0;
		for (u32 i = 0; i < n; i++) {
			const float *p = a[i], *q = a[(i + 1) % n]; const float dp = (p[axis] - limit) * sign, dq = (q[axis] - limit) * sign;
			if (dp >= 0) { b[m][0] = p[0]; b[m++][1] = p[1]; }
			if ((dp >= 0) != (dq >= 0)) { const float k = dp / (dp - dq); b[m][0] = p[0] + (q[0] - p[0]) * k; b[m++][1] = p[1] + (q[1] - p[1]) * k; }
		}
		memcpy(a, b, sizeof a); n = m;
	}
	float sum = 0; for (u32 i = 1; i + 1 < n; i++) sum += (a[i][0] - a[0][0]) * (a[i + 1][1] - a[0][1]) - (a[i + 1][0] - a[0][0]) * (a[i][1] - a[0][1]);
	return fabsf(sum) * 0.5f;
}
// Profundidad de 160 x 90 que imita al Hi-Z: qué parte de un triángulo opaco seguiría a la vista al llegarle el turno.
enum { TRACE_W = 160, TRACE_H = 90 };
static float trace_depth[TRACE_H][TRACE_W];
static u32 trace_raster(const float (*c)[3], u32 w, u32 h, bool test, bool write)
{
	float p[3][2]; for (u32 k = 0; k < 3; k++) { p[k][0] = c[k][0] * TRACE_W / (float)w; p[k][1] = c[k][1] * TRACE_H / (float)h; }
	const float area = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[2][0] - p[0][0]) * (p[1][1] - p[0][1]); if (area == 0.0f) return 0;
	u32 passed = 0;
	for (u32 y = 0; y < TRACE_H; y++) for (u32 x = 0; x < TRACE_W; x++) {
		const float px = (float)x + 0.5f, py = (float)y + 0.5f; float e[3]; bool in = true;
		for (u32 k = 0; k < 3; k++) { const float *a = p[(k + 1) % 3], *b = p[(k + 2) % 3]; e[k] = ((b[0] - a[0]) * (py - a[1]) - (b[1] - a[1]) * (px - a[0])) / area; if (e[k] < 0) in = false; }
		if (!in) continue;
		const float z = e[0] * c[0][2] + e[1] * c[1][2] + e[2] * c[2][2]; if (test && z < trace_depth[y][x]) continue;
		passed++; if (write) trace_depth[y][x] = z;
	}
	return passed;
}
static void trace_draw(const Shader* s, u32 pass, const PassUse* u, const Program* const* p, const Geometry& g)
{
	const Layout* l = layout_get(g.layout); const RVertexChannel &at = l->channels[RCHANNEL_POSITION], &uv = l->channels[RCHANNEL_UV0]; u32 w, h; target_size(&w, &h); if (at.format != RVERTEX_FLOAT) return;
	const u8* vertices = (const u8*)(uintptr_t)(0xA0000000u | g.address); const u16* indices = g.indices ? (const u16*)(uintptr_t)(0xA0000000u | g.indices) : NULL;
	RMatrix object, m; memcpy(&object, draw_state.values[DRAW_OBJECT_TO_WORLD], sizeof object); matrix_mul(&m, &trace_matrix, &object);
	const float box[4] = { 0, 0, (float)w, (float)h }; float seen = 0, whole = 0, texels = 0, facing = 0; u32 passed = 0; const u32 dc = u->depth.depth_control; const bool strip = g.primitive == XSDK_PRIMITIVE_TRIANGLE_STRIP;
	for (u32 i = 0; i + 2 < g.count; i += strip ? 1 : 3) {
		float c[3][2], z3[3][3], t[3][2]; bool bad = false;
		for (u32 k = 0; k < 3; k++) {
			const float* v = (const float*)(vertices + (indices ? indices[i + k] : i + k) * l->stride + at.offset); const float z = at.dimension > 2 ? v[2] : 0.0f, q = m.m[3] * v[0] + m.m[7] * v[1] + m.m[11] * z + m.m[15]; if (q <= 0) bad = true;
			c[k][0] = ((m.m[0] * v[0] + m.m[4] * v[1] + m.m[8] * z + m.m[12]) / q * 0.5f + 0.5f) * (float)w; c[k][1] = ((m.m[1] * v[0] + m.m[5] * v[1] + m.m[9] * z + m.m[13]) / q * 0.5f + 0.5f) * (float)h;
			z3[k][0] = c[k][0]; z3[k][1] = c[k][1]; z3[k][2] = (m.m[2] * v[0] + m.m[6] * v[1] + m.m[10] * z + m.m[14]) / q;
			const float* o = (const float*)(vertices + (indices ? indices[i + k] : i + k) * l->stride + uv.offset); t[k][0] = uv.format == RVERTEX_FLOAT ? o[0] : 0; t[k][1] = uv.format == RVERTEX_FLOAT ? o[1] : 0;
		}
		if (bad) continue;
		const float one = clipped_area(c, box); seen += one; if ((c[1][0] - c[0][0]) * (c[2][1] - c[0][1]) - (c[2][0] - c[0][0]) * (c[1][1] - c[0][1]) > 0) facing += one;
		if (dc & 6) passed += trace_raster(z3, w, h, (dc & 2) != 0, (dc & 4) != 0);
		 whole += fabsf((c[1][0] - c[0][0]) * (c[2][1] - c[0][1]) - (c[2][0] - c[0][0]) * (c[1][1] - c[0][1])) * 0.5f; texels += fabsf((t[1][0] - t[0][0]) * (t[2][1] - t[0][1]) - (t[2][0] - t[0][0]) * (t[1][1] - t[0][1])) * 0.5f;
	}
	const Texture* x = texture_get(gpu.textures[0]); const float layers = seen / (float)(w * h); trace_total += layers * (float)(w * h) / (1280.0f * 720.0f); if (x) texels *= (float)(x->desc.width * x->desc.height);
	if (dc & 6) XLOG("    profundidad: prueba=%d escribe=%d, giro positivo=%.3f pantallas, a la vista con las dos caras=%.3f", (dc & 2) != 0, (dc & 4) != 0, (double)(facing / (float)(w * h)), (double)passed / (TRACE_W * TRACE_H));
	XLOG("    relleno: %.3f pantallas en %ux%u, triangulos=%u, %s pase %u, mezcla=%08X, constantes=%u, texturas=%u: %ux%u formato %d niveles %d %s, texeles por pixel=%.2f, recorte=%d", (double)layers, (unsigned)w, (unsigned)h, (unsigned)(g.count / 3), name_text(s->name), (unsigned)pass,
		(unsigned)u->blend.blend_control, (unsigned)program_registers(p[1]), (unsigned)u->pixel->texture_count, x ? (unsigned)x->desc.width : 0, x ? (unsigned)x->desc.height : 0, x ? (int)x->desc.format : -1, x ? (int)x->desc.mips : 0, x && x->target ? "(destino)" : "", whole > 0 ? (double)(texels / whole) : 0.0, window.has_scissor);
}

void draw_geometry(RMaterial h, u32 pass, u32 keywords, u32 state, const Geometry& g)
{
	Material* m = material_get(h); Shader* s = m ? shader_get(m->shader) : NULL; if (!s || !g.count) return;
	PassUse* u = material_pass(m, pass, keywords, state); if (!u) { XLOG_ONCE("xenos: un pase sin programa en la consola (sombreador %08X, pase %u)", (unsigned)s->hash, (unsigned)pass); return; }
	Program* p[2] = { u->vertex->program, u->pixel->program }; const XsdkShader* vs = program_vertex(p[0], g.layout); if (!vs || !program_load(p[1])) return;
	if (!target_begin(false) || edram.nothing) return;
	const Variant* v[2] = { u->vertex, u->pixel }; static RNameId main_name, alpha_name; if (!main_name) { main_name = render_name_id("_MainTex"); alpha_name = render_name_id("_AlphaTex"); }
	shaders_set(p[0], vs, p[1]); states_set(blend_for_target(u->blend), u->depth, u->raster[target_flipped() != draw_state.mirrored]);
	for (u32 k = 0; k < 2; k++) {
		if (draw_state.block) { static float image[XSDK_FLOAT_CONSTANTS * 4]; constants_build(p[k], m, s, draw_state.block, image, NULL); constants_set(k, image, program_registers(p[k]), 0); }
		else {
			if (draw_newer(p[k]->draw_mask, u->patched[k])) { constants_patch(p[k], m, s, u->image[k]); u->patched[k] = draw_state.version; u->stamp[k] = ++image_stamp; }
			constants_set(k, u->image[k], program_registers(p[k]), u->stamp[k]);
		}
		for (u32 i = 0; i < v[k]->texture_count && i < 8; i++) {
			const TextureUse& use = v[k]->textures[i]; RTexture t = u->textures[k][i]; const TextureValue* b = draw_state.block ? draw_state.block->find_texture(use.name) : NULL;
			if (b) t = b->texture;
			if (use.name == main_name && draw_state.main_texture) t = draw_state.main_texture;
			if (use.name == alpha_name && draw_state.alpha_texture) t = draw_state.alpha_texture;
			texture_set(use.slot + (k ? 0 : 16), t, use);
		}
	}
	if (tracing == 2) trace_draw(s, pass, u, p, g);
	if (u->depth.depth_control & (1 | 4)) edram.far = false;      // prueba de plantilla o escritura de profundidad
	streams_set(g.address, g.bytes);
	if (!g.indices) xsdk_gpu_draw(g.primitive, g.count);
	else for (u32 at = 0; at < g.count; at += 65532) xsdk_gpu_draw_indexed(g.primitive, g.indices + at * 2, g.count - at < 65532 ? g.count - at : 65532, false);
	edram.dirty = true; frame.stats.draws++; frame.stats.triangles += g.count / 3;
}

void draw_material(RMaterial h, u32 keywords, u32 state, const Geometry* g, u32 count, bool every)
{
	Material* m = material_get(h); Shader* s = m ? shader_get(m->shader) : NULL; if (!s) return;
	if (!s->supported) { XLOG_ONCE("xenos: sombreador sin programa en la consola: %08X; lo que lo usa no se dibuja", (unsigned)s->hash); return; }
	for (u32 i = 0; i < s->pass_count; i++) {
		const Pass& p = s->passes[i]; if (p.mode == PASS_GRAB) { target_grab(p.grab); continue; }
		if (p.mode != PASS_ALWAYS && p.mode != PASS_FORWARD_BASE && (p.mode != PASS_VERTEX || s->forward) && !(every && p.mode == PASS_OTHER && p.vertex_count && p.pixel_count)) continue;
		if (!pass_enabled(m, &p)) continue;
		for (u32 k = 0; k < count; k++) draw_geometry(h, i, keywords | (p.mode == PASS_FORWARD_BASE ? KEYWORD_LIGHT : 0), state, g[k]);
	}
	frame.stats.batches++;
}

// ---- Vista
View view_current;
void view_set(const View& given, bool matrices_only)
{
	const View v = given; if (!matrices_only) view_current = v; u32 w, h; target_size(&w, &h); const float vw = window.has_viewport ? window.viewport.w : (float)w, vh = window.has_viewport ? window.viewport.h : (float)h; const bool flip = target_flipped();
	RMatrix p = v.projection, vp, inverse; for (int c = 0; c < 4; c++) { p.m[c * 4 + 2] = (p.m[c * 4 + 3] - p.m[c * 4 + 2]) * 0.5f; if (flip) p.m[c * 4 + 1] = -p.m[c * 4 + 1]; }
	matrix_mul(&vp, &p, &v.view); matrix_inverse(&inverse, &v.view); trace_matrix = vp;
	static RNameId n[16]; if (!n[0]) { static const char* const t[] = { "unity_MatrixVP", "unity_MatrixV", "glstate_matrix_projection", "unity_MatrixInvV", "unity_CameraProjection", "unity_WorldToCamera", "_WorldSpaceCameraPos", "_ProjectionParams", "_ScreenParams", "_ZBufferParams", "unity_OrthoParams", "unity_CameraToWorld" }; for (u32 i = 12; i-- > 0;) n[i] = render_name_id(t[i]); }
	RMatrix cam = v.view; for (int c = 0; c < 4; c++) cam.m[c * 4 + 2] = -cam.m[c * 4 + 2];      // sin la z negada
	RMatrix cam_inverse; matrix_inverse(&cam_inverse, &cam);
	globals_set(n[0], vp.m, 4); globals_set(n[1], v.view.m, 4); globals_set(n[2], p.m, 4); globals_set(n[3], inverse.m, 4);
	static float last_near = 0.3f, last_far = 1000.0f;
	const float near_clip = matrices_only ? last_near : v.near_clip != 0.0f ? v.near_clip : 0.01f, far_clip = matrices_only ? last_far : v.far_clip > near_clip ? v.far_clip : near_clip + 1.0f, ratio = far_clip / near_clip; last_near = near_clip; last_far = far_clip;
	const float position[4] = { v.position[0], v.position[1], v.position[2], 0 }, projection[4] = { flip ? -1.0f : 1.0f, near_clip, far_clip, 1.0f / far_clip }, size[4] = { vw, vh, 1.0f + 1.0f / vw, 1.0f + 1.0f / vh },
		zbuffer[4] = { ratio - 1.0f, 1.0f, (ratio - 1.0f) / far_clip, 1.0f / far_clip }, ortho[4] = { v.size * vw / vh, v.size, 0, v.orthographic ? 1.0f : 0.0f };
	globals_set(n[7], projection, 1); globals_set(n[8], size, 1); if (matrices_only) return;      // como Unity: un efecto que lee la profundidad cuenta con el resto de la última cámara
	globals_set(n[4], v.projection.m, 4); globals_set(n[5], cam.m, 4); globals_set(n[11], cam_inverse.m, 4); globals_set(n[6], position, 1); globals_set(n[9], zbuffer, 1); globals_set(n[10], ortho, 1);
}

// ---- Blit
// La memoria de la pantalla tiene la fila 0 arriba y la de una textura de destino, abajo. Direct3D no lo arregla cuando una lista de órdenes copia
// la pantalla: la copia queda cabeza abajo y el sombreador del último paso, o una escala de -1, la endereza. Si aquí se entregara derecha, esa
// segunda vuelta dejaría la imagen invertida. Las copias propias (una cámara con efecto que no borra) no llevan esa segunda vuelta: raw = false.
void render_blit(RTexture source, RTexture target, RMaterial material, int pass) { const RVec4 same = { 1, 1, 0, 0 }; blit_draw(source, target, material, pass, same, false); }
void blit_draw(RTexture source, RTexture target, RMaterial material, int pass, const RVec4& st, bool raw)
{
	if (!frame.open) return;
	static RMaterial copy; if (!material_get(copy)) copy = render_material_create(render_shader_find("Hidden/muse360/Copy"));
	bool turned = false; if (!source && !target) return;
	if (!source) {      // la pantalla se copia a su textura, que tiene la fila 0 arriba
		target_set(0); if (!target_begin(false)) return;
		edram.dirty = true; target_flush(); source = screen.texture; turned = !raw;
	} else if (source == target_wanted || source == edram.bound) target_flush();
	target_set(target); if (!target_begin(!material)) return;      // una copia opaca de pantalla entera no necesita lo que hubiera
	u32 address; volatile u32* o = ring_alloc(6 * 24, &address); if (!o) return;
	static const s8_pair corners[6] = { { 0, 0 }, { 0, 1 }, { 1, 1 }, { 0, 0 }, { 1, 1 }, { 1, 0 } };
	for (u32 i = 0; i < 6; i++, o += 6) {
		const float x = corners[i].x, y = corners[i].y, v = y * st.y + st.w; o[0] = float_word(x); o[1] = float_word(y); o[2] = float_word(0.1f); o[3] = 0xFFFFFFFF;
		o[4] = float_word(x * st.x + st.z); o[5] = float_word(turned ? 1.0f - v : v);
	}
	View v; memset(&v, 0, sizeof v); matrix_identity(&v.view); matrix_identity(&v.projection); v.projection.m[0] = v.projection.m[5] = 2.0f; v.projection.m[10] = -2.0f / 101.0f; v.projection.m[12] = v.projection.m[13] = -1.0f; v.projection.m[14] = -99.0f / 101.0f; v.near_clip = -1.0f; v.far_clip = 100.0f; v.orthographic = true; v.size = 0.5f;
	view_set(v, true); draw_values_reset(); draw_textures(source, 0);
	const Geometry g = { LAYOUT_SPRITE, address, 6 * 24, 0, 6, XSDK_PRIMITIVE_TRIANGLE_LIST }; const RMaterial m = material ? material : copy;
	if (pass >= 0) draw_geometry(m, (u32)pass, 0, 0, g); else for (int i = 0; i < render_material_pass_count(m); i++) draw_geometry(m, (u32)i, 0, 0, g);
	draw_textures(0, 0);
}

// ---- Apertura y cierre
bool draw_open(const RenderConfig* c)
{
	for (u32 i = 0; i < 2; i++) { ring.memory[i] = xsdk_gpu_alloc(c->dynamic_bytes); if (!ring.memory[i]) { XLOG("xenos: sin memoria de GPU para el anillo de %u bytes", (unsigned)c->dynamic_bytes); return false; } ring.address[i] = xsdk_gpu_address(ring.memory[i]); ring.pending[i] = false; }
	ring.used = 0; if (!gpu_block_alloc(&missing_channels, 32, 32)) return false;
	for (u32 i = 0; i < 8; i++) missing_channels.p[i] = i < 4 ? 0x3F800000 : 0;
	xsdk_gpu_set_resolve_clears(false, false); memset(&edram, 0, sizeof edram); draw_state_reset(); uploaded[0] = uploaded[1] = 0;
	uint32_t w = 0, h = 0; const NTSTATUS s = xsdk_present_open(XSDK_DISPLAY_720P, 2 + (c->buffers == 3), c->swap_interval ? c->swap_interval : 1, &w, &h);
	frame.display = NT_SUCCESS(s); frame.width = frame.display ? w : c->width; frame.height = frame.display ? h : c->height;
	if (frame.display) XLOG("xenos: pantalla %ux%u", (unsigned)w, (unsigned)h); else XLOG("xenos: sin salida de vídeo (0x%08X); se dibuja fuera de pantalla", (unsigned)s);
	const RTargetDesc d = { frame.width, frame.height, RFORMAT_RGBA8, 24, 1, RFILTER_BILINEAR, RWRAP_CLAMP }; memset(&screen, 0, sizeof screen); screen.buffers = 2 + (c->buffers == 3); screen.texture = render_target_create(&d); draw_values_reset(); target_set(0);
	return screen.texture != 0;
}

// Ritmo: espera al barrido, trabajo de la CPU y veces que la GPU seguía con el fotograma anterior.
static struct { u32 frames, late, missed; u64 wait, draw, begun; u32 gpu; bool measure; } pace;      // measure: la GPU no llega y conviene cronometrar un fotograma suyo
static u64 left_us; static u32 drawn_us;                // fin del dibujo anterior y lo que costó
// Con tres búferes, si sobra tiempo se espera como con dos: así no se añade retraso.
static void keep_pace()
{
	if (screen.buffers < 3 || !ring.pending[frame.slot ^ 1] || time_us() - left_us + drawn_us > 15000 || !xsdk_gpu_fence_done(ring.fence[frame.slot ^ 1])) return;
	XsdkPresentStats p; const u64 from = time_us();
	for (xsdk_present_stats(&p); p.flips < screen.sent && time_us() - from < 40000; xsdk_present_stats(&p)) (void)xsdk_thread_sleep(1);
}
// xsdk da el búfer al empezar el fotograma: mientras se espera, la Guía puede usar la eDRAM, así que no se deja nada en ella.
static bool frame_begin()
{
	target_flush(); edram.kept = false; if (!frame.display) return true;
	if (ring.pending[frame.slot ^ 1] && !xsdk_gpu_fence_done(ring.fence[frame.slot ^ 1])) pace.late++;
	keep_pace();
	screen.guide = xsdk_system_ui_open(); const NTSTATUS s = xsdk_present_begin(&screen.address, WAIT_MS); if (NT_SUCCESS(s)) return true;
	// Con la GPU colgada, enviarle algo más esperaría sin plazo: no se dibuja nada más.
	screen.failed = true; frame.open = false; XLOG("xenos: la salida de vídeo dejó de responder: 0x%08X", (unsigned)s); return false;
}

static void frame_end()
{
	const u64 begin = time_us(); target_set(0); target_begin(false); sweep_begin();
	if (frame.display) {
		xsdk_gpu_resolve(screen.address, frame.width, frame.height, 0); frame.stats.resolves++;
		if (NT_SUCCESS(xsdk_texture_init(&screen.front, XSDK_FORMAT_B8G8R8A8, frame.width, frame.height, 1, true))) { screen.front.texels = xsdk_present_pixels(screen.address); screen.front.address = screen.address; }
	} else { edram.dirty = true; target_flush(); }
	edram.live = edram.dirty = edram.kept = edram.screen_used = false; draw_state_reset(); if (swept.valid) { xsdk_gpu_set_resolve_clears(false, false); swept.system = system_draws(); } uploaded[0] = uploaded[1] = 0;      // la Guía carga sus constantes entre dos fotogramas
	ring.fence[frame.slot] = xsdk_gpu_fence(); ring.pending[frame.slot] = true; if (frame.display) { xsdk_present_end(); screen.sent++; }
	if (pace.measure && frame.display) {      // hasta que la GPU acaba, desde que se le empezó a mandar
		while (!xsdk_gpu_fence_done(ring.fence[frame.slot]) && time_us() - pace.begun < 100000) (void)xsdk_thread_sleep(1);
		pace.gpu = (u32)(time_us() - pace.begun); pace.measure = false;
	}
	const u32 used = ring.used + extra_bytes; extra_bytes = 0; frame.stats.dynamic_bytes_used = used; if (used > health.ring) health.ring = used;
	frame.slot ^= 1; frame.number++; if (frame.number % 64 == 0) meshes_idle();
	if (ring.pending[frame.slot] && !NT_SUCCESS(xsdk_gpu_wait(ring.fence[frame.slot], WAIT_MS))) XLOG_ONCE("xenos: la GPU no terminó un fotograma en %u ms", (unsigned)WAIT_MS);
	extra_drop(frame.slot); gpu_memory_collect(frame.slot); ring.used = 0; xsdk_gpu_invalidate(ring.address[frame.slot], frame.config.dynamic_bytes);
	if (!frame.display && frame.config.swap_interval) {      // sin refresco que esperar, el ritmo lo pone el reloj
		u64 now = time_us(); while (now < screen.next_us) { (void)xsdk_thread_sleep(1); now = time_us(); }
		screen.next_us = (now - screen.next_us > 16667 ? now : screen.next_us) + 16667 * frame.config.swap_interval;
	}
	frame.stats.gpu_wait_us = (u32)(time_us() - begin);
}

static const float screen_black[4] = { 0, 0, 0, 1 };
void render_wait_system_ui(void)
{
	if (!frame.open || !frame.display || screen.failed) return;
	screen.guide = xsdk_system_ui_open();
	while (screen.guide) { if (!frame_begin()) break; target_set(0); target_clear(NULL, screen_black, true, 1.0f); frame_end(); }
}
int render_has_display(void) { return frame.open && frame.display; }
void render_screen_size(int* width, int* height) { *width = (int)frame.width; *height = (int)frame.height; }
void draw_close()
{
	// Con la Guía abierta sigue haciendo falta presentar: es XAM quien la dibuja en cada cambio de imagen.
	render_wait_system_ui();
	if (!screen.failed) (void)xsdk_gpu_wait(xsdk_gpu_fence(), WAIT_MS);
	if (frame.display) xsdk_present_close();
	extra_drop(0); extra_drop(1); gpu_block_free(&missing_channels);
	for (u32 i = 0; i < 2; i++) { if (ring.memory[i]) xsdk_gpu_free(ring.memory[i]); ring.memory[i] = NULL; }
}

int render_open(const RenderConfig* config)
{
	if (frame.open) return 1;
	const NTSTATUS s = xsdk_gpu_open(); if (!NT_SUCCESS(s)) { XLOG("xenos: xsdk_gpu_open: 0x%08X", (unsigned)s); return 0; }
	memset(&frame, 0, sizeof frame); frame.config = *config; frame.number = 1; if (!frame.config.dynamic_bytes) frame.config.dynamic_bytes = 4 << 20;
	if (!draw_open(&frame.config) || !textures_open() || !shaders_open()) { render_close(); return 0; }
	layout_find(0, NULL);        // las disposiciones fijas tienen que estar antes del primer dibujo, haya mallas o no
	frame.open = true; scene_open(); XLOG("xenos: abierto; memoria de GPU %u bytes y anillo de 2 x %u", (unsigned)gpu_memory_used(), (unsigned)frame.config.dynamic_bytes); return 1;
}
void render_close(void)
{
	draw_close(); frame.open = false; scene_close(); meshes_close(); materials_close(); shaders_close(); textures_close(); gpu_memory_close();
	const NTSTATUS s = xsdk_gpu_close(); if (!NT_SUCCESS(s)) XLOG("xenos: xsdk_gpu_close: 0x%08X", (unsigned)s);
}
const RenderStats* render_stats(void) { return &frame.last; }

void render_frame(void)
{
	if (!frame.open) { if (screen.failed) (void)xsdk_thread_sleep(16); return; }
	const u64 begin = time_us(); if (!frame_begin()) return;
	const u64 work = pace.begun = time_us();
	if (callbacks.will_render_canvases) callbacks.will_render_canvases();
	lights_apply(); cameras_draw(); scene_overlays(); if (tracing == 2) { XLOG("relleno: %.2f pantallas en total, dibujos=%u, vuelcos=%u", (double)trace_total, (unsigned)frame.stats.draws, (unsigned)frame.stats.resolves); trace_total = 0; memset(trace_depth, 0, sizeof trace_depth); } scene_visibility(); scene_queued_clear(); textures_age();
	const u32 cpu = (u32)(time_us() - work); pace.wait += work - begin; pace.draw += cpu; drawn_us = cpu; frame_end(); left_us = time_us();
	frame.stats.cpu_us = cpu; frame.last = frame.stats; memset(&frame.stats, 0, sizeof frame.stats);
	if (++pace.frames >= 300) {
		XsdkPresentStats p; memset(&p, 0, sizeof p); if (frame.display) xsdk_present_stats(&p);
		XLOG("ritmo: fotograma %u, espera=%u us, dibujo=%u us, gpu ocupada=%u de %u, barridos perdidos=%u, gpu=%u us", (unsigned)frame.number, (unsigned)(pace.wait / pace.frames), (unsigned)(pace.draw / pace.frames), (unsigned)pace.late, (unsigned)pace.frames, (unsigned)(p.missed - pace.missed), (unsigned)pace.gpu);
		pace.measure = pace.late > 30; pace.gpu = 0; pace.frames = pace.late = 0; pace.wait = pace.draw = 0; pace.missed = p.missed;
	}
}

// ---- Captura
const XsdkTexture* screen_pixels(RTexture* handle)
{
	*handle = screen.texture; if (frame.display) return screen.front.texels ? &screen.front : NULL;
	const Texture* t = texture_get(screen.texture); return t && t->written && t->memory.p ? &t->x : NULL;
}
static void put_le(u8* p, u32 v, u32 bytes) { for (u32 i = 0; i < bytes; i++) p[i] = (u8)(v >> 8 * i); }
int render_capture(const char* path)
{
	enum { ROWS = 16 }; const u32 w = frame.width, h = frame.height, stride = (w * 3 + 3) & ~3u; u8 head[54]; memset(head, 0, sizeof head); head[0] = 'B'; head[1] = 'M';
	put_le(head + 2, 54 + stride * h, 4); put_le(head + 10, 54, 4); put_le(head + 14, 40, 4); put_le(head + 18, w, 4); put_le(head + 22, h, 4); put_le(head + 26, 1, 2); put_le(head + 28, 24, 2); put_le(head + 34, stride * h, 4);
	RColor32* rows = (RColor32*)malloc(w * ROWS * sizeof(RColor32)); u8* out = (u8*)malloc(stride * ROWS); const int fd = rows && out ? open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644) : -1; bool ok = fd >= 0 && write(fd, head, 54) == 54;
	for (u32 y = 0; ok && y < h; y += ROWS) {      // un BMP va de abajo arriba, como las lecturas de Unity
		const u32 n = h - y < (u32)ROWS ? h - y : (u32)ROWS; ok = render_target_read(0, 0, y, w, n, rows) != 0;
		for (u32 k = 0; ok && k < n; k++) for (u32 x = 0; x < w; x++) { const RColor32& c = rows[k * w + x]; u8* o = out + k * stride + x * 3; o[0] = c.b; o[1] = c.g; o[2] = c.r; }
		for (u32 done = 0; ok && done < stride * n;) { const ssize_t put = write(fd, out + done, stride * n - done); if (put <= 0) ok = false; else done += (u32)put; }
	}
	if (fd >= 0) close(fd);
	free(rows); free(out); if (!ok) XLOG("xenos: no se pudo guardar la captura");
	return ok;
}
