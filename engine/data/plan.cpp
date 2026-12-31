// Planes: qué campos de una clase guarda Unity y dónde están. Con ellos se llenan, copian y recorren los guiones.
// Un plan de datos sigue los nodos de su esquema; uno de clase sale de las reglas públicas de serialización de 2019.4.
#include "data.h"
#include "muse_value.h"
#include "il2cpp-class-internals.h"
#include "il2cpp-tabledefs.h"
#include <stdio.h>

namespace
{
enum { MAX_DEPTH = 7, HEADER = 8, BUCKETS = 1024 };      // HEADER: cabecera de objeto; en una estructura sin caja no está
struct PlanEntry : PlanFull { PlanEntry* next; uint32_t node; bool receives, constructed; const MethodInfo* constructor; };
PlanEntry* buckets[BUCKETS];
enum { UNMATCHED_NAMED = 64 };                           // con datos de otra versión serían miles: los demás van en un solo aviso
uint32_t unmatched;
pthread_mutex_t plans_lock;
Il2CppClass *object_base, *serialize_field, *fixed_buffer, *receiver;
Il2CppClass* list_definition;

bool is_named(Il2CppClass* k, const char* space, const char* name) { return strcmp(il2cpp_class_get_name(k), name) == 0 && strcmp(il2cpp_class_get_namespace(k), space) == 0; }

void prepare()
{
	static bool done;
	if (done) return;
	pthread_mutexattr_t a;
	pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
	pthread_mutex_init(&plans_lock, &a);
	pthread_mutexattr_destroy(&a);
	object_base = engine_class("Object");
	serialize_field = engine_class("SerializeField");
	receiver = engine_class("ISerializationCallbackReceiver");
	fixed_buffer = il2cpp_class_from_name(il2cpp_get_corlib(), "System.Runtime.CompilerServices", "FixedBufferAttribute");
	list_definition = il2cpp_class_from_name(il2cpp_get_corlib(), "System.Collections.Generic", "List`1");
	done = true;
}

// ---- Estructuras del motor: sus nombres en los datos no son los de C#. Todas son números de 4 bytes seguidos.
struct EngineStruct { const char* name; uint8_t op; const char* fields; };
const EngineStruct engine_structs[] =
{
	{ "Vector2", MUB_F32, "x,y" }, { "Vector3", MUB_F32, "x,y,z" }, { "Vector4", MUB_F32, "x,y,z,w" }, { "Quaternion", MUB_F32, "x,y,z,w" },
	{ "Color", MUB_F32, "r,g,b,a" }, { "Color32", MUB_U32, "rgba" }, { "Rect", MUB_F32, "x,y,width,height" }, { "RectInt", MUB_I32, "x,y,width,height" },
	{ "Vector2Int", MUB_I32, "x,y" }, { "Vector3Int", MUB_I32, "x,y,z" }, { "LayerMask", MUB_U32, "m_Bits" },
	{ "Matrix4x4", MUB_F32, "e00,e01,e02,e03,e10,e11,e12,e13,e20,e21,e22,e23,e30,e31,e32,e33" },
	{ "Bounds", MUB_STRUCT, "Vector3,m_Center,m_Extent" }, { "BoundsInt", MUB_STRUCT, "Vector3Int,m_Position,m_Size" }
};
const char* const engine_values[] = { "AnimationCurve", "Gradient", "RectOffset", "GUIStyle" };

const EngineStruct* engine_struct(Il2CppClass* k)
{
	if (strcmp(il2cpp_class_get_namespace(k), "UnityEngine") != 0) return NULL;
	for (size_t i = 0; i < sizeof(engine_structs) / sizeof(engine_structs[0]); i++)
		if (strcmp(engine_structs[i].name, il2cpp_class_get_name(k)) == 0) return &engine_structs[i];
	return NULL;
}
bool engine_value(Il2CppClass* k)
{
	if (strcmp(il2cpp_class_get_namespace(k), "UnityEngine") != 0) return false;
	for (int i = 0; i < 4; i++) if (strcmp(engine_values[i], il2cpp_class_get_name(k)) == 0) return true;
	return false;
}

PlanEntry* entry_find(Il2CppClass* k, uint64_t schema, uint32_t node, uint32_t* bucket)
{
	const uint32_t h = (uint32_t)((uintptr_t)k >> 4) * 2654435761u ^ (uint32_t)schema ^ node * 40503u;
	*bucket = (h ^ h >> 13) % BUCKETS;
	for (PlanEntry* p = buckets[*bucket]; p != NULL; p = p->next) if (p->klass == k && p->schema == schema && p->node == node) return p;
	return NULL;
}

PlanEntry* entry_new(Il2CppClass* k, uint64_t schema, uint32_t first, uint32_t node, uint32_t bucket)
{
	PlanEntry* p = (PlanEntry*)muse_alloc(sizeof(PlanEntry), MUSE_MEM_SERIAL);
	p->klass = k; p->schema = schema; p->first = first; p->node = node;
	if (bucket < BUCKETS) { p->next = buckets[bucket]; buckets[bucket] = p; }
	return p;
}

struct Draft { MuseArray<MusePlanField> fields; MuseArray<PlanExtra> extra; };
void draft_push(Draft* d, const MusePlanField& f, uint8_t copy, bool align)
{
	d->fields.push(f, MUSE_MEM_SERIAL);
	PlanExtra e; e.copy = copy; e.align = align;
	d->extra.push(e, MUSE_MEM_SERIAL);
}
void draft_close(Draft* d, PlanEntry* p) { p->fields = d->fields.data; p->extra = d->extra.data; p->count = d->fields.count; }

const PlanEntry* engine_plan(Il2CppClass* k, const EngineStruct* s)
{
	uint32_t bucket;
	PlanEntry* p = entry_find(k, 0, 0, &bucket);
	if (p != NULL) return p;
	p = entry_new(k, 0, 0, 0, bucket);
	Draft d;
	memset((void*)&d, 0, sizeof(d));
	char* text = muse_strdup(s->fields, MUSE_MEM_SERIAL); // los nombres del plan apuntan aquí; no se libera
	const PlanEntry* inner = NULL;
	Il2CppClass* inner_class = NULL;
	uint32_t i = 0;
	const bool matrix = strcmp(s->name, "Matrix4x4") == 0;
	for (char* name = text; name != NULL;)
	{
		char* comma = strchr(name, ',');
		if (comma) *comma = 0;
		if (s->op == MUB_STRUCT && inner == NULL) { inner_class = engine_class(name); inner = engine_plan(inner_class, engine_struct(inner_class)); }
		else
		{
			MusePlanField f;
			memset(&f, 0, sizeof(f));
			f.kind = MUSE_FIELD_BITS; f.op = s->op; f.name = name; f.klass = inner_class; f.inner = inner; f.size = inner ? 12 : 4;
			// En los datos va por filas y en memoria por columnas.
			f.offset = matrix ? ((i & 3) * 4 + (i >> 2)) * 4 : i * f.size;
			draft_push(&d, f, s->op == MUB_U32 && strcmp(name, "rgba") == 0 ? COPY_REVERSED : COPY_RAW, false);
			i++;
		}
		name = comma ? comma + 1 : NULL;
	}
	draft_close(&d, p);
	return p;
}

// ---- Clasificación de un tipo de C#
struct Shape { uint8_t kind, op; Il2CppClass *klass, *container; };   // klass: la clase, o la del elemento en una matriz
uint8_t scalar_op(int type)
{
	switch (type)
	{
	case IL2CPP_TYPE_BOOLEAN: return MUB_BOOL;
	case IL2CPP_TYPE_U1: return MUB_U8;
	case IL2CPP_TYPE_I1: return MUB_I8;
	case IL2CPP_TYPE_CHAR: case IL2CPP_TYPE_U2: return MUB_U16;
	case IL2CPP_TYPE_I2: return MUB_I16;
	case IL2CPP_TYPE_U4: return MUB_U32;
	case IL2CPP_TYPE_I4: return MUB_I32;
	case IL2CPP_TYPE_U8: return MUB_U64;
	case IL2CPP_TYPE_I8: return MUB_I64;
	case IL2CPP_TYPE_R4: return MUB_F32;
	case IL2CPP_TYPE_R8: return MUB_F64;
	default: return 0;
	}
}

bool system_image(Il2CppClass* k)
{
	const char* n = il2cpp_image_get_name(il2cpp_class_get_image(k));
	return strncmp(n, "mscorlib", 8) == 0 || strncmp(n, "netstandard", 11) == 0 || strcmp(n, "System") == 0 || strncmp(n, "System.", 7) == 0;
}

bool shape_of(const Il2CppType* type, bool element, Shape* out)
{
	const int t = il2cpp_type_get_type(type);
	memset(out, 0, sizeof(*out));
	if ((out->op = scalar_op(t)) != 0) { out->kind = MUSE_FIELD_BITS; out->klass = il2cpp_class_from_type(type); return true; }
	if (t == IL2CPP_TYPE_STRING) { out->kind = MUSE_FIELD_STRING; out->op = MUB_STRING; out->klass = il2cpp_class_from_type(type); return true; }
	if (t != IL2CPP_TYPE_SZARRAY && t != IL2CPP_TYPE_GENERICINST && t != IL2CPP_TYPE_VALUETYPE && t != IL2CPP_TYPE_CLASS) return false;
	Il2CppClass* k = il2cpp_class_from_type(type);
	out->klass = out->container = k;
	if (t == IL2CPP_TYPE_SZARRAY || t == IL2CPP_TYPE_GENERICINST)
	{
		// De las genéricas solo se guarda List<T>, y no hay matrices de matrices.
		if (element) return false;
		if (t == IL2CPP_TYPE_GENERICINST)
		{
			if (!is_named(k, "System.Collections.Generic", "List`1") || il2cpp_class_get_image(k) != il2cpp_get_corlib()) return false;
			out->kind = MUSE_FIELD_LIST;
			FieldInfo* items = il2cpp_class_get_field_from_name(k, "_items");
			k = il2cpp_class_get_element_class(il2cpp_class_from_type(il2cpp_field_get_type(items)));
		}
		else { out->kind = MUSE_FIELD_ARRAY; k = il2cpp_class_get_element_class(k); }
		out->op = MUB_ARRAY; out->klass = k;
		Shape inner;
		return shape_of(il2cpp_class_get_type(k), true, &inner);
	}
	if (il2cpp_class_is_enum(k))
	{
		out->kind = MUSE_FIELD_BITS;
		out->op = scalar_op(il2cpp_type_get_type(il2cpp_class_enum_basetype(k)));
		return out->op != 0 && out->op != MUB_U64 && out->op != MUB_I64;
	}
	if (il2cpp_class_is_interface(k)) return false;
	if (t == IL2CPP_TYPE_CLASS && il2cpp_class_is_subclass_of(k, object_base, false)) { out->kind = MUSE_FIELD_REFERENCE; out->op = MUB_PPTR; return true; }
	out->op = MUB_STRUCT;
	if (engine_value(k)) { out->kind = MUSE_FIELD_VALUE; return true; }
	if (engine_struct(k)) { out->kind = MUSE_FIELD_STRUCT; return true; }
	const int flags = il2cpp_class_get_flags(k);
	if (system_image(k) || !(flags & TYPE_ATTRIBUTE_SERIALIZABLE) || il2cpp_class_is_generic(k)) return false;
	if (t == IL2CPP_TYPE_CLASS && ((flags & TYPE_ATTRIBUTE_ABSTRACT) || il2cpp_class_is_subclass_of(k, il2cpp_defaults.delegate_class, false))) return false;
	out->kind = t == IL2CPP_TYPE_CLASS ? MUSE_FIELD_CLASS : MUSE_FIELD_STRUCT;
	return true;
}

bool chain_ends(Il2CppClass* k)
{
	if (k == NULL || k == object_base || k == il2cpp_defaults.object_class || k == il2cpp_defaults.value_type_class) return true;
	return is_named(k, "UnityEngine", "MonoBehaviour") || is_named(k, "UnityEngine", "ScriptableObject");
}

bool field_saved(FieldInfo* f)
{
	const int flags = il2cpp_field_get_flags(f);
	if (flags & (FIELD_ATTRIBUTE_STATIC | FIELD_ATTRIBUTE_LITERAL | FIELD_ATTRIBUTE_INIT_ONLY | FIELD_ATTRIBUTE_NOT_SERIALIZED)) return false;
	if ((flags & FIELD_ATTRIBUTE_FIELD_ACCESS_MASK) != FIELD_ATTRIBUTE_PUBLIC && !il2cpp_field_has_attribute(f, serialize_field)) return false;
	return fixed_buffer == NULL || !il2cpp_field_has_attribute(f, fixed_buffer);
}

uint32_t instance_fields(Il2CppClass* k)
{
	uint32_t n = 0;
	void* it = NULL;
	while (FieldInfo* f = il2cpp_class_get_fields(k, &it)) n += !(il2cpp_field_get_flags(f) & FIELD_ATTRIBUTE_STATIC);
	return n;
}

const PlanEntry* plan_build(Il2CppClass* k, uint64_t schema, uint32_t first, uint32_t node);

void unmatched_add(Il2CppClass* k, const char* field)
{
	char text[80];
	snprintf(text, sizeof(text), "%s.%s", il2cpp_class_get_name(k), field);
	muse_warn_once("campo de datos sin sitio en la clase", unmatched++ < UNMATCHED_NAMED ? text : NULL);
}

// Completa el campo a partir de su forma. schema 0: sin nodos. Devuelve false si los datos no casan con la clase.
bool field_build(MusePlanField* f, const Shape& s, uint64_t schema, uint32_t first, uint32_t node, uint8_t* copy, bool* align)
{
	f->kind = s.kind; f->op = s.op; f->klass = s.klass; f->node = (uint16_t)node;
	*copy = COPY_RAW; *align = false;
	MubNode n;
	memset(&n, 0, sizeof(n));
	if (schema != 0) { n = mub_node(muse_schemas(), first + node); *align = (n.flags & MUB_NODE_ALIGN) != 0; }
	switch (s.kind)
	{
	case MUSE_FIELD_BITS:
		f->size = mub_width(s.op);
		return schema == 0 || (mub_width(n.op) == f->size && n.op != MUB_PPTR);
	case MUSE_FIELD_STRING: f->size = sizeof(void*); return schema == 0 || n.op == MUB_STRING;
	case MUSE_FIELD_REFERENCE: f->size = sizeof(void*); return schema == 0 || n.op == MUB_PPTR;
	case MUSE_FIELD_VALUE: f->size = sizeof(void*); return schema == 0 || n.op == MUB_STRUCT;
	case MUSE_FIELD_CLASS:
		f->size = sizeof(void*);
		if (schema != 0 && n.op != MUB_STRUCT) return false;
		f->inner = plan_build(s.klass, schema, first, node);
		return true;
	case MUSE_FIELD_STRUCT:
	{
		if (schema != 0 && n.op != MUB_STRUCT) return false;
		uint32_t natural;
		f->size = (uint32_t)il2cpp_class_value_size(s.klass, &natural);
		if (const EngineStruct* e = engine_struct(s.klass))
		{
			f->inner = engine_plan(s.klass, e);
			if (schema != 0 && n.fixed != f->size) return false;
			if (strcmp(e->name, "Matrix4x4") == 0) *copy = COPY_FIELDS;
			else { f->kind = MUSE_FIELD_BITS; if (e->op == MUB_U32 && f->size == 4 && strcmp(e->name, "Color32") == 0) *copy = COPY_REVERSED; }
			return true;
		}
		const PlanEntry* inner = plan_build(s.klass, schema, first, node);
		f->inner = inner;
		// Se copia de una vez si no lleva referencias, si no hay campos que Unity no guarde y si los datos caen en su sitio.
		bool flat = inner->count == instance_fields(s.klass) && inner->count != 0;
		uint32_t at = 0;
		for (uint32_t i = 0; flat && i < inner->count; i++)
		{
			const MusePlanField& g = inner->fields[i];
			flat = g.kind == MUSE_FIELD_BITS && inner->extra[i].copy == COPY_RAW && (schema == 0 || g.offset == at);
			at += g.size;
			if (inner->extra[i].align) at = (at + 3) & ~3u;
		}
		if (flat && (schema == 0 || (at == f->size && n.fixed == f->size))) f->kind = MUSE_FIELD_BITS;
		else *copy = COPY_FIELDS;
		return true;
	}
	case MUSE_FIELD_ARRAY: case MUSE_FIELD_LIST:
	{
		if (schema != 0 && n.op != MUB_ARRAY && n.op != MUB_BYTES) return false;
		f->size = sizeof(void*);
		if (schema != 0) f->op = n.op;
		Shape e;
		if (!shape_of(il2cpp_class_get_type(s.klass), true, &e)) return false;
		PlanEntry* p = entry_new(s.container, schema, first, node, BUCKETS);
		MusePlanField g;
		memset(&g, 0, sizeof(g));
		g.name = "data";
		uint8_t element_copy;
		bool element_align;
		if (n.op == MUB_BYTES)
		{
			// Los datos no tienen nodo de elemento: son bytes seguidos.
			g.kind = MUSE_FIELD_BITS; g.op = e.op; g.klass = e.klass; g.size = 1; element_copy = COPY_RAW; element_align = false;
			if (e.kind != MUSE_FIELD_BITS || mub_width(e.op) != 1) return false;
		}
		else if (!field_build(&g, e, schema, first, node + 1, &element_copy, &element_align)) return false;
		Draft d;
		memset((void*)&d, 0, sizeof(d));
		draft_push(&d, g, element_copy, element_align);
		draft_close(&d, p);
		f->inner = p;
		return true;
	}
	}
	return false;
}

void chain_of(Il2CppClass* k, MuseArray<Il2CppClass*>* out)
{
	if (chain_ends(k)) return;
	chain_of(il2cpp_class_get_parent(k), out);
	out->push(k, MUSE_MEM_SERIAL);
}

const PlanEntry* plan_build(Il2CppClass* k, uint64_t schema, uint32_t first, uint32_t node)
{
	uint32_t bucket;
	PlanEntry* p = entry_find(k, schema, node, &bucket);
	if (p != NULL) return p;
	p = entry_new(k, schema, first, node, bucket);       // antes que sus campos: una clase puede contenerse en una lista
	p->receives = receiver != NULL && il2cpp_class_is_assignable_from(receiver, k);
	if (p->receives && il2cpp_class_is_valuetype(k)) muse_warn_once("estructura con avisos de serializacion", NULL);
	MuseArray<Il2CppClass*> chain;
	MuseArray<FieldInfo*> fields;
	memset((void*)&chain, 0, sizeof(chain)); memset((void*)&fields, 0, sizeof(fields));
	chain_of(k, &chain);
	const uint32_t header = il2cpp_class_is_valuetype(k) ? HEADER : 0;
	for (uint32_t i = 0; i < chain.count; i++)
	{
		void* it = NULL;
		while (FieldInfo* f = il2cpp_class_get_fields(chain[i], &it)) if (field_saved(f)) fields.push(f, MUSE_MEM_SERIAL);
	}
	Draft d;
	memset((void*)&d, 0, sizeof(d));
	if (schema == 0)
	{
		for (uint32_t i = 0; i < fields.count; i++)
		{
			Shape s;
			MusePlanField f;
			memset(&f, 0, sizeof(f));
			uint8_t copy; bool align;
			if (!shape_of(il2cpp_field_get_type(fields[i]), false, &s) || !field_build(&f, s, 0, 0, 0, &copy, &align)) continue;
			f.offset = (uint32_t)il2cpp_field_get_offset(fields[i]) - header; f.name = il2cpp_field_get_name(fields[i]);
			draft_push(&d, f, copy, false);
		}
	}
	else
	{
		const MubSchemas* all = muse_schemas();
		const uint32_t end = node + mub_node(all, first + node).subtree;
		uint32_t child = 0;
		for (uint32_t j = node + 1; j < end; child++)
		{
			const MubNode n = mub_node(all, first + j);
			MusePlanField f;
			memset(&f, 0, sizeof(f));
			uint8_t copy = COPY_RAW;
			bool align = false, found = false;
			for (uint32_t i = 0; i < fields.count && !found; i++)
			{
				if (fields[i] == NULL || strcmp(il2cpp_field_get_name(fields[i]), n.name) != 0) continue;
				Shape s;
				if (!shape_of(il2cpp_field_get_type(fields[i]), false, &s) || !field_build(&f, s, schema, first, j, &copy, &align)) break;
				f.offset = (uint32_t)il2cpp_field_get_offset(fields[i]) - header;
				fields[i] = NULL; found = true;
			}
			if (!found)
			{
				memset(&f, 0, sizeof(f));
				f.kind = MUSE_FIELD_SKIP; f.op = n.op; f.node = (uint16_t)j;
				if (node != 0 || child >= 4) unmatched_add(k, n.name);
			}
			f.name = n.name;
			draft_push(&d, f, copy, align);
			j += n.subtree;
		}
	}
	chain.clear(); fields.clear();
	draft_close(&d, p);
	return p;
}
}

uint32_t plan_unmatched() { return unmatched; }
Il2CppClass* plan_object_class() { prepare(); return object_base; }

Il2CppClass* engine_class(const char* name)
{
	size_t n = 0;
	const Il2CppAssembly** all = il2cpp_domain_get_assemblies(il2cpp_domain_get(), &n);
	for (size_t i = 0; i < n; i++)
	{
		const Il2CppImage* image = il2cpp_assembly_get_image(all[i]);
		if (strncmp(il2cpp_image_get_name(image), "UnityEngine", 11) != 0) continue;
		if (Il2CppClass* k = il2cpp_class_from_name(image, "UnityEngine", name)) return k;
	}
	return NULL;
}

bool plan_is(Il2CppClass* k, const char* name)
{
	for (; k != NULL; k = il2cpp_class_get_parent(k)) if (is_named(k, "UnityEngine", name)) return true;
	return false;
}

const MusePlan* muse_plan_of_class(Il2CppClass* k)
{
	if (k == NULL) return NULL;
	prepare();
	DatosLock lock(&plans_lock);
	return plan_build(k, 0, 0, 0);
}

const MusePlan* muse_plan_of_data(Il2CppClass* k, uint64_t schema)
{
	uint32_t first, count;
	if (k == NULL || schema == 0 || muse_schemas() == NULL || mub_schema(muse_schemas(), schema, &first, &count) < 0) return NULL;
	prepare();
	DatosLock lock(&plans_lock);
	return plan_build(k, schema, first, 0);
}

const MusePlanField* muse_plan_find(const MusePlan* plan, const char* path, uint32_t* offset)
{
	uint32_t at = 0;
	while (plan != NULL)
	{
		const char* dot = strchr(path, '.');
		const uint32_t n = dot ? (uint32_t)(dot - path) : (uint32_t)strlen(path);
		const MusePlanField* f = NULL;
		for (uint32_t i = 0; i < plan->count && f == NULL; i++)
			if (plan->fields[i].kind != MUSE_FIELD_SKIP && strncmp(plan->fields[i].name, path, n) == 0 && plan->fields[i].name[n] == 0) f = &plan->fields[i];
		if (f == NULL) return NULL;
		at += f->offset;
		if (dot == NULL) { *offset = at; return f; }
		// Solo se baja por estructuras: lo que cuelga de otra clase está en otro objeto.
		if (f->kind != MUSE_FIELD_BITS && f->kind != MUSE_FIELD_STRUCT) return NULL;
		plan = f->inner; path = dot + 1;
	}
	return NULL;
}

// ---- Llenar
void plan_received(const MusePlan* plan, Il2CppObject* o)
{
	if (((const PlanEntry*)plan)->receives) muse_guard("OnAfterDeserialize", [&] { muse_call_ISerializationCallbackReceiver_OnAfterDeserialize(o); });
}
namespace
{
enum { SENT_SCOPES = 4, SENT_ROOTS = 8 };
struct SentScope { MuseId roots[SENT_ROOTS]; uint32_t count; };
SentScope sent_scopes[SENT_SCOPES];
int sent_open;
}
int muse_sent_begin()
{
	if (sent_open == SENT_SCOPES || !muse_is_main_thread()) return 0;
	sent_scopes[sent_open].count = 0;
	return ++sent_open;
}
void muse_sent_end(int scope) { if (scope > 0 && scope <= sent_open) sent_open = scope - 1; }
bool muse_sent(MuseId root)
{
	if (sent_open == 0 || !muse_is_main_thread()) return false;
	const SentScope& s = sent_scopes[sent_open - 1];
	for (uint32_t i = 0; i < s.count; i++) if (s.roots[i] == root) return true;
	return false;
}
void muse_sent_add(MuseId root)
{
	if (sent_open == 0 || !muse_is_main_thread() || muse_sent(root)) return;
	SentScope& s = sent_scopes[sent_open - 1];
	if (s.count < SENT_ROOTS) s.roots[s.count++] = root;
}

void plan_sending(const MusePlan* plan, Il2CppObject* o)
{
	if (((const PlanEntry*)plan)->receives) muse_guard("OnBeforeSerialize", [&] { muse_call_ISerializationCallbackReceiver_OnBeforeSerialize(o); });
}
// Unity corta en el séptimo nivel las clases que se contienen a sí mismas.
bool plan_too_deep(const MusePlanField* f, int depth)
{
	const MusePlanField* leaf = f->kind == MUSE_FIELD_ARRAY || f->kind == MUSE_FIELD_LIST ? &f->inner->fields[0] : f;
	return depth >= MAX_DEPTH && (leaf->kind == MUSE_FIELD_CLASS || (leaf->inner != NULL && engine_struct(leaf->klass) == NULL));
}

Il2CppObject* plan_new_object(Il2CppClass* k)
{
	Il2CppObject* o = il2cpp_object_new(k);
	if (il2cpp_class_is_valuetype(k)) return o;
	muse_guard("constructor de tipo", [&] { il2cpp_runtime_class_init(k); });
	const MethodInfo* m = il2cpp_class_get_method_from_name(k, ".ctor", 0);
	if (m != NULL && m->methodPointer != NULL) muse_guard("constructor", [&] { ((void (*)(Il2CppObject*, const MethodInfo*))m->methodPointer)(o, m); });
	return o;
}

namespace
{

Il2CppObject* checked(Il2CppObject* o, Il2CppClass* k) { return o != NULL && (o->klass == k || il2cpp_class_is_assignable_from(k, o->klass)) ? o : NULL; }


}

// Como plan_new_object, con el constructor ya buscado: se llama una vez por elemento de cada lista.
Il2CppObject* plan_new_element(const MusePlan* plan)
{
	PlanEntry* p = (PlanEntry*)plan;
	if (!p->constructed)
	{
		muse_guard("constructor de tipo", [&] { il2cpp_runtime_class_init(p->klass); });
		const MethodInfo* m = il2cpp_class_get_method_from_name(p->klass, ".ctor", 0);
		p->constructor = m != NULL && m->methodPointer != NULL ? m : NULL;
		__sync_synchronize();
		p->constructed = true;
	}
	Il2CppObject* o = il2cpp_object_new(p->klass);
	if (p->constructor != NULL) muse_guard("constructor", [&] { ((void (*)(Il2CppObject*, const MethodInfo*))p->constructor->methodPointer)(o, p->constructor); });
	return o;
}

// La clase de la matriz de cada tipo de elemento, que il2cpp busca con un cerrojo cada vez.
static Il2CppClass* array_class(Il2CppClass* element)
{
	static Il2CppClass* known[256];
	Il2CppClass** slot = &known[((uintptr_t)element >> 4) % 256];
	Il2CppClass* k = __atomic_load_n(slot, __ATOMIC_ACQUIRE);
	if (k == NULL || il2cpp_class_get_element_class(k) != element) { k = il2cpp_array_class_get(element, 1); __atomic_store_n(slot, k, __ATOMIC_RELEASE); }
	return k;
}

// Matriz nueva de n elementos para el campo; una lista que ya exista se aprovecha.
Il2CppArray* plan_container(char* base, const MusePlanField* f, uint32_t n)
{
	Il2CppObject* list = f->kind == MUSE_FIELD_ARRAY ? NULL : object_at(base, f->offset);
	if (f->kind != MUSE_FIELD_ARRAY && list == NULL)
	{
		list = plan_new_element(f->inner);
		set_reference(base + f->offset, list);
		// Recién hecha ya trae su matriz vacía.
		Il2CppArray* own = muse_ref<muse_fields::List_1__items>(list);
		if (n == 0 && own != NULL && il2cpp_array_length(own) == 0) return own;
	}
	else if (list != NULL && n == 0)
	{
		// El constructor ya le puso su matriz vacía: pedir otra igual al recolector era casi todo el coste de copiar un guion.
		Il2CppArray* own = muse_ref<muse_fields::List_1__items>(list);
		if (own != NULL && il2cpp_array_length(own) == 0) { muse_set<muse_fields::List_1__size>(list, 0); muse_ref<muse_fields::List_1__version>(list)++; return own; }
	}
	Il2CppArray* a = il2cpp_array_new_specific(array_class(f->klass), n);
	if (f->kind == MUSE_FIELD_ARRAY) { set_reference(base + f->offset, a); return a; }
	muse_set_ref<muse_fields::List_1__items>(list, a);
	muse_set<muse_fields::List_1__size>(list, (int32_t)n);
	muse_ref<muse_fields::List_1__version>(list)++;
	return a;
}

// Paso entre elementos de una matriz de C#.
uint32_t plan_stride(const MusePlanField* element) { return element->kind == MUSE_FIELD_BITS || element->kind == MUSE_FIELD_STRUCT ? element->size : (uint32_t)sizeof(void*); }

namespace
{
inline void node_align(MuseReader* r, bool align) { if (align) muse_read_align(r); }

void node_skip(MuseReader* r, uint32_t node)
{
	const uint32_t to = r->failed ? 0xFFFFFFFFu : mub_skip(muse_schemas(), node, r->data, r->at, r->size);
	if (to == 0xFFFFFFFFu) r->failed = true; else r->at = to;
}

void fill(char* base, const MusePlan* plan, MuseReader* r)
{
	const PlanFull* full = plan_full(plan);
	for (uint32_t i = 0; i < plan->count && !r->failed; i++)
	{
		const MusePlanField* f = &plan->fields[i];
		const PlanExtra x = full->extra[i];
		char* at = base + f->offset;
		switch (f->kind)
		{
		case MUSE_FIELD_SKIP: node_skip(r, full->first + f->node); continue; // ya alinea
		case MUSE_FIELD_BITS:
		{
			// Una estructura plana solo cae en su sitio si empieza alineada.
			if (f->inner != NULL && (r->at & 3) != 0) { fill(at, f->inner, r); break; }
			const uint8_t* p = muse_read_bytes(r, f->size);
			if (r->failed) return;
			if (x.copy == COPY_REVERSED) for (uint32_t k = 0; k < 4; k++) at[k] = (char)p[3 - k];
			else memcpy(at, p, f->size);
			break;
		}
		case MUSE_FIELD_STRING:
		{
			const uint32_t n = muse_read_count(r, 1);
			const uint8_t* p = muse_read_bytes(r, n);
			if (r->failed) return;
			set_reference(at, il2cpp_string_new_len((const char*)p, n));
			break;
		}
		case MUSE_FIELD_REFERENCE:
		{
			const MuseId id = muse_read_reference(r);
			set_reference(at, id ? checked(muse_managed_id(id), f->klass) : NULL);
			break;
		}
		case MUSE_FIELD_STRUCT: fill(at, f->inner, r); break;
		case MUSE_FIELD_CLASS:
		{
			Il2CppObject* o = object_at(base, f->offset);
			if (o == NULL || o->klass != f->klass) { o = plan_new_element(f->inner); set_reference(at, o); }
			fill((char*)o, f->inner, r);
			plan_received(f->inner, o);
			break;
		}
		case MUSE_FIELD_VALUE:
		{
			// El lector de estos valores es de otro módulo: se comprueba que no se salga de su nodo.
			MuseReader part = *r;
			node_skip(r, full->first + f->node);
			if (r->failed) return;
			part.size = r->at;
			Il2CppObject* o = muse_value_read(f->klass, &part);
			if (part.failed || part.at != part.size) muse_warn_once("valor mal leido", il2cpp_class_get_name(f->klass));
			set_reference(at, o);
			continue;
		}
		case MUSE_FIELD_ARRAY: case MUSE_FIELD_LIST:
		{
			const MusePlanField* e = &f->inner->fields[0];
			const PlanExtra ex = plan_full(f->inner)->extra[0];
			const uint32_t n = muse_read_count(r, 1), stride = plan_stride(e);
			if (r->failed) return;
			Il2CppArray* a = plan_container(base, f, n);
			char* items = muse_items<char>(a);
			if (e->kind == MUSE_FIELD_BITS && ex.copy == COPY_RAW && !ex.align && (e->inner == NULL || (r->at & 3) == 0))
			{
				if (n > (r->size - r->at) / stride) { r->failed = true; return; }
				const uint8_t* p = muse_read_bytes(r, n * stride);
				memcpy(items, p, n * stride);
			}
			else for (uint32_t k = 0; k < n && !r->failed; k++) fill(items + k * stride, f->inner, r);
			break;
		}
		}
		node_align(r, x.align);
	}
}

// engine_struct compara nombres; al copiar se pregunta por cada campo, así que se recuerda la respuesta en el bit bajo.
inline bool known_engine_struct(Il2CppClass* k)
{
	static uintptr_t known[256];
	uintptr_t* slot = &known[((uintptr_t)k >> 4) % 256];
	const uintptr_t v = __atomic_load_n(slot, __ATOMIC_RELAXED);
	if ((v & ~(uintptr_t)1) == (uintptr_t)k) return v & 1;
	const bool yes = engine_struct(k) != NULL;
	__atomic_store_n(slot, (uintptr_t)k | (yes ? 1 : 0), __ATOMIC_RELAXED);
	return yes;
}

void clone(char* to, char* from, const MusePlan* plan, const MuseRemap* remap, int depth, bool sent)
{
	for (uint32_t i = 0; i < plan->count; i++)
	{
		const MusePlanField* f = &plan->fields[i];
		char *out = to + f->offset, *in = from + f->offset;
		if (plan_too_deep(f, depth)) continue;
		switch (f->kind)
		{
		case MUSE_FIELD_BITS: memcpy(out, in, f->size); break;
		case MUSE_FIELD_STRING: { Il2CppObject* s = object_at(from, f->offset); set_reference(out, s ? s : (Il2CppObject*)il2cpp_string_new("")); break; }
		case MUSE_FIELD_REFERENCE:
		{
			Il2CppObject* o = object_at(from, f->offset);
			const MuseObject* native = muse_native(o);
			if (native == NULL) o = NULL;
			else { const MuseId id = muse_remap(remap, native->id); if (id != native->id) o = checked(muse_managed_id(id), f->klass); }
			set_reference(out, o);
			break;
		}
		case MUSE_FIELD_STRUCT: clone(out, in, f->inner, remap, depth + !known_engine_struct(f->klass), sent); break;
		case MUSE_FIELD_CLASS:
		{
			Il2CppObject *o = object_at(to, f->offset), *source = object_at(from, f->offset);
			if (o == NULL || o == source || o->klass != f->klass) { o = plan_new_element(f->inner); set_reference(out, o); }
			if (source != NULL)
			{
				if (!sent) plan_sending(f->inner, source);
				clone((char*)o, (char*)source, f->inner, remap, depth + 1, sent);
			}
			plan_received(f->inner, o);
			break;
		}
		case MUSE_FIELD_VALUE: { Il2CppObject* v = object_at(from, f->offset); set_reference(out, v ? muse_value_clone(v) : muse_value_read(f->klass, NULL)); break; }
		case MUSE_FIELD_ARRAY: case MUSE_FIELD_LIST:
		{
			Il2CppObject* source = object_at(from, f->offset);
			Il2CppArray* a = NULL;
			uint32_t n = 0;
			if (source != NULL && f->kind == MUSE_FIELD_ARRAY) { a = (Il2CppArray*)source; n = il2cpp_array_length(a); }
			else if (source != NULL) { a = muse_get<muse_fields::List_1__items>(source); n = (uint32_t)muse_get<muse_fields::List_1__size>(source); }
			// La lista del destino no puede ser la del origen.
			if (f->kind == MUSE_FIELD_LIST && object_at(to, f->offset) == source) set_reference(out, NULL);
			char* items = muse_items<char>(plan_container(to, f, n));
			const MusePlanField* leaf = &f->inner->fields[0];
			const uint32_t stride = plan_stride(leaf);
			if (leaf->kind == MUSE_FIELD_BITS) { if (n) memcpy(items, muse_items<char>(a), n * stride); }
			else for (uint32_t k = 0; k < n; k++) clone(items + k * stride, muse_items<char>(a) + k * stride, f->inner, remap, depth, sent);
			break;
		}
		}
	}
}
}

bool muse_fill_managed(Il2CppObject* object, const MusePlan* plan, MuseReader* reader)
{
	if (object == NULL || plan == NULL || plan->schema == 0) return false;
	fill((char*)object, plan, reader);
	const bool ok = muse_read_done(reader);
	plan_received(plan, object);
	return ok;
}

MuseId muse_remap(const MuseRemap* remap, MuseId id)
{
	if (remap == NULL) return id;
	uint32_t a = 0, b = remap->count;
	while (a < b)
	{
		const uint32_t m = (a + b) / 2;
		if (remap->from[m] == id) return remap->to[m];
		if (remap->from[m] < id) a = m + 1; else b = m;
	}
	return id;
}

void muse_clone_managed(Il2CppObject* to, Il2CppObject* from, const MusePlan* plan, const MuseRemap* remap, bool sent)
{
	if (plan == NULL || to == NULL || from == NULL) return;
	if (!sent) plan_sending(plan, from);
	clone((char*)to, (char*)from, plan, remap, 0, sent);
	plan_received(plan, to);
}

// JsonUtility vale en cualquier hilo: las clases del motor que miran los planes se buscan aquí, antes de que haya otros.
static bool serial_init() { datos_init(); plan_object_class(); return true; }
const MuseModule muse_module_serial = { "serial", serial_init, NULL, NULL, NULL, NULL };
