// Teclado de la consola para los campos de texto. Un campo de Unity pide el modo de escritura (Input.imeCompositionMode) al
// activarse; con eso y una pulsación de A se abre el teclado del sistema. Lo escrito se entrega como sucesos de teclado,
// igual que en Windows: el campo aplica sus reglas y avisa al juego él mismo. Cancelar equivale a Escape.
#include "player.h"
#include "muse_object.h"
#include "xsdk/system.h"
#include "xsdk/xam.h"
#include "il2cpp-class-internals.h"

const char* muse_keyboard_answer;

namespace
{
enum { MOST = 256, QUEUE = MOST + 3, CANCELLED = 1223, ACCESS_DENIED = 5, LANGUAGE_SPANISH = 5, RETRY_US = 1000000 };
enum { KEY_DOWN = 4, EXECUTE_COMMAND = 14, KEY_BACKSPACE = 8, KEY_RETURN = 13, KEY_ESCAPE = 27 };      // EventType y KeyCode

enum State { CLOSED, OPENING, OPEN };
State state;
uint32_t pad;
int asked_by = -1;                                       // mando que pulsó A y cuya pulsación aún no se ha gastado
int loose;                                               // fotogramas desde que se soltó
bool was_writing;
int64_t since;

// Estático: el sistema lee y escribe aquí mientras la ventana está abierta.
XAM_OVERLAPPED call;
uint16_t initial[MOST + 1], text[MOST + 1], title[64], hint[64];
uint32_t capacity;

KeyboardEvent queue[QUEUE];
uint32_t queued, taken;

void add(int32_t type, int32_t key, uint16_t character, const char* command)
{
	if (queued == QUEUE) return;
	const KeyboardEvent e = { type, key, character, command };
	queue[queued++] = e;
}

void widen(uint16_t* out, uint32_t size, const char* utf8)
{
	Il2CppString* s = muse_string_new(utf8);
	const uint32_t n = (uint32_t)il2cpp_string_length(s) < size - 1 ? (uint32_t)il2cpp_string_length(s) : size - 1;
	memcpy(out, il2cpp_string_chars(s), n * sizeof(uint16_t));
	out[n] = 0;
}

// Lo que ya dice el campo que escucha y cuánto admite. Sirve para InputField y para TMP_InputField, que nombran igual lo suyo.
// El modo de escritura no basta: un campo que se cierra sin poder usarse lo deja puesto.
struct Field { Il2CppString* text; int32_t limit; bool found; };
bool listening(MuseObject* object, void* user)
{
	const MuseMonoBehaviour* b = (const MuseMonoBehaviour*)object;
	if (b->game_object == NULL || !b->game_object->active_in_hierarchy || b->script == NULL) return true;
	Il2CppClass* k = b->script->klass;
	while (k != NULL && strcmp(k->name, "InputField") != 0 && strcmp(k->name, "TMP_InputField") != 0) k = k->parent;
	Il2CppObject* o = k != NULL ? muse_managed(object) : NULL;
	if (o == NULL) return true;
	FieldInfo *active = il2cpp_class_get_field_from_name(k, "m_AllowInput"), *value = il2cpp_class_get_field_from_name(k, "m_Text"), *limit = il2cpp_class_get_field_from_name(k, "m_CharacterLimit");
	bool on = false;
	if (active != NULL) il2cpp_field_get_value(o, active, &on);
	if (!on) return true;
	Field* f = (Field*)user;
	f->found = true;
	if (value != NULL) il2cpp_field_get_value(o, value, &f->text);
	if (limit != NULL) il2cpp_field_get_value(o, limit, &f->limit);
	return false;
}

Field find_field()
{
	Field f = { NULL, 0, false };
	muse_object_each(114, listening, &f);
	return f;
}

bool prepare()
{
	const Field f = find_field();
	if (!f.found) return false;
	// Un texto que no cabe entero volvería cortado.
	if (muse_keyboard_answer == NULL && f.text != NULL && il2cpp_string_length(f.text) > MOST) { MUSE_LOG("teclado: el campo ya tiene demasiado texto"); return false; }
	capacity = f.limit > 0 && f.limit < MOST ? (uint32_t)f.limit : (uint32_t)MOST;
	memset(initial, 0, sizeof(initial));
	memset(text, 0, sizeof(text));
	if (muse_keyboard_answer != NULL) widen(initial, capacity + 1, muse_keyboard_answer);
	else if (f.text != NULL)
	{
		const uint32_t n = (uint32_t)il2cpp_string_length(f.text);
		memcpy(initial, il2cpp_string_chars(f.text), (n < capacity ? n : capacity) * sizeof(uint16_t));
	}
	widen(title, 64, &muse_game != NULL && muse_game.title != NULL ? muse_game.title : "muse360");
	widen(hint, 64, xsdk_system_language() == LANGUAGE_SPANISH ? "Escribe el texto." : "Enter the text.");
	return true;
}

void deliver()
{
	uint32_t n = 0;
	while (n < capacity && text[n] != 0) n++;
	add(EXECUTE_COMMAND, 0, 0, "SelectAll");
	add(KEY_DOWN, KEY_BACKSPACE, 0, "");
	for (uint32_t i = 0; i < n; i++) add(KEY_DOWN, 0, text[i], "");
	add(KEY_DOWN, KEY_RETURN, 0, "");
	MUSE_LOG("teclado: %u letras", (unsigned)n);
}

void finish(uint32_t result, bool writing)
{
	state = CLOSED;
	const bool cancelled = result != ERROR_SUCCESS || (call.extended_error & 0xFFFF) == CANCELLED;
	if (cancelled) MUSE_LOG("teclado: cerrado sin escribir (0x%X, 0x%X)", (unsigned)result, (unsigned)call.extended_error);
	queued = taken = 0;
	if (!writing || !find_field().found) return;
	if (cancelled) add(KEY_DOWN, KEY_ESCAPE, 0, ""); else deliver();
}

void open()
{
	const uint32_t r = xsdk_xam_keyboard(pad, title, hint, initial, text, capacity + 1, &call);
	if (r == ERROR_IO_PENDING) { state = OPEN; MUSE_LOG("teclado: abierto"); return; }
	if (r == ERROR_SUCCESS || r == CANCELLED) { finish(r, true); return; }
	// Otra ventana sin cerrar del todo: se repite en el fotograma siguiente, durante un momento.
	if (r == ACCESS_DENIED && muse_time_us() - since < RETRY_US) return;
	MUSE_LOG("teclado: no se abre (0x%X)", (unsigned)r);
	state = CLOSED;
}
}

bool keyboard_update(bool writing, int pressed_by, uint32_t held)
{
	if (!writing) queued = taken = 0;                    // el campo se cerró sin recoger lo que quedaba
	if (was_writing && !writing) asked_by = -1;          // esa pulsación salió del campo
	switch (state)
	{
	case CLOSED:
		// Se decide un fotograma después de la pulsación: así cuenta la que activa el campo y no la que sale de él. Un clic del
		// puntero lo activa al soltar, así que la pulsación vale hasta el fotograma siguiente a ese.
		if (writing && asked_by >= 0 && taken == queued)
		{
			pad = (uint32_t)asked_by;
			asked_by = -1;
			since = muse_time_us();
			if (prepare()) { state = OPENING; open(); } else writing = find_field().found;
		}
		else if (asked_by >= 0 && (held & 1u << asked_by) != 0) loose = 0;
		else if (++loose > 1) asked_by = -1;
		break;
	case OPENING:
		if (writing) open(); else state = CLOSED;
		break;
	case OPEN:
	{
		const uint32_t r = xsdk_xam_wait(&call, 0, NULL);
		if (r != ERROR_IO_INCOMPLETE) finish(r, writing);
		break;
	}
	}
	if (state != CLOSED) asked_by = -1; else if (pressed_by >= 0) { asked_by = pressed_by; loose = 0; }
	was_writing = writing;
	return writing;
}

const KeyboardEvent* keyboard_next() { return taken < queued ? &queue[taken++] : NULL; }
