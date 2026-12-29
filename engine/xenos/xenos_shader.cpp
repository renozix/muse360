// Nombres, biblioteca de sombreadores traducidos (shaders.bin, que se genera en el equipo de cada uno) y programas en
// la memoria de la GPU. La biblioteca ya está en big-endian y alineada: se lee en su sitio.
#include "xenos.h"
#include <strings.h>

// ---- Nombres
static Vec<const char*> names;       // el 0 no se usa: 0 es "sin nombre"
static u32* name_table; static u32 name_mask;

static u32 name_hash(const char* s) { u32 h = 2166136261u; while (*s) h = (h ^ (u8)*s++) * 16777619u; return h; }
static void name_insert(u32 id) { u32 i = name_hash(names[id]) & name_mask; while (name_table[i]) i = (i + 1) & name_mask; name_table[i] = id; }

RNameId render_name_id(const char* name)
{
	if (!name || !*name) return 0;
	if (!names.count) names.push("");
	if (names.count * 2 >= name_mask) {
		const u32 size = name_mask ? (name_mask + 1) * 2 : 2048;
		u32* table = (u32*)xen_alloc(size * sizeof(u32)); if (!table) return 0;
		free(name_table); name_table = table; name_mask = size - 1;
		for (u32 i = 1; i < names.count; i++) name_insert(i);
	}
	for (u32 i = name_hash(name) & name_mask; name_table[i]; i = (i + 1) & name_mask) if (!strcmp(names[name_table[i]], name)) return (RNameId)name_table[i];
	const size_t n = strlen(name) + 1; char* copy = (char*)malloc(n); if (!copy) return 0;
	memcpy(copy, name, n); names.push(copy); name_insert(names.count - 1); return (RNameId)(names.count - 1);
}
const char* name_text(RNameId id) { return id > 0 && (u32)id < names.count ? names[(u32)id] : ""; }
const char* render_name_text(RNameId id) { return name_text(id); }
u32 name_count() { return names.count; }

// ---- El archivo
struct FileHeader { char magic[4]; u32 version, size, shader_count, shaders, program_count, programs, name_count, names, crc; };
struct FileShader { u32 name; s32 queue; u32 property_count, properties, sub_count, subs, fallback, hash, bytes; };
struct FileProperty { u32 name, type, flags, default_name, dim; float value[4]; };
struct FileSub { u32 lod, pass_count, passes; };
struct FileValue { float value; u32 name; };
struct FilePass { u32 name, mode, type, grab, state, vertex_count, vertex, pixel_count, pixel; };
struct FileVariant { u32 program, keyword_count, keywords, texture_count, textures; };
struct FileTexture { u32 name, slot, dim; };
struct FileProgram { u32 pixel, container, size, registers, const_count, consts, literal_count, literals, loop_count, loops, input_count, inputs; };
struct FileConst { u32 name, offset; u16 reg; u8 comp, width; };
struct FileLiteral { u32 reg; float value[4]; };
struct FileInput { u32 location, channel, mask; };

static const unsigned char builtin_library[] __attribute__((aligned(64))) = {
#embed "shaders.bin"
};

struct Library { const u8* data; u32 size; RNameId* names; Program* programs; u32 program_count; };
static Vec<Library> libraries;
static Pool<Shader> shaders;

static const struct { const char* name; u8 draw; } draw_names[] = {
	{ "unity_ObjectToWorld", DRAW_OBJECT_TO_WORLD }, { "unity_WorldToObject", DRAW_WORLD_TO_OBJECT }, { "_RendererColor", DRAW_RENDERER_COLOR }, { "_Flip", DRAW_FLIP },
	{ "_ClipRect", DRAW_CLIP_RECT }, { "_UIMaskSoftnessX", DRAW_SOFTNESS_X }, { "_UIMaskSoftnessY", DRAW_SOFTNESS_Y }, { "_TextureSampleAdd", DRAW_SAMPLE_ADD },
	{ "_EnableExternalAlpha", DRAW_EXTERNAL_ALPHA }, { "unity_WorldTransformParams", DRAW_TRANSFORM_PARAMS } };

static RNameId file_name(const Library& l, u32 i) { return i == 0xFFFFFFFFu ? 0 : l.names[i]; }
static RNameId base_name(const char* text, const char* suffix)
{
	const size_t n = strlen(text), k = strlen(suffix); char b[128];
	if (n <= k || n - k >= sizeof b || strcmp(text + n - k, suffix)) return 0;
	memcpy(b, text, n - k); b[n - k] = 0; return render_name_id(b);
}

static bool library_programs(Library& l)
{
	const FileHeader* h = (const FileHeader*)l.data; const FileProgram* f = (const FileProgram*)(l.data + h->programs);
	l.program_count = h->program_count; l.programs = (Program*)xen_alloc(h->program_count * sizeof(Program)); if (!l.programs) return false;
	for (u32 i = 0; i < h->program_count; i++) {
		Program& p = l.programs[i]; p.file = l.data; p.f = &f[i]; p.pixel = f[i].pixel != 0; p.const_count = f[i].const_count;
		p.consts = (Const*)xen_alloc((p.const_count + 1) * sizeof(Const)); if (!p.consts) return false;
		const FileConst* c = (const FileConst*)(l.data + f[i].consts);
		for (u32 k = 0; k < p.const_count; k++) {
			Const& o = p.consts[k]; o.name = file_name(l, c[k].name); o.reg = c[k].reg; o.offset = (u16)c[k].offset; o.comp = c[k].comp; o.width = c[k].width;
			const char* text = name_text(o.name);
			for (u32 d = 0; d < sizeof draw_names / sizeof draw_names[0]; d++) if (!strcmp(text, draw_names[d].name)) { o.kind = CONST_DRAW; o.draw = draw_names[d].draw; p.draw_consts = true; p.draw_mask |= 1u << o.draw; }
			if (o.kind == CONST_SHEET && (o.base = base_name(text, "_TexelSize"))) { o.kind = CONST_TEXEL; p.draw_consts = true; p.draw_mask = (2u << DRAW_VALUES) - 1; }      // con un tamaño de textura se rehace ante cualquier cambio
			if (o.kind == CONST_SHEET && (base_name(text, "_ST") || base_name(text, "_HDR"))) o.kind = CONST_IDENTITY_ST;
		}
		const FileInput* in = (const FileInput*)(l.data + f[i].inputs);
		for (u32 k = 0; k < f[i].input_count; k++) p.inputs |= 1u << in[k].channel;
	}
	return true;
}

static Variant* file_variants(const Library& l, u32 at, u32 count)
{
	const FileVariant* f = (const FileVariant*)(l.data + at); Variant* r = (Variant*)xen_alloc((count + 1) * sizeof(Variant));
	for (u32 i = 0; r && i < count; i++) {
		r[i].program = &l.programs[f[i].program]; r[i].keyword_count = f[i].keyword_count; r[i].texture_count = f[i].texture_count;
		RNameId* k = (RNameId*)xen_alloc((f[i].keyword_count + 1) * sizeof(RNameId)); TextureUse* t = (TextureUse*)xen_alloc((f[i].texture_count + 1) * sizeof(TextureUse));
		if (!k || !t) return NULL;
		const u32* fk = (const u32*)(l.data + f[i].keywords); const FileTexture* ft = (const FileTexture*)(l.data + f[i].textures);
		for (u32 j = 0; j < f[i].keyword_count; j++) k[j] = file_name(l, fk[j]);
		for (u32 j = 0; j < f[i].texture_count; j++) { t[j].name = file_name(l, ft[j].name); t[j].slot = (u8)ft[j].slot; t[j].dim = (u8)ft[j].dim; }
		r[i].keywords = k; r[i].textures = t;
	}
	return r;
}

static u8 pass_mode(const char* m)
{
	static const struct { const char* name; u8 mode; } modes[] = { { "", PASS_ALWAYS }, { "always", PASS_ALWAYS }, { "forwardbase", PASS_FORWARD_BASE }, { "forwardadd", PASS_FORWARD_ADD }, { "shadowcaster", PASS_SHADOW }, { "vertex", PASS_VERTEX } };
	for (u32 i = 0; i < sizeof modes / sizeof modes[0]; i++) if (!strcmp(m, modes[i].name)) return modes[i].mode;
	return PASS_OTHER;
}

// Vale el primer subsombreador cuyos pases de la vía directa tengan programa en las dos etapas.
static bool sub_supported(const Library& l, const FileSub& s)
{
	const FilePass* p = (const FilePass*)(l.data + s.passes); u32 drawn = 0;
	for (u32 i = 0; i < s.pass_count; i++) {
		if (p[i].type) continue;
		const u8 mode = pass_mode(name_text(file_name(l, p[i].mode))); if (mode == PASS_OTHER && p[i].vertex_count && p[i].pixel_count) drawn++;      // ninguna cámara lo dibuja, pero Blit y las listas de órdenes sí
		if (mode == PASS_OTHER || mode == PASS_SHADOW || mode == PASS_FORWARD_ADD) continue;
		if (!p[i].vertex_count || !p[i].pixel_count) return false;
		drawn++;
	}
	return drawn > 0;
}

static bool shader_passes(const Library& l, Shader* s, const FileSub& sub)
{
	const FilePass* f = (const FilePass*)(l.data + sub.passes);
	s->passes = (Pass*)xen_alloc((sub.pass_count + 1) * sizeof(Pass)); s->pass_count = sub.pass_count; s->inputs = 0; if (!s->passes) return false;
	for (u32 i = 0; i < sub.pass_count; i++) {
		Pass& p = s->passes[i]; p.name = file_name(l, f[i].name); p.light_mode = file_name(l, f[i].mode); p.grab = file_name(l, f[i].grab);
		p.mode = f[i].type == 2 ? (u8)PASS_GRAB : f[i].type ? (u8)PASS_OTHER : pass_mode(name_text(p.light_mode));
		if (p.mode == PASS_GRAB) { s->grabs = true; continue; }
		if (p.mode == PASS_FORWARD_BASE) s->forward = true;
		if (f[i].state) { const FileValue* v = (const FileValue*)(l.data + f[i].state); for (u32 k = 0; k < STATE_VALUES; k++) { p.state[k].value = v[k].value; p.state[k].name = file_name(l, v[k].name); } }
		p.vertex_count = f[i].vertex_count; p.pixel_count = f[i].pixel_count;
		if (!(p.vertex = file_variants(l, f[i].vertex, p.vertex_count)) || !(p.pixel = file_variants(l, f[i].pixel, p.pixel_count))) return false;
		for (u32 k = 0; k < p.vertex_count; k++) s->inputs |= p.vertex[k].program->inputs;
	}
	return true;
}

static RShader shader_from_file(const Library& l, const FileShader& f)
{
	const RShader h = shaders.create(); Shader* s = shaders.get(h); if (!s) return 0;
	s->name = file_name(l, f.name); s->hash = f.hash; s->bytes = f.bytes; s->queue = f.queue; s->file = l.data; s->record = &f;
	const FileProperty* p = (const FileProperty*)(l.data + f.properties);
	s->properties = (ShaderProperty*)xen_alloc((f.property_count + 1) * sizeof(ShaderProperty)); if (!s->properties) return 0;
	for (u32 i = 0; i < f.property_count; i++) {
		ShaderProperty& o = s->properties[s->property_count++]; o.name = file_name(l, p[i].name); o.type = (int)p[i].type;
		if (p[i].type == 4) {
			s->defaults.put_texture(o.name, texture_builtin(file_name(l, p[i].default_name), (int)p[i].dim));
			char st[128]; const char* text = name_text(o.name);
			if (strlen(text) < sizeof st - 4) { strcpy(st, text); strcat(st, "_ST"); RVec4* v = s->defaults.put(render_name_id(st), 1); if (v) { v->x = v->y = 1.0f; v->z = v->w = 0.0f; } }
		} else { RVec4* v = s->defaults.put(o.name, 1); if (v) memcpy(v, p[i].value, sizeof *v); }
	}
	const FileSub* sub = (const FileSub*)(l.data + f.subs);
	for (u32 i = 0; i < f.sub_count && !s->supported; i++) if (sub_supported(l, sub[i])) { s->supported = true; if (!shader_passes(l, s, sub[i])) return 0; }
	return h;
}

RShader render_shader_load(const void* data, uint32_t size)
{
	const FileHeader* h = (const FileHeader*)data;
	if (((uintptr_t)data & 15) || size < sizeof *h || memcmp(h->magic, "MXS1", 4) || h->version != 1 || h->size > size) { XLOG("xenos: sombreadores con otro formato o mal alineados"); return 0; }
	Library l; memset(&l, 0, sizeof l); l.data = (const u8*)data; l.size = h->size;
	l.names = (RNameId*)xen_alloc((h->name_count + 1) * sizeof(RNameId)); if (!l.names) return 0;
	const u32* at = (const u32*)(l.data + h->names);
	for (u32 i = 0; i < h->name_count; i++) l.names[i] = render_name_id((const char*)l.data + at[i]);
	if (!library_programs(l) || !libraries.push(l)) return 0;
	const FileShader* f = (const FileShader*)(l.data + h->shaders); RShader first = 0; const u32 from = shaders.top;
	for (u32 i = 0; i < h->shader_count; i++) { const RShader s = shader_from_file(l, f[i]); if (!s) return 0; if (!first) first = s; }
	// Sin subsombreador que valga se toman los pases del de reserva, si está en la biblioteca y vale.
	for (u32 i = from; i < shaders.top; i++) {
		Shader* s = shaders.at(i); if (!s || s->supported) continue;
		const RNameId back = file_name(l, ((const FileShader*)s->record)->fallback); Shader* b = back ? shader_get(render_shader_find(name_text(back))) : NULL;
		if (b && b->supported) { s->passes = b->passes; s->pass_count = b->pass_count; s->inputs = b->inputs; s->forward = b->forward; s->grabs = b->grabs; s->supported = true; }
	}
	return first;
}

bool shaders_open() { return libraries.count || render_shader_load(builtin_library, sizeof builtin_library); }
void shaders_close()
{
	// Los textos y las tablas se quedan (los identificadores deben seguir valiendo); se suelta lo que está en la GPU.
	for (u32 k = 0; k < libraries.count; k++) for (u32 i = 0; i < libraries[k].program_count; i++) {
		Program& p = libraries[k].programs[i]; p.loaded = p.failed = false; if (p.shader.microcode) xsdk_shader_free(&p.shader);
		for (VertexProgram* v = p.layouts; v;) { VertexProgram* n = v->next; if (v->shader.microcode) xsdk_shader_free(&v->shader); free(v); v = n; }
		p.layouts = NULL;
	}
}

Shader* shader_get(RShader shader) { return shaders.get(shader); }
RShader render_shader_find(const char* name) { return render_shader_find_sized(name, 0); }
RShader render_shader_find_sized(const char* name, uint32_t program_bytes)
{
	const RNameId id = render_name_id(name); RShader found = 0; if (!id) return 0;
	for (u32 i = 0; i < shaders.top; i++) { Shader* s = shaders.at(i); if (s && s->name == id && (!found || s->bytes == program_bytes)) found = shaders.handle(i); }
	return found;
}
int render_shader_supported(RShader shader) { Shader* s = shader_get(shader); return s && s->supported; }
int render_shader_queue(RShader shader) { Shader* s = shader_get(shader); return s ? s->queue : 2000; }
int render_shader_property_count(RShader shader) { Shader* s = shader_get(shader); return s ? (int)s->property_count : 0; }
RNameId render_shader_property(RShader shader, int index, int* type)
{
	Shader* s = shader_get(shader); if (!s || index < 0 || (u32)index >= s->property_count) return 0;
	if (type) *type = s->properties[index].type;
	return s->properties[index].name;
}

// ---- Programas en la GPU
// xsdk reparte sus páginas entre varios programas: el microcódigo se queda donde él lo pone y solo se devuelve con xsdk_shader_free.
bool program_load(Program* p)
{
	if (p->loaded || p->failed) return p->loaded;
	const NTSTATUS s = xsdk_shader_load(&p->shader, (const uint32_t*)(p->file + p->f->container), p->f->size);
	if (!NT_SUCCESS(s)) { p->failed = true; XLOG("xenos: un programa no entra en la GPU: 0x%08X", (unsigned)s); return false; }
	return p->loaded = true;
}

// Formato de xsdk y orden de los componentes. La GPU cuenta los de cada palabra desde los bits bajos y los datos vienen
// en el orden de la memoria de la consola, que es el contrario.
static bool channel_format(const RVertexChannel& c, u32* format, u8 components[4])
{
	static const u8 four[4] = { XSDK_COMPONENT_W, XSDK_COMPONENT_Z, XSDK_COMPONENT_Y, XSDK_COMPONENT_X }, halves[4] = { XSDK_COMPONENT_Y, XSDK_COMPONENT_X, XSDK_COMPONENT_W, XSDK_COMPONENT_Z };
	const u32 n = c.dimension; memset(components, XSDK_COMPONENT_OWN, 4);
	if (c.format == RVERTEX_FLOAT && n >= 1 && n <= 4) { *format = XSDK_VERTEX_FLOAT1 + n - 1; return true; }
	if ((c.format == RVERTEX_UNORM8 || c.format == RVERTEX_SNORM8) && n == 4) { memcpy(components, four, 4); *format = c.format == RVERTEX_UNORM8 ? XSDK_VERTEX_UBYTE4N : XSDK_VERTEX_BYTE4N; return true; }
	if (n != 2 && n != 4) return false;
	memcpy(components, halves, n);
	if (c.format == RVERTEX_HALF) *format = n == 2 ? XSDK_VERTEX_HALF2 : XSDK_VERTEX_HALF4;
	else if (c.format == RVERTEX_UNORM16) *format = n == 2 ? XSDK_VERTEX_USHORT2N : XSDK_VERTEX_USHORT4N;
	else if (c.format == RVERTEX_SNORM16) *format = n == 2 ? XSDK_VERTEX_SHORT2N : XSDK_VERTEX_SHORT4N;
	else return false;
	return true;
}

// El microcódigo lleva dentro la disposición de los vértices: hace falta una copia por cada una con que se use.
const XsdkShader* program_vertex(Program* p, u32 layout)
{
	for (VertexProgram* v = p->layouts; v; v = v->next) if (v->layout == layout) return v->ok ? &v->shader : NULL;
	VertexProgram* v = (VertexProgram*)xen_alloc(sizeof *v); const Layout* l = layout_get(layout); if (!v || !l) return NULL;
	v->layout = layout; v->next = p->layouts; p->layouts = v;
	XsdkVertexElement e[16]; memset(e, 0, sizeof e); const u32 strides[2] = { l->stride, 0 };
	const FileInput* in = (const FileInput*)(p->file + p->f->inputs); u32 n = 0;
	for (; n < p->f->input_count && n < 16; n++) {
		const u32 at = in[n].location; e[n].usage = at == 0 ? XSDK_USAGE_POSITION : at == 1 ? XSDK_USAGE_COLOR : XSDK_USAGE_TEXCOORD; e[n].usage_index = at < 2 ? 0 : at - 2;
		const RVertexChannel& c = l->channels[in[n].channel];
		if (in[n].channel < RCHANNEL_COUNT && c.format != RVERTEX_NONE) {
			if (!channel_format(c, &e[n].format, e[n].components)) { XLOG("xenos: formato de vértice sin equivalente: canal %u formato %u x %u", (unsigned)in[n].channel, c.format, c.dimension); return NULL; }
			e[n].offset_bytes = c.offset;
		} else { e[n].format = XSDK_VERTEX_FLOAT4; e[n].stream = 1; e[n].offset_bytes = in[n].channel == RCHANNEL_COLOR ? 0 : 16; }   // lo que falta: blanco o cero
	}
	NTSTATUS s = xsdk_shader_load(&v->shader, (const uint32_t*)(p->file + p->f->container), p->f->size);
	if (!NT_SUCCESS(s)) { XLOG("xenos: un programa de vértices no entra en la GPU: 0x%08X", (unsigned)s); return NULL; }
	s = xsdk_shader_set_vertex_layout(&v->shader, e, n, strides);
	if (NT_SUCCESS(s) && !(p->f->input_count > 16)) s = xsdk_shader_move_textures(&v->shader, 16);
	if (!NT_SUCCESS(s)) { XLOG("xenos: la disposición %u no le vale a un programa: 0x%08X", (unsigned)layout, (unsigned)s); return NULL; }
	v->ok = true; return &v->shader;
}

// ---- Constantes de una etapa
static void texel_size(float* to, const Const& c, RTexture own)
{
	static RNameId main_name; if (!main_name) main_name = render_name_id("_MainTex");
	const Texture* t = texture_get(c.base == main_name && draw_state.main_texture ? draw_state.main_texture : own);
	const float w = t ? (float)t->desc.width : 1.0f, h = t ? (float)t->desc.height : 1.0f; const float size[4] = { 1.0f / w, 1.0f / h, w, h }; memcpy(to, size, c.width * 4);
}
// Solo lo que cambia de un dibujo a otro, sobre unas constantes ya montadas.
void constants_patch(const Program* p, const Material* material, const Shader* shader, float* image)
{
	for (u32 i = 0; i < p->const_count; i++) {
		const Const& c = p->consts[i]; float* to = image + c.reg * 4 + c.comp;
		if (c.kind == CONST_DRAW) memcpy(to, draw_state.values[c.draw] + c.offset, c.width * 4);
		else if (c.kind == CONST_TEXEL) texel_size(to, c, texture_value(c.base, material, shader, NULL, NULL));
	}
}
void constants_build(const Program* p, const Material* material, const Shader* shader, const Sheet* block, float* image, bool* globals)
{
	const FileLiteral* lit = (const FileLiteral*)(p->file + p->f->literals);
	memset(image, 0, p->f->registers * 16);
	for (u32 i = 0; i < p->const_count; i++) {
		const Const& c = p->consts[i]; float* to = image + c.reg * 4 + c.comp; const RVec4* v = NULL; u32 n = 0;
		if (c.kind == CONST_DRAW) { memcpy(to, draw_state.values[c.draw] + c.offset, c.width * 4); continue; }
		if (c.kind == CONST_TEXEL) { texel_size(to, c, texture_value(c.base, material, shader, block, globals)); continue; }
		if (block) v = block->find(c.name, &n);
		if (!v && material) v = material->values.find(c.name, &n);
		if (!v && shader) v = shader->defaults.find(c.name, &n);
		if (!v) { v = global_sheet.find(c.name, &n); if (globals) *globals = true; }
		if (v) { if ((u32)(c.offset + c.width) <= n * 4) memcpy(to, &v->x + c.offset, c.width * 4); }
		else if (c.kind == CONST_IDENTITY_ST) { const float one[4] = { 1.0f, 1.0f, 0.0f, 0.0f }; memcpy(to, one, c.width * 4); }
	}
	for (u32 i = 0; i < p->f->literal_count; i++) memcpy(image + lit[i].reg * 4, lit[i].value, 16);
}
u32 program_registers(const Program* p) { return p->f->registers; }
u32 program_loops(const Program* p, const u32** loops) { *loops = (const u32*)(p->file + p->f->loops); return p->f->loop_count; }
