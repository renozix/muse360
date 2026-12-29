// JsonUtility sobre los mismos planes que la carga. El catálogo de Addressables es un texto grande: se lee de una pasada, sin
// árbol intermedio. Vale en cualquier hilo de C#.
#include "data.h"
#include "muse_icalls.gen.h"
#include <stdio.h>
#include <stdlib.h>

namespace
{
enum { MAX_NESTING = 128 };

// ---- Escribir
struct Writer
{
	MuseArray<Il2CppChar> out;
	bool pretty;
	int level;

	void put(char c) { out.push((Il2CppChar)(uint8_t)c, MUSE_MEM_SERIAL); }
	void text(const char* s) { while (*s) put(*s++); }
	void line() { if (!pretty) return; put('\n'); for (int i = 0; i < level * 4; i++) put(' '); }
	void open(char c) { put(c); level++; }
	void close(char c, bool empty) { level--; if (!empty) line(); put(c); }
	void key(const char* name, bool* first)
	{
		if (!*first) put(',');
		*first = false;
		line();
		put('"'); text(name); text(pretty ? "\": " : "\":");
	}
	void string(Il2CppString* s)
	{
		put('"');
		const Il2CppChar* p = s ? il2cpp_string_chars(s) : NULL;
		const int32_t n = s ? il2cpp_string_length(s) : 0;
		for (int32_t i = 0; i < n; i++)
		{
			const Il2CppChar c = p[i];
			const char* named = c == '"' ? "\\\"" : c == '\\' ? "\\\\" : c == '\n' ? "\\n" : c == '\r' ? "\\r" : c == '\t' ? "\\t" : c == '\b' ? "\\b" : c == '\f' ? "\\f" : NULL;
			if (named) text(named);
			else if (c < 32) { char b[8]; snprintf(b, sizeof(b), "\\u%04X", (unsigned)c); text(b); }
			else out.push(c, MUSE_MEM_SERIAL);
		}
		put('"');
	}
	// El decimal más corto que vuelve al mismo double. Un float pasa antes a double, como en Unity: 0.1f da 0.10000000149011612.
	void number(double v)
	{
		if (v != v || v - v != 0) { text("null"); return; }
		if (v == 0) { union { double d; uint64_t u; } b; b.d = v; text(b.u >> 63 ? "-0.0" : "0.0"); return; }
		char raw[40], digits[24];
		for (int precision = 0; precision < 17; precision++)
		{
			// Casi todo se resuelve con pocas cifras o con las 17.
			if (precision == 9) precision = 14;
			snprintf(raw, sizeof(raw), "%.*e", precision, v);
			if (precision == 16 || strtod(raw, NULL) == v) break;
		}
		const char* p = raw;
		if (*p == '-') { put('-'); p++; }
		int n = 0;
		for (; *p && *p != 'e'; p++) if (*p != '.') digits[n++] = *p;
		const int exponent = atoi(p + 1), point = exponent + 1;
		while (n > 1 && digits[n - 1] == '0') n--;
		if (point > 0 && point <= 21)
		{
			for (int i = 0; i < point; i++) put(i < n ? digits[i] : '0');
			put('.');
			if (n <= point) put('0'); else for (int i = point; i < n; i++) put(digits[i]);
		}
		else if (point > -6 && point <= 0)
		{
			text("0.");
			for (int i = point; i < 0; i++) put('0');
			for (int i = 0; i < n; i++) put(digits[i]);
		}
		else
		{
			put(digits[0]);
			if (n > 1) { put('.'); for (int i = 1; i < n; i++) put(digits[i]); }
			snprintf(raw, sizeof(raw), "e%d", exponent);
			text(raw);
		}
	}
	void scalar(const char* at, uint8_t op, uint8_t copy)
	{
		char b[24];
		long long v = 0;
		switch (op)
		{
		case MUB_BOOL: text(*at ? "true" : "false"); return;
		case MUB_F32: number(*(const float*)at); return;
		case MUB_F64: number(*(const double*)at); return;
		case MUB_U64: snprintf(b, sizeof(b), "%llu", *(const unsigned long long*)at); text(b); return;
		case MUB_U8: v = *(const uint8_t*)at; break;
		case MUB_I8: v = *(const int8_t*)at; break;
		case MUB_U16: v = *(const uint16_t*)at; break;
		case MUB_I16: v = *(const int16_t*)at; break;
		case MUB_U32: v = copy == COPY_REVERSED ? __builtin_bswap32(*(const uint32_t*)at) : *(const uint32_t*)at; break;
		case MUB_I32: v = *(const int32_t*)at; break;
		case MUB_I64: v = *(const int64_t*)at; break;
		}
		snprintf(b, sizeof(b), "%lld", v);
		text(b);
	}
	void object(char* base, const MusePlan* plan, int depth)
	{
		open('{');
		bool first = true;
		const char* name = il2cpp_class_get_name(plan->klass);
		// Estos tres llevan en los datos una segunda versión de su forma.
		if (plan->count != 0 && plan->fields[0].klass == NULL && (strcmp(name, "Rect") == 0 || strcmp(name, "Color32") == 0 || strcmp(name, "LayerMask") == 0))
		{ key("serializedVersion", &first); text("\"2\""); }
		for (uint32_t i = 0; i < plan->count; i++)
		{
			const MusePlanField* f = &plan->fields[i];
			if (plan_too_deep(f, depth)) continue;
			key(f->name, &first);
			field(base, f, plan_full(plan)->extra[i].copy, depth);
		}
		close('}', first);
	}
	void field(char* base, const MusePlanField* f, uint8_t copy, int depth)
	{
		char* at = base + f->offset;
		switch (f->kind)
		{
		case MUSE_FIELD_BITS: case MUSE_FIELD_STRUCT: if (f->inner) object(at, f->inner, depth + 1); else scalar(at, f->op, copy); break;
		case MUSE_FIELD_STRING: string(*(Il2CppString**)at); break;
		case MUSE_FIELD_REFERENCE:
		{
			const MuseObject* o = muse_native(object_at(base, f->offset));
			char b[40];
			snprintf(b, sizeof(b), pretty ? "\"instanceID\": %d" : "\"instanceID\":%d", o ? (int)o->id : 0);
			open('{'); line(); text(b); close('}', false);
			break;
		}
		case MUSE_FIELD_CLASS:
		{
			Il2CppObject* o = object_at(base, f->offset);
			if (o == NULL) o = plan_new_element(f->inner);
			plan_sending(f->inner, o);
			object((char*)o, f->inner, depth + 1);
			break;
		}
		case MUSE_FIELD_ARRAY: case MUSE_FIELD_LIST:
		{
			Il2CppObject* o = object_at(base, f->offset);
			Il2CppArray* a = o == NULL ? NULL : f->kind == MUSE_FIELD_ARRAY ? (Il2CppArray*)o : muse_get<muse_fields::List_1__items>(o);
			const uint32_t n = o == NULL ? 0 : f->kind == MUSE_FIELD_ARRAY ? il2cpp_array_length(a) : (uint32_t)muse_get<muse_fields::List_1__size>(o);
			const MusePlanField* e = &f->inner->fields[0];
			const uint32_t stride = plan_stride(e);
			open('[');
			for (uint32_t i = 0; i < n; i++)
			{
				if (i != 0) put(',');
				line();
				field(muse_items<char>(a) + i * stride, e, plan_full(f->inner)->extra[0].copy, depth);
			}
			close(']', n == 0);
			break;
		}
		default: muse_warn_once("JsonUtility con un valor nativo", f->klass ? il2cpp_class_get_name(f->klass) : NULL); text("{}"); break;
		}
	}
};

// ---- Leer
struct Reader
{
	const char *p, *error;

	bool fail(const char* what) { if (error == NULL) error = what; return false; }
	void space() { while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++; }
	bool take(char c) { space(); if (*p != c) return false; p++; return true; }
	bool word(const char* w) { const size_t n = strlen(w); if (strncmp(p, w, n) != 0) return false; p += n; return true; }

	// Deja p tras la comilla final. escaped: hay que descifrarlo.
	bool raw_string(const char** from, uint32_t* n, bool* escaped)
	{
		if (!take('"')) return fail("member name expected");
		*from = p; *escaped = false;
		for (; *p != '"'; p++)
		{
			if (*p == 0) return fail("unterminated string");
			if (*p == '\\') { *escaped = true; if (*++p == 0) return fail("bad escape"); }
		}
		*n = (uint32_t)(p++ - *from);
		return true;
	}
	static int32_t hex(const char* s)
	{
		int32_t v = 0;
		for (int i = 0; i < 4; i++)
		{
			const char c = s[i];
			const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
			if (d < 0) return -1;
			v = v << 4 | d;
		}
		return v;
	}
	Il2CppString* string()
	{
		const char* from; uint32_t n; bool escaped;
		if (!raw_string(&from, &n, &escaped)) return NULL;
		if (!escaped) return il2cpp_string_new_len(from, n);
		char* text = (char*)muse_alloc(n + 1, MUSE_MEM_SERIAL);
		uint32_t k = 0;
		bool ok = true;
		for (const char *s = from, *end = from + n; s < end && ok;)
		{
			if (*s != '\\') { text[k++] = *s++; continue; }
			const char c = s[1];
			s += 2;
			switch (c)
			{
			case '"': case '\\': case '/': text[k++] = c; break;
			case 'b': text[k++] = '\b'; break;
			case 'f': text[k++] = '\f'; break;
			case 'n': text[k++] = '\n'; break;
			case 'r': text[k++] = '\r'; break;
			case 't': text[k++] = '\t'; break;
			case 'u':
			{
				int32_t v = end - s >= 4 ? hex(s) : -1;
				if (v < 0) { ok = false; break; }
				s += 4;
				if (v >= 0xD800 && v < 0xDC00 && end - s >= 6 && s[0] == '\\' && s[1] == 'u')
				{
					const int32_t low = hex(s + 2);
					if (low >= 0xDC00 && low < 0xE000) { v = 0x10000 + ((v - 0xD800) << 10) + (low - 0xDC00); s += 6; }
				}
				if (v < 0x80) text[k++] = (char)v;
				else if (v < 0x800) { text[k++] = (char)(0xC0 | v >> 6); text[k++] = (char)(0x80 | (v & 63)); }
				else if (v < 0x10000) { text[k++] = (char)(0xE0 | v >> 12); text[k++] = (char)(0x80 | (v >> 6 & 63)); text[k++] = (char)(0x80 | (v & 63)); }
				else { text[k++] = (char)(0xF0 | v >> 18); text[k++] = (char)(0x80 | (v >> 12 & 63)); text[k++] = (char)(0x80 | (v >> 6 & 63)); text[k++] = (char)(0x80 | (v & 63)); }
				break;
			}
			default: ok = false;
			}
		}
		Il2CppString* s = ok ? il2cpp_string_new_len(text, k) : NULL;
		muse_free(text);
		if (!ok) fail("bad escape");
		return s;
	}
	bool skip(int nesting)
	{
		space();
		if (nesting > MAX_NESTING) return fail("nested too deep");
		const char* from; uint32_t n; bool escaped;
		if (*p == '"') return raw_string(&from, &n, &escaped);
		if (*p == '{' || *p == '[')
		{
			const char close = *p++ == '{' ? '}' : ']';
			if (take(close)) return true;
			do
			{
				if (close == '}' && (!raw_string(&from, &n, &escaped) || !take(':'))) return fail("':' expected");
				if (!skip(nesting + 1)) return false;
			}
			while (take(','));
			return take(close) || fail(close == '}' ? "',' or '}' expected" : "',' or ']' expected");
		}
		if (word("true") || word("false") || word("null")) return true;
		if (*p != '-' && (*p < '0' || *p > '9')) return fail("value expected");
		for (p++; (*p >= '0' && *p <= '9') || *p == '.' || *p == 'e' || *p == 'E' || *p == '+' || *p == '-';) p++;
		return true;
	}
	// Un valor de otro tipo se salta y el campo conserva lo que tenía.
	bool scalar(char* at, uint8_t op, uint8_t copy)
	{
		space();
		const char* from = p;
		if (*p == 't' || *p == 'f')
		{
			const bool v = *p == 't';
			if (!skip(0)) return false;
			if (op == MUB_BOOL) *at = v;
			return true;
		}
		if (*p != '-' && (*p < '0' || *p > '9')) return skip(0);
		if (!skip(0)) return false;
		bool whole = true;
		uint64_t u = 0;
		const char* s = from + (*from == '-');
		for (; s < p; s++) { if (*s < '0' || *s > '9') { whole = false; break; } u = u * 10 + (uint64_t)(*s - '0'); }
		if (op == MUB_F32) { *(float*)at = (float)strtod(from, NULL); return true; }
		if (op == MUB_F64) { *(double*)at = strtod(from, NULL); return true; }
		if (!whole) u = (uint64_t)(int64_t)strtod(from, NULL); else if (*from == '-') u = 0 - u;
		switch (op)
		{
		case MUB_BOOL: *at = u != 0; break;
		case MUB_U8: case MUB_I8: *(uint8_t*)at = (uint8_t)u; break;
		case MUB_U16: case MUB_I16: *(uint16_t*)at = (uint16_t)u; break;
		case MUB_U32: case MUB_I32: *(uint32_t*)at = copy == COPY_REVERSED ? __builtin_bswap32((uint32_t)u) : (uint32_t)u; break;
		case MUB_U64: case MUB_I64: *(uint64_t*)at = u; break;
		}
		return true;
	}
	bool object(char* base, const MusePlan* plan, int nesting)
	{
		space();
		if (*p != '{') return skip(nesting);
		p++;
		if (take('}')) return true;
		uint32_t next = 0;
		do
		{
			const char* name; uint32_t n; bool escaped;
			if (!raw_string(&name, &n, &escaped)) return false;
			if (!take(':')) return fail("':' expected");
			// Los campos suelen venir en el orden de la clase.
			uint32_t found = plan->count;
			for (uint32_t k = 0; k < plan->count; k++)
			{
				const uint32_t i = next + k < plan->count ? next + k : next + k - plan->count;
				if (strncmp(plan->fields[i].name, name, n) == 0 && plan->fields[i].name[n] == 0) { found = i; break; }
			}
			if (found == plan->count) { if (!skip(nesting + 1)) return false; continue; }
			next = found + 1;
			if (!field(base, &plan->fields[found], plan_full(plan)->extra[found].copy, nesting + 1)) return false;
		}
		while (take(','));
		return take('}') || fail("',' or '}' expected");
	}
	bool field(char* base, const MusePlanField* f, uint8_t copy, int nesting)
	{
		char* at = base + f->offset;
		space();
		if (nesting > MAX_NESTING) return fail("nested too deep");
		switch (f->kind)
		{
		case MUSE_FIELD_BITS: case MUSE_FIELD_STRUCT: return f->inner ? object(at, f->inner, nesting) : scalar(at, f->op, copy);
		case MUSE_FIELD_STRING:
		{
			if (*p != '"' && *p != 'n') return skip(nesting);
			Il2CppString* s = *p == 'n' ? (skip(nesting) ? il2cpp_string_new("") : NULL) : string();
			if (s == NULL) return false;
			set_reference(at, s);
			return true;
		}
		case MUSE_FIELD_REFERENCE:
		{
			const char* from = p;
			if (!skip(nesting)) return false;
			int32_t id = 0;
			if (*from == '{')
			{
				Reader r = { from + 1, NULL };
				const char* name; uint32_t n; bool escaped;
				if (r.raw_string(&name, &n, &escaped) && n == 10 && memcmp(name, "instanceID", 10) == 0 && r.take(':')) r.scalar((char*)&id, MUB_I32, COPY_RAW);
			}
			Il2CppObject* o = id != 0 && muse_is_main_thread() ? muse_managed_id(id) : NULL;
			set_reference(at, o != NULL && il2cpp_class_is_assignable_from(f->klass, il2cpp_object_get_class(o)) ? o : NULL);
			return true;
		}
		case MUSE_FIELD_CLASS:
		{
			if (*p != '{') return skip(nesting);
			Il2CppObject* o = object_at(base, f->offset);
			if (o == NULL || il2cpp_object_get_class(o) != f->klass) { o = plan_new_element(f->inner); set_reference(at, o); }
			if (!object((char*)o, f->inner, nesting)) return false;
			plan_received(f->inner, o);
			return true;
		}
		case MUSE_FIELD_ARRAY: case MUSE_FIELD_LIST:
		{
			if (*p != '[') return skip(nesting);
			// Dos pasadas: contar y llenar. Así la matriz se reserva una vez con su tamaño.
			Reader count = { p + 1, NULL };
			uint32_t n = 0;
			if (!count.take(']')) do { if (!count.skip(nesting + 1)) { p = count.p; return fail(count.error); } n++; } while (count.take(','));
			Il2CppArray* a = plan_container(base, f, n);
			const MusePlanField* e = &f->inner->fields[0];
			const uint32_t stride = plan_stride(e);
			p++;
			for (uint32_t i = 0; i < n; i++)
			{
				if (e->kind == MUSE_FIELD_CLASS || e->kind == MUSE_FIELD_STRING)
				{
					space();
					if (*p == 'n' && e->kind == MUSE_FIELD_CLASS) set_reference(muse_items<char>(a) + i * stride, plan_new_element(e->inner));
				}
				if (!field(muse_items<char>(a) + i * stride, e, plan_full(f->inner)->extra[0].copy, nesting + 1)) return false;
				if (i + 1 < n && !take(',')) return fail("',' or ']' expected");
			}
			return take(']') || fail("',' or ']' expected");
		}
		default: muse_warn_once("JsonUtility con un valor nativo", f->klass ? il2cpp_class_get_name(f->klass) : NULL); return skip(nesting);
		}
	}
};

// Una clase que no es [Serializable] ni guion no tiene campos que guardar.
const MusePlan* plan_of_root(Il2CppClass* k)
{
	if (!plan_is(k, "MonoBehaviour") && !plan_is(k, "ScriptableObject") && !(il2cpp_class_get_flags(k) & 0x2000)) return NULL;
	return muse_plan_of_class(k);
}
inline char* base_of(Il2CppObject* o, Il2CppClass* k) { return (char*)o + (il2cpp_class_is_valuetype(k) ? sizeof(Il2CppObject) : 0); }
}

Il2CppString* muse_json_write(Il2CppObject* o, bool pretty)
{
	if (o == NULL) return muse_string_new("");
	Il2CppClass* k = il2cpp_object_get_class(o);
	const MusePlan* plan = plan_of_root(k);
	if (plan == NULL) return muse_string_new("{}");
	Writer w;
	memset((void*)&w, 0, sizeof(w));
	w.pretty = pretty;
	plan_sending(plan, o);
	w.object(base_of(o, k), plan, 0);
	Il2CppString* s = il2cpp_string_new_utf16(w.out.data, (int32_t)w.out.count);
	w.out.clear();
	return s;
}

Il2CppObject* muse_json_read(const char* json, Il2CppObject* overwrite, Il2CppClass* klass)
{
	Il2CppClass* k = overwrite ? il2cpp_object_get_class(overwrite) : klass;
	Reader r = { json, NULL };
	r.space();
	if (*r.p != '{') return NULL;
	Il2CppObject* o = overwrite ? overwrite : plan_new_object(k);
	const MusePlan* plan = plan_of_root(k);
	if (plan == NULL) return o;
	if (r.object(base_of(o, k), plan, 0)) { r.space(); if (*r.p != 0) r.fail("text after the document"); }
	if (r.error != NULL) return NULL;
	plan_received(plan, o);
	return o;
}

// ---- Llamadas internas
Il2CppString* muse_JsonUtility_ToJsonInternal(Il2CppObject* obj, bool prettyPrint) { return muse_json_write(obj, prettyPrint); }

Il2CppObject* muse_JsonUtility_FromJsonInternal(Il2CppString* json, Il2CppObject* objectToOverwrite, Il2CppReflectionType* type)
{
	char* text = muse_string_dup(json, MUSE_MEM_SERIAL);
	const char* p = text;
	while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
	const bool is_object = *p == '{';
	Il2CppObject* o = muse_json_read(text, objectToOverwrite, muse_class_of(type));
	muse_free(text);
	if (o == NULL) muse_throw("System", "ArgumentException", is_object ? "JSON parse error" : "JSON must represent an object type.");
	return o;
}
