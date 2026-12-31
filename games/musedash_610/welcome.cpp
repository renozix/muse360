// La pantalla de bienvenida tiene dos pasos, cada uno con un botón transparente a pantalla completa: el de la cuenta, que pregunta
// al servidor y sigue aunque no conteste, y el que carga el juego. Los dos se pulsan con A o Start por el mismo camino que un clic:
// Button.Press, que comprueba si está activo y admite pulsaciones y avisa al juego. La primera vez, antes de pasar se piden perfil y
// lugar de guardado, como en los demás juegos de la consola.
#include "musedash.h"
#include "player/player.h"
#include "player/save.h"
#include "muse_scene.h"
#include "muse_script.h"

namespace
{
enum Asking { NOT_ASKING, WANTED, OPEN, READING };       // WANTED: falta que se suelte el botón
Asking asking;
bool ask_first, can_save;

// Lo que se busca aquí viene en los datos de una escena y no se clona, y el que sigue vivo al cambiar de escena no se destruye. Recorrer todos los guiones en cada pulsación costaba de 7 a 12 ms
// en la consola, y machacando un botón se perdía un fotograma tras otro: se recorren una vez por escena cargada y se apuntan los suyos.
struct Marked
{
	enum { ROOM = 8 };
	MuseId ids[ROOM];
	uint32_t count;
	void add(MuseId id) { if (count < ROOM) ids[count++] = id; }
};
// Guiones AccountCanvas y WelcomeBtnLogin, y de las ventanas de cuentas los lectores que solo oyen la tecla Escape.
Marked canvases, logins, exits;
Il2CppClass *canvas_class, *login_class, *reader_class;

bool only_escape(MuseMonoBehaviour* b)
{
	static FieldInfo* field;
	const MuseTransform* top = b->game_object->transform;
	while (top != NULL && top->parent != NULL) top = top->parent;
	if (top == NULL || strcmp(muse_object_name(top->game_object), "MDAccountCanvas")) return false;
	if (field == NULL && (field = il2cpp_class_get_field_from_name(reader_class, "buttonName")) == NULL) return false;
	Il2CppString* text = NULL;
	char name[16] = "";
	il2cpp_field_get_value(muse_managed(b), field, &text);
	if (text != NULL) muse_string_utf8(text, name, sizeof(name));
	return strcmp(name, "Esc") == 0;
}
void mark()
{
	static uint32_t scenes = 0xFFFFFFFFu;
	if (scenes == muse_scene_loads) return;
	scenes = muse_scene_loads;
	canvases.count = logins.count = exits.count = 0;
	if (canvas_class == NULL) canvas_class = muse_script_find("Assembly-CSharp", "", "AccountCanvas");
	if (login_class == NULL) login_class = muse_script_find("Assembly-CSharp", "", "WelcomeBtnLogin");
	if (reader_class == NULL) reader_class = muse_script_find("Assembly-CSharp", "Assets.Scripts.PeroTools.UI", "InputKeyBinding");
	muse_object_each(114, [](MuseObject* object, void*) {
		MuseMonoBehaviour* b = (MuseMonoBehaviour*)object;
		if (b->script == NULL || b->script->klass == NULL || b->game_object == NULL) return true;
		if (b->script->klass == canvas_class) canvases.add(b->id);
		else if (b->script->klass == login_class) logins.add(b->id);
		else if (b->script->klass == reader_class && only_escape(b)) exits.add(b->id);
		return true;
	}, NULL);
}

// El primero de los apuntados que siga vivo y a la vista.
MuseMonoBehaviour* in_sight(const Marked& list, bool enabled)
{
	mark();
	for (uint32_t i = 0; i < list.count; i++)
	{
		MuseMonoBehaviour* b = muse_ref<MuseMonoBehaviour>(list.ids[i]);
		if (b != NULL && b->script != NULL && (b->enabled || !enabled) && b->game_object != NULL && b->game_object->active_in_hierarchy) return b;
	}
	return NULL;
}

MuseMonoBehaviour* component_named(const MuseGameObject* go, Il2CppClass* klass)
{
	for (uint32_t i = 0; go != NULL && klass != NULL && i < go->components.count; i++)
	{
		MuseMonoBehaviour* b = (MuseMonoBehaviour*)go->components[i];
		if (b->type->class_id == 114 && b->script != NULL && b->script->klass != NULL && il2cpp_class_is_assignable_from(klass, b->script->klass)) return b;
	}
	return NULL;
}
Il2CppClass* button_class()
{
	static Il2CppClass* k;
	if (k == NULL) k = muse_script_find("UnityEngine.UI", "UnityEngine.UI", "Button");
	return k;
}
// Lo que contesta el guion a una pregunta de sí o no; sí, si no la tiene o falla.
bool says(MuseMonoBehaviour* script, const char* question)
{
	const MethodInfo* m = script != NULL ? il2cpp_class_get_method_from_name(script->script->klass, question, 0) : NULL;
	Il2CppException* thrown = NULL;
	Il2CppObject* r = m != NULL ? il2cpp_runtime_invoke(m, muse_managed(script), NULL, &thrown) : NULL;
	return r == NULL || thrown != NULL || *(bool*)il2cpp_object_unbox(r);
}
// El juego solo deja oír el mando al panel de encima de su pila: con un aviso delante, la bienvenida no se puede pasar.
bool on_top(MuseMonoBehaviour* reader) { return says(reader, "get_IsOnCurrentPanel"); }

// El botón que pasa la bienvenida, si está a la vista y se puede pulsar: el de la cuenta o, cuando ese se ha ido, el que carga el juego.
Il2CppObject* welcome_button()
{
	static FieldInfo* field;
	MuseMonoBehaviour* native = NULL;
	if (MuseMonoBehaviour* found = in_sight(canvases, false))
	{
		if (field == NULL && (field = il2cpp_class_get_field_from_name(canvas_class, "m_BtnLogin")) == NULL) { muse_warn_once("la bienvenida ha cambiado; se pasa con el puntero", NULL); return NULL; }
		Il2CppObject* button = NULL;
		il2cpp_field_get_value(muse_managed(found), field, &button);
		native = (MuseMonoBehaviour*)muse_native(button);
		if (native != NULL && (native->game_object == NULL || !native->game_object->active_in_hierarchy)) native = NULL;
	}
	if (native == NULL)
	{
		// Este lo enciende el primero; hasta entonces no admite pulsaciones.
		const MuseMonoBehaviour* found = in_sight(logins, true);
		native = found != NULL ? component_named(found->game_object, button_class()) : NULL;
	}
	if (native == NULL || native->script == NULL || !native->enabled || !says(native, "IsInteractable") || !on_top(component_named(native->game_object, reader_class))) return NULL;
	return muse_managed(native);
}

// Los dos botones traen además un lector que los pulsa con cualquier tecla del mando. Mientras falte la pregunta no debe oír nada.
void hush(bool on)
{
	static MuseId quiet;
	if (!on)
	{
		if (MuseMonoBehaviour* b = muse_ref<MuseMonoBehaviour>(quiet)) muse_behaviour_set_enabled(b, true);
		quiet = 0;
		return;
	}
	const MuseBehaviour* button = (const MuseBehaviour*)muse_native(welcome_button());
	MuseMonoBehaviour* reader = button != NULL ? component_named(button->game_object, reader_class) : NULL;
	if (reader == NULL || !reader->enabled) return;
	quiet = reader->id;
	muse_behaviour_set_enabled(reader, false);
}

Il2CppObject* instance_of(const char* space, const char* name)
{
	Il2CppClass* k = muse_script_find("Assembly-CSharp", space, name);
	const MethodInfo* get = k != NULL ? il2cpp_class_get_method_from_name(k, "get_instance", 0) : NULL;
	Il2CppException* thrown = NULL;
	Il2CppObject* o = get != NULL ? il2cpp_runtime_invoke(get, NULL, NULL, &thrown) : NULL;
	if (o == NULL || thrown != NULL) { MUSE_LOG("error: no hay %s", name); return NULL; }
	return o;
}

// Los mismos pasos que da el juego cuando trae una partida de otro sitio: leer los datos otra vez de las preferencias, que empieza por
// dejarlos en su estado inicial, y que quien guardaba algo sacado de ellos lo vuelva a sacar.
void load_again()
{
	const int64_t begin = muse_time_us();
	Il2CppObject* data = instance_of("Assets.Scripts.PeroTools.Nice.Datas", "DataManager");
	if (data == NULL) return;
	muse_invoke_named(data, il2cpp_object_get_class(data), "Init", "partida elegida");
	if (Il2CppObject* accounts = instance_of("Account", "GameAccountSystem")) muse_invoke_named(accounts, il2cpp_object_get_class(accounts), "RefreshDatas", "partida elegida");
	MUSE_LOG("partida: el juego la ha vuelto a cargar en %d ms", (int)((muse_time_us() - begin) / 1000));
}

void pass(Il2CppObject* button) { if (button != NULL) muse_invoke_named(button, il2cpp_object_get_class(button), "Press", "bienvenida"); }
}

// Hay decenas de portadas y el juego enseña la que toca: para ver en una prueba la que hace falta se le cambia el índice. El que se pide
// no se comprueba, porque aquí no se sabe cuántas hay.
int32_t test_welcome = -1;
int32_t muse_test_welcome(int32_t index)
{
	if (test_welcome < 0) return index;
	static bool told;
	if (!told) MUSE_LOG("prueba: portada %d en vez de la %d", (int)test_welcome, (int)index);
	told = true;
	return test_welcome;
}

void welcome_ask(bool on) { ask_first = on; }
bool welcome_waiting() { return ask_first && asking == NOT_ASKING && welcome_button() != NULL; }
bool welcome_busy() { return asking != NOT_ASKING; }

void welcome_press()
{
	if (asking != NOT_ASKING) return;
	Il2CppObject* button = welcome_button();
	if (button == NULL) return;
	if (ask_first) { asking = WANTED; muse_save_ready_to_ask(); muse_fault_note("pregunta: perfil y lugar, en la bienvenida"); return; }
	pass(button);
}

void welcome_update(bool released)
{
	mark();
	if (ask_first) hush(true);
	bool changed;
	switch (asking)
	{
	case NOT_ASKING: break;
	case WANTED: if (released) asking = OPEN; break;
	case OPEN:
	{
		const MuseSaveState state = muse_save_ask(muse_save_package, muse_game.title);
		if (state == MUSE_SAVE_ASKING) break;
		can_save = state == MUSE_SAVE_READY;
		prefs_second_look();
		asking = READING;
		break;
	}
	case READING:
		if (!prefs_second_done(&changed)) break;
		if (can_save && prefs_import()) changed = true;
		if (changed) load_again();
		ask_first = false;
		hush(false);
		asking = NOT_ASKING;
		muse_fault_note("pregunta: contestada");
		pass(welcome_button());
		break;
	}
}

// Las ventanas de cuentas que se cierran con Escape y no con ningún botón del mando: B pulsa el suyo. Las demás ya oyen el mando.
bool account_window(bool close)
{
	if (!close) return false;
	mark();
	for (uint32_t i = 0; i < exits.count; i++)
	{
		MuseMonoBehaviour* b = muse_ref<MuseMonoBehaviour>(exits.ids[i]);
		if (b == NULL || b->script == NULL || !b->enabled || b->game_object == NULL || !b->game_object->active_in_hierarchy || !on_top(b)) continue;
		MuseMonoBehaviour* button = component_named(b->game_object, button_class());
		if (button == NULL) continue;
		muse_invoke_named(muse_managed(button), button->script->klass, "Press", "cuentas");
		return true;
	}
	return false;
}
