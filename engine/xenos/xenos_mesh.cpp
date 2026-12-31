// Memoria de la GPU, anillo del fotograma, disposiciones de vértices y mallas.
#include "xenos.h"

void* xen_alloc(size_t bytes) { void* p = calloc(1, bytes); if (!p) XLOG("xenos: sin memoria para %u bytes", (unsigned)bytes); return p; }

// ---- Reparto de la memoria de la GPU: primer hueco que valga, con los huecos ordenados y unidos.
// La memoria de la GPU va en páginas de 64 KB. Lo grande que las llena bien va suelto y vuelve al sistema al soltarlo; lo demás, en
// bloques pequeños: uno de 1 MB quedaba retenido por una sola textura viva.
enum { HEAP_BYTES = 256 << 10, HEAP_BIG = 192 << 10, HEAP_ALONE = 128 << 10, HEAP_PAGE = 64 << 10 };
static bool block_alone(u32 bytes) { const u32 left = (0u - bytes) & (HEAP_PAGE - 1); return bytes >= HEAP_BIG || (bytes >= HEAP_ALONE && left * 8 <= bytes); }
struct Hole { u32 at, size; };
struct Heap { volatile u32* base; Vec<Hole> holes; };
static Vec<Heap> heaps; static Vec<GpuBlock> garbage[2]; static u32 gpu_bytes, gpu_pages;
// Lo pedido al sistema, en páginas enteras y con los huecos de los bloques: es lo que falta de la memoria libre de la consola.
u32 gpu_memory_used() { return gpu_pages; }
static u32 page_up(u32 bytes) { return (bytes + HEAP_PAGE - 1) & ~(u32)(HEAP_PAGE - 1); }

static bool heap_take(u32 index, u32 bytes, u32 align, GpuBlock* b)
{
	Vec<Hole>& h = heaps[index].holes;
	for (u32 i = 0; i < h.count; i++) {
		const u32 at = (h[i].at + align - 1) & ~(align - 1), skip = at - h[i].at; if (h[i].size < skip + bytes) continue;
		const Hole rest = { at + bytes, h[i].size - skip - bytes };
		if (skip) { h[i].size = skip; if (rest.size) { h.push(rest); for (u32 k = h.count - 1; k > i + 1; k--) { const Hole t = h[k]; h[k] = h[k - 1]; h[k - 1] = t; } } }
		else if (rest.size) h[i] = rest;
		else h.remove(i);
		b->p = heaps[index].base + at / 4; b->size = bytes; b->chunk = (s32)index; return true;
	}
	return false;
}
static bool block_take(GpuBlock* b, u32 bytes, u32 align)
{
	if (block_alone(bytes)) { b->p = xsdk_gpu_alloc(bytes); b->size = bytes; b->chunk = -1; if (b->p) gpu_pages += page_up(bytes); }
	else {
		for (u32 i = 0; i < heaps.count; i++) if (heap_take(i, bytes, align, b)) { gpu_bytes += bytes; return true; }
		// Un bloque devuelto deja su sitio en la lista: los GpuBlock guardan el número.
		u32 k = 0; while (k < heaps.count && heaps[k].base) k++;
		if (k == heaps.count) { Heap h; memset(&h, 0, sizeof h); if (!heaps.push(h)) return false; }
		Heap& h = heaps[k]; const Hole all = { 0, HEAP_BYTES }; h.holes.count = 0;
		if (!h.holes.push(all)) return false;
		h.base = xsdk_gpu_alloc(HEAP_BYTES);
		if (h.base) { gpu_pages += HEAP_BYTES; heap_take(k, bytes, align, b); } else h.holes.count = 0;
	}
	if (!b->p) return false;
	gpu_bytes += bytes; return true;
}
bool gpu_block_alloc(GpuBlock* b, u32 bytes, u32 align)
{
	bytes = (bytes + 31) & ~31u; memset(b, 0, sizeof *b); if (align < 32) align = 32;
	if (block_take(b, bytes, align)) return true;
	// Lo soltado en los dos últimos fotogramas sigue ocupado hasta que la GPU los pase: se la espera antes de rendirse.
	if ((garbage[0].count || garbage[1].count) && NT_SUCCESS(xsdk_gpu_wait(xsdk_gpu_fence(), 5000))) { gpu_memory_collect(0); gpu_memory_collect(1); draw_state_reset(); if (block_take(b, bytes, align)) return true; }
	XLOG("xenos: sin memoria de GPU para %u bytes; en uso %u", (unsigned)bytes, (unsigned)gpu_bytes); return false;
}
void gpu_block_free(GpuBlock* b) { if (b->p) garbage[frame.slot].push(*b); memset(b, 0, sizeof *b); }
static void block_return(const GpuBlock& b)
{
	gpu_bytes -= b.size; if (b.chunk < 0) { xsdk_gpu_free(b.p); gpu_pages -= page_up(b.size); return; }
	Vec<Hole>& h = heaps[(u32)b.chunk].holes; const Hole n = { (u32)(b.p - heaps[(u32)b.chunk].base) * 4, b.size };
	u32 k = 0; while (k < h.count && h[k].at < n.at) k++;
	h.push(n); for (u32 j = h.count - 1; j > k; j--) { const Hole t = h[j]; h[j] = h[j - 1]; h[j - 1] = t; }
	if (k + 1 < h.count && h[k].at + h[k].size == h[k + 1].at) { h[k].size += h[k + 1].size; h.remove(k + 1); }
	if (k && h[k - 1].at + h[k - 1].size == h[k].at) { h[k - 1].size += h[k].size; h.remove(k); }
	// Se guarda un bloque vacío de sobra; los demás vuelven al sistema.
	if (h.count != 1 || h[0].size != HEAP_BYTES) return;
	for (u32 i = 0; i < heaps.count; i++) if (i != (u32)b.chunk && heaps[i].base && heaps[i].holes.count == 1 && heaps[i].holes[0].size == HEAP_BYTES) { xsdk_gpu_free(heaps[(u32)b.chunk].base); gpu_pages -= HEAP_BYTES; heaps[(u32)b.chunk].base = NULL; h.count = 0; return; }
}
void gpu_block_release(GpuBlock* b) { if (b->p) block_return(*b); memset(b, 0, sizeof *b); }
void gpu_memory_collect(u32 slot) { Vec<GpuBlock>& g = garbage[slot]; for (u32 i = 0; i < g.count; i++) block_return(g[i]); g.count = 0; }
// Lo soltado espera dos fotogramas a que la GPU acabe con él. Tras vaciar una escena se cobra ya: la siguiente empieza a pedir enseguida.
void render_memory_reclaim(void)
{
	if (!frame.open || (!garbage[0].count && !garbage[1].count) || !NT_SUCCESS(xsdk_gpu_wait(xsdk_gpu_fence(), 5000))) return;
	gpu_memory_collect(0); gpu_memory_collect(1); draw_state_reset();
}
void gpu_memory_close()
{
	gpu_memory_collect(0); gpu_memory_collect(1);
	for (u32 i = 0; i < heaps.count; i++) { if (heaps[i].base) xsdk_gpu_free(heaps[i].base); heaps[i].holes.drop(); }
	heaps.drop(); gpu_bytes = gpu_pages = 0;
}

// Con palabras de 32 bits: esa memoria no admite otra cosa si el compilador decide juntar escrituras.
void gpu_copy(volatile u32* to, const void* from, u32 bytes)
{
	if (bytes >= 256 && !((uintptr_t)from & 3)) { memcpy((void*)to, from, bytes); return; }
	const u8* f = (const u8*)from; for (u32 i = 0; i < bytes; i += 4) { u32 v = 0; memcpy(&v, f + i, bytes - i < 4 ? bytes - i : 4); to[i / 4] = v; }
}

// ---- Disposiciones de vértices
static Vec<Layout> layouts;
const Layout* layout_get(u32 l) { return l < layouts.count ? &layouts[l] : NULL; }
u32 layout_find(u32 stride, const RVertexChannel* channels)
{
	if (!layouts.count) {
		static const struct { u32 stride; RVertexChannel c[8]; } own[LAYOUT_FIXED] = {
			{ 24, { { 0, RVERTEX_FLOAT, 3, 0 }, {}, {}, { 12, RVERTEX_UNORM8, 4, 0 }, { 16, RVERTEX_FLOAT, 2, 0 }, {}, {}, {} } },
			{ 32, { { 0, RVERTEX_FLOAT, 3, 0 }, {}, {}, { 12, RVERTEX_UNORM8, 4, 0 }, { 16, RVERTEX_FLOAT, 2, 0 }, { 24, RVERTEX_FLOAT, 2, 0 }, {}, {} } },
			{ sizeof(RUiVertex), { { 0, RVERTEX_FLOAT, 3, 0 }, { 12, RVERTEX_FLOAT, 3, 0 }, { 24, RVERTEX_FLOAT, 4, 0 }, { 40, RVERTEX_UNORM8, 4, 0 }, { 44, RVERTEX_FLOAT, 2, 0 }, { 52, RVERTEX_FLOAT, 2, 0 }, { 60, RVERTEX_FLOAT, 2, 0 }, { 68, RVERTEX_FLOAT, 2, 0 } } },
			{ sizeof(RDynamicVertex), { { 0, RVERTEX_FLOAT, 3, 0 }, {}, {}, { 12, RVERTEX_UNORM8, 4, 0 }, { 16, RVERTEX_FLOAT, 4, 0 }, {}, {}, {} } } };
		for (u32 i = 0; i < LAYOUT_FIXED; i++) { Layout l; memset(&l, 0, sizeof l); l.stride = own[i].stride; memcpy(l.channels, own[i].c, sizeof own[i].c); layouts.push(l); }
	}
	if (!channels) return LAYOUT_SPRITE;
	Layout l; memset(&l, 0, sizeof l); l.stride = stride; for (u32 i = 0; i < RCHANNEL_COUNT; i++) if (channels[i].format && channels[i].dimension) l.channels[i] = channels[i];
	for (u32 i = 0; i < layouts.count; i++) if (!memcmp(&layouts[i], &l, sizeof l)) return i;
	return layouts.push(l) ? layouts.count - 1 : 0xFFFFFFFFu;
}

// ---- Mallas. La copia de la CPU se conserva mientras la GPU no la tenga, o siempre si la malla es dinámica.
static Pool<Mesh> meshes;
Mesh* mesh_get(RMesh m) { return meshes.get(m); }
static u32 round4(u32 v) { return (v + 3) & ~3u; }

RMesh render_mesh_create(int dynamic) { const RMesh h = meshes.create(); Mesh* m = meshes.get(h); if (m) m->dynamic = dynamic != 0; return h; }
int render_mesh_set(RMesh h, const RMeshData* d)
{
	Mesh* m = meshes.get(h); if (!m || (!d->stride && d->vertex_count) || d->stride % 4) return 0;      // vacía y sin disposición es válida: la parte de un esqueleto que ahora no enseña nada
	for (u32 i = 0; i < RCHANNEL_COUNT; i++) if (d->channels[i].format && d->channels[i].stream) { XLOG("xenos: malla con varios flujos de vértices"); return 0; }
	const u32 vb = d->stride * d->vertex_count, ib = d->index_count * 2; u8* v = (u8*)malloc(vb + 4); u16* i = (u16*)malloc(round4(ib) + 4);
	if (!v || !i || !m->parts.assign(d->submeshes, d->submesh_count)) { free(v); free(i); return 0; }
	memcpy(v, d->vertices, vb); memcpy(i, d->indices, ib); if (d->index_count & 1) i[d->index_count] = 0;
	free(m->vertices); free(m->indices); m->vertices = v; m->indices = i; gpu_block_free(&m->gpu);
	m->stride = d->stride; m->vertex_count = d->vertex_count; m->index_count = d->index_count; m->bounds = d->bounds; m->layout = layout_find(d->stride, d->channels); m->ring_frame = 0; m->vertex_address = 0; m->used_frame = frame.number; return 1;
}
int render_mesh_touch(RMesh h) { Mesh* m = meshes.get(h); if (!m) return 1; m->used_frame = frame.number; return !m->dynamic || m->vertices || !m->vertex_count || !m->index_count; }
// Las mallas de los enemigos que ya pasaron siguen vivas hasta el final de la canción: su copia, que el motor también tiene, son varios MB.
void meshes_idle()
{
	enum { IDLE = 90 };
	for (u32 i = 0; i < meshes.top; i++) {
		Mesh* m = meshes.at(i); if (!m || !m->dynamic || !m->vertices || frame.number - m->used_frame < IDLE) continue;
		free(m->vertices); free(m->indices); m->vertices = NULL; m->indices = NULL; m->vertex_address = 0; m->ring_frame = 0;
	}
}
void render_mesh_destroy(RMesh h) { Mesh* m = meshes.get(h); if (!m) return; free(m->vertices); free(m->indices); m->parts.drop(); gpu_block_free(&m->gpu); meshes.destroy(h); }

bool mesh_upload(Mesh* m)
{
	m->used_frame = frame.number;      // dibujarla también es usarla: una lista de órdenes ya grabada no pasa por render_mesh_touch
	if (m->gpu.p || (m->dynamic && m->vertex_address && m->ring_frame == frame.number)) return true;
	if (!m->vertices || !m->vertex_count || !m->index_count) return false;
	const u32 vb = m->stride * m->vertex_count, ib = round4(m->index_count * 2); volatile u32* v; volatile u32* i;
	if (m->dynamic) {
		v = ring_alloc(vb, &m->vertex_address); i = ring_alloc(ib, &m->index_address); if (!v || !i) { m->vertex_address = 0; return false; }
		m->ring_frame = frame.number;
	} else {
		if (!gpu_block_alloc(&m->gpu, vb + ib, 32)) return false;
		v = m->gpu.p; i = v + vb / 4; m->vertex_address = xsdk_gpu_address(v); m->index_address = m->vertex_address + vb;
	}
	gpu_copy(v, m->vertices, vb); gpu_copy(i, m->indices, ib);
	if (!m->dynamic) { xsdk_gpu_invalidate(m->vertex_address, vb + ib); free(m->vertices); free(m->indices); m->vertices = NULL; m->indices = NULL; }
	return true;
}
bool mesh_cpu(Mesh* m)
{
	if (m->vertices) return true;
	if (!m->gpu.p) return false;
	const u32 vb = m->stride * m->vertex_count, ib = round4(m->index_count * 2); m->vertices = (u8*)malloc(vb + 4); m->indices = (u16*)malloc(ib + 4);
	if (!m->vertices || !m->indices) { free(m->vertices); free(m->indices); m->vertices = NULL; m->indices = NULL; return false; }
	for (u32 i = 0; i < vb / 4; i++) ((volatile u32*)m->vertices)[i] = m->gpu.p[i];
	for (u32 i = 0; i < ib / 4; i++) ((volatile u32*)m->indices)[i] = m->gpu.p[vb / 4 + i];
	return true;
}
void meshes_close() { for (u32 i = 0; i < meshes.top; i++) { Mesh* m = meshes.at(i); if (m) { mesh_cpu(m); gpu_block_free(&m->gpu); } } }

// ---- Matrices
void matrix_mul(RMatrix* o, const RMatrix* a, const RMatrix* b)
{
	RMatrix r; for (int c = 0; c < 4; c++) for (int f = 0; f < 4; f++) r.m[c * 4 + f] = a->m[f] * b->m[c * 4] + a->m[4 + f] * b->m[c * 4 + 1] + a->m[8 + f] * b->m[c * 4 + 2] + a->m[12 + f] * b->m[c * 4 + 3];
	*o = r;
}
void matrix_identity(RMatrix* o) { memset(o, 0, sizeof *o); o->m[0] = o->m[5] = o->m[10] = o->m[15] = 1.0f; }
float matrix_determinant3(const RMatrix* x) { const float* m = x->m; return m[0] * (m[5] * m[10] - m[6] * m[9]) - m[4] * (m[1] * m[10] - m[2] * m[9]) + m[8] * (m[1] * m[6] - m[2] * m[5]); }
bool matrix_inverse(RMatrix* o, const RMatrix* x)
{
	const float* m = x->m; float a[6], b[6];
	a[0] = m[0] * m[5] - m[1] * m[4]; a[1] = m[0] * m[6] - m[2] * m[4]; a[2] = m[0] * m[7] - m[3] * m[4]; a[3] = m[1] * m[6] - m[2] * m[5]; a[4] = m[1] * m[7] - m[3] * m[5]; a[5] = m[2] * m[7] - m[3] * m[6];
	b[0] = m[8] * m[13] - m[9] * m[12]; b[1] = m[8] * m[14] - m[10] * m[12]; b[2] = m[8] * m[15] - m[11] * m[12]; b[3] = m[9] * m[14] - m[10] * m[13]; b[4] = m[9] * m[15] - m[11] * m[13]; b[5] = m[10] * m[15] - m[11] * m[14];
	const float d = a[0] * b[5] - a[1] * b[4] + a[2] * b[3] + a[3] * b[2] - a[4] * b[1] + a[5] * b[0]; if (d == 0.0f) { matrix_identity(o); return false; }
	const float k = 1.0f / d; RMatrix r;
	r.m[0] = (m[5] * b[5] - m[6] * b[4] + m[7] * b[3]) * k; r.m[1] = (-m[1] * b[5] + m[2] * b[4] - m[3] * b[3]) * k; r.m[2] = (m[13] * a[5] - m[14] * a[4] + m[15] * a[3]) * k; r.m[3] = (-m[9] * a[5] + m[10] * a[4] - m[11] * a[3]) * k;
	r.m[4] = (-m[4] * b[5] + m[6] * b[2] - m[7] * b[1]) * k; r.m[5] = (m[0] * b[5] - m[2] * b[2] + m[3] * b[1]) * k; r.m[6] = (-m[12] * a[5] + m[14] * a[2] - m[15] * a[1]) * k; r.m[7] = (m[8] * a[5] - m[10] * a[2] + m[11] * a[1]) * k;
	r.m[8] = (m[4] * b[4] - m[5] * b[2] + m[7] * b[0]) * k; r.m[9] = (-m[0] * b[4] + m[1] * b[2] - m[3] * b[0]) * k; r.m[10] = (m[12] * a[4] - m[13] * a[2] + m[15] * a[0]) * k; r.m[11] = (-m[8] * a[4] + m[9] * a[2] - m[11] * a[0]) * k;
	r.m[12] = (-m[4] * b[3] + m[5] * b[1] - m[6] * b[0]) * k; r.m[13] = (m[0] * b[3] - m[1] * b[1] + m[2] * b[0]) * k; r.m[14] = (-m[12] * a[3] + m[13] * a[1] - m[14] * a[0]) * k; r.m[15] = (m[8] * a[3] - m[9] * a[1] + m[10] * a[0]) * k;
	*o = r; return true;
}
