// Mesh: un solo flujo entrelazado con la disposición que pidió C# o la de los datos.
#include "render.h"

static const uint8_t format_bytes[] = { 0, 4, 2, 1, 1, 2, 2, 1, 1, 2, 2, 4, 4 };           // por RVertexFormat; detrás, los enteros, que solo salen en los huesos
uint32_t channel_bytes(const RVertexChannel& c) { return c.format < sizeof(format_bytes) ? format_bytes[c.format] * c.dimension : 0; }

static void layout_set(MuseMesh* m, const RVertexChannel* want)
{
	RVertexChannel to[RCHANNEL_COUNT];
	uint32_t stride = 0;
	for (int i = 0; i < RCHANNEL_COUNT; i++)
	{
		to[i] = want[i];
		to[i].offset = stride;
		to[i].stream = 0;
		stride += (channel_bytes(to[i]) + 3) & ~3u;
	}
	uint8_t* data = stride && m->vertex_count ? (uint8_t*)muse_alloc(stride * m->vertex_count, MUSE_MEM_MESH) : NULL;
	for (int i = 0; data && i < RCHANNEL_COUNT; i++)
	{
		const RVertexChannel& a = m->channels[i];
		const uint32_t n = channel_bytes(to[i]);
		if (n == 0 || a.format != to[i].format || a.dimension != to[i].dimension || m->vertices == NULL) continue;
		for (uint32_t v = 0; v < m->vertex_count; v++) memcpy(data + v * stride + to[i].offset, m->vertices + v * m->stride + a.offset, n);
	}
	muse_free(m->vertices);
	m->vertices = data;
	m->stride = stride;
	memcpy(m->channels, to, sizeof(to));
}

void mesh_set_channel(MuseMesh* m, int channel, int format, int dimension, const void* from, uint32_t from_stride, uint32_t count)
{
	if (channel == RCHANNEL_POSITION && count != m->vertex_count)
	{
		// Unity cambia el número de vértices y conserva los demás canales de los que quedan.
		uint8_t* data = count && m->stride ? (uint8_t*)muse_alloc(count * m->stride, MUSE_MEM_MESH) : NULL;
		if (data && m->vertices) memcpy(data, m->vertices, (count < m->vertex_count ? count : m->vertex_count) * m->stride);
		muse_free(m->vertices);
		m->vertices = data;
		m->vertex_count = count;
	}
	m->dirty = true;
	if (count == 0 && m->vertex_count == 0) return;  // malla vacía: se guarda la disposición para la próxima vez
	if (count == 0 || m->channels[channel].format != format || m->channels[channel].dimension != dimension)
	{
		RVertexChannel want[RCHANNEL_COUNT];
		memcpy(want, m->channels, sizeof(want));
		want[channel].format = count ? format : RVERTEX_NONE;
		want[channel].dimension = count ? dimension : 0;
		layout_set(m, want);
	}
	if (count == 0 || m->vertices == NULL) return;
	const RVertexChannel& c = m->channels[channel];
	const uint32_t n = channel_bytes(c);
	uint8_t* to = m->vertices + c.offset;
	const uint8_t* p = (const uint8_t*)from;
	for (uint32_t v = 0; v < count; v++, to += m->stride, p += from_stride) memcpy(to, p, n);
}

void mesh_interleave(MuseMesh* m, const RVertexChannel* serial, uint32_t channels, const uint8_t* data, uint32_t size, uint32_t vertices)
{
	uint32_t stride[4] = { 0, 0, 0, 0 }, start[4] = { 0, 0, 0, 0 };
	RVertexChannel want[RCHANNEL_COUNT];
	memset(want, 0, sizeof(want));
	for (uint32_t i = 0; i < channels; i++)
	{
		RVertexChannel c = serial[i];
		c.dimension &= 15;
		if (c.dimension == 0) continue;
		if (c.stream > 3 || c.format > (i < RCHANNEL_COUNT ? 5 : 11)) { muse_warn_once("malla: canal con flujo o formato sin soporte", NULL); return; }
		c.format++;                                  // VertexFormat de los datos a RVertexFormat
		const uint32_t end = c.offset + channel_bytes(c);
		if (end > stride[c.stream]) stride[c.stream] = end;
		if (i < RCHANNEL_COUNT) want[i] = c;
	}
	uint32_t at = 0;
	for (int s = 0; s < 4; s++) { stride[s] = (stride[s] + 3) & ~3u; at = (at + 15) & ~15u; start[s] = at; at += stride[s] * vertices; }
	if (at > size + 15) { muse_warn_once("malla: faltan datos de vértices", NULL); return; }
	m->vertex_count = vertices;
	muse_free(m->vertices);
	m->vertices = NULL;
	layout_set(m, want);
	for (int i = 0; i < RCHANNEL_COUNT && m->vertices; i++)
	{
		const uint32_t n = channel_bytes(want[i]);
		if (n == 0) continue;
		const uint8_t* p = data + start[want[i].stream] + want[i].offset;
		uint8_t* to = m->vertices + m->channels[i].offset;
		for (uint32_t v = 0; v < vertices; v++, p += stride[want[i].stream], to += m->stride) memcpy(to, p, n);
	}
}

static float from_half(uint16_t h)
{
	const int e = h >> 10 & 31, k = h & 1023;
	const float v = e == 0 ? k * 5.9604644775390625e-8f : __builtin_ldexpf((float)(k | 1024), e - 25);
	return h & 0x8000 ? -v : v;
}
static float component(const uint8_t* p, int format, int i)
{
	switch (format)
	{
		case RVERTEX_FLOAT: return ((const float*)p)[i];
		case RVERTEX_HALF: return from_half(((const uint16_t*)p)[i]);
		case RVERTEX_UNORM8: return p[i] * (1 / 255.0f);
		case RVERTEX_SNORM8: { const float v = ((const int8_t*)p)[i] * (1 / 127.0f); return v < -1 ? -1 : v; }
		case RVERTEX_UNORM16: return ((const uint16_t*)p)[i] * (1 / 65535.0f);
		case RVERTEX_SNORM16: { const float v = ((const int16_t*)p)[i] * (1 / 32767.0f); return v < -1 ? -1 : v; }
	}
	return 0;
}
bool muse_mesh_channel(const MuseMesh* m, int channel, float* to, uint32_t dimension, uint32_t stride_floats)
{
	const RVertexChannel* c = channel >= 0 && channel < RCHANNEL_COUNT ? &m->channels[channel] : NULL;
	const bool present = c && c->dimension && m->vertices;
	// Lo que falta vale cero, salvo el color, que es blanco, y la cuarta componente, que es 1.
	const float missing = channel == RCHANNEL_COLOR ? 1 : 0;
	for (uint32_t v = 0; v < m->vertex_count; v++, to += stride_floats)
	{
		const uint8_t* p = present ? m->vertices + v * m->stride + c->offset : NULL;
		for (uint32_t i = 0; i < dimension; i++) to[i] = present && i < c->dimension ? component(p, c->format, i) : i == 3 ? 1 : missing;
	}
	return present;
}

void mesh_bounds(MuseMesh* m)
{
	memset(&m->bounds, 0, sizeof(m->bounds));
	const RVertexChannel& c = m->channels[RCHANNEL_POSITION];
	if (m->vertex_count == 0 || m->vertices == NULL || c.format != RVERTEX_FLOAT) return;
	float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
	for (uint32_t v = 0; v < m->vertex_count; v++)
	{
		const float* p = (const float*)(m->vertices + v * m->stride + c.offset);
		for (int i = 0; i < 3; i++)
		{
			const float x = i < c.dimension ? p[i] : 0;
			if (x < lo[i]) lo[i] = x;
			if (x > hi[i]) hi[i] = x;
		}
	}
	for (int i = 0; i < 3; i++) { (&m->bounds.m_Center.x)[i] = (lo[i] + hi[i]) * 0.5f; (&m->bounds.m_Extents.x)[i] = (hi[i] - lo[i]) * 0.5f; }
}

struct MeshData : MuseMesh { bool dynamic, created_dynamic; MeshSkin skin; };
const MeshSkin* mesh_skin(const MuseMesh* mesh) { const MeshData* m = (const MeshData*)mesh; return m->skin.weights && m->skin.bind && m->skin.vertices == m->vertex_count ? &m->skin : NULL; }
void mesh_flush(MuseMesh* mesh)
{
	MeshData* m = (MeshData*)mesh;
	if (m->handle && !m->dirty && render_mesh_touch(m->handle)) return;
	drawing_open();
	if (m->handle && m->dynamic != m->created_dynamic) { render_mesh_destroy(m->handle); m->handle = 0; }
	if (m->handle == 0)
	{
		m->handle = render_mesh_create(m->dynamic);
		m->created_dynamic = m->dynamic;
		resource_epoch++;
		if (m->handle == 0) { muse_warn_once("malla: el dibujo no la pudo crear", NULL); return; }
	}
	RMeshData d;
	memset(&d, 0, sizeof(d));
	d.vertices = m->vertices;
	d.stride = m->stride;
	d.vertex_count = m->vertex_count;
	memcpy(d.channels, m->channels, sizeof(d.channels));
	d.indices = m->indices;
	d.index_count = m->index_count;
	d.submeshes = m->submeshes.data;
	d.submesh_count = m->submeshes.count;
	memcpy(&d.bounds, &m->bounds, sizeof(d.bounds));
	if (!render_mesh_set(m->handle, &d)) muse_warn_once("malla: el dibujo rechazó los datos", NULL);
	m->dirty = false;
}
RMesh muse_mesh_handle(MuseId id)
{
	MuseMesh* m = muse_ref<MuseMesh>(id);
	if (m == NULL || m->type->class_id != MUSE_CLASS_Mesh) return 0;
	mesh_flush(m);
	return m->handle;
}

// ---- Huesos: hasta cuatro por vértice, como los guarda Unity 2019 en los canales 12 (pesos) y 13 (índices)
enum { CHANNEL_WEIGHT = 12, CHANNEL_JOINT = 13 };
static void read_skin(MeshData* m, const RVertexChannel* serial, uint32_t channels, const uint8_t* data, uint32_t size, uint32_t vertices)
{
	if (channels <= CHANNEL_JOINT || (serial[CHANNEL_WEIGHT].dimension & 15) == 0 || (serial[CHANNEL_JOINT].dimension & 15) == 0 || m->vertices == NULL) return;
	uint32_t stride[4] = { 0, 0, 0, 0 }, start[4], at = 0;
	for (uint32_t i = 0; i < channels; i++)
	{
		RVertexChannel c = serial[i];
		c.dimension &= 15;
		c.format++;
		if (c.dimension && c.offset + channel_bytes(c) > stride[c.stream & 3]) stride[c.stream & 3] = c.offset + channel_bytes(c);
	}
	for (int s = 0; s < 4; s++) { stride[s] = (stride[s] + 3) & ~3u; at = (at + 15) & ~15u; start[s] = at; at += stride[s] * vertices; }
	if (at > size + 15) return;
	RVertexChannel w = serial[CHANNEL_WEIGHT], j = serial[CHANNEL_JOINT];
	w.dimension &= 15; w.format++;
	j.dimension &= 15;                               // VertexAttributeFormat: 6 y 7 de 8 bits, 8 y 9 de 16, 10 y 11 de 32
	if (w.format > RVERTEX_SNORM16 || j.format < 6) { muse_warn_once("malla: pesos de hueso en un formato sin soporte", NULL); return; }
	m->skin.vertices = vertices;
	m->skin.weights = (float*)muse_alloc(vertices * 16, MUSE_MEM_MESH);
	m->skin.joints = (uint16_t*)muse_alloc(vertices * 8, MUSE_MEM_MESH);
	for (uint32_t v = 0; v < vertices; v++)
	{
		const uint8_t* a = data + start[w.stream & 3] + v * stride[w.stream & 3] + w.offset;
		const uint8_t* b = data + start[j.stream & 3] + v * stride[j.stream & 3] + j.offset;
		for (int i = 0; i < 4; i++)
		{
			m->skin.weights[v * 4 + i] = i < w.dimension ? component(a, w.format, i) : w.dimension == 1 && i == 0 ? 1 : 0;
			m->skin.joints[v * 4 + i] = i >= j.dimension ? 0 : j.format < 8 ? b[i] : j.format < 10 ? ((const uint16_t*)b)[i] : (uint16_t)((const uint32_t*)b)[i];
		}
	}
}

// ---- Tipo
static void read_packed(MuseReader* r, bool range) { muse_read_u32(r); if (range) read_skip(r, 8); read_skip_bytes(r); muse_read_u8(r); muse_read_align(r); }
static bool read_mesh(MuseObject* o, MuseReader* r)
{
	MeshData* m = (MeshData*)o;
	m->name = muse_read_string(r, MUSE_MEM_MESH);
	struct Part { uint32_t first_byte, count; int32_t topology; uint32_t base; };
	MuseArray<Part> parts = { NULL, 0, 0 };
	for (uint32_t n = muse_read_count(r, 48); n--; )
	{
		Part p;
		p.first_byte = muse_read_u32(r); p.count = muse_read_u32(r); p.topology = muse_read_i32(r); p.base = muse_read_u32(r);
		read_skip(r, 32);                            // firstVertex, vertexCount y caja
		parts.push(p, MUSE_MEM_MESH);
	}
	const uint32_t shapes[2] = { 40, 12 };           // vértices y formas de las mezclas, sin soporte
	uint32_t blend = 0;
	for (int i = 0; i < 2; i++) { const uint32_t n = muse_read_count(r, shapes[i]); read_skip(r, n * shapes[i]); blend += n; }
	for (uint32_t n = muse_read_count(r, 16); n--; ) { read_skip_bytes(r); read_skip(r, 12); }
	read_skip(r, muse_read_count(r, 4) * 4);
	const uint32_t bones = muse_read_count(r, 64);
	if (bones)
	{
		m->skin.bones = bones;
		m->skin.bind = (MuseMatrix4x4*)muse_alloc(bones * sizeof(MuseMatrix4x4), MUSE_MEM_MESH);
		for (uint32_t b = 0; b < bones; b++)
		{
			float e[16];                                 // en los datos va por filas
			muse_read_floats(r, e, 16);
			for (int i = 0; i < 16; i++) (&m->skin.bind[b].m00)[(i & 3) * 4 + (i >> 2)] = e[i];
		}
	}
	read_skip(r, muse_read_count(r, 4) * 4);
	muse_read_u32(r);
	read_skip(r, muse_read_count(r, 24) * 24);
	read_skip(r, muse_read_count(r, 4) * 4);
	const uint8_t compression = muse_read_u8(r);
	m->readable = muse_read_bool(r);
	read_skip(r, 2); muse_read_align(r);
	const int32_t wide = muse_read_i32(r);
	const uint32_t index_bytes = muse_read_count(r, 1);
	const uint8_t* indices = r->data + r->at;
	read_skip(r, index_bytes); muse_read_align(r);
	const uint32_t vertices = muse_read_u32(r);
	RVertexChannel serial[16];
	uint32_t channels = 0;
	for (uint32_t n = muse_read_count(r, 4); n--; )
	{
		RVertexChannel c;
		c.stream = muse_read_u8(r); c.offset = muse_read_u8(r); c.format = muse_read_u8(r); c.dimension = muse_read_u8(r);
		if (channels < 16) serial[channels++] = c;
	}
	const uint32_t vertex_bytes = muse_read_count(r, 1);
	const uint8_t* data = r->data + r->at;
	read_skip(r, vertex_bytes); muse_read_align(r);
	static const bool ranges[10] = { true, true, true, true, false, false, false, true, false, false };
	for (int i = 0; i < 10; i++) read_packed(r, ranges[i]);
	muse_read_u32(r);
	muse_read_floats(r, &m->bounds.m_Center.x, 6);
	muse_read_i32(r);
	read_skip_bytes(r); read_skip_bytes(r);
	read_skip(r, 8);
	read_skip(r, 8);
	read_skip_bytes(r);
	if (r->failed) { parts.clear(); return false; }
	if (compression || blend) muse_warn_once("malla: comprimida o con mezclas de forma, sin soporte", NULL);

	mesh_interleave(m, serial, channels, data, vertex_bytes, vertices);
	if (bones) read_skin(m, serial, channels, data, vertex_bytes, vertices);
	const uint32_t size = wide ? 4 : 2;
	m->index_count = index_bytes / size;
	m->indices = m->index_count ? (uint16_t*)muse_alloc(m->index_count * 2, MUSE_MEM_MESH) : NULL;
	if (wide) for (uint32_t i = 0; i < m->index_count; i++) m->indices[i] = (uint16_t)mub_u32(indices + i * 4);
	else if (m->indices) memcpy(m->indices, indices, index_bytes);
	if (vertices > 65536) muse_warn_once("malla: más de 65536 vértices", NULL);
	for (uint32_t i = 0; i < parts.count; i++)
	{
		const RSubMesh s = { parts[i].first_byte / size, parts[i].count, parts[i].base, parts[i].topology };
		m->submeshes.push(s, MUSE_MEM_MESH);
	}
	parts.clear();
	m->dirty = true;
	return true;
}
static void clone_mesh(MuseObject* to, const MuseObject* from, const MuseRemap*)
{
	MeshData* m = (MeshData*)to;
	const MeshData* s = (const MeshData*)from;
	m->stride = s->stride;
	m->vertex_count = s->vertex_count;
	memcpy(m->channels, s->channels, sizeof(m->channels));
	if (s->vertices) { m->vertices = (uint8_t*)muse_alloc(s->stride * s->vertex_count, MUSE_MEM_MESH); memcpy(m->vertices, s->vertices, s->stride * s->vertex_count); }
	m->index_count = s->index_count;
	if (s->indices) { m->indices = (uint16_t*)muse_alloc(s->index_count * 2, MUSE_MEM_MESH); memcpy(m->indices, s->indices, s->index_count * 2); }
	for (uint32_t i = 0; i < s->submeshes.count; i++) m->submeshes.push(s->submeshes[i], MUSE_MEM_MESH);
	if (s->skin.bind)
	{
		m->skin.bones = s->skin.bones;
		m->skin.bind = (MuseMatrix4x4*)muse_alloc(s->skin.bones * sizeof(MuseMatrix4x4), MUSE_MEM_MESH);
		memcpy((void*)m->skin.bind, s->skin.bind, s->skin.bones * sizeof(MuseMatrix4x4));
	}
	if (s->skin.weights)
	{
		const uint32_t n = m->skin.vertices = s->skin.vertices;
		m->skin.weights = (float*)muse_alloc(n * 16, MUSE_MEM_MESH);
		memcpy(m->skin.weights, s->skin.weights, n * 16);
		m->skin.joints = (uint16_t*)muse_alloc(n * 8, MUSE_MEM_MESH);
		memcpy(m->skin.joints, s->skin.joints, n * 8);
	}
	m->bounds = s->bounds;
	m->readable = s->readable;
	m->dynamic = true;
	m->dirty = true;
}
static void drop_skin(MeshSkin& skin)
{
	muse_free(skin.bind);
	muse_free(skin.weights);
	muse_free(skin.joints);
	memset(&skin, 0, sizeof(skin));
}
static void destruct_mesh(MuseObject* o)
{
	MuseMesh* m = (MuseMesh*)o;
	if (m->handle) { render_mesh_destroy(m->handle); resource_epoch++; }
	m->handle = 0;
	muse_free(m->vertices);
	muse_free(m->indices);
	m->vertices = NULL;
	m->indices = NULL;
	m->submeshes.clear();
	drop_skin(((MeshData*)m)->skin);
}
MuseMesh* mesh_private(const MuseMesh* from)
{
	MeshData* m = (MeshData*)muse_alloc(sizeof(MeshData), MUSE_MEM_MESH);
	clone_mesh(m, from, NULL);
	drop_skin(m->skin);                              // los pesos se leen de la original: la copia solo guarda la postura
	return m;
}
void mesh_private_free(MuseMesh* mesh) { if (mesh) { destruct_mesh(mesh); muse_free(mesh); } }
static MuseTypeInfo type_mesh = { MUSE_CLASS_Mesh, "Mesh", NULL, sizeof(MeshData), MUSE_TYPE_ASSET, "UnityEngine.CoreModule", "UnityEngine", 0xdadae66d8a422dc7ull, NULL, read_mesh, NULL, clone_mesh, NULL, NULL, destruct_mesh };
void mesh_types() { type_add(&type_mesh, MUSE_CLASS_Object); }

// ---- Índices
static uint32_t index_bytes_of(int32_t format) { return format ? 4 : 2; }                  // IndexFormat
static void submesh_replace(MuseMesh* m, uint32_t which, int topology, const uint8_t* from, uint32_t size, uint32_t count, uint32_t base)
{
	RSubMesh& s = m->submeshes[which];
	if (count != s.index_count || m->indices == NULL)
	{
		const uint32_t total = m->index_count - s.index_count + count, tail = s.first_index + s.index_count;
		uint16_t* data = total ? (uint16_t*)muse_alloc(total * 2, MUSE_MEM_MESH) : NULL;
		if (data && m->indices)
		{
			memcpy(data, m->indices, s.first_index * 2);
			memcpy(data + s.first_index + count, m->indices + tail, (m->index_count - tail) * 2);
		}
		for (uint32_t i = 0; i < m->submeshes.count; i++) if (i != which && m->submeshes[i].first_index >= tail) m->submeshes[i].first_index += count - s.index_count;
		muse_free(m->indices);
		m->indices = data;
		m->index_count = total;
		s.index_count = count;
	}
	uint16_t* to = m->indices ? m->indices + s.first_index : NULL;
	if (size == 4) for (uint32_t i = 0; i < count; i++) to[i] = (uint16_t)((const uint32_t*)from)[i];
	else if (count) memcpy(to, from, count * 2);
	s.topology = topology;
	s.base_vertex = base;
	m->dirty = true;
}
static void submesh_count(MuseMesh* m, uint32_t count)
{
	while (m->submeshes.count > count) { submesh_replace(m, m->submeshes.count - 1, 0, NULL, 2, 0, 0); m->submeshes.count--; }
	while (m->submeshes.count < count) { const RSubMesh s = { m->index_count, 0, 0, 0 }; m->submeshes.push(s, MUSE_MEM_MESH); }
	m->dirty = true;
}

extern "C" {
void muse_Mesh_Internal_Create(Il2CppObject* mono)
{
	MeshData* m = (MeshData*)muse_object_new(&type_mesh, 0);
	m->readable = m->dynamic = m->dirty = true;
	muse_object_publish(m);
	submesh_count(m, 1);
	muse_managed_bind(m, mono);
}
void muse_Mesh_ClearImpl(Il2CppObject* self, bool keepVertexLayout)
{
	MuseMesh* m = muse_self<MuseMesh>(self);
	muse_free(m->vertices);
	m->vertices = NULL;
	m->vertex_count = 0;
	submesh_count(m, 1);
	submesh_replace(m, 0, 0, NULL, 2, 0, 0);
	if (!keepVertexLayout) { memset(m->channels, 0, sizeof(m->channels)); m->stride = 0; }
	memset(&m->bounds, 0, sizeof(m->bounds));
}
void muse_Mesh_MarkDynamicImpl(Il2CppObject* self) { MeshData* m = (MeshData*)muse_self<MuseMesh>(self); if (!m->dynamic) m->dynamic = m->dirty = true; }
void muse_Mesh_UploadMeshDataImpl(Il2CppObject* self, bool markNoLongerReadable)
{
	MuseMesh* m = muse_self<MuseMesh>(self);
	mesh_flush(m);
	if (markNoLongerReadable) m->readable = false;   // los datos se quedan: la interfaz y las mallas dinámicas los vuelven a mandar
}
bool muse_Mesh_get_canAccess(Il2CppObject* self) { return muse_self<MuseMesh>(self)->readable; }
int32_t muse_Mesh_get_vertexCount(Il2CppObject* self) { return muse_self<MuseMesh>(self)->vertex_count; }
int32_t muse_Mesh_get_subMeshCount(Il2CppObject* self) { return muse_self<MuseMesh>(self)->submeshes.count; }
void muse_Mesh_set_subMeshCount(Il2CppObject* self, int32_t value) { MuseMesh* m = muse_self<MuseMesh>(self); if (value < 0) muse_throw_argument("subMeshCount"); submesh_count(m, value); }
void muse_Mesh_get_bounds_Injected(Il2CppObject* self, MuseBounds* ret) { *ret = muse_self<MuseMesh>(self)->bounds; }
void muse_Mesh_set_bounds_Injected(Il2CppObject* self, MuseBounds* value) { MuseMesh* m = muse_self<MuseMesh>(self); m->bounds = *value; m->dirty = true; }
void muse_Mesh_RecalculateBoundsImpl(Il2CppObject* self) { MuseMesh* m = muse_self<MuseMesh>(self); mesh_bounds(m); m->dirty = true; }
void muse_Mesh_PrintErrorCantAccessChannel(Il2CppObject* self, int32_t ch) { muse_warn_once("Mesh: no se puede leer ni escribir, isReadable es falso", NULL); }
bool muse_Mesh_HasVertexAttribute(Il2CppObject* self, int32_t attr) { MuseMesh* m = muse_self<MuseMesh>(self); return attr >= 0 && attr < RCHANNEL_COUNT && m->channels[attr].dimension; }

void muse_Mesh_SetArrayForChannelImpl(Il2CppObject* self, int32_t channel, int32_t format, int32_t dim, Il2CppArray* values, int32_t arraySize, int32_t valuesStart, int32_t valuesCount)
{
	MuseMesh* m = muse_self<MuseMesh>(self);
	if (channel < 0 || channel >= RCHANNEL_COUNT || format < 0 || format > 5 || dim < 1 || dim > 4) { muse_warn_once("Mesh: canal o formato sin soporte", NULL); return; }
	const uint32_t count = values ? valuesCount : 0;
	if (channel != RCHANNEL_POSITION && count != 0 && count != m->vertex_count) { muse_warn_once("Mesh: el canal no tiene tantos elementos como vértices", NULL); return; }
	const uint32_t size = format_bytes[format + 1] * dim;
	mesh_set_channel(m, channel, format + 1, dim, values ? muse_items<uint8_t>(values) + valuesStart * size : NULL, size, count);
	if (channel == RCHANNEL_POSITION && count > 65536) muse_warn_once("Mesh: más de 65536 vértices", NULL);
}
Il2CppArray* muse_Mesh_GetAllocArrayFromChannelImpl(Il2CppObject* self, int32_t channel, int32_t format, int32_t dim)
{
	static Il2CppClass* classes[6];
	static const char* const names[6] = { "Color32", "Color", "Vector2", "Vector3", "Vector4", NULL };
	MuseMesh* m = muse_self<MuseMesh>(self);
	const int which = format == 2 ? 0 : channel == RCHANNEL_COLOR ? 1 : dim;
	if (which > 4 || dim < 2) muse_throw_argument("dim");
	if (classes[which] == NULL) classes[which] = core_class("UnityEngine", names[which]);
	const bool present = channel >= 0 && channel < RCHANNEL_COUNT && m->channels[channel].dimension;
	Il2CppArray* a = (Il2CppArray*)il2cpp_array_new(classes[which], present ? m->vertex_count : 0);
	if (!present || m->vertices == NULL) return a;
	if (which != 0) { muse_mesh_channel(m, channel, muse_items<float>(a), dim, dim); return a; }
	uint8_t* to = muse_items<uint8_t>(a);
	const RVertexChannel& c = m->channels[channel];
	for (uint32_t v = 0; v < m->vertex_count; v++, to += 4)
	{
		const uint8_t* p = m->vertices + v * m->stride + c.offset;
		for (int i = 0; i < 4; i++)
		{
			float x = i < c.dimension ? component(p, c.format, i) : 1;
			x = x < 0 ? 0 : x > 1 ? 1 : x;
			to[i] = (uint8_t)(x * 255 + 0.5f);
		}
	}
	return a;
}
void muse_Mesh_SetIndicesImpl(Il2CppObject* self, int32_t submesh, int32_t topology, int32_t indicesFormat, Il2CppArray* indices, int32_t arrayStart, int32_t arraySize, bool calculateBounds, int32_t baseVertex)
{
	MuseMesh* m = muse_self<MuseMesh>(self);
	if (submesh == -1) { submesh_count(m, 1); submesh = 0; }                               // Mesh.triangles: toda la malla
	if (submesh < 0 || submesh >= (int32_t)m->submeshes.count) { muse_warn_once("Mesh: submalla fuera de rango", NULL); return; }
	const uint32_t size = index_bytes_of(indicesFormat), count = indices ? arraySize : 0;
	const uint8_t* from = indices ? muse_items<uint8_t>(indices) + arrayStart * size : NULL;
	if ((topology == 0 && count % 3) || (topology == 2 && count % 4)) { muse_warn_once("Mesh: el número de índices no casa con la topología", NULL); return; }
	for (uint32_t i = 0; i < count; i++)
	{
		const uint32_t v = size == 4 ? ((const uint32_t*)from)[i] : ((const uint16_t*)from)[i];
		if (v + baseVertex >= m->vertex_count) { muse_warn_once("Mesh: índice fuera de los vértices", NULL); return; }
	}
	submesh_replace(m, submesh, topology, from, size, count, baseVertex);
	if (calculateBounds) mesh_bounds(m);
}
Il2CppArray* muse_Mesh_GetIndicesImpl(Il2CppObject* self, int32_t submesh, bool applyBaseVertex)
{
	MuseMesh* m = muse_self<MuseMesh>(self);
	const bool all = submesh == -1;                  // Mesh.triangles: las submallas seguidas
	uint32_t first = all ? 0 : submesh, last = all ? m->submeshes.count : first + 1, total = 0;
	if (last > m->submeshes.count) first = last = 0;
	for (uint32_t k = first; k < last; k++) total += m->submeshes[k].index_count;
	Il2CppArray* a = (Il2CppArray*)il2cpp_array_new(il2cpp_class_from_name(il2cpp_get_corlib(), "System", "Int32"), total);
	int32_t* to = muse_items<int32_t>(a);
	for (uint32_t k = first; k < last; k++)
	{
		const RSubMesh& s = m->submeshes[k];
		for (uint32_t i = 0; i < s.index_count; i++) *to++ = m->indices[s.first_index + i] + (applyBaseVertex ? s.base_vertex : 0);
	}
	return a;
}
void muse_Mesh_RecalculateNormalsImpl(Il2CppObject* self)
{
	MuseMesh* m = muse_self<MuseMesh>(self);
	const uint32_t n = m->vertex_count;
	if (n == 0) return;
	MuseVector3* p = (MuseVector3*)muse_alloc(n * sizeof(MuseVector3) * 2, MUSE_MEM_MESH);
	MuseVector3* normal = p + n;
	muse_mesh_channel(m, RCHANNEL_POSITION, &p->x, 3, 3);
	for (uint32_t k = 0; k < m->submeshes.count; k++)
	{
		const RSubMesh& s = m->submeshes[k];
		const uint32_t step = s.topology == 0 ? 3 : s.topology == 2 ? 4 : 0;
		for (uint32_t i = 0; step && i + step <= s.index_count; i += step)
		{
			uint32_t v[4];
			for (uint32_t j = 0; j < step; j++) v[j] = m->indices[s.first_index + i + j] + s.base_vertex;
			const MuseVector3 &a = p[v[0]], &b = p[v[1]], &c = p[v[2]];
			const float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z, wx = c.x - a.x, wy = c.y - a.y, wz = c.z - a.z;
			const float x = uy * wz - uz * wy, y = uz * wx - ux * wz, z = ux * wy - uy * wx;
			for (uint32_t j = 0; j < step; j++) { normal[v[j]].x += x; normal[v[j]].y += y; normal[v[j]].z += z; }
		}
	}
	for (uint32_t i = 0; i < n; i++)
	{
		MuseVector3& v = normal[i];
		const float l = __builtin_sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
		if (l > 0) { v.x /= l; v.y /= l; v.z /= l; }
	}
	mesh_set_channel(m, RCHANNEL_NORMAL, RVERTEX_FLOAT, 3, normal, sizeof(MuseVector3), n);
	muse_free(p);
}
}
