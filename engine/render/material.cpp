// Shader, Material, MaterialPropertyBlock y ShaderVariantCollection.
// Cada material guarda sus valores aquí además de mandarlos al dibujo: C# los lee aunque el sombreador no esté traducido, y así
// se pueden copiar, comparar y volver a mandar.
#include "render.h"

// Mientras un objeto está en el hilo de carga, sus nombres son texto; awake los cambia por identificadores.
static RNameId text_name(char* text) { return (RNameId)(intptr_t)text; }
static RNameId read_name(MuseReader* r) { return text_name(muse_read_string(r, MUSE_MEM_MISC)); }
static void name_resolve(RNameId* n) { char* text = (char*)(intptr_t)*n; *n = text && *text ? render_name_id(text) : 0; muse_free(text); }
static void name_drop(RNameId n) { muse_free((void*)(intptr_t)n); }

// ---- Hoja
SheetProperty* sheet_find(const Sheet* s, RNameId name)
{
	uint32_t a = 0, b = s->list.count;
	while (a < b) { const uint32_t m = (a + b) / 2; if (s->list[m].name < name) a = m + 1; else b = m; }
	return a < s->list.count && s->list.data[a].name == name ? &s->list.data[a] : NULL;
}
SheetProperty* sheet_put(Sheet* s, RNameId name, int kind)
{
	SheetProperty* p = sheet_find(s, name);
	if (p == NULL)
	{
		SheetProperty v;
		memset(&v, 0, sizeof(v));
		v.name = name;
		s->list.push(v, MUSE_MEM_MISC);
		uint32_t i = s->list.count - 1;
		for (; i > 0 && s->list[i - 1].name > name; i--) s->list[i] = s->list[i - 1];
		s->list[i] = v;
		p = &s->list[i];
	}
	if (p->kind != kind)
	{
		muse_free(p->matrix);
		memset(p, 0, sizeof(*p));
		p->name = name;
		p->kind = kind;
		if (kind == SHEET_TEXTURE) p->value.x = p->value.y = 1;
		if (kind == SHEET_MATRIX) p->matrix = (RMatrix*)muse_alloc(sizeof(RMatrix), MUSE_MEM_MISC);
	}
	return p;
}
void sheet_clear(Sheet* s)
{
	for (uint32_t i = 0; i < s->list.count; i++) muse_free(s->list[i].matrix);
	s->list.clear();
}
void sheet_copy(Sheet* to, const Sheet* from)
{
	sheet_clear(to);
	if (from->list.count == 0) return;
	to->list.reserve(from->list.count, MUSE_MEM_MISC);
	to->list.count = from->list.count;
	memcpy(to->list.data, from->list.data, from->list.count * sizeof(SheetProperty));
	for (uint32_t i = 0; i < to->list.count; i++)
	{
		SheetProperty& p = to->list[i];
		p.sent = 0;
		if (p.matrix) { p.matrix = (RMatrix*)muse_alloc(sizeof(RMatrix), MUSE_MEM_MISC); *p.matrix = *from->list[i].matrix; }
	}
}

// ---- Shader
static bool read_tags(ShaderData* s, MuseReader* r, uint32_t* first)
{
	*first = s->tags.count;
	for (uint32_t n = muse_read_count(r, 8); n--; )
	{
		ShaderTag t;
		t.name = read_name(r);
		t.value = read_name(r);
		s->tags.push(t, MUSE_MEM_MISC);
	}
	return true;
}
// SerializedPass: del estado solo interesan el nombre y las etiquetas; los programas de PC no sirven en la consola.
static void read_pass(ShaderData* s, MuseReader* r, uint32_t node)
{
	ShaderPass p;
	memset(&p, 0, sizeof(p));
	char* use = NULL;
	schema_fields(r, node, [&](const char* field, uint32_t at) -> bool
	{
		if (strcmp(field, "m_State") == 0)
		{
			schema_fields(r, at, [&](const char* inner, uint32_t) -> bool
			{
				if (strcmp(inner, "m_Name") == 0) { p.name = read_name(r); return true; }
				if (strcmp(inner, "m_Tags") == 0) { read_tags(s, r, &p.first_tag); p.tag_count = s->tags.count - p.first_tag; return true; }
				return false;
			});
			return true;
		}
		if (strcmp(field, "m_UseName") == 0) { use = muse_read_string(r, MUSE_MEM_MISC); return true; }
		return false;
	});
	if (use && *use)                                 // UsePass "Sombreador/PASE"
	{
		const char* last = strrchr(use, '/');
		name_drop(p.name);
		p.name = text_name(muse_strdup(last ? last + 1 : use, MUSE_MEM_MISC));
	}
	muse_free(use);
	s->passes.push(p, MUSE_MEM_MISC);
}
static bool read_shader(MuseObject* o, MuseReader* r)
{
	ShaderData* s = (ShaderData*)o;
	const uint32_t root = schema_root(s->type->schema);
	if (root == 0xFFFFFFFFu) { muse_warn_once("Shader: falta su esquema", NULL); return false; }
	schema_fields(r, root, [&](const char* field, uint32_t node) -> bool
	{
		if (strcmp(field, "decompressedLengths") == 0)
		{
			for (uint32_t n = muse_read_count(r, 4); n--; ) for (uint32_t k = muse_read_count(r, 4); k--; ) { const uint32_t v = muse_read_u32(r); if (s->program_bytes == 0) s->program_bytes = v; }
			return true;
		}
		if (strcmp(field, "m_ParsedForm") != 0) return false;
		schema_fields(r, node, [&](const char* part, uint32_t at) -> bool
		{
			if (strcmp(part, "m_PropInfo") == 0)
			{
				for (uint32_t n = muse_read_count(r, 44); n--; )
				{
					ShaderProperty p;
					p.name = read_name(r);
					read_skip_bytes(r);              // descripción
					for (uint32_t k = muse_read_count(r, 4); k--; ) read_skip_bytes(r);
					p.type = muse_read_i32(r);
					p.flags = muse_read_u32(r);
					muse_read_floats(r, p.value, 4);
					read_skip_bytes(r);
					muse_read_i32(r);
					s->properties.push(p, MUSE_MEM_MISC);
				}
				muse_read_align(r);
				return true;
			}
			if (strcmp(part, "m_SubShaders") == 0)
			{
				const uint32_t sub_node = at + 1;
				for (uint32_t n = muse_read_count(r, 12); n-- && !r->failed; )
				{
					ShaderSub sub;
					memset(&sub, 0, sizeof(sub));
					sub.first_pass = s->passes.count;
					schema_fields(r, sub_node, [&](const char* f, uint32_t i) -> bool
					{
						if (strcmp(f, "m_Passes") == 0) { for (uint32_t k = muse_read_count(r, 16); k-- && !r->failed; ) read_pass(s, r, i + 1); muse_read_align(r); return true; }
						if (strcmp(f, "m_Tags") == 0) { read_tags(s, r, &sub.first_tag); sub.tag_count = s->tags.count - sub.first_tag; return true; }
						return false;
					});
					sub.pass_count = s->passes.count - sub.first_pass;
					s->subs.push(sub, MUSE_MEM_MISC);
				}
				muse_read_align(r);
				return true;
			}
			if (strcmp(part, "m_Name") == 0) { muse_free(s->name); s->name = muse_read_string(r, MUSE_MEM_MISC); return true; }
			if (strcmp(part, "m_FallbackName") == 0) { s->fallback = read_name(r); return true; }
			return false;
		});
		return true;
	});
	return !r->failed;
}
static void shader_resolve(ShaderData* s)
{
	if (s->resolved) return;
	s->resolved = true;
	for (uint32_t i = 0; i < s->properties.count; i++) name_resolve(&s->properties[i].name);
	for (uint32_t i = 0; i < s->passes.count; i++) name_resolve(&s->passes[i].name);
	for (uint32_t i = 0; i < s->tags.count; i++) { name_resolve(&s->tags[i].name); name_resolve(&s->tags[i].value); }
	name_resolve(&s->fallback);
}
static void awake_shader(MuseObject* o, int) { shader_resolve((ShaderData*)o); }
static void destruct_shader(MuseObject* o)
{
	ShaderData* s = (ShaderData*)o;
	if (!s->resolved)
	{
		for (uint32_t i = 0; i < s->properties.count; i++) name_drop(s->properties[i].name);
		for (uint32_t i = 0; i < s->passes.count; i++) name_drop(s->passes[i].name);
		for (uint32_t i = 0; i < s->tags.count; i++) { name_drop(s->tags[i].name); name_drop(s->tags[i].value); }
		name_drop(s->fallback);
	}
	s->properties.clear(); s->passes.clear(); s->tags.clear(); s->subs.clear();
}
static ShaderData* shader_of(MuseId id)
{
	ShaderData* s = muse_ref<ShaderData>(id);
	if (s) shader_resolve(s);                        // un material puede despertar antes que su sombreador
	return s;
}
RShader shader_handle(MuseId id)
{
	ShaderData* s = shader_of(id);
	if (s == NULL) return 0;
	if (!s->tried)
	{
		s->tried = true;
		drawing_open();
		s->handle = render_shader_find_sized(s->name ? s->name : "", s->program_bytes);
		if (s->handle == 0) { char n[16]; __builtin_snprintf(n, sizeof(n), "%d", (int)s->id); muse_warn_once("sombreador sin programa de la consola, objeto", n); }
	}
	return s->handle;
}
const ShaderProperty* shader_property(const ShaderData* s, RNameId name)
{
	for (uint32_t i = 0; s && i < s->properties.count; i++) if (s->properties[i].name == name) return &s->properties[i];
	return NULL;
}
struct ShaderSearch { const char* name; MuseId found; };
static bool match_shader(MuseObject* o, void* user)
{
	ShaderSearch* q = (ShaderSearch*)user;
	if (o->name == NULL || strcmp(o->name, q->name) != 0) return true;
	q->found = o->id;
	return false;
}

// ---- Material
static void material_push(MaterialData* m, SheetProperty* p)
{
	if (m->handle == 0) return;
	switch (p->kind)
	{
		case SHEET_FLOAT: render_material_set_float(m->handle, p->name, p->value.x); break;
		case SHEET_VECTOR: render_material_set_vectors(m->handle, p->name, &p->value, 1); break;
		case SHEET_MATRIX: render_material_set_matrix(m->handle, p->name, p->matrix); break;
		case SHEET_TEXTURE:
		{
			const RVec2 scale = { p->value.x, p->value.y }, offset = { p->value.z, p->value.w };
			p->sent = muse_texture_handle(p->texture);
			render_material_set_texture(m->handle, p->name, p->sent);
			render_material_set_texture_st(m->handle, p->name, scale, offset);
			break;
		}
	}
}
static void material_resolve(MaterialData* m)
{
	if (m->resolved) return;
	m->resolved = true;
	for (uint32_t i = 0; i < m->keywords.count; i++) name_resolve(&m->keywords[i]);
	for (uint32_t i = 0; i < m->disabled.count; i++) name_resolve(&m->disabled[i]);
	for (uint32_t i = 0; i < m->tags.count; i++) { name_resolve(&m->tags[i].name); name_resolve(&m->tags[i].value); }
	MuseArray<SheetProperty>& l = m->sheet.list;
	for (uint32_t i = 0; i < l.count; i++) name_resolve(&l[i].name);
	for (uint32_t i = 1; i < l.count; i++)           // los datos van por texto y la hoja por identificador
	{
		SheetProperty p = l[i];
		uint32_t k = i;
		for (; k > 0 && l[k - 1].name > p.name; k--) l[k] = l[k - 1];
		l[k] = p;
	}
	// Un mismo nombre puede venir a la vez como número y como color de un sombreador anterior: vale el que declara el actual.
	const ShaderData* s = shader_of(m->shader);
	for (uint32_t i = 1; i < l.count; )
	{
		if (l[i].name != l[i - 1].name) { i++; continue; }
		const ShaderProperty* p = shader_property(s, l[i].name);
		const int want = p == NULL ? 0 : p->type == PROPERTY_TEXTURE ? SHEET_TEXTURE : p->type <= PROPERTY_VECTOR ? SHEET_VECTOR : SHEET_FLOAT;
		l.remove(l[i].kind == want ? i - 1 : i);
	}
}
static bool material_open(MaterialData* m)
{
	material_resolve(m);
	if (m->handle) return true;
	const RShader shader = shader_handle(m->shader);
	drawing_open();
	m->handle = render_material_create(shader);
	if (m->handle == 0) { muse_warn_once("material: el dibujo no lo pudo crear", NULL); return false; }
	resource_epoch++;
	for (uint32_t i = 0; i < m->sheet.list.count; i++) material_push(m, &m->sheet.list[i]);
	for (uint32_t i = 0; i < m->keywords.count; i++) render_material_keyword(m->handle, m->keywords[i], 1);
	for (uint32_t i = 0; i < m->disabled.count; i++) render_material_pass_enabled(m->handle, m->disabled[i], 0);
	render_material_set_queue(m->handle, m->queue);
	return true;
}
RMaterial muse_material_handle(MuseId id)
{
	MaterialData* m = muse_ref<MaterialData>(id);
	return m && m->type->class_id == MUSE_CLASS_Material && material_open(m) ? m->handle : 0;
}
void materials_refresh()
{
	static uint32_t seen;
	if (seen == resource_epoch) return;
	seen = resource_epoch;
	muse_object_each(MUSE_CLASS_Material, [](MuseObject* o, void*) -> bool
	{
		MaterialData* m = (MaterialData*)o;
		for (uint32_t i = 0; m->handle && i < m->sheet.list.count; i++)
		{
			SheetProperty& p = m->sheet.list[i];
			if (p.kind == SHEET_TEXTURE && p.sent != muse_texture_handle(p.texture)) material_push(m, &p);
		}
		return true;
	}, NULL);
}

static void construct_material(MuseObject* o) { ((MaterialData*)o)->queue = -1; }
static bool read_material(MuseObject* o, MuseReader* r)
{
	MaterialData* m = (MaterialData*)o;
	m->name = muse_read_string(r, MUSE_MEM_MISC);
	m->shader = muse_read_reference(r);
	char* words = muse_read_string(r, MUSE_MEM_MISC);
	for (char* p = words; p && *p; )
	{
		char* end = p;
		while (*end && *end != ' ') end++;
		const bool last = *end == 0;
		*end = 0;
		if (end > p) m->keywords.push(text_name(muse_strdup(p, MUSE_MEM_MISC)), MUSE_MEM_MISC);
		p = last ? end : end + 1;
	}
	muse_free(words);
	muse_read_u32(r);
	m->instancing = muse_read_bool(r);
	muse_read_bool(r); muse_read_align(r);
	m->queue = muse_read_i32(r);
	for (uint32_t n = muse_read_count(r, 8); n--; ) { ShaderTag t; t.name = read_name(r); t.value = read_name(r); m->tags.push(t, MUSE_MEM_MISC); }
	for (uint32_t n = muse_read_count(r, 4); n--; ) m->disabled.push(read_name(r), MUSE_MEM_MISC);
	muse_read_align(r);
	for (int kind = 0; kind < 3; kind++)
	{
		static const uint8_t kinds[3] = { SHEET_TEXTURE, SHEET_FLOAT, SHEET_VECTOR };
		for (uint32_t n = muse_read_count(r, 8); n--; )
		{
			SheetProperty p;
			memset(&p, 0, sizeof(p));
			p.kind = kinds[kind];
			p.name = read_name(r);
			if (kind == 0) { p.texture = muse_read_reference(r); muse_read_floats(r, &p.value.x, 4); }
			else muse_read_floats(r, &p.value.x, kind == 1 ? 1 : 4);
			m->sheet.list.push(p, MUSE_MEM_MISC);
		}
	}
	return !r->failed;
}
static void awake_material(MuseObject* o, int) { material_resolve((MaterialData*)o); }
static void clone_material(MuseObject* to, const MuseObject* from, const MuseRemap*)
{
	MaterialData* m = (MaterialData*)to;
	MaterialData* s = (MaterialData*)from;
	material_resolve(s);
	m->resolved = true;
	m->shader = s->shader;
	m->queue = s->queue;
	m->instancing = s->instancing;
	sheet_copy(&m->sheet, &s->sheet);
	m->keywords.clear(); m->disabled.clear(); m->tags.clear();
	for (uint32_t i = 0; i < s->keywords.count; i++) m->keywords.push(s->keywords[i], MUSE_MEM_MISC);
	for (uint32_t i = 0; i < s->disabled.count; i++) m->disabled.push(s->disabled[i], MUSE_MEM_MISC);
	for (uint32_t i = 0; i < s->tags.count; i++) m->tags.push(s->tags[i], MUSE_MEM_MISC);
}
static void visit_material(MuseObject* o, MuseVisitor* v)
{
	MaterialData* m = (MaterialData*)o;
	muse_visit(v, m->shader);
	for (uint32_t i = 0; i < m->sheet.list.count; i++) muse_visit(v, m->sheet.list[i].texture);
}
static void destruct_material(MuseObject* o)
{
	MaterialData* m = (MaterialData*)o;
	if (m->handle) { render_material_destroy(m->handle); resource_epoch++; m->handle = 0; }
	if (!m->resolved)
	{
		for (uint32_t i = 0; i < m->sheet.list.count; i++) name_drop(m->sheet.list[i].name);
		for (uint32_t i = 0; i < m->keywords.count; i++) name_drop(m->keywords[i]);
		for (uint32_t i = 0; i < m->disabled.count; i++) name_drop(m->disabled[i]);
		for (uint32_t i = 0; i < m->tags.count; i++) { name_drop(m->tags[i].name); name_drop(m->tags[i].value); }
	}
	sheet_clear(&m->sheet);
	m->keywords.clear(); m->disabled.clear(); m->tags.clear();
}

// ---- ShaderVariantCollection: la consola no compila variantes en marcha; solo se consume y se sujetan los sombreadores.
struct VariantsData : MuseObject { MuseArray<MuseId> shaders; };
static bool read_variants(MuseObject* o, MuseReader* r)
{
	VariantsData* v = (VariantsData*)o;
	v->name = muse_read_string(r, MUSE_MEM_MISC);
	for (uint32_t n = muse_read_count(r, 16); n-- && !r->failed; )
	{
		v->shaders.push(muse_read_reference(r), MUSE_MEM_MISC);
		for (uint32_t k = muse_read_count(r, 8); k--; ) { read_skip_bytes(r); muse_read_i32(r); }
	}
	return !r->failed;
}
static void visit_variants(MuseObject* o, MuseVisitor* v) { VariantsData* d = (VariantsData*)o; for (uint32_t i = 0; i < d->shaders.count; i++) muse_visit(v, d->shaders[i]); }
static void destruct_variants(MuseObject* o) { ((VariantsData*)o)->shaders.clear(); }

static MuseTypeInfo type_shader = { MUSE_CLASS_Shader, "Shader", NULL, sizeof(ShaderData), MUSE_TYPE_ASSET, "UnityEngine.CoreModule", "UnityEngine", 0x588713768b0f33a1ull, NULL, read_shader, awake_shader, NULL, NULL, NULL, destruct_shader };
static MuseTypeInfo type_material = { MUSE_CLASS_Material, "Material", NULL, sizeof(MaterialData), MUSE_TYPE_ASSET, "UnityEngine.CoreModule", "UnityEngine", 0x759fdcf2ece058cbull, construct_material, read_material, awake_material, clone_material, NULL, visit_material, destruct_material };
static MuseTypeInfo type_variants = { MUSE_CLASS_ShaderVariantCollection, "ShaderVariantCollection", NULL, sizeof(VariantsData), MUSE_TYPE_ASSET, "UnityEngine.CoreModule", "UnityEngine", 0x0d8fc5e5d48c9bedull, NULL, read_variants, NULL, NULL, NULL, visit_variants, destruct_variants };
void material_types()
{
	type_add(&type_shader, MUSE_CLASS_Object);
	type_add(&type_material, MUSE_CLASS_Object);
	type_add(&type_variants, MUSE_CLASS_Object);
}

MaterialData* material_new(MuseId shader, const char* name)
{
	MaterialData* m = (MaterialData*)muse_object_new(&type_material, 0);
	m->queue = -1;
	m->resolved = true;
	m->shader = shader;
	muse_object_publish(m);
	if (name) muse_object_set_name(m, name);
	return m;
}
MaterialData* material_instance(MuseId source, MuseId owner)
{
	MaterialData* s = muse_ref<MaterialData>(source);
	if (s == NULL) return NULL;
	if (s->owner == owner && owner != 0) return s;
	char name[256];
	__builtin_snprintf(name, sizeof(name), "%s (Instance)", s->name ? s->name : "");
	MaterialData* m = material_new(s->shader, name);
	clone_material(m, s, NULL);
	m->owner = owner;
	return m;
}
// Los sombreadores que trae Unity no los nombra ningún dato del juego: se piden por su identificador, que es fijo. Sin el
// objeto Shader el material no sabe qué propiedades tiene, y Mask de UnityEngine.UI deja entonces de recortar.
static MuseId shader_builtin(int which)
{
	static const int64_t paths[3] = { 10753, 10770, 10782 };
	static MusePack* pack;                           // no se cierra nunca
	static bool tried[3];
	if (tried[which]) return 0;
	tried[which] = true;
	if (pack == NULL) pack = muse_pack_open(muse_file_hash_of_path("resources/unity_builtin_extra"));
	const MuseId id = pack != NULL && pack->series_count != 0 ? muse_series_reference(&pack->series[0], 0, paths[which]) : 0;
	if (id == 0 || !muse_load_now(&id, 1) || muse_object_find(id) == NULL) { muse_warn_once("falta un sombreador de Unity", NULL); return 0; }
	return id;
}
MuseMaterial* muse_material_builtin(int which)
{
	static MuseId ids[3];
	static const char* const shaders[3] = { "Sprites/Default", "UI/Default", "UI/Default Font" };
	if (which < 0 || which > 2) return NULL;
	MaterialData* m = muse_ref<MaterialData>(ids[which]);
	if (m && m->shader) return m;
	ShaderSearch q = { shaders[which], 0 };
	muse_object_each(MUSE_CLASS_Shader, match_shader, &q);
	if (q.found == 0) q.found = shader_builtin(which);
	if (m) { m->shader = q.found; return m; }        // el sombreador puede llegar después que el primer uso
	m = material_new(q.found, which == 0 ? "Sprites-Default" : which == 1 ? "Default UI Material" : "Default Font Material");
	m->flags |= 61;
	if (q.found == 0)                                // sin el objeto Shader en memoria se pide el programa por su nombre
	{
		drawing_open();
		m->handle = render_material_create(render_shader_find(shaders[which]));
		if (m->handle) resource_epoch++;
	}
	ids[which] = m->id;
	return m;
}

// ---- Llamadas de Material
static int32_t keyword_index(const MaterialData* m, RNameId word) { for (uint32_t i = 0; i < m->keywords.count; i++) if (m->keywords[i] == word) return i; return -1; }
static void keyword_set(MaterialData* m, RNameId word, bool on)
{
	const int32_t at = keyword_index(m, word);
	if ((at >= 0) == on || word == 0) return;
	if (on) m->keywords.push(word, MUSE_MEM_MISC); else m->keywords.remove(at);
	if (m->handle) render_material_keyword(m->handle, word, on);
}
static MaterialData* self_material(Il2CppObject* self) { MaterialData* m = muse_self<MaterialData>(self); material_resolve(m); return m; }
static void missing(const char* what, RNameId name)
{
	char detail[80];
	const char* text = render_name_text(name);
	snprintf(detail, sizeof(detail), "%s de %s", what, text ? text : "(sin nombre)");
	muse_warn_once("material: propiedad ausente en", detail);
}
static bool get_vector(MaterialData* m, int32_t name, float* v)
{
	const SheetProperty* p = sheet_find(&m->sheet, name);
	if (p && (p->kind == SHEET_VECTOR || p->kind == SHEET_FLOAT)) { memcpy(v, &p->value, 16); return true; }
	const ShaderProperty* s = shader_property(shader_of(m->shader), name);
	if (s && s->type != PROPERTY_TEXTURE) { memcpy(v, s->value, 16); return true; }
	memset(v, 0, 16);
	return false;
}
static const ShaderTag* tag_in(const ShaderData* s, uint32_t first, uint32_t count, RNameId name) { for (uint32_t i = 0; i < count; i++) if (s->tags[first + i].name == name) return &s->tags[first + i]; return NULL; }

extern "C" {
void muse_Material_CreateWithShader(Il2CppObject* self_, Il2CppObject* shader)
{
	MuseShader* s = muse_argument<MuseShader>(shader);
	if (s == NULL) muse_throw_argument("shader");
	muse_managed_bind(material_new(s->id, s->name), self_);
}
void muse_Material_CreateWithMaterial(Il2CppObject* self_, Il2CppObject* source)
{
	MaterialData* s = muse_argument<MaterialData>(source);
	if (s == NULL) muse_throw_argument("source");
	MaterialData* m = material_new(s->shader, s->name);
	clone_material(m, s, NULL);
	muse_managed_bind(m, self_);
}
void muse_Material_CopyPropertiesFromMaterial(Il2CppObject* self, Il2CppObject* mat)
{
	MaterialData* m = self_material(self);
	MaterialData* s = muse_argument<MaterialData>(mat);
	if (s == NULL) muse_throw_null("mat");
	const MuseId shader = m->shader;
	clone_material(m, s, NULL);                      // el sombreador no se copia
	m->shader = shader;
	if (m->handle) { render_material_destroy(m->handle); m->handle = 0; resource_epoch++; material_open(m); }
}
Il2CppObject* muse_Material_get_shader(Il2CppObject* self) { return muse_managed_id(muse_self<MaterialData>(self)->shader); }
void muse_Material_set_shader(Il2CppObject* self, Il2CppObject* value)
{
	MaterialData* m = self_material(self);
	MuseShader* s = muse_argument<MuseShader>(value);
	if (s == NULL) muse_throw_null("shader");
	if (m->shader == s->id) return;
	m->shader = s->id;
	if (m->handle) render_material_set_shader(m->handle, shader_handle(m->shader));
}
void muse_Material_EnableKeyword(Il2CppObject* self, Il2CppString* keyword) { keyword_set(self_material(self), name_of(keyword), true); }
void muse_Material_DisableKeyword(Il2CppObject* self, Il2CppString* keyword) { keyword_set(self_material(self), name_of(keyword), false); }
Il2CppArray* muse_Material_GetShaderKeywords(Il2CppObject* self)
{
	MaterialData* m = self_material(self);
	Il2CppArray* a = (Il2CppArray*)il2cpp_array_new(il2cpp_class_from_name(il2cpp_get_corlib(), "System", "String"), m->keywords.count);
	for (uint32_t i = 0; i < m->keywords.count; i++) il2cpp_gc_wbarrier_set_field((Il2CppObject*)a, (void**)&muse_items<Il2CppString*>(a)[i], muse_string_new(render_name_text(m->keywords[i])));
	return a;
}
void muse_Material_SetShaderKeywords(Il2CppObject* self, Il2CppArray* names)
{
	MaterialData* m = self_material(self);
	if (m->handle) for (uint32_t i = 0; i < m->keywords.count; i++) render_material_keyword(m->handle, m->keywords[i], 0);
	m->keywords.count = 0;
	for (uint32_t i = 0; names && i < il2cpp_array_length(names); i++) if (Il2CppString* s = muse_items<Il2CppString*>(names)[i]) keyword_set(m, name_of(s), true);
}
bool muse_Material_HasProperty(Il2CppObject* self, int32_t nameID)
{
	MaterialData* m = self_material(self);
	const ShaderData* s = shader_of(m->shader);
	return s ? shader_property(s, nameID) != NULL : sheet_find(&m->sheet, nameID) != NULL;
}
int32_t muse_Material_GetFirstPropertyNameIdByAttribute(Il2CppObject* self, int32_t attributeFlag)
{
	const ShaderData* s = shader_of(muse_self<MaterialData>(self)->shader);
	for (uint32_t i = 0; s && i < s->properties.count; i++) if (s->properties[i].flags & attributeFlag) return s->properties[i].name;
	return -1;
}
void muse_Material_GetColorImpl_Injected(Il2CppObject* self, int32_t name, MuseColor* ret) { if (!get_vector(self_material(self), name, &ret->r)) missing("GetColor", name); }
float muse_Material_GetFloatImpl(Il2CppObject* self, int32_t name) { float v[4]; if (!get_vector(self_material(self), name, v)) missing("GetFloat", name); return v[0]; }
void muse_Material_SetColorImpl_Injected(Il2CppObject* self, int32_t name, MuseColor* value) { MaterialData* m = self_material(self); SheetProperty* p = sheet_put(&m->sheet, name, SHEET_VECTOR); memcpy(&p->value, value, 16); material_push(m, p); }
void muse_Material_SetFloatImpl(Il2CppObject* self, int32_t name, float value) { MaterialData* m = self_material(self); SheetProperty* p = sheet_put(&m->sheet, name, SHEET_FLOAT); p->value.x = value; material_push(m, p); }
// Los vectores van directos al dibujo: la hoja guarda uno por nombre, así que una copia del material no se los lleva.
void muse_Material_SetVectorArrayImpl(Il2CppObject* self, int32_t name, Il2CppArray* values, int32_t count)
{
	MaterialData* m = self_material(self);
	if (values == NULL) muse_throw_null("values");
	const int32_t n = (int32_t)il2cpp_array_length(values);
	const RMaterial handle = muse_material_handle(m->id);
	if (handle && count > 0) render_material_set_vectors(handle, name, muse_items<RVec4>(values), (uint32_t)(count < n ? count : n));
}
void muse_Material_SetMatrixImpl_Injected(Il2CppObject* self, int32_t name, MuseMatrix4x4* value) { MaterialData* m = self_material(self); SheetProperty* p = sheet_put(&m->sheet, name, SHEET_MATRIX); *p->matrix = *render_matrix(value); material_push(m, p); }
Il2CppObject* muse_Material_GetTextureImpl(Il2CppObject* self, int32_t name)
{
	MaterialData* m = self_material(self);
	const SheetProperty* p = sheet_find(&m->sheet, name);
	if (p == NULL && shader_property(shader_of(m->shader), name) == NULL) missing("GetTexture", name);
	return p && p->kind == SHEET_TEXTURE ? muse_managed_id(p->texture) : NULL;
}
void muse_Material_SetTextureImpl(Il2CppObject* self, int32_t name, Il2CppObject* value)
{
	MaterialData* m = self_material(self);
	SheetProperty* p = sheet_put(&m->sheet, name, SHEET_TEXTURE);
	p->texture = muse_id(muse_argument<MuseTexture>(value));
	material_push(m, p);
}
void muse_Material_GetTextureScaleAndOffsetImpl_Injected(Il2CppObject* self, int32_t name, MuseVector4* ret)
{
	const SheetProperty* p = sheet_find(&self_material(self)->sheet, name);
	const MuseVector4 plain = { 1, 1, 0, 0 };
	if (p && p->kind == SHEET_TEXTURE) memcpy(ret, &p->value, 16); else *ret = plain;
}
void muse_Material_SetTextureOffsetImpl_Injected(Il2CppObject* self, int32_t name, MuseVector2* offset) { MaterialData* m = self_material(self); SheetProperty* p = sheet_put(&m->sheet, name, SHEET_TEXTURE); p->value.z = offset->x; p->value.w = offset->y; material_push(m, p); }
void muse_Material_SetTextureScaleImpl_Injected(Il2CppObject* self, int32_t name, MuseVector2* scale) { MaterialData* m = self_material(self); SheetProperty* p = sheet_put(&m->sheet, name, SHEET_TEXTURE); p->value.x = scale->x; p->value.y = scale->y; material_push(m, p); }
void muse_Material_SetBufferImpl(Il2CppObject* self, int32_t name, Il2CppObject* value) { muse_self<MaterialData>(self); muse_warn_once("Material.SetBuffer: la consola no tiene búferes estructurados", NULL); }
void muse_Material_Lerp(Il2CppObject* self, Il2CppObject* start, Il2CppObject* end, float t)
{
	MaterialData* m = self_material(self);
	MaterialData *a = muse_argument<MaterialData>(start), *b = muse_argument<MaterialData>(end);
	if (a == NULL || b == NULL) muse_throw_null(NULL);
	material_resolve(a);
	material_resolve(b);
	const float w = t < 0 ? 0 : t > 1 ? 1 : t;
	for (uint32_t i = 0; i < a->sheet.list.count; i++)
	{
		const SheetProperty p = a->sheet.list[i];
		const SheetProperty* q = sheet_find(&b->sheet, p.name);
		if (q == NULL || q->kind != p.kind || p.kind == SHEET_TEXTURE || p.kind == SHEET_MATRIX) continue;
		SheetProperty* o = sheet_put(&m->sheet, p.name, p.kind);
		for (int k = 0; k < 4; k++) (&o->value.x)[k] = (&p.value.x)[k] + ((&q->value.x)[k] - (&p.value.x)[k]) * w;
		material_push(m, o);
	}
}
// Huella del contenido: dos materiales iguales dan la misma, que es lo único que promete.
int32_t muse_Material_ComputeCRC(Il2CppObject* self)
{
	MaterialData* m = self_material(self);
	uint32_t h = 2166136261u;
	auto mix = [&h](const void* data, uint32_t n) { for (const uint8_t* p = (const uint8_t*)data; n--; p++) h = (h ^ *p) * 16777619u; };
	mix(&m->shader, 4);
	mix(&m->queue, 4);
	uint32_t words = 0;
	for (uint32_t i = 0; i < m->keywords.count; i++) words += (uint32_t)m->keywords[i] * 2654435761u;    // sin depender del orden
	mix(&words, 4);
	for (uint32_t i = 0; i < m->sheet.list.count; i++)
	{
		const SheetProperty& p = m->sheet.list[i];
		mix(&p.name, 4);
		mix(&p.value, 16);
		mix(&p.texture, 4);
		if (p.matrix) mix(p.matrix, sizeof(RMatrix));
	}
	return (int32_t)h;
}
Il2CppString* muse_Material_GetTagImpl(Il2CppObject* self, Il2CppString* tag, bool currentSubShaderOnly, Il2CppString* defaultValue)
{
	MaterialData* m = self_material(self);
	const RNameId name = name_of(tag);
	for (uint32_t i = 0; i < m->tags.count; i++) if (m->tags[i].name == name) return muse_string_new(render_name_text(m->tags[i].value));
	const ShaderData* s = shader_of(m->shader);
	for (uint32_t i = 0; s && i < (currentSubShaderOnly && s->subs.count ? 1 : s->subs.count); i++)
	{
		const ShaderSub& sub = s->subs[i];
		const ShaderTag* t = tag_in(s, sub.first_tag, sub.tag_count, name);
		for (uint32_t k = 0; t == NULL && k < sub.pass_count; k++) t = tag_in(s, s->passes[sub.first_pass + k].first_tag, s->passes[sub.first_pass + k].tag_count, name);
		if (t) return muse_string_new(render_name_text(t->value));
	}
	return defaultValue;
}
void muse_Material_SetOverrideTag(Il2CppObject* self, Il2CppString* tag, Il2CppString* val)
{
	MaterialData* m = self_material(self);
	ShaderTag t = { name_of(tag), name_of(val) };
	for (uint32_t i = 0; i < m->tags.count; i++) if (m->tags[i].name == t.name) { if (t.value) m->tags[i] = t; else m->tags.remove(i); return; }
	if (t.value) m->tags.push(t, MUSE_MEM_MISC);
}
int32_t muse_Material_get_passCount(Il2CppObject* self)
{
	MaterialData* m = self_material(self);
	const ShaderData* s = shader_of(m->shader);
	return s && s->subs.count ? s->subs[0].pass_count : material_open(m) ? render_material_pass_count(m->handle) : 0;
}
void muse_Material_set_enableInstancing(Il2CppObject* self, bool value) { muse_self<MaterialData>(self)->instancing = value; }
void muse_Material_set_renderQueue(Il2CppObject* self, int32_t value) { MaterialData* m = self_material(self); m->queue = value; if (m->handle) render_material_set_queue(m->handle, value); }

// ---- Shader
Il2CppObject* muse_Shader_Find(Il2CppString* name)
{
	char text[256];
	muse_string_utf8(name, text, sizeof(text));
	ShaderSearch q = { text, 0 };
	muse_object_each(MUSE_CLASS_Shader, match_shader, &q);
	if (q.found) return muse_managed_id(q.found);
	// Los sombreadores siempre incluidos no tienen objeto en los datos si nadie los nombra: basta con que exista su programa.
	drawing_open();
	const RShader handle = render_shader_find(text);
	if (handle == 0) return NULL;
	ShaderData* s = (ShaderData*)muse_object_new(&type_shader, 0);
	s->handle = handle;
	s->tried = s->resolved = true;
	const int n = render_shader_property_count(handle);
	for (int i = 0; i < n; i++)
	{
		ShaderProperty p;
		memset(&p, 0, sizeof(p));
		int type = 0;
		p.name = render_shader_property(handle, i, &type);
		p.type = type;
		s->properties.push(p, MUSE_MEM_MISC);
	}
	muse_object_publish(s);
	muse_object_set_name(s, text);
	s->flags |= 61;
	return muse_managed(s);
}
int32_t muse_Shader_PropertyToID(Il2CppString* name) { return name_of(name); }
int32_t muse_Shader_TagToID(Il2CppString* name) { return name_of(name); }
bool muse_Shader_get_isSupported(Il2CppObject* self) { const RShader h = shader_handle(muse_self<ShaderData>(self)->id); return h != 0 && render_shader_supported(h); }
void muse_Shader_SetGlobalFloatImpl(int32_t name, float value) { const RVec4 v = { value, value, value, value }; render_global_set_vectors(name, &v, 1); }
void muse_Shader_SetGlobalVectorImpl_Injected(int32_t name, MuseVector4* value) { render_global_set_vectors(name, (const RVec4*)value, 1); }
void muse_Shader_SetGlobalMatrixImpl_Injected(int32_t name, MuseMatrix4x4* value) { render_global_set_matrix(name, render_matrix(value)); }
void muse_Shader_SetGlobalVectorArrayImpl(int32_t name, Il2CppArray* values, int32_t count)
{
	if (values == NULL) muse_throw_null("values");
	const int32_t n = il2cpp_array_length(values);
	render_global_set_vectors(name, muse_items<RVec4>(values), count < n ? count : n);
}
void muse_Shader_EnableKeyword(Il2CppString* keyword) { render_global_keyword(name_of(keyword), 1); }
void muse_Shader_DisableKeyword(Il2CppString* keyword) { render_global_keyword(name_of(keyword), 0); }
void muse_Shader_set_globalRenderPipeline(Il2CppString* value) { }                       // etiqueta de tuberías programables, que no hay
int32_t muse_ShaderKeyword_GetGlobalKeywordIndex(Il2CppString* keyword) { return name_of(keyword); }
void muse_ShaderVariantCollection_WarmUp(Il2CppObject* self)
{
	VariantsData* v = muse_self<VariantsData>(self);
	for (uint32_t i = 0; i < v->shaders.count; i++) shader_handle(v->shaders[i]);
}

// ---- MaterialPropertyBlock
intptr_t muse_MaterialPropertyBlock_CreateImpl() { return (intptr_t)block_new(); }
void muse_MaterialPropertyBlock_DestroyImpl(intptr_t mpb) { if (mpb) muse_defer([](void* p) { block_free((BlockData*)p); }, (void*)mpb); }
void muse_MaterialPropertyBlock_Clear(Il2CppObject* self, bool keepMemory) { BlockData* b = block_of(self); sheet_clear(&b->sheet); render_block_clear(b->handle); }
void muse_MaterialPropertyBlock_SetFloatImpl(Il2CppObject* self, int32_t name, float value) { BlockData* b = block_of(self); sheet_put(&b->sheet, name, SHEET_FLOAT)->value.x = value; render_block_set_float(b->handle, name, value); }
void muse_MaterialPropertyBlock_SetVectorImpl_Injected(Il2CppObject* self, int32_t name, MuseVector4* value) { BlockData* b = block_of(self); SheetProperty* p = sheet_put(&b->sheet, name, SHEET_VECTOR); memcpy(&p->value, value, 16); render_block_set_vectors(b->handle, name, &p->value, 1); }
}

BlockData* block_new()
{
	BlockData* b = (BlockData*)muse_alloc(sizeof(BlockData), MUSE_MEM_MISC);
	b->handle = render_block_create();
	return b;
}
void block_free(BlockData* b)
{
	if (b == NULL) return;
	if (b->handle) render_block_destroy(b->handle);
	sheet_clear(&b->sheet);
	muse_free(b);
}
BlockData* block_of(Il2CppObject* managed)
{
	BlockData* b = managed ? (BlockData*)muse_get<muse_fields::MaterialPropertyBlock_m_Ptr>(managed) : NULL;
	if (b == NULL) muse_throw_null("MaterialPropertyBlock");
	return b;
}
void block_copy(BlockData* to, const BlockData* from)
{
	if (from) sheet_copy(&to->sheet, &from->sheet); else sheet_clear(&to->sheet);
	render_block_clear(to->handle);
	for (uint32_t i = 0; i < to->sheet.list.count; i++)
	{
		SheetProperty& p = to->sheet.list[i];
		switch (p.kind)
		{
			case SHEET_FLOAT: render_block_set_float(to->handle, p.name, p.value.x); break;
			case SHEET_VECTOR: render_block_set_vectors(to->handle, p.name, &p.value, 1); break;
			case SHEET_MATRIX: render_block_set_matrix(to->handle, p.name, p.matrix); break;
			case SHEET_TEXTURE: render_block_set_texture(to->handle, p.name, muse_texture_handle(p.texture)); break;
		}
	}
}
