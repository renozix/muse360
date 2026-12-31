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
		int32_t order = 0; Il2CppString* text = NULL; bool pad = false, keys = false; char button[40] = "", path[300];
		il2cpp_field_get_value(m, il2cpp_class_get_field_from_name(il2cpp_object_get_class(m), "m_PanelOrder"), &order);
		il2cpp_field_get_value(m, il2cpp_class_get_field_from_name(il2cpp_object_get_class(m), "buttonName"), &text);
		il2cpp_field_get_value(m, il2cpp_class_get_field_from_name(il2cpp_object_get_class(m), "onlyHandleController"), &pad);
		il2cpp_field_get_value(m, il2cpp_class_get_field_from_name(il2cpp_object_get_class(m), "onlyKeyboard"), &keys);
		if (text != NULL) muse_string_utf8(text, button, sizeof(button));
		path_of(b->game_object->transform, path, sizeof(path));
		MUSE_LOG("  panel=%d boton=%s%s%s en %s", (int)order, button, pad ? " mando" : "", keys ? " teclado" : "", path);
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

// La pila de paneles del juego, de abajo arriba: el de encima es el único que oye el mando (0, ninguno).
const char* muse_panels_line(char* out, size_t size)
{
	static Il2CppClass* owner;
	snprintf(out, size, "-");
	if (owner == NULL)
	{
		size_t count = 0;
		const Il2CppAssembly** all = il2cpp_domain_get_assemblies(il2cpp_domain_get(), &count);
		for (size_t i = 0; i < count && owner == NULL; i++) owner = il2cpp_class_from_name(il2cpp_assembly_get_image(all[i]), "Assets.Scripts.PeroTools.UI", "PanelManage");
		if (owner == NULL) return out;
	}
	FieldInfo* field = il2cpp_class_get_field_from_name(owner, "panel");
	struct Stack { Il2CppObject head; Il2CppArray* items; int32_t size, version; }* stack = NULL;
	if (field == NULL || !owner->cctor_finished) return out;
	il2cpp_field_static_get_value(field, &stack);
	if (stack == NULL || stack->items == NULL) return out;
	const int32_t* v = (const int32_t*)((const char*)stack->items + il2cpp_array_object_header_size());
	size_t n = 0;
	out[0] = 0;
	for (int32_t i = stack->size > 8 ? stack->size - 8 : 0; i < stack->size && n + 12 < size; i++) n += snprintf(out + n, size - n, "%s%d", n ? "," : "", (int)v[i]);
	return out;
}

const MuseGame muse_game = { "Muse Dash 360", welcome_ask, welcome_waiting, welcome_busy, welcome_press, welcome_update, account_window, listens_asleep, listener_exit, NULL, muse_panels_line, dump };
