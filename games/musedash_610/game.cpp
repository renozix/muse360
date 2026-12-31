// Lo que el motor no puede saber de Muse Dash: qué clases suyas hay que atender y cómo se llaman.
#include "musedash.h"
#include "muse_player.h"
#include "muse_scene.h"
#include "il2cpp-class-internals.h"
#include <stdio.h>

namespace
{
// El juego apunta los paneles que nunca se abren a una lista estática de sucesos. Si se destruyen sin haber despertado no reciben
// OnDestroy y su parte de C# se queda ahí, medio mega por canción: se dan de baja con su propio OnExit.
uint32_t released_count;
bool listens_asleep(const MuseMonoBehaviour* b)
{
	static Il2CppClass* klass; static FieldInfo* entered; static bool sought;
	if (b == NULL || b->script == NULL || (b->state & MUSE_BEHAVIOUR_AWAKE)) return false;
	if (klass == NULL)
	{
		if (sought || strcmp(b->script->klass->name, "OnCustomEvent") || strcmp(b->script->klass->namespaze, "Assets.Scripts.PeroTools.Nice.Events")) return false;
		sought = true;
		entered = il2cpp_class_get_field_from_name(b->script->klass, "m_HasEnter");
		if (entered == NULL) return false;
		klass = b->script->klass;
	}
	Il2CppObject* self = b->script->klass == klass ? muse_managed((MuseObject*)b) : NULL;
	bool value = false;
	if (self != NULL) il2cpp_field_get_value(self, entered, &value);
	return value;
}
void listener_exit(MuseMonoBehaviour* b)
{
	if (Il2CppObject* self = muse_managed(b)) { muse_invoke_named(self, b->script->klass, "OnExit", "OnCustomEvent.OnExit"); released_count++; }
}

// Valor de un campo por su nombre; el que se da si la clase ya no lo tiene.
template<class T> T field_of(Il2CppObject* self, const char* name, T none)
{
	FieldInfo* f = self ? il2cpp_class_get_field_from_name(il2cpp_object_get_class(self), name) : NULL;
	if (f != NULL) il2cpp_field_get_value(self, f, &none);
	return none;
}
const char* panel_name(Il2CppObject* manager)
{
	const MuseMonoBehaviour* b = (const MuseMonoBehaviour*)muse_native(manager);
	return b != NULL && b->game_object != NULL ? muse_object_name(b->game_object) : "ninguno";
}
const char* class_name(const MuseMonoBehaviour* b) { return b->script && b->script->klass ? b->script->klass->name : "?"; }

void path_of(MuseTransform* t, char* out, size_t size)
{
	MuseTransform* chain[24];
	int n = 0;
	for (; t != NULL && n < 24; t = t->parent) chain[n++] = t;
	size_t used = 0;
	out[0] = 0;
	while (n-- > 0 && used + 1 < size) used += (size_t)snprintf(out + used, size - used, "%s%s", used ? "/" : "", muse_object_name(chain[n]->game_object));
}

void dump()
{
	char panels[80];
	MUSE_LOG("arbol: paneles %s; sucesos dormidos dados de baja=%u", muse_panels_line(panels, sizeof(panels)), (unsigned)released_count);
	MUSE_LOG("arbol: a qué panel y botón atiende cada lector");
	muse_object_each(114, [](MuseObject* o, void*) {
		MuseMonoBehaviour* b = (MuseMonoBehaviour*)o;
		if (b->game_object == NULL || !b->game_object->active_in_hierarchy || !b->enabled || strcmp(class_name(b), "InputKeyBinding")) return true;
		Il2CppObject* m = muse_managed(b);
		char button[40] = "", axis[40] = "", path[300];
		if (Il2CppString* text = field_of<Il2CppString*>(m, "buttonName", NULL)) muse_string_utf8(text, button, sizeof(button));
		if (Il2CppString* text = field_of<Il2CppString*>(m, "axisName", NULL)) muse_string_utf8(text, axis, sizeof(axis));
		path_of(b->game_object->transform, path, sizeof(path));
		MUSE_LOG("  panel=%s boton=%s eje=%s%s%s en %s", panel_name(field_of<Il2CppObject*>(m, "m_UiManage", NULL)), button, axis,
			field_of<bool>(m, "onlyKeyboard", false) ? " teclado" : "", field_of<bool>(m, "ignorePnlCheck", false) ? " siempre" : "", path);
		return true;
	}, NULL);
	MUSE_LOG("arbol: guiones de la bienvenida, activos o no");
	muse_object_each(114, [](MuseObject* o, void*) {
		MuseMonoBehaviour* b = (MuseMonoBehaviour*)o;
		char path[300];
		if (b->game_object == NULL) return true;
		path_of(b->game_object->transform, path, sizeof(path));
		if (strstr(path, "PnlWelcome") == NULL || strstr(path, "WelcomeUi") != NULL) return true;
		MUSE_LOG("  %s en %s activo=%d habilitado=%d estado=%u", class_name(b), path, b->game_object->active_in_hierarchy, b->enabled, (unsigned)b->state);
		return true;
	}, NULL);
}
}

// La pila de paneles del juego, de abajo arriba: el de encima es el único que oye el mando. Cada uno, con el nombre de su objeto.
const char* muse_panels_line(char* out, size_t size)
{
	static FieldInfo* field;
	static Il2CppClass* owner;
	snprintf(out, size, "-");
	if (owner == NULL)
	{
		owner = muse_script_find("Assembly-CSharp", "Assets.Scripts.PeroTools.UI", "PanelManage");
		if (owner == NULL || (field = il2cpp_class_get_field_from_name(owner, "s_UiSelectManagers")) == NULL) { muse_warn_once("la pila de paneles del juego ha cambiado", NULL); return out; }
	}
	struct Stack { Il2CppObject head; Il2CppArray* items; int32_t size, version; }* stack = NULL;
	if (field == NULL || !owner->cctor_finished) return out;
	il2cpp_field_static_get_value(field, &stack);
	if (stack == NULL || stack->items == NULL) return out;
	Il2CppObject* const* v = (Il2CppObject* const*)((const char*)stack->items + il2cpp_array_object_header_size());
	size_t n = 0;
	out[0] = 0;
	for (int32_t i = stack->size > 3 ? stack->size - 3 : 0; i < stack->size && n + 1 < size; i++) n += (size_t)snprintf(out + n, size - n, "%s%s", n ? "," : "", panel_name(v[i]));
	return out;
}

const MuseGame muse_game = { "Muse Dash 360", welcome_ask, welcome_waiting, welcome_busy, welcome_press, welcome_update, account_window, listens_asleep, listener_exit, listeners_clean, muse_panels_line, dump };
