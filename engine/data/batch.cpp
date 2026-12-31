// Lote de carga. La lectura cierra por referencias, así que la tabla de precarga del bundle sobra: es un superconjunto de eso.
// Los lotes se leen de uno en uno: cuando uno encuentra un objeto marcado por otro, el otro ya está leído y basta publicarlo antes.
#include "data.h"
#include "muse_scene.h"
#include <algorithm>

enum BatchStep { STEP_VERIFY, STEP_PUBLISH, STEP_FILL, STEP_AWAKE, STEP_DONE };
struct BatchItem { MuseSeries* series; uint32_t object; MuseObject* native; ObjectBytes bytes; bool script; };
struct BatchClaim { MuseSeries* series; uint32_t object, at; };
struct MuseBatch
{
	MuseBatch *next;
	uint16_t tag;
	bool read, ok, published, verifying;
	MuseArray<MuseId> wanted, objects;
	MuseArray<MuseId> assumed;                           // los da por cargados otro: se comprueban antes de publicar
	MuseArray<BatchItem> items;
	MuseArray<BatchClaim> wave, skipped;
	MuseArray<MusePack*> packs;
	struct Other { MuseBatch* batch; uint16_t tag; };
	MuseArray<Other> others;                             // los que cargan algo de lo que este necesita
	int step;
	uint32_t cursor;
	volatile uint32_t done, total;
};

namespace
{
MuseBatch* active;                                       // con datos_tables
uint16_t last_tag;
pthread_mutex_t turn = PTHREAD_MUTEX_INITIALIZER;

// ---- Referencias de un guion, sin su clase: solo con el esquema
struct Scan { uint64_t key; uint32_t first; uint8_t* holds; };
MuseArray<Scan> scans;                                   // con turn

const Scan* scan_of(uint64_t key)
{
	for (uint32_t i = 0; i < scans.count; i++) if (scans[i].key == key) return &scans[i];
	const MubSchemas* all = muse_schemas();
	Scan s;
	uint32_t count;
	if (all == NULL || mub_schema(all, key, &s.first, &count) < 0) return NULL;
	s.key = key;
	s.holds = (uint8_t*)muse_alloc(count, MUSE_MEM_SERIAL);
	for (uint32_t i = count; i-- > 0;)
	{
		const MubNode n = mub_node(all, s.first + i);
		s.holds[i] = n.op == MUB_PPTR;
		if (n.op == MUB_ARRAY) s.holds[i] = s.holds[i + 1];
		else if (n.op == MUB_STRUCT) for (uint32_t j = i + 1; j < i + n.subtree; j += mub_node(all, s.first + j).subtree) s.holds[i] |= s.holds[j];
	}
	return scans.push(s, MUSE_MEM_SERIAL);
}

void scan(const Scan* s, uint32_t i, MuseReader* r)
{
	const MubSchemas* all = muse_schemas();
	const MubNode n = mub_node(all, s->first + i);
	if (!s->holds[i])
	{
		const uint32_t to = mub_skip(all, s->first + i, r->data, r->at, r->size);
		if (to == 0xFFFFFFFFu) r->failed = true; else r->at = to;
		return;
	}
	if (n.op == MUB_PPTR) muse_read_reference(r);
	else if (n.op == MUB_ARRAY) { for (uint32_t c = muse_read_count(r, 1); c != 0 && !r->failed; c--) scan(s, i + 1, r); }
	else for (uint32_t j = i + 1; j < i + n.subtree && !r->failed; j += mub_node(all, s->first + j).subtree)
	{
		// El tercer hijo de la raíz es m_Script: ya lo dice el tipo.
		if (i == 0 && r->at >= 12 && strcmp(mub_node(all, s->first + j).name, "m_Script") == 0) muse_read_bytes(r, 12);
		else scan(s, j, r);
	}
	if (n.flags & MUB_NODE_ALIGN) muse_read_align(r);
}

void pin(MuseBatch* b, MusePack* p)
{
	for (uint32_t i = b->packs.count; i-- > 0;) if (b->packs[i] == p) return;
	p->users++;
	b->packs.push(p, MUSE_MEM_SERIAL);
}

void claim(MuseBatch* b, MuseId id)
{
	DatosLock lock(&datos_tables);
	BatchClaim c;
	if (!muse_series_locate(id, &c.series, &c.object)) return;
	uint16_t& state = series_extra(c.series)->state[c.object];
	if (state == b->tag) return;
	if (state != STATE_NONE) { b->assumed.push(id, MUSE_MEM_SERIAL); return; }
	state = b->tag;
	pin(b, c.series->pack);
	c.at = mub_object(&c.series->pack->mub, c.series->record, c.object).offset;
	b->wave.push(c, MUSE_MEM_SERIAL);
	b->total++;
}

const MuseTypeInfo* with_read(const MuseTypeInfo* t) { while (t != NULL && t->read == NULL) t = t->base; return t; }
const MuseTypeInfo* with_awake(const MuseTypeInfo* t) { while (t != NULL && t->awake == NULL) t = t->base; return t; }

// Índices del archivo, no objetos: AssetBundle, ResourceManager y PreloadData los usa la carga y nadie los instancia.
bool quiet(int32_t class_id) { return class_id == 142 || class_id == 147 || class_id == 150; }

void read_one(MuseBatch* b, const BatchClaim& c, MuseArray<MuseId>* references)
{
	const ObjectRow row = object_row(c.series, c.object);
	BatchItem item;
	memset((void*)&item, 0, sizeof(item));
	item.series = c.series; item.object = c.object; item.script = row.class_id == MUSE_CLASS_MonoBehaviour;
	const MuseTypeInfo *type = muse_type_by_id(row.class_id), *reader_type = with_read(type);
	const Scan* s = NULL;
	bool good = !quiet(row.class_id) && !row.missing_script;
	if (good && item.script) { s = scan_of(row.schema); good = s != NULL; }
	else if (good && (type == NULL || reader_type == NULL)) { warn_class("clase nativa sin registrar", row.class_id); good = false; }
	else if (good && type->schema != 0 && type->schema != row.schema) { warn_class("esquema distinto del esperado, clase", row.class_id); good = false; }
	if (!good) { b->skipped.push(c, MUSE_MEM_SERIAL); return; }
	const uint32_t before = references->count;
	good = object_bytes_open(c.series, c.object, &item.bytes);
	if (good)
	{
		MuseReader r;
		memset((void*)&r, 0, sizeof(r));
		r.data = item.bytes.data; r.size = item.bytes.size; r.series = c.series; r.references = references;
		r.object = series_id(c.series, c.object); r.resource = mub_object(&c.series->pack->mub, c.series->record, c.object).resource;
		if (item.script) { scan(s, 0, &r); good = muse_read_done(&r); }
		else
		{
			item.native = muse_object_new(type, r.object);
			good = item.native != NULL && reader_type->read(item.native, &r) && !r.failed && r.at == r.size;
			if (item.native != NULL)
			{
				item.native->series = c.series->index; item.native->path_id = mub_object(&c.series->pack->mub, c.series->record, c.object).path_id;
				if (!c.series->is_scene) item.native->flags |= MUSE_OBJECT_PERSISTENT;
			}
			object_bytes_close(&item.bytes);
		}
	}
	if (!good)
	{
		// Roto: se queda fuera, con sus referencias. Quien apunte a él verá nulo.
		b->ok = false;
		references->count = before;
		if (item.native != NULL) muse_object_destroy_now(item.native, true);
		if (item.script) object_bytes_close(&item.bytes);
		b->skipped.push(c, MUSE_MEM_SERIAL);
		return;
	}
	b->items.push(item, MUSE_MEM_SERIAL);
}

void state_set(MuseSeries* s, uint32_t object, uint16_t state) { DatosLock lock(&datos_tables); series_extra(s)->state[object] = state; }

void unskip(MuseBatch* b)
{
	for (uint32_t i = 0; i < b->skipped.count; i++) state_set(b->skipped[i].series, b->skipped[i].object, STATE_NONE);
	b->skipped.clear();
}

// Nativo de un guion: su clase solo se puede buscar en el hilo principal. Devuelve NULL si falta.
MuseObject* script_new(const BatchItem& item)
{
	const ObjectRow row = object_row(item.series, item.object);
	SeriesType* t = series_type(item.series, row.type);
	MuseScript* script = t->klass != NULL ? muse_script_of(t->klass) : NULL;
	if (script == NULL)
	{
		// Los que ya faltaban al hornear no llegan aquí (read_one los aparta): el nombre señala una clase que se esperaba.
		const char* names[3];
		script_names(item.series, row.type, names);
		muse_warn_once("guion sin clase", names[2]);
		return NULL;
	}
	MuseMonoBehaviour* o = muse_behaviour_new(script, series_id(item.series, item.object));
	if (o == NULL) return NULL;
	MuseReader r;
	memset((void*)&r, 0, sizeof(r));
	r.data = item.bytes.data; r.size = item.bytes.size;
	muse_read_i32(&r);
	const bool component = muse_read_i64(&r) != 0;
	o->enabled = muse_read_bool(&r);
	muse_read_align(&r);
	muse_read_bytes(&r, 12);
	char* name = muse_read_string(&r, MUSE_MEM_OBJECT);
	if (component) muse_free(name); else { muse_free(o->name); o->name = name; }
	o->series = item.series->index;
	o->path_id = mub_object(&item.series->pack->mub, item.series->record, item.object).path_id;
	if (!item.series->is_scene) o->flags |= MUSE_OBJECT_PERSISTENT;
	return o;
}

void publish(MuseBatch* b)
{
	if (b->published) return;
	b->published = true;
	uint32_t n = 0;
	for (uint32_t i = 0; i < b->items.count; i++)
	{
		BatchItem item = b->items[i];
		if (item.script) item.native = script_new(item);
		if (item.native == NULL) { state_set(item.series, item.object, STATE_NONE); object_bytes_close(&item.bytes); continue; }
		b->items[n++] = item;
		b->objects.push(item.native->id, MUSE_MEM_SERIAL);
	}
	b->items.count = n;
	for (uint32_t i = 0; i < n; i++)
	{
		muse_object_publish(b->items[i].native);
		state_set(b->items[i].series, b->items[i].object, STATE_LOADED);
	}
	unskip(b);
	muse_hierarchy_link(b->objects.data, b->objects.count);
}

void verify(MuseBatch* b)
{
	// Si dos lotes se esperan entre sí, el que ya estaba comprobando se publica: sus referencias se resuelven más tarde.
	if (b->published) return;
	if (b->verifying) { publish(b); return; }
	b->verifying = true;
	std::sort(b->assumed.data, b->assumed.data + b->assumed.count);
	MuseArray<MuseId> lost;
	memset((void*)&lost, 0, sizeof(lost));
	for (uint32_t i = 0; i < b->assumed.count; i++)
	{
		const MuseId id = b->assumed[i];
		if ((i != 0 && id == b->assumed[i - 1]) || muse_object_find(id) != NULL) continue;
		MuseBatch* other = NULL;
		{
			DatosLock lock(&datos_tables);
			MuseSeries* s; uint32_t object;
			if (!muse_series_locate(id, &s, &object)) continue;
			uint16_t& state = series_extra(s)->state[object];
			if (state == STATE_LOADED) state = STATE_NONE;
			for (other = active; other != NULL && other->tag != state;) other = other->next;
			if (state == b->tag) other = NULL;
		}
		if (other != NULL && other->read)
		{
			verify(other); publish(other);
			const MuseBatch::Other o = { other, other->tag };
			b->others.push(o, MUSE_MEM_SERIAL);
		}
		if (muse_object_find(id) == NULL) lost.push(id, MUSE_MEM_SERIAL);
	}
	// Lo que se destruyó desde que se leyó el lote, o se lo llevó otro que se abandonó.
	if (lost.count != 0) muse_load_now(lost.data, lost.count);
	lost.clear();
}
}

MuseBatch* muse_batch_new(const MuseId* wanted, uint32_t count)
{
	MuseBatch* b = (MuseBatch*)muse_alloc(sizeof(MuseBatch), MUSE_MEM_SERIAL);
	b->ok = true;
	b->wanted.reserve(count, MUSE_MEM_SERIAL);
	DatosLock lock(&datos_tables);
	for (uint32_t i = 0; i < count; i++)
	{
		MuseSeries* s; uint32_t object;
		if (wanted[i] == 0 || muse_object_find(wanted[i]) != NULL || !muse_series_locate(wanted[i], &s, &object)) continue;
		if (series_extra(s)->state[object] == STATE_LOADED) series_extra(s)->state[object] = STATE_NONE;
		b->wanted.push(wanted[i], MUSE_MEM_SERIAL);
		pin(b, s->pack);                                 // aunque lo descarguen antes de que le toque leer
	}
	for (bool used = true; used;)
	{
		if (++last_tag == STATE_LOADED) last_tag = 1;
		used = false;
		for (MuseBatch* o = active; o != NULL; o = o->next) used |= o->tag == last_tag;
	}
	b->tag = last_tag;
	b->next = active; active = b;
	return b;
}

bool muse_batch_read(MuseBatch* b)
{
	if (b->read) return b->ok;
	DatosLock lock(&turn);
	MuseArray<MuseId> references;
	MuseArray<BatchClaim> wave;
	memset((void*)&references, 0, sizeof(references));
	for (uint32_t i = 0; i < b->wanted.count; i++) claim(b, b->wanted[i]);
	while (b->wave.count != 0)
	{
		wave = b->wave;
		memset((void*)&b->wave, 0, sizeof(b->wave));
		// En el orden del archivo: cada bloque se suelta una vez y el disco no vuelve atrás.
		std::sort(wave.data, wave.data + wave.count, [](const BatchClaim& x, const BatchClaim& y) { return x.series->index != y.series->index ? x.series->index < y.series->index : x.at < y.at; });
		uint32_t fetched = 0;
		for (uint32_t i = 0; i < wave.count; i++)
		{
			if (i == fetched)
			{
				// Adelanta de una vez los bloques seguidos que pide la tanda, hasta 512 KiB sueltos.
				const uint32_t first = wave[i].at >> 16;
				uint32_t last = first;
				for (; fetched < wave.count && wave[fetched].series == wave[i].series && (wave[fetched].at >> 16) <= last + 1 && (wave[fetched].at >> 16) < first + 8; fetched++) last = wave[fetched].at >> 16;
				if (last != first) series_fetch(wave[i].series, first, last - first + 1);
			}
			read_one(b, wave[i], &references);
			b->done++;
		}
		wave.clear();
		for (uint32_t i = 0; i < references.count; i++) claim(b, references[i]);
		references.count = 0;
	}
	references.clear();
	__sync_synchronize();
	b->read = true;
	return b->ok;
}

bool muse_batch_integrate(MuseBatch* b, int64_t until)
{
	if (!b->read) muse_batch_read(b);
	if (b->step == STEP_VERIFY) { b->step = STEP_PUBLISH; verify(b); }
	if (b->step == STEP_PUBLISH) { b->step = STEP_FILL; publish(b); }
	// El cursor avanza antes de llamar a C#: si desde ahí se vuelve a entrar, no se repite ninguno.
	while (b->step == STEP_FILL)
	{
		if (b->cursor == b->items.count) { b->step = STEP_AWAKE; b->cursor = 0; break; }
		BatchItem* item = &b->items[b->cursor++];
		if (!item->script) continue;
		ObjectBytes bytes = item->bytes;
		memset((void*)&item->bytes, 0, sizeof(bytes));
		MuseSeries* series = item->series;
		const MubObject row = mub_object(&series->pack->mub, series->record, item->object);
		MuseObject* o = muse_object_find(series_id(series, item->object));
		const SeriesType* t = series_type(series, row.type);
		if (o != NULL && t->plan != NULL)
			if (Il2CppObject* managed = muse_managed(o))
			{
				MuseReader r;
				memset((void*)&r, 0, sizeof(r));
				r.data = bytes.data; r.size = bytes.size; r.series = series; r.object = o->id; r.resource = row.resource;
				((MuseMonoBehaviour*)o)->state |= MUSE_BEHAVIOUR_FILLED;
				if (!muse_fill_managed(managed, t->plan, &r)) b->ok = false;
			}
		object_bytes_close(&bytes);
		if (muse_time_us() >= until) return false;
	}
	while (b->step == STEP_AWAKE)
	{
		if (b->cursor == b->objects.count) { b->step = STEP_DONE; break; }
		MuseObject* o = muse_object_find(b->objects[b->cursor++]);
		if (o == NULL || o->type->class_id == MUSE_CLASS_GameObject) continue;
		// Un componente despierta con su GameObject; un ScriptableObject no tiene ninguno.
		if (o->type->class_id == MUSE_CLASS_MonoBehaviour ? ((MuseComponent*)o)->game_object != NULL : muse_type_is(o->type, MUSE_CLASS_Component)) continue;
		const MuseTypeInfo* t = with_awake(o->type);
		if (t != NULL) t->awake(o, MUSE_AWAKE_LOAD);
		if (muse_time_us() >= until) return false;
	}
	// Lo que trae otro lote ya estaba publicado, pero quien pidió este lo espera además lleno.
	while (b->others.count != 0)
	{
		const MuseBatch::Other o = b->others[--b->others.count];
		MuseBatch* p;
		{ DatosLock lock(&datos_tables); for (p = active; p != NULL && (p != o.batch || p->tag != o.tag);) p = p->next; }
		if (p != NULL && !muse_batch_integrate(p, until)) { b->others.push(o, MUSE_MEM_SERIAL); return false; }
	}
	return true;
}

const MuseId* muse_batch_objects(const MuseBatch* b, uint32_t* count) { *count = b->objects.count; return b->objects.data; }

float muse_batch_progress(const MuseBatch* b)
{
	if (b->step == STEP_DONE) return 1;
	const float read = b->total ? (float)b->done / (float)b->total : 0;
	if (!b->read) return read * 0.8f;
	return b->step == STEP_FILL && b->items.count != 0 ? 0.8f + 0.2f * (float)b->cursor / (float)b->items.count : 0.8f;
}

void muse_batch_free(MuseBatch* b)
{
	if (b == NULL) return;
	unskip(b);
	for (uint32_t i = 0; i < b->items.count; i++)
	{
		BatchItem& item = b->items[i];
		object_bytes_close(&item.bytes);
		if (b->published) continue;
		state_set(item.series, item.object, STATE_NONE);
		if (item.native != NULL) muse_object_destroy_now(item.native, true);
	}
	{
		DatosLock lock(&datos_tables);
		for (MuseBatch** p = &active; *p != NULL; p = &(*p)->next) if (*p == b) { *p = b->next; break; }
	}
	for (uint32_t i = 0; i < b->packs.count; i++) muse_pack_close(b->packs[i]);
	b->wanted.clear(); b->objects.clear(); b->assumed.clear(); b->items.clear(); b->wave.clear(); b->skipped.clear(); b->packs.clear(); b->others.clear();
	muse_free(b);
}

bool muse_load_now(const MuseId* wanted, uint32_t count)
{
	bool missing = false;
	for (uint32_t i = 0; i < count && !missing; i++) missing = wanted[i] != 0 && muse_object_find(wanted[i]) == NULL;
	if (!missing) return true;
	MuseBatch* b = muse_batch_new(wanted, count);
	muse_batch_read(b);
	while (!muse_batch_integrate(b, INT64_MAX)) { }
	const bool ok = b->ok;
	muse_batch_free(b);
	return ok;
}

void batch_destroy(MuseArray<MuseId>* ids)
{
	muse_object_destroy_set(ids->data, ids->count);
	for (uint32_t i = 0; i < ids->count; i++) object_forget((*ids)[i]);
}

bool batch_idle() { DatosLock lock(&datos_tables); return active == NULL; }

void batch_visit(MuseVisitor* v)
{
	// El recolector no para los hilos de carga: un lote a medio leer no se toca. Lo que diera por cargado se comprueba al publicar.
	for (MuseBatch* b = active; b != NULL; b = b->next)
	{
		if (!b->read) continue;
		for (uint32_t i = 0; i < b->assumed.count; i++) muse_visit(v, b->assumed[i]);
		for (uint32_t i = 0; i < b->objects.count; i++) muse_visit(v, b->objects[i]);
	}
}

// ---- Tipos de una serie. Solo hilo principal.
const char* const* script_names(const MuseSeries* s, uint32_t type, const char* names[3])
{
	const uint8_t* t = mub_type(&s->pack->mub, s->record, type);
	for (int i = 0; i < 3; i++) names[i] = mub_string(&s->pack->mub, mub_u32(t + 44 + 4 * i));
	return names;
}

SeriesType* series_type(MuseSeries* s, uint32_t type)
{
	SeriesType* t = &series_extra(s)->types[type];
	if (t->resolved) return t;
	const uint8_t* record = mub_type(&s->pack->mub, s->record, type);
	const int32_t class_id = (int32_t)mub_u32(record);
	if (class_id != MUSE_CLASS_MonoBehaviour) t->klass = native_class(class_id);
	else if (!(mub_u32(record + 4) & 1))
	{
		const char* n[3];
		script_names(s, type, n);
		t->klass = muse_script_find(n[0], n[1], n[2]);
		if (t->klass != NULL) t->plan = muse_plan_of_data(t->klass, mub_u64(record + 8));
	}
	t->resolved = true;
	return t;
}

Il2CppClass* native_class(int32_t class_id)
{
	for (const MuseTypeInfo* t = muse_type_by_id(class_id); t != NULL; t = t->base) if (Il2CppClass* k = muse_type_class(t)) return k;
	return NULL;
}

Il2CppClass* object_class(MuseSeries* s, uint32_t object) { return series_type(s, object_row(s, object).type)->klass; }
