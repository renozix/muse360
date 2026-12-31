// Atajos para trabajo que el juego repite al montar los menús. El resultado es el mismo.
#pragma once
#include "il2cpp-api.h"
#include "../../engine/serialization/pattern.h"
#include <string.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

bool muse_is_main_thread();
uint32_t muse_fast_frame();
int muse_sent_begin();
void muse_sent_end(int scope);
bool muse_canvas_renderer_set_lists(Il2CppObject* renderer, Il2CppObject* const lists[8], Il2CppObject* indices);

namespace muse_fast
{
inline const uint16_t* chars(String_t* s) { return (const uint16_t*)il2cpp_string_chars((Il2CppString*)s); }
inline int32_t length(String_t* s) { return il2cpp_string_length((Il2CppString*)s); }

// Cada celda de una lista vuelve a interpretar el mismo JSON y solo lo lee: se guarda el de los últimos textos.
template<class T> T* parsed(String_t* text, T* (*parse)(String_t*, const RuntimeMethod*))
{
	enum { KEPT = 6 };
	static struct { String_t* text; T* value; uint32_t handles[2]; } kept[KEPT];
	static uint32_t next;
	if (text == NULL) return parse(text, NULL);
	const int32_t n = length(text);
	for (int i = 0; i < KEPT; i++) if (kept[i].text != NULL && (kept[i].text == text || (length(kept[i].text) == n && memcmp(chars(kept[i].text), chars(text), n * 2) == 0))) return kept[i].value;
	T* value = parse(text, NULL);
	if (value == NULL) return value;
	auto& k = kept[next++ % KEPT];
	if (k.text != NULL) { il2cpp_gchandle_free(k.handles[0]); il2cpp_gchandle_free(k.handles[1]); }
	k.text = text; k.value = value;
	k.handles[0] = il2cpp_gchandle_new((Il2CppObject*)text, false);
	k.handles[1] = il2cpp_gchandle_new((Il2CppObject*)value, false);
	return value;
}

// Al montar una lista, cada celda sacaba del mismo JSON la columna entera de una clave: 28 celdas por unas quinientas canciones. Se guarda
// la columna solo mientras dura el fotograma, así que un cambio posterior en los datos no se puede perder.
struct Column { void* array; String_t* key; uint32_t frame, handles[3]; Il2CppArray* values; };
struct ColumnList { Il2CppObject head; Il2CppArray* items; int32_t size, version; };
inline Column* column() { static Column kept; return &kept; }
inline Il2CppObject** cells(Il2CppArray* a) { return (Il2CppObject**)((char*)a + il2cpp_array_object_header_size()); }
inline void copy_cells(Il2CppArray* to, Il2CppArray* from, int32_t n) { for (int32_t i = 0; i < n; i++) il2cpp_gc_wbarrier_set_field((Il2CppObject*)to, (void**)&cells(to)[i], cells(from)[i]); }
inline bool column_get(void* array, String_t* key, void* list, int32_t n)
{
	Column* k = column(); ColumnList* to = (ColumnList*)list;
	if (k->values == NULL || n == 0 || !muse_is_main_thread() || k->array != array || k->frame != muse_fast_frame() || (int32_t)il2cpp_array_length(k->values) != n || to->size != n) return false;
	if (length(k->key) != length(key) || memcmp(chars(k->key), chars(key), length(key) * 2) != 0) return false;
	copy_cells(to->items, k->values, n);
	return true;
}
inline void column_keep(void* array, String_t* key, void* list)
{
	Column* k = column(); ColumnList* from = (ColumnList*)list;
	if (!muse_is_main_thread() || from->size == 0 || (k->array == array && k->frame == muse_fast_frame() && k->key == key)) return;
	Il2CppArray* values = il2cpp_array_new_specific(il2cpp_object_get_class((Il2CppObject*)from->items), from->size);
	copy_cells(values, from->items, from->size);
	for (int i = 0; i < 3; i++) if (k->handles[i] != 0) il2cpp_gchandle_free(k->handles[i]);
	k->array = array; k->key = key; k->values = values; k->frame = muse_fast_frame();
	void* const all[] = { array, key, values };
	for (int i = 0; i < 3; i++) k->handles[i] = il2cpp_gchandle_new((Il2CppObject*)all[i], false);
}

// Cada celda preguntaba qué recursos hay en una carpeta, y para eso se comparaba la ruta con la de todos los del juego. Se recuerda la
// respuesta de las últimas carpetas, también si no hay ninguno (las celdas de los discos); deja de valer si el diccionario cambia. Quien pregunta recibe siempre una lista suya.
struct Names { void* catalog; int32_t version, count; String_t* path; void* type; Il2CppArray* values; int32_t size; uint32_t handles[4]; };
inline Names* names(int i) { static Names kept[8]; return &kept[i]; }
inline Names* names_find(void* catalog, int32_t version, int32_t count, String_t* path, void* type)
{
	if (path == NULL || !muse_is_main_thread()) return NULL;
	for (int i = 0; i < 8; i++)
	{
		Names* k = names(i);
		if (k->values != NULL && k->catalog == catalog && k->version == version && k->count == count && k->type == type && length(k->path) == length(path)
			&& memcmp(chars(k->path), chars(path), length(path) * 2) == 0) return k;
	}
	return NULL;
}
inline bool names_get(void* catalog, int32_t version, int32_t count, String_t* path, void* type, void* list)
{
	const Names* k = names_find(catalog, version, count, path, type); ColumnList* to = (ColumnList*)list;
	if (k == NULL) return false;
	Il2CppArray* items = il2cpp_array_new_specific(il2cpp_object_get_class((Il2CppObject*)k->values), k->size);
	copy_cells(items, k->values, k->size);
	il2cpp_gc_wbarrier_set_field((Il2CppObject*)to, (void**)&to->items, items);
	to->size = k->size; to->version++;
	return true;
}
inline void names_keep(void* catalog, int32_t version, int32_t count, String_t* path, void* type, void* list)
{
	static uint32_t next;
	ColumnList* from = (ColumnList*)list;
	if (path == NULL || from->items == NULL || !muse_is_main_thread() || names_find(catalog, version, count, path, type) != NULL) return;
	Il2CppArray* values = il2cpp_array_new_specific(il2cpp_object_get_class((Il2CppObject*)from->items), from->size);
	copy_cells(values, from->items, from->size);
	Names* k = names(next++ % 8);
	for (int i = 0; i < 4; i++) if (k->handles[i] != 0) il2cpp_gchandle_free(k->handles[i]);
	k->catalog = catalog; k->version = version; k->count = count; k->path = path; k->type = type; k->values = values; k->size = from->size;
	void* const all[] = { catalog, path, type, values };
	for (int i = 0; i < 4; i++) k->handles[i] = all[i] != NULL ? il2cpp_gchandle_new((Il2CppObject*)all[i], false) : 0;
}

// La colección copia unas cien veces la misma marca apagada, y el filtro una celda por canción y tres objetos por álbum: entre una copia y la
// siguiente no corre código que pueda cambiar los modelos, así que cada uno se prepara una vez.
struct SameSource
{
	int scope;
	SameSource() : scope(muse_sent_begin()) {}
	~SameSource() { muse_sent_end(scope); }
	void done() { muse_sent_end(scope); scope = 0; }
};

// La reflexión comprueba en cada campo leído o escrito que su clase no sea genérica abierta, y para eso pedía la lista de sus tipos. Solo se
// recuerdan las que ya se vio que están cerradas; de una clase a otra no cambia nunca. Una palabra por fila: vale en cualquier hilo.
inline const void** closed_slot(const void* type) { static const void* known[256]; return &known[((uintptr_t)type >> 4) & 255]; }
inline bool type_closed(void* type) { const void* t = ((Il2CppReflectionType*)type)->type; return __atomic_load_n(closed_slot(t), __ATOMIC_RELAXED) == t; }
inline void type_closed_keep(void* type) { const void* t = ((Il2CppReflectionType*)type)->type; __atomic_store_n(closed_slot(t), t, __ATOMIC_RELAXED); }

// Las casillas de la colección preguntan con fórmulas Find(a,b,'clave'): el dato de esa clave en el elemento b de la lista a. Devuelve la
// clave, o NULL si la fórmula es otra o no es de solo letras; entonces la resuelve el intérprete de siempre.
inline String_t* find_key(String_t* formula)
{
	enum { KEYS = 32 };
	static String_t* keys[KEYS];
	static int used;
	if (formula == NULL || !muse_is_main_thread()) return NULL;
	const uint16_t* c = chars(formula); const int32_t n = length(formula);
	const char* const shape = "Find(a,b,'";
	int32_t at = 0;
	for (const char* s = shape; *s != 0; s++)
	{
		while (s != shape && s > shape + 4 && at < n && c[at] == ' ') at++;
		if (at >= n || c[at++] != (uint16_t)*s) return NULL;
	}
	const int32_t from = at;
	while (at < n && ((c[at] >= 'a' && c[at] <= 'z') || (c[at] >= 'A' && c[at] <= 'Z'))) at++;
	const int32_t size = at - from;
	if (size == 0 || at >= n || c[at++] != '\'') return NULL;
	while (at < n && c[at] == ' ') at++;
	if (at != n - 1 || c[at] != ')') return NULL;
	for (int i = 0; i < used; i++) if (length(keys[i]) == size && memcmp(chars(keys[i]), c + from, (size_t)size * 2) == 0) return keys[i];
	if (used == KEYS) return NULL;
	String_t* key = (String_t*)il2cpp_string_new_utf16((const Il2CppChar*)(c + from), size);
	il2cpp_gchandle_new((Il2CppObject*)key, false);
	return keys[used++] = key;
}
// 1: el elemento está en *item. 0: el índice se sale, que daba una excepción y NULL. -1: no es una List<T> de objetos con un entero.
inline int find_item(void* list, void* index, RuntimeObject** item)
{
	if (list == NULL || index == NULL) return -1;
	Il2CppClass *k = il2cpp_object_get_class((Il2CppObject*)list), *i = il2cpp_object_get_class((Il2CppObject*)index);
	if (strcmp(il2cpp_class_get_name(k), "List`1") != 0 || strcmp(il2cpp_class_get_namespace(k), "System.Collections.Generic") != 0) return -1;
	if (strcmp(il2cpp_class_get_name(i), "Int32") != 0 || strcmp(il2cpp_class_get_namespace(i), "System") != 0) return -1;
	const ColumnList* l = (const ColumnList*)list;
	if (l->items == NULL || il2cpp_class_is_valuetype(il2cpp_class_get_element_class(il2cpp_object_get_class((Il2CppObject*)l->items)))) return -1;
	const int32_t at = *(const int32_t*)il2cpp_object_unbox((Il2CppObject*)index);
	if ((uint32_t)at >= (uint32_t)l->size) return 0;
	*item = (RuntimeObject*)cells(l->items)[at];
	return 1;
}

// Cada elemento de la interfaz pasaba su geometría por una malla compartida, canal a canal, y se volvía a leer de ella.
template<class R, class V> bool send_mesh(R* renderer, V* v)
{
	Il2CppObject* const lists[8] = { (Il2CppObject*)v->get_m_Positions_0(), (Il2CppObject*)v->get_m_Colors_1(), (Il2CppObject*)v->get_m_Uv0S_2(), (Il2CppObject*)v->get_m_Uv1S_3(),
		(Il2CppObject*)v->get_m_Uv2S_4(), (Il2CppObject*)v->get_m_Uv3S_5(), (Il2CppObject*)v->get_m_Normals_6(), (Il2CppObject*)v->get_m_Tangents_7() };
	return muse_canvas_renderer_set_lists((Il2CppObject*)renderer, lists, (Il2CppObject*)v->get_m_Indices_8());
}

inline bool simple(String_t* pattern) { return pattern != NULL && simple(chars(pattern), length(pattern)); }
inline bool match(String_t* pattern, String_t* text) { return match(chars(pattern), length(pattern), chars(text), length(text)); }
// Para finales de solo letras y un punto, que ningún idioma compara de otra manera.
inline bool ends(String_t* text, String_t* end) { const int32_t n = length(end), at = length(text) - n; return at >= 0 && memcmp(chars(text) + at, chars(end), (size_t)n * 2) == 0; }

// Comparar según el idioma recorre tablas para cada letra. Con letras, cifras y estos signos, que ningún idioma de los admitidos une ni
// pasa por alto, da lo mismo que comparar uno a uno. Resultado: 0 no, 1 sí, -1 hay otros signos y lo decide la función de siempre.
inline bool common(uint16_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '/' || c == ' '; }
inline bool common(String_t* culture)
{
	if (culture == NULL) return false;
	const uint16_t* n = chars(culture);
	const int32_t size = length(culture);
	return size == 0 || (size >= 2 && ((n[0] == 'e' && (n[1] == 'n' || n[1] == 's')) || (n[0] == 'z' && n[1] == 'h') || (n[0] == 'j' && n[1] == 'a') || (n[0] == 'k' && n[1] == 'o')));
}
inline int32_t compare(String_t* text, String_t* part, String_t* culture, bool at_end)
{
	if (text == NULL || part == NULL || !common(culture)) return -1;
	const uint16_t *t = chars(text), *p = chars(part);
	const int32_t n = length(text), m = length(part);
	for (int32_t i = 0; i < m; i++) if (!common(p[i])) return -1;
	for (int32_t i = 0; i < m; i++)
	{
		if (i >= n) return 0;
		const uint16_t a = at_end ? t[n - 1 - i] : t[i], b = at_end ? p[m - 1 - i] : p[i];
		if (!common(a)) return -1;
		if (a != b)
		{
			// Una marca que siga a la letra podría cambiarla: se mira también la vecina.
			const int32_t next = at_end ? n - i : i + 1;
			return next < n && !common(t[next]) ? -1 : 0;
		}
	}
	return n > m && !common(at_end ? t[n - m - 1] : t[m]) ? -1 : 1;
}

// El catálogo de recursos ocupa 6 MB y se leía en trozos de 4 KB. Un archivo ASCII se lee en tramos grandes; con cualquier otro, o si algo
// falla, decide la función de siempre. Una marca de orden de bytes lleva siempre algún byte alto, así que también va por ella.
inline String_t* read_text(String_t* path, String_t* (*slow)(String_t*, const RuntimeMethod*))
{
	char name[512];
	const int32_t n = path != NULL ? length(path) : 0;
	if (n == 0 || n >= (int32_t)sizeof(name)) return slow(path, NULL);
	for (int32_t i = 0; i < n; i++)
	{
		const uint16_t c = chars(path)[i];
		if (c == 0 || c >= 0x80) return slow(path, NULL);
		name[i] = (char)c;
	}
	name[n] = 0;
	const int fd = ::open(name, O_RDONLY);
	if (fd < 0) return slow(path, NULL);
	struct stat st;
	int32_t size = 0, at = 0;
	if (::fstat(fd, &st) == 0 && st.st_size > 0 && st.st_size < (64 << 20)) size = (int32_t)st.st_size;
	char* data = size != 0 ? (char*)malloc(size) : NULL;
	bool good = data != NULL;
	while (good && at < size)
	{
		const int32_t left = size - at;
		const int32_t got = (int32_t)::read(fd, data + at, left < (256 << 10) ? left : 256 << 10);
		if (got <= 0) { good = false; break; }
		for (int32_t i = 0; i < got && good; i++) good = (signed char)data[at + i] >= 0;
		at += got;
	}
	::close(fd);
	String_t* text = good ? (String_t*)il2cpp_string_new_len(data, (uint32_t)size) : NULL;
	free(data);
	return text != NULL ? text : slow(path, NULL);
}

// El catálogo repite el mismo tipo en miles de entradas y cada una lo buscaba por su nombre. Solo hilo principal.
struct KnownType { String_t *assembly, *name; Type_t* type; uint32_t handles[3]; };
inline KnownType& last_type() { static KnownType k; return k; }
inline bool same(String_t* a, String_t* b) { return a != NULL && b != NULL && length(a) == length(b) && memcmp(chars(a), chars(b), (size_t)length(a) * 2) == 0; }
inline Type_t* known_type(String_t* assembly, String_t* name)
{
	const KnownType& k = last_type();
	return k.type != NULL && same(k.name, name) && same(k.assembly, assembly) ? k.type : NULL;
}
inline Type_t* keep_type(String_t* assembly, String_t* name, Type_t* type)
{
	if (type == NULL) return type;
	KnownType& k = last_type();
	if (k.type != NULL) for (int i = 0; i < 3; i++) il2cpp_gchandle_free(k.handles[i]);
	k.assembly = assembly; k.name = name; k.type = type;
	void* const all[] = { assembly, name, type };
	for (int i = 0; i < 3; i++) k.handles[i] = il2cpp_gchandle_new((Il2CppObject*)all[i], false);
	return type;
}

// Prueba (-DMUSE_FAST_CHECK): se hacen las dos comparaciones y se cuentan las que no coinciden.
#ifdef MUSE_FAST_CHECK
}
bool muse_is_main_thread();
void muse_fast_checked(int quick, int slow, const uint16_t* text, int n, const uint16_t* part, int m);
namespace muse_fast
{
#define MUSE_FAST_BOTH(call, quick, text, part) { static bool inside; if (!muse_is_main_thread() || inside) quick = -1; else if (quick >= 0) { inside = true; const bool slow = call; inside = false; \
	muse_fast_checked(quick, slow, muse_fast::chars(text), muse_fast::length(text), muse_fast::chars(part), muse_fast::length(part)); } }
#else
#define MUSE_FAST_BOTH(call, quick, text, part)
#endif

// ---- Pila de paneles del juego: quita la entrada de un aviso que se apila y no trae ningún botón que la quite. Se busca desde arriba,
// porque las dos pilas no van siempre a la par. Con la entrada apagada hay un 0 encima.
struct List { Il2CppObject head; Il2CppArray* items; int32_t size, version; };
inline bool orphan(void* close, void* close_all) { return (close == NULL || ((List*)close)->size == 0) && (close_all == NULL || ((List*)close_all)->size == 0); }
template<class T> bool take_out(void* stack, T value, int32_t skip)
{
	List* s = (List*)stack;
	if (s == NULL || s->items == NULL) return false;
	T* at = (T*)((char*)s->items + il2cpp_array_object_header_size());
	int32_t i = s->size - 1 - skip;
	while (i >= 0 && at[i] != value) i--;
	if (i < 0) return false;
	for (; i + 1 < s->size; i++) at[i] = at[i + 1];
	at[--s->size] = T();
	s->version++;
	return true;
}
inline void close_panel(void* panels, void* managers, bool enabled, int32_t panel, void* self) { if (take_out<int32_t>(panels, panel, enabled ? 0 : 1)) take_out<void*>(managers, self, 0); }
// La lista de canciones (panel 2) abre el cartel de la primera visita (8 y el bit 32 de los avisos) antes de apuntarse ella, y el cartel quedaba
// debajo, sin oír el mando. raise_tips lo deja encima cada vez que la lista se apunta; under_tips dice que la entrada a quitar no es la de arriba.
inline bool under_tips(void* panels, bool enabled, int32_t panel)
{
	const List* s = (const List*)panels; const int32_t top = s->size - (enabled ? 1 : 2);
	return panel == 2 && top >= 1 && ((const int32_t*)((const char*)s->items + il2cpp_array_object_header_size()))[top] == 40;
}
inline void raise_tips(void* panels, void* managers, bool enabled, int32_t panel, void* self)
{
	List* p = (List*)panels; List* m = (List*)managers; const int32_t top = p->size - (enabled ? 1 : 2);
	if (panel != 2 || top < 1 || m->size < 2) return;
	int32_t* id = (int32_t*)((char*)p->items + il2cpp_array_object_header_size());
	void** who = (void**)((char*)m->items + il2cpp_array_object_header_size()) + m->size - 2;
	if (id[top] != 2 || id[top - 1] != 40 || who[1] != self) return;
	id[top] = 40; id[top - 1] = 2; who[1] = who[0]; who[0] = self;
	p->version++; m->version++;
}
// ---- Consultas de los menús (edits/18-menu-queries.json). Cada casilla evalúa sus fórmulas al encenderse, y cada fórmula partía un texto, buscaba un miembro
// por su nombre o volvía a leer el JSON de cada propiedad para saber cómo se llama. Lo buscado no cambia, así que se guarda lo último de cada
// texto. Nadie escribe en lo guardado. Solo hilo principal: en otro no se encuentra nada y se hace lo de siempre.
struct Lookup { void* type; String_t* text; uint32_t hash; void *first, *second; uint32_t handles[4]; };
inline Lookup* lookup(void* type, String_t* text)
{
	enum { ROWS = 256 };                       // de dos en dos: con choque se tira la más vieja
	static Lookup table[ROWS];
	if (text == NULL || !muse_is_main_thread()) return NULL;
	const uint16_t* c = chars(text); const int32_t n = length(text);
	uint32_t h = 2166136261u ^ (uint32_t)n;
	for (int32_t i = 0; i < n; i++) h = (h ^ c[i]) * 16777619u;
	h = (h ^ (uint32_t)(uintptr_t)type >> 4) * 16777619u; h ^= h >> 15;
	Lookup* row = &table[h & (ROWS - 2)];
	for (int i = 0; i < 2; i++) if (row[i].text != NULL && row[i].hash == h && row[i].type == type && same(row[i].text, text)) return &row[i];
	const Lookup old = row[1]; row[1] = row[0];
	if (old.text != NULL) for (int i = 0; i < 4; i++) if (old.handles[i] != 0) il2cpp_gchandle_free(old.handles[i]);
	memset(&row[0], 0, sizeof row[0]);
	row[0].type = type; row[0].hash = h;       // sin texto todavía: no vale hasta lookup_keep
	return &row[0];
}
inline void lookup_keep(Lookup* k, void* type, String_t* text, void* first, void* second)
{
	// Entre la búsqueda y esto corre código del juego: si la fila ya es de otro, no se guarda.
	if (k == NULL || k->text != NULL || k->type != type || first == NULL) return;
	k->text = text; k->first = first; k->second = second;
	void* const all[] = { type, text, first, second };
	for (int i = 0; i < 4; i++) k->handles[i] = all[i] != NULL ? il2cpp_gchandle_new((Il2CppObject*)all[i], false) : 0;
}

inline bool is_class(void* object, const char* name)
{
	Il2CppClass* k = object != NULL ? il2cpp_object_get_class((Il2CppObject*)object) : NULL;
	return k != NULL && strcmp(il2cpp_class_get_name(k), name) == 0 && strcmp(il2cpp_class_get_namespace(k), "Newtonsoft.Json.Linq") == 0;
}

// Lo que sigue a la última aparición de la letra, o el texto entero si no está. Se partía el texto en todos sus trozos para quedarse con uno.
inline String_t* last_after(String_t* text, uint16_t letter)
{
	const uint16_t* c = chars(text); const int32_t n = length(text);
	int32_t i = n;
	while (i > 0 && c[i - 1] != letter) i--;
	return i == 0 ? text : (String_t*)il2cpp_string_new_utf16((const Il2CppChar*)(c + i), n - i);
}

// ---- Nota doble (edits/13-double-notes.json): si la pareja aún no se ha encendido no hay animación en marcha ni instante que copiarle, y la
// de esta nota se lanza desde el principio. Devuelve si lo ha hecho.
template<class Pair, class Note, class Track> bool start_alone(Pair* pair, Note* note, String_t* action, void (*play)(String_t*, int32_t, float, bool, const RuntimeMethod*), Track current)
{
	if (pair->get_m_SkeletonAnimation_8() != NULL)
	{
		auto* state = pair->get_m_SkeletonAnimation_8()->get_state_44();
		if (state != NULL && current(state, 0, NULL) != NULL) return false;
	}
	play(action, note->get_address_of_m_MusicData_20()->get_doubleIdx_5(), 0.0f, true, NULL);
	return true;
}
}
