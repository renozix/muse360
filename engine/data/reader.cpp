// Lectura de un objeto nativo y esquemas.
#include "data.h"

namespace { MubSchemas schemas; }

char* muse_read_string(MuseReader* r, int use)
{
	const uint32_t n = muse_read_count(r, 1);
	char* text = (char*)muse_alloc(n + 1, use);
	const uint8_t* p = muse_read_bytes(r, n);
	if (!r->failed) memcpy(text, p, n);
	muse_read_align(r);
	return text;
}

MuseId muse_read_reference(MuseReader* r)
{
	const int32_t file = muse_read_i32(r);
	const int64_t path = muse_read_i64(r);
	if (r->failed || path == 0) return 0;
	const MuseId id = muse_series_reference(r->series, file, path);
	if (id != 0 && r->references != NULL) r->references->push(id, MUSE_MEM_SERIAL);
	return id;
}

bool muse_read_done(MuseReader* r)
{
	if (!r->failed && r->at == r->size) return true;
	MuseSeries* s;
	uint32_t object;
	int32_t class_id = -1;
	if (muse_series_locate(r->object, &s, &object)) class_id = object_row(s, object).class_id;
	warn_class(r->failed ? "objeto corto o roto, clase" : "sobran bytes en un objeto, clase", class_id);
	return false;
}

void warn_class(const char* what, int32_t class_id)
{
	char text[16];
	bool negative = class_id < 0;
	uint32_t v = negative ? 0u - (uint32_t)class_id : (uint32_t)class_id, i = sizeof(text) - 1;
	text[i] = 0;
	do text[--i] = (char)('0' + v % 10); while ((v /= 10) != 0);
	if (negative) text[--i] = '-';
	muse_warn_once(what, text + i);
}

bool muse_schemas_open(const uint8_t* data, uint32_t size)
{
	if (size < 48 || memcmp(data, "MUE1", 4) != 0 || mub_u32(data + 4) != 1 || mub_u32(data + 8) != size) return false;
	const uint32_t n = mub_u32(data + 16), at = mub_u32(data + 20), nodes = mub_u32(data + 24), nodes_at = mub_u32(data + 28), text = mub_u32(data + 32), text_size = mub_u32(data + 36);
	if ((uint64_t)at + (uint64_t)n * MUB_SCHEMA > size || (uint64_t)nodes_at + (uint64_t)nodes * MUB_NODE > size || (uint64_t)text + text_size > size) return false;
	schemas.data = data; schemas.size = size;
	return true;
}

const MubSchemas* muse_schemas() { return schemas.data ? &schemas : NULL; }
