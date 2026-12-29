// La pantalla de bienvenida solo se puede pasar con el ratón: el botón que lee el mando viene apagado en los datos y el que vale es
// otro, transparente y a pantalla completa. Con A o Start se pulsa ese, por el mismo camino que un clic: Button.Press, que comprueba
// si está activo y admite pulsaciones y avisa al juego. La primera vez, antes de pasar se piden perfil y lugar de guardado, como en
// los demás juegos de la consola.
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

// Lo que se busca aquí viene en los datos de una escena y no se clona. Recorrer todos los guiones en cada pulsación costaba de 7 a 12 ms
// en la consola, y machacando un botón se perdía un fotograma tras otro: se recorren una vez por escena cargada y se apuntan los suyos.
struct Marked
{
	enum { ROOM = 8 };
	MuseId ids[ROOM];
	uint32_t count;
	void add(MuseId id) { if (count < ROOM) ids[count++] = id; }
};
Marked canvases, cancels;                                 // guiones AccountCanvas, y los botones BtnCancel de la ventana de cuentas
Il2CppClass* canvas_class;

void mark()
{
	static uint32_t scenes = 0xFFFFFFFFu;
	if (scenes == muse_scene_loads) return;
	scenes = muse_scene_loads;
	canvases.count = cancels.count = 0;
	if (canvas_class == NULL) canvas_class = muse_script_find("Assembly-CSharp", "", "AccountCanvas");
	muse_object_each(114, [](MuseObject* object, void*) {
		MuseMonoBehaviour* b = (MuseMonoBehaviour*)object;
		if (b->script == NULL || b->script->klass == NULL || b->game_object == NULL) return true;
		if (b->script->klass == canvas_class) { canvases.add(b->id); return true; }
		const MuseTransform* parent = b->game_object->transform ? b->game_object->transform->parent : NULL;
		if (parent == NULL || parent->game_object == NULL || strcmp(muse_object_name(b->game_object), "BtnCancel") || strcmp(muse_object_name(parent->game_object), "MDAccountCanvas")) return true;
		if (strcmp(il2cpp_class_get_name(b->script->klass), "Button") == 0) cancels.add(b->id);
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

// El botón que pasa la bienvenida, si está a la vista y se puede pulsar.
Il2CppObject* welcome_button()
{
	static FieldInfo* field;
	MuseMonoBehaviour* found = in_sight(canvases, false);
	if (found == NULL) return NULL;
	if (field == NULL && (field = il2cpp_class_get_field_from_name(canvas_class, "m_BtnLogin")) == NULL) { muse_warn_once("la bienvenida ha cambiado; se pasa con el puntero", NULL); return NULL; }
	Il2CppObject* button = NULL;
	il2cpp_field_get_value(muse_managed(found), field, &button);
	const MuseBehaviour* native = (const MuseBehaviour*)muse_native(button);
	return native == NULL || !native->enabled || native->game_object == NULL || !native->game_object->active_in_hierarchy ? NULL : button;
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

// Los mismos pasos que da el juego cuando trae una partida de otro sitio: datos a su estado inicial, leerlos otra vez de las
// preferencias, y que quien guardaba algo sacado de ellos lo vuelva a sacar.
void load_again()
{
	const int64_t begin = muse_time_us();
	Il2CppObject* data = instance_of("Assets.Scripts.PeroTools.Nice.Datas", "DataManager");
	if (data == NULL) return;
	muse_invoke_named(data, il2cpp_object_get_class(data), "ResetLocalData", "partida elegida");
	muse_invoke_named(data, il2cpp_object_get_class(data), "Init", "partida elegida");
	if (Il2CppObject* accounts = instance_of("Account", "GameAccountSystem")) muse_invoke_named(accounts, il2cpp_object_get_class(accounts), "RefreshDatas", "partida elegida");
	MUSE_LOG("partida: el juego la ha vuelto a cargar en %d ms", (int)((muse_time_us() - begin) / 1000));
}

void pass(Il2CppObject* button) { if (button != NULL) muse_invoke_named(button, il2cpp_object_get_class(button), "Press", "bienvenida"); }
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
		asking = NOT_ASKING;
		muse_fault_note("pregunta: contestada");
		pass(welcome_button());
		break;
	}
}

// Si la ventana de cuentas está abierta; close pulsa el botón que la cierra, que ocupa toda la pantalla por detrás de ella.
bool account_window(bool close)
{
	MuseMonoBehaviour* found = in_sight(cancels, true);
	if (found == NULL) return false;
	if (close) { Il2CppObject* button = muse_managed(found); muse_invoke_named(button, il2cpp_object_get_class(button), "Press", "cuentas"); }
	return true;
}
