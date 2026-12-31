// Archivos .mub abiertos: series, identificadores, bloques sueltos y recursos.
// Los identificadores de una serie son un tramo seguido y nunca se repiten: ir de identificador a objeto es una búsqueda en
// las series abiertas, sin tabla aparte. Las tablas las tocan el hilo principal y los de carga, siempre bajo datos_tables.
#include "data.h"

pthread_mutex_t datos_tables;

namespace
{
struct Block { Block *next, *previous; MuseSeries* series; uint32_t index, pins, size, pad[2]; };
static_assert(sizeof(Block) % 16 == 0, "los datos que siguen a la cabecera van alineados a 16");
enum { CACHE_BYTES = 4 << 20, FETCH_BYTES = 512 << 10 };
uint8_t* const LOADING = (uint8_t*)1;

MuseArray<MusePack*> packs;
MuseArray<MuseSeries*> series_open;                      // por índice, que crece igual que base
uint32_t next_index = 1, generation = 1;
MuseId next_id = 1;
Block idle;                                              // los que nadie retiene, del más antiguo al más reciente
uint32_t idle_bytes;
pthread_mutex_t block_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t block_ready = PTHREAD_COND_INITIALIZER;

inline Block* block_of(uint8_t* data) { return (Block*)data - 1; }
void idle_remove(Block* b) { b->next->previous = b->previous; b->previous->next = b->next; b->next = b->previous = NULL; idle_bytes -= b->size; }
void idle_push(Block* b) { b->previous = idle.previous; b->next = &idle; b->previous->next = b; idle.previous = b; idle_bytes += b->size; }
void trim(uint32_t keep)
{
	while (idle_bytes > keep) { Block* b = idle.next; idle_remove(b); b->series->blocks[b->index] = NULL; muse_free(b); }
}

// Con block_lock tomado y el bloque marcado LOADING. packed son sus bytes en el archivo, ya leídos.
void block_store(MuseSeries* s, uint32_t i, Block* b)
{
	pthread_mutex_lock(&block_lock);
	s->blocks[i] = b ? (uint8_t*)(b + 1) : NULL;
	if (b) idle_push(b);
	pthread_cond_broadcast(&block_ready);
	pthread_mutex_unlock(&block_lock);
}

Block* block_unpack(MuseSeries* s, uint32_t i, const uint8_t* packed)
{
	uint32_t at, size, loose; bool lz4;
	mub_block(&s->pack->mub, s->record, i, &at, &size, &lz4, &loose);
	// Unos bytes de más a cero: quien lee un campo de 64 en el borde no se sale del bloque.
	Block* b = (Block*)muse_alloc(sizeof(Block) + loose + 16, MUSE_MEM_SERIAL);
	b->series = s; b->index = i; b->size = loose;
	uint8_t* data = (uint8_t*)(b + 1);
	bool ok = true;
	if (lz4) ok = mub_lz4(packed, size, data, loose);
	else if (size == loose) memcpy(data, packed, loose);
	else ok = false;
	if (ok) return b;
	muse_warn_once("bloque de datos roto", NULL);
	muse_free(b);
	return NULL;
}
}

// Carga los que falten de [first, last). Los marca todos antes de leer, así otro hilo espera en vez de repetir la lectura.
// Devuelve false si alguno de los que cargó esta llamada no se pudo leer.
bool series_fetch(MuseSeries* s, uint32_t first, uint32_t count)
{
	bool good = true;
	const uint32_t total = series_extra(s)->block_count;
	uint32_t last = first + count < total ? first + count : total;
	while (first < last)
	{
		uint32_t at0 = 0, end = 0, n = 0;
		pthread_mutex_lock(&block_lock);
		while (first < last && s->blocks[first] != NULL) first++;
		for (uint32_t i = first; i < last && s->blocks[i] == NULL; i++)
		{
			uint32_t at, size, loose; bool lz4;
			mub_block(&s->pack->mub, s->record, i, &at, &size, &lz4, &loose);
			if (n == 0) at0 = at;
			else if (at < end || at - end > 4096 || at + size - at0 > FETCH_BYTES) break;
			end = at + size;
			s->blocks[i] = LOADING;
			n++;
		}
		pthread_mutex_unlock(&block_lock);
		if (n == 0) return good;
		uint8_t* packed = (uint8_t*)muse_alloc(end - at0, MUSE_MEM_FILE);
		const bool ok = muse_file_read(s->pack->file, at0, packed, end - at0);
		if (!ok) muse_warn_once("lectura de datos fallida", NULL);
		for (uint32_t i = first; i < first + n; i++)
		{
			uint32_t at, size, loose; bool lz4;
			mub_block(&s->pack->mub, s->record, i, &at, &size, &lz4, &loose);
			Block* b = ok ? block_unpack(s, i, packed + (at - at0)) : NULL;
			good = b != NULL && good;
			block_store(s, i, b);
		}
		muse_free(packed);
		first += n;
	}
	return good;
}

namespace
{
uint8_t* block_hold(MuseSeries* s, uint32_t i)
{
	// Recién cargado queda libre, y otro hilo puede vaciar la caché antes de que se tome: se repite mientras la lectura vaya bien.
	if (i >= series_extra(s)->block_count) return NULL;
	for (;;)
	{
		pthread_mutex_lock(&block_lock);
		while (s->blocks[i] == LOADING) pthread_cond_wait(&block_ready, &block_lock);
		uint8_t* data = s->blocks[i];
		if (data != NULL)
		{
			Block* b = block_of(data);
			if (b->pins++ == 0) idle_remove(b);
			pthread_mutex_unlock(&block_lock);
			return data;
		}
		pthread_mutex_unlock(&block_lock);
		if (!series_fetch(s, i, 1)) return NULL;
	}
}

void block_drop(uint8_t* data)
{
	pthread_mutex_lock(&block_lock);
	Block* b = block_of(data);
	if (--b->pins == 0) { idle_push(b); trim(CACHE_BYTES); }
	pthread_mutex_unlock(&block_lock);
}
}

void series_cache_trim(uint32_t keep) { DatosLock lock(&block_lock); trim(keep); }

bool object_bytes_open(MuseSeries* s, uint32_t object, ObjectBytes* out)
{
	memset(out, 0, sizeof(*out));
	const MubObject o = mub_object(&s->pack->mub, s->record, object);
	const uint32_t total = mub_u32(s->record + 44);
	if (o.offset > total || o.size > total - o.offset) return false;
	out->size = o.size;
	static const uint8_t none[16] = { 0 };
	if (o.size == 0) { out->data = none; return true; }
	const uint32_t a = o.offset >> 16, b = (o.offset + o.size - 1) >> 16;
	if (a == b)
	{
		out->block = block_hold(s, a);
		if (out->block == NULL) return false;
		out->data = out->block + (o.offset & 0xFFFF);
		return true;
	}
	if (b > a + 1) series_fetch(s, a, b - a + 1);
	uint8_t* copy = (uint8_t*)muse_alloc(o.size + 16, MUSE_MEM_SERIAL);
	uint32_t done = 0;
	for (uint32_t i = a; i <= b; i++)
	{
		uint8_t* d = block_hold(s, i);
		if (d == NULL) { muse_free(copy); return false; }
		const uint32_t from = i == a ? o.offset & 0xFFFF : 0, left = o.size - done, n = left < 65536 - from ? left : 65536 - from;
		memcpy(copy + done, d + from, n);
		done += n;
		block_drop(d);
	}
	out->copy = copy; out->data = copy;
	return true;
}

void object_bytes_close(ObjectBytes* b)
{
	if (b->block) block_drop(b->block);
	muse_free(b->copy);
	memset(b, 0, sizeof(*b));
}

// ---- Series
SeriesExtra* series_extra(const MuseSeries* s)
{
	SeriesExtra* first = (SeriesExtra*)(s->pack->series + s->pack->series_count);
	return first + (s - s->pack->series);
}

MuseSeries* muse_series_get(uint32_t index)
{
	DatosLock lock(&datos_tables);
	uint32_t a = 0, b = series_open.count;
	while (a < b)
	{
		const uint32_t m = (a + b) / 2;
		if (series_open[m]->index == index) return series_open[m];
		if (series_open[m]->index < index) a = m + 1; else b = m;
	}
	return NULL;
}

MuseSeries* muse_series_find(const char* name)
{
	const uint32_t hash = muse_hash32(name, (uint32_t)strlen(name), true);
	DatosLock lock(&datos_tables);
	// El último abierto manda, por si la misma serie sigue retenida por un lote de antes.
	for (uint32_t i = series_open.count; i-- > 0;)
		if (series_extra(series_open[i])->name_hash == hash && strcmp(series_open[i]->name, name) == 0) return series_open[i];
	return NULL;
}

bool muse_series_locate(MuseId id, MuseSeries** series, uint32_t* object)
{
	if (id <= 0) return false;
	DatosLock lock(&datos_tables);
	uint32_t a = 0, b = series_open.count;
	while (a < b)
	{
		const uint32_t m = (a + b) / 2;
		const SeriesExtra* e = series_extra(series_open[m]);
		if (id < e->base) b = m;
		else if ((uint32_t)(id - e->base) >= e->object_count) a = m + 1;
		else { *series = series_open[m]; *object = (uint32_t)(id - e->base); return true; }
	}
	return false;
}

MuseSeries* series_external(const MuseSeries* s, uint32_t i)
{
	DatosLock lock(&datos_tables);
	if (i >= mub_u32(s->record + 32)) return NULL;
	SeriesLink* link = &series_extra(s)->links[i];
	if (link->generation == generation) return link->series;
	const uint8_t* e = mub_external(&s->pack->mub, s->record, i);
	const char *path = mub_string(&s->pack->mub, mub_u32(e + 20)), *last = mub_string(&s->pack->mub, mub_u32(e + 24));
	MuseSeries* found = muse_series_find(last);
	if (found == NULL && strncmp(path, "archive:/", 9) != 0)
	{
		// Un archivo suelto del programa no se cierra nunca: queda abierto con la primera referencia.
		MusePack* p = muse_pack_open(muse_file_hash_of_path(path));
		if (p != NULL && p->series_count != 0) found = &p->series[0];
		else muse_warn_once("archivo externo ausente", NULL);
	}
	link->series = found; link->generation = generation;
	return found;
}

MuseId muse_series_reference(const MuseSeries* s, int32_t file_id, int64_t path_id)
{
	if (path_id == 0 || s == NULL) return 0;
	DatosLock lock(&datos_tables);
	const MuseSeries* t = file_id == 0 ? s : series_external(s, (uint32_t)file_id - 1);
	if (t == NULL) return 0;
	const int32_t i = mub_find(&t->pack->mub, t->record, path_id);
	return i < 0 ? 0 : series_id(t, (uint32_t)i);
}

ObjectRow object_row(const MuseSeries* s, uint32_t object)
{
	const MubObject o = mub_object(&s->pack->mub, s->record, object);
	const uint8_t* t = mub_type(&s->pack->mub, s->record, o.type);
	ObjectRow r;
	r.class_id = (int32_t)mub_u32(t); r.type = o.type; r.schema = mub_u64(t + 8); r.missing_script = (mub_u32(t + 4) & 1) != 0;
	return r;
}

void muse_series_objects(MuseSeries* s, MuseArray<MuseId>* objects)
{
	const uint32_t n = series_extra(s)->object_count;
	objects->reserve(objects->count + n, MUSE_MEM_SERIAL);
	for (uint32_t i = 0; i < n; i++) objects->push(series_id(s, i), MUSE_MEM_SERIAL);
}

void batch_sweep(MusePack* only)
{
	if (!batch_idle()) return;
	DatosLock lock(&datos_tables);
	for (uint32_t i = 0; i < series_open.count; i++)
	{
		MuseSeries* s = series_open[i];
		if (only != NULL && s->pack != only) continue;
		const SeriesExtra* e = series_extra(s);
		for (uint32_t k = 0; k < e->object_count; k++) if (e->state[k] == STATE_LOADED && muse_object_find(e->base + (MuseId)k) == NULL) e->state[k] = STATE_NONE;
	}
}

void object_forget(MuseId id)
{
	DatosLock lock(&datos_tables);
	MuseSeries* s;
	uint32_t object;
	if (muse_series_locate(id, &s, &object) && series_extra(s)->state[object] == STATE_LOADED) series_extra(s)->state[object] = STATE_NONE;
}

// Las mismas cuentas con las que reserva pack_load.
void datos_counts(DatosCounts* out)
{
	DatosLock lock(&datos_tables);
	out->packs = packs.count; out->series = series_open.count; out->loose_bytes = idle_bytes;
	out->metadata_bytes = 0; out->table_bytes = packs.count * sizeof(MusePack);
	for (uint32_t i = 0; i < packs.count; i++) out->metadata_bytes += packs[i]->mub.meta_size;
	for (uint32_t i = 0; i < series_open.count; i++)
	{
		const MuseSeries* s = series_open[i];
		const SeriesExtra* e = series_extra(s);
		out->table_bytes += sizeof(MuseSeries) + sizeof(SeriesExtra) + e->block_count * sizeof(uint8_t*) + e->object_count * sizeof(uint16_t)
			+ mub_u32(s->record + 32) * sizeof(SeriesLink) + mub_u32(s->record + 24) * sizeof(SeriesType);
	}
}

// ---- Paquetes
namespace
{
MusePack* pack_find(uint64_t hash)
{
	for (uint32_t i = 0; i < packs.count; i++) if (packs[i]->hash == hash) return packs[i];
	return NULL;
}

void pack_free(MusePack* p)
{
	for (uint32_t i = 0; i < p->series_count; i++)
	{
		const SeriesExtra* e = series_extra(&p->series[i]);
		muse_free(p->series[i].blocks); muse_free(e->state); muse_free(e->links); muse_free(e->types);
	}
	muse_free(p->series);
	muse_free((void*)p->mub.meta);
	muse_file_close(p->file);
	muse_free(p);
}

// Bytes [from, from + size) del archivo: los que ya trajo la primera lectura se copian de ella.
bool meta_read(uint32_t file, const uint8_t* first, uint32_t have, uint32_t from, uint8_t* to, uint32_t size)
{
	uint32_t n = from < have ? have - from : 0;
	if (n > size) n = size;
	if (n != 0) memcpy(to, first + from, n);
	return n == size || muse_file_read(file, from + n, to + n, size - n);
}

MusePack* pack_load(uint64_t hash)
{
	const uint32_t file = muse_file_open(hash);
	if (file == MUSE_FILE_NONE) return NULL;
	const uint32_t size = muse_file_size(file);
	// Con la primera lectura entran la cabecera y, casi siempre, todas las tablas: un salto de disco menos.
	const uint32_t have = size < 16384 ? size : 16384;
	uint8_t *first = (uint8_t*)muse_alloc(have, MUSE_MEM_FILE), *meta = NULL;
	MusePack* p = NULL;
	if (have >= MUB_HEADER && muse_file_read(file, 0, first, have) && memcmp(first, "MUB1", 4) == 0)
	{
		const uint32_t want = mub_u32(first + 12);
		if (want >= MUB_HEADER && want <= size)
		{
			// La precarga no se trae: se lee hasta ella y después lo que la sigue, que son las cadenas.
			uint32_t cut;
			const uint32_t spare = mub_preload(first, &cut), kept = want - spare;
			if (spare == 0) cut = want;
			meta = (uint8_t*)muse_alloc(kept, MUSE_MEM_FILE);
			p = (MusePack*)muse_alloc(sizeof(MusePack), MUSE_MEM_FILE);
			bool ok = meta_read(file, first, have, 0, meta, cut);
			if (ok && spare != 0) { ok = meta_read(file, first, have, cut + spare, meta + cut, kept - cut); mub_drop_preload(meta, cut, spare); }
			if (!ok || !mub_open(&p->mub, meta, kept) || p->mub.file_size != size) { muse_free(p); p = NULL; }
		}
	}
	muse_free(first);
	if (p == NULL) { muse_warn_once("archivo horneado roto", NULL); muse_free(meta); muse_file_close(file); return NULL; }
	const uint32_t n = mub_head(&p->mub, 44);
	p->file = file; p->hash = hash; p->series_count = n;
	p->series = (MuseSeries*)muse_alloc(n * (sizeof(MuseSeries) + sizeof(SeriesExtra)), MUSE_MEM_FILE);
	for (uint32_t i = 0; i < n; i++)
	{
		MuseSeries* s = &p->series[i];
		s->pack = p; s->record = mub_series(&p->mub, i);
		SeriesExtra* e = series_extra(s);
		s->name = mub_string(&p->mub, mub_u32(s->record + 4));
		const uint32_t flags = mub_u32(s->record + 8);
		s->is_scene = (flags & 1) != 0; s->is_shared = (flags & 2) != 0;
		e->object_count = mub_u32(s->record + 16); e->block_count = mub_u32(s->record + 40);
		e->name_hash = muse_hash32(s->name, (uint32_t)strlen(s->name), true);
		s->blocks = (uint8_t**)muse_alloc(e->block_count * sizeof(uint8_t*), MUSE_MEM_FILE);
		e->state = (uint16_t*)muse_alloc(e->object_count * sizeof(uint16_t), MUSE_MEM_FILE);
		e->links = (SeriesLink*)muse_alloc(mub_u32(s->record + 32) * sizeof(SeriesLink), MUSE_MEM_FILE);
		e->types = (SeriesType*)muse_alloc(mub_u32(s->record + 24) * sizeof(SeriesType), MUSE_MEM_FILE);
	}
	return p;
}
}

MusePack* muse_pack_open(uint64_t hash)
{
	{
		DatosLock lock(&datos_tables);
		MusePack* p = pack_find(hash);
		if (p != NULL) { p->users++; return p; }
	}
	// La lectura va sin el cerrojo. Si otro hilo abrió el mismo entretanto, vale el suyo.
	MusePack* p = pack_load(hash);
	if (p == NULL) return NULL;
	DatosLock lock(&datos_tables);
	MusePack* other = pack_find(hash);
	if (other != NULL) { other->users++; pack_free(p); return other; }
	p->users = 1;
	packs.push(p, MUSE_MEM_FILE);
	for (uint32_t i = 0; i < p->series_count; i++)
	{
		MuseSeries* s = &p->series[i];
		SeriesExtra* e = series_extra(s);
		s->index = next_index++;
		e->base = next_id; next_id += (MuseId)e->object_count;
		series_open.push(s, MUSE_MEM_FILE);
	}
	generation++;
	return p;
}

void muse_pack_close(MusePack* p)
{
	if (p == NULL) return;
	DatosLock lock(&datos_tables);
	if (--p->users != 0) return;
	generation++;
	for (uint32_t i = 0; i < packs.count; i++) if (packs[i] == p) { packs.remove(i); break; }
	for (uint32_t i = 0; i < series_open.count;) if (series_open[i]->pack == p) series_open.remove(i); else i++;
	{
		DatosLock blocks(&block_lock);
		for (uint32_t i = 0; i < p->series_count; i++)
			for (uint32_t k = 0; k < series_extra(&p->series[i])->block_count; k++)
			{
				uint8_t* data = p->series[i].blocks[k];
				if (data == NULL) continue;
				Block* b = block_of(data);
				if (data == LOADING || b->pins != 0) muse_fatal("se cierra un archivo con un bloque en uso");
				idle_remove(b);
				muse_free(b);
			}
	}
	pack_free(p);
}

// ---- Recursos
bool muse_resource_get(const MuseSeries* s, int32_t i, MuseResource* out)
{
	memset(out, 0, sizeof(*out));
	if (s == NULL || i < 0 || (uint32_t)i >= mub_head(&s->pack->mub, 60)) return false;
	const uint8_t* r = mub_resource(&s->pack->mub, i);
	memcpy(out->kind, r, 4);
	out->file = s->pack->file; out->at = mub_u32(r + 4); out->packed = mub_u32(r + 8); out->format = mub_u16(r + 26); out->flags = mub_u32(r + 28);
	for (uint32_t k = 0; k < 11; k++) out->parameters[k] = mub_u32(r + 32 + 4 * k);
	out->loose = mub_u32(r + 76);
	return true;
}

bool muse_resource_read(const MuseResource* r, uint32_t at, void* to, uint32_t size)
{
	if (at > r->loose || size > r->loose - at) return false;
	if (size == 0) return true;
	if (!(r->flags & MUB_RES_LZ4)) return muse_file_read(r->file, r->at + at, to, size);
	// Los tramos van seguidos, cada uno con su tamaño delante: hay que pasar por los anteriores. Se lee por ventanas.
	enum { WINDOW = 256 << 10 };
	uint8_t* window = (uint8_t*)muse_alloc(WINDOW, MUSE_MEM_FILE);
	uint8_t* spare = NULL;
	uint32_t base = 0, filled = 0, p = 0, loose = 0;     // p: posición del tramo dentro del recurso
	bool ok = true;
	while (ok && loose < at + size)
	{
		if (p + 4 > r->packed) { ok = false; break; }
		if (p + 4 + 65536 > base + filled && base + filled < r->packed)
		{
			const uint32_t kept = p < base + filled ? base + filled - p : 0;
			memmove(window, window + (p - base), kept);
			base = p; filled = r->packed - p < WINDOW ? r->packed - p : (uint32_t)WINDOW;
			if (!muse_file_read(r->file, r->at + base + kept, window + kept, filled - kept)) { ok = false; break; }
		}
		const uint32_t head = mub_u32(window + (p - base)), packed = head & 0x7FFFFFFF, n = r->loose - loose < 65536 ? r->loose - loose : 65536;
		if (packed > 65536 || p + 4 + packed > r->packed || p + 4 + packed > base + filled) { ok = false; break; }
		const uint8_t* in = window + (p - base) + 4;
		if (loose + n > at)
		{
			const bool whole = loose >= at && loose + n <= at + size;
			if (!whole && spare == NULL) spare = (uint8_t*)muse_alloc(65536, MUSE_MEM_FILE);
			uint8_t* out = whole ? (uint8_t*)to + (loose - at) : spare;
			if (head >> 31) ok = mub_lz4(in, packed, out, n);
			else if (packed == n) memcpy(out, in, n);
			else ok = false;
			if (ok && !whole)
			{
				const uint32_t a = loose > at ? loose : at, b = loose + n < at + size ? loose + n : at + size;
				memcpy((uint8_t*)to + (a - at), spare + (a - loose), b - a);
			}
		}
		p += 4 + ((packed + 3) & ~3u);
		loose += n;
	}
	muse_free(window); muse_free(spare);
	return ok;
}

// ---- Alta
bool datos_init()
{
	static bool done;
	if (done) return true;
	pthread_mutexattr_t a;
	pthread_mutexattr_init(&a);
	pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
	pthread_mutex_init(&datos_tables, &a);
	pthread_mutexattr_destroy(&a);
	idle.next = idle.previous = &idle;
	return done = true;
}
