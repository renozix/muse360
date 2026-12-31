// Prueba: recorre las canciones de una lista sin nadie delante, con el mando simulado y por los mismos menús que una persona.
// La lista es «uid:dificultades» separados por comas, por ejemplo 0-48:12,0-1:123. Se salta a cada una con la función del juego;
// lo que no esté en la lista se salta, y lo que el juego no deje abrir se anota y se salta también. Al acabar pide salir.
// Al final del archivo está la otra prueba con el mando simulado, el guion, que visita paneles y espera por lo que hay en pantalla.
#include "musedash.h"
#include "player/player.h"
#include "muse_scene.h"
#include "muse_script.h"
#include "xsdk/xam.h"
#include <stdlib.h>

namespace
{
enum { MAX_SONGS = 80, MAX_LEVEL = 4, EVERY = 16, PRESS = 8, TRIES = 6 };
struct Song { char uid[12]; uint8_t wanted, done, failed; };
Song songs[MAX_SONGS];
uint32_t song_count;
enum Place { NOWHERE, LIST, READY, PLAYING, RESULTS, LOST };
const char* const place_names[] = { "otra", "lista", "preparacion", "cancion", "resultados", "derrota" };
Place place;
uint16_t held;
uint32_t since, released, tries, still, steps, shots, errors_before, finished, counted = ~0u;
int current = -1, level;
uint32_t cuts;
char last[12];
bool over;

}
uint32_t muse_tour_cut;
namespace
{
struct Seen { bool battle, victory, fail, ready, list; };
Place look()
{
	Seen seen = { false, false, false, false, false };
	muse_object_each(1, [](MuseObject* object, void* user) {
		const MuseGameObject* g = (const MuseGameObject*)object;
		if (!g->active_in_hierarchy) return true;
		const char* n = muse_object_name(g);
		if (n[0] != 'P' || n[1] != 'n') return true;
		Seen* s = (Seen*)user;
		// El de los resultados está dentro de otro con su mismo nombre, que está encendido durante toda la canción.
		const MuseTransform* t = g->transform; const MuseTransform* above = t && t->parent ? t->parent->parent : NULL;
		s->battle |= !strcmp(n, "PnlBattle"); s->victory |= !strcmp(n, "PnlVictory") && above != NULL && !strcmp(muse_object_name(above->game_object), n); s->fail |= !strcmp(n, "PnlFail");
		s->ready |= !strcmp(n, "PnlPreparation"); s->list |= !strcmp(n, "PnlStage");
		return true;
	}, &seen);
	return seen.fail ? LOST : seen.victory ? RESULTS : seen.battle ? PLAYING : seen.ready ? READY : seen.list ? LIST : NOWHERE;
}

Il2CppObject* call(Il2CppObject* self, Il2CppClass* owner, const char* name, void** arguments, int count)
{
	const MethodInfo* m = owner != NULL ? il2cpp_class_get_method_from_name(owner, name, count) : NULL;
	Il2CppException* thrown = NULL;
	Il2CppObject* r = m != NULL ? il2cpp_runtime_invoke(m, self, arguments, &thrown) : NULL;
	if (m == NULL || thrown != NULL) MUSE_LOG("recorrido: %s %s", name, m == NULL ? "no existe" : "lanza una excepción");
	return thrown != NULL ? NULL : r;
}
Il2CppClass* helper()
{
	static Il2CppClass* k;
	if (k == NULL)
	{
		size_t count = 0;
		const Il2CppAssembly** all = il2cpp_domain_get_assemblies(il2cpp_domain_get(), &count);
		const char* const spaces[] = { "", "Assets.Scripts.Common", "Assets.Scripts.PeroTools.Commons", "Assets.Scripts.GameCore", "Assets.Scripts.Database", "Assets.Scripts.UI", "Assets.Scripts.PeroTools.Nice.Datas" };
		for (size_t i = 0; i < count && k == NULL; i++)
			for (size_t s = 0; s < sizeof(spaces) / sizeof(spaces[0]) && k == NULL; s++) k = il2cpp_class_from_name(il2cpp_assembly_get_image(all[i]), spaces[s], "DataHelper");
	}
	return k;
}
bool selected(char* out, size_t size)
{
	out[0] = 0;
	Il2CppString* s = (Il2CppString*)call(NULL, helper(), "get_selectedMusicUidFromInfoList", NULL, 0);
	if (s != NULL) muse_string_utf8(s, out, size);
	return out[0] != 0;
}
void choose_level(int n)
{
	int32_t v = n;
	void* a[] = { &v };
	call(NULL, helper(), "set_selectedDifficulty", a, 1);
}

int left(const Song& s) { for (int i = 1; i <= MAX_LEVEL; i++) if ((s.wanted & ~(s.done | s.failed)) >> i & 1) return i; return 0; }
void close(bool ok, const char* why)
{
	if (current < 0) return;
	Song& s = songs[current];
	(ok ? s.done : s.failed) |= (uint8_t)(1 << level);
	finished++;
	char line[200];
	snprintf(line, sizeof(line), "recorrido: %s %d %s; excepciones=%u; libre=%u KiB; fotograma %u", s.uid, level, why, (unsigned)(muse_exception_count() - errors_before), (unsigned)(muse_memory_free() >> 10), (unsigned)muse_clock.frame);
	muse_fault_note(line);
	current = -1;
}
void press(uint16_t button, uint32_t frames = PRESS) { held = button; released = muse_clock.frame + frames; }

// El objeto encendido con ese nombre, o ninguno.
struct Wanted { const char* name; MuseGameObject* found; };
MuseGameObject* shown(const char* name)
{
	Wanted w = { name, NULL };
	muse_object_each(1, [](MuseObject* object, void* user) {
		Wanted* w = (Wanted*)user;
		MuseGameObject* g = (MuseGameObject*)object;
		if (g->active_in_hierarchy && !strcmp(muse_object_name(g), w->name)) w->found = g;
		return w->found == NULL;
	}, &w);
	return w.found;
}
Il2CppClass* panel_class()
{
	size_t count = 0;
	const Il2CppAssembly** all = il2cpp_domain_get_assemblies(il2cpp_domain_get(), &count);
	Il2CppClass* k = NULL;
	for (size_t i = 0; i < count && k == NULL; i++) k = il2cpp_class_from_name(il2cpp_assembly_get_image(all[i]), "Assets.Scripts.UI.Panels", "PnlStage");
	return k;
}
int jumped = -1, jumps;

void in_list()
{
	char uid[12];
	if (!selected(uid, sizeof(uid))) return;
	still = strcmp(uid, last) ? 0 : still + 1;
	strcpy(last, uid);
	int at = -1, pending = 0;
	for (uint32_t i = 0; i < song_count; i++) { if (left(songs[i])) pending++; if (!strcmp(songs[i].uid, uid) && left(songs[i])) at = (int)i; }
	if (pending == 0 || steps > 800)
	{
		if (over) return;
		over = true;
		char line[120];
		snprintf(line, sizeof(line), "recorrido: fin, %u partidas, quedan %d canciones", (unsigned)finished, pending);
		muse_fault_note(line);
		for (uint32_t i = 0; i < song_count; i++) if (left(songs[i])) MUSE_LOG("recorrido: %s no salio en la lista", songs[i].uid);
		muse_player_quit(0);
		return;
	}
	// La lista tiene cientos de canciones: se pide al juego que salte a la siguiente que falta. Un aviso delante, como el de una
	// recompensa por nivel, se acepta antes.
	if (at < 0)
	{
		steps++;
		if (shown("PnlCommonMessageBox")) { press(INPUT_GAMEPAD_A); return; }
		if (still % 8 != 2) return;
		int next = 0;
		while (!left(songs[next])) next++;
		if (next != jumped) { jumped = next; jumps = 0; }
		if (jumps++ >= 3) { current = next; level = left(songs[next]); errors_before = muse_exception_count(); close(false, "no esta en la lista"); return; }
		MuseGameObject* panel = shown("PnlStage");
		Il2CppClass* k = panel_class();
		MuseComponent* c = panel != NULL && k != NULL ? muse_component_get(panel, k) : NULL;
		if (c == NULL) { MUSE_LOG("recorrido: no se encuentra el panel de la lista"); return; }
		void* a[] = { muse_string_new(songs[next].uid) };
		call(muse_managed(c), k, "SelectAllTagAndJumpToAssginIndex", a, 1);
		return;
	}
	if (still < 3) return;
	if (still == 3 && finished != counted) { counted = finished; muse_heap_census("en la lista"); }
	if (current != at) { current = at; tries = 0; }
	level = left(songs[at]);
	if (tries++ >= TRIES) { close(false, "no se abre"); return; }
	errors_before = muse_exception_count();
	choose_level(level);
	// Al volver de una canción puede haber un aviso delante: a la mitad de los intentos se prueba a cerrarlo.
	press(tries == TRIES / 2 ? INPUT_GAMEPAD_B : INPUT_GAMEPAD_A);
	since = muse_clock.frame;
}
}

void muse_tour_add(char* text)
{
	char* rest = NULL;
	for (char* one = strtok_r(text, ",", &rest); one != NULL && song_count < MAX_SONGS; one = strtok_r(NULL, ",", &rest))
	{
		char* levels = strchr(one, ':');
		if (levels == NULL || levels - one >= (int)sizeof(songs[0].uid)) { MUSE_LOG("recorrido: no se entiende %s", one); continue; }
		*levels++ = 0;
		Song& s = songs[song_count++];
		memset(&s, 0, sizeof(s));
		strcpy(s.uid, one);
		for (; *levels >= '1' && *levels <= '0' + MAX_LEVEL; levels++) s.wanted |= (uint8_t)(1 << (*levels - '0'));
	}
	MUSE_LOG("recorrido: %u canciones", (unsigned)song_count);
}

bool muse_tour_in_song() { return place == READY || place == PLAYING; }

// Botones de este fotograma. shot: conviene guardar una imagen de este fotograma.
bool muse_tour_frame(uint16_t* buttons, bool* shot)
{
	*shot = false;
	if (song_count == 0) return false;
	const uint32_t f = muse_clock.frame;
	if (held != 0 && f >= released) held = 0;
	if (f % EVERY == 0 && held == 0 && f >= released + EVERY / 2 && !over)
	{
		const Place now = look();
		if (now != place)
		{
			MUSE_LOG("recorrido: fotograma %u, %s", (unsigned)f, place_names[now]);
			if (muse_tour_cut != 0 && place == PLAYING && (now == NOWHERE || now == LIST)) close(true, "cortada");
			if (now == PLAYING) cuts = 0;
			if (now == PLAYING && current >= 0) MUSE_LOG("recorrido: empieza %s %d", songs[current].uid, level);
			if (now == RESULTS) close(true, "terminada");
			if (now == LOST) close(false, "perdida");
			place = now; since = f; shots = 0; still = 0;
			if (now == RESULTS || now == LOST) shots = 1;
		}
		const uint32_t passed = f - since;
		switch (place)
		{
		// Al salir de los resultados la lista tarda en contestar.
		case LIST: if (passed >= 64) in_list(); break;
		case READY:
			if (passed >= 96) { if (current < 0) press(INPUT_GAMEPAD_B); else if (tries++ > 2 * TRIES) { close(false, "no empieza"); press(INPUT_GAMEPAD_B); } else press(INPUT_GAMEPAD_A); since = f; }
			break;
		case PLAYING:
			if (muse_tour_cut != 0 && passed >= muse_tour_cut + cuts * 48)
			{
				// Pausa, el botón de la izquierda y aceptar.
				static const uint16_t leave[] = { INPUT_GAMEPAD_START, INPUT_GAMEPAD_DPAD_LEFT, INPUT_GAMEPAD_DPAD_LEFT, INPUT_GAMEPAD_A, INPUT_GAMEPAD_A, 0, 0, 0 };
				press(leave[cuts % 8]);
				if (cuts == 3) *shot = true;
				cuts++;
			}
			// Ocho minutos es más que la canción más larga.
			if (passed > 8 * 3600) { close(false, "no acaba"); over = true; muse_player_quit(3); }
			else if (passed / 1200 > shots) { if (shots == 0) muse_heap_census("en la canción"); shots = passed / 1200; *shot = true; muse_who(shots == 1 ? 1 : 2); }
			break;
		case RESULTS: case LOST:
			if (passed >= 240 && shots == 1) { shots = 2; *shot = true; }
			else if (passed >= 360) { press(INPUT_GAMEPAD_A); since = f - 240; }
			break;
		case NOWHERE: if (passed >= 180) { press(INPUT_GAMEPAD_A); since = f; } break;
		}
	}
	*buttons = held;
	return true;
}

// ---- Guion: visita paneles sin nadie delante. Los fotogramas de cada carga cambian de una ejecución a otra y de Xenia a la consola,
// así que cada paso espera por lo que hay en pantalla. Los pasos van separados por punto y coma:
//   espera:PANEL[:limite]        hasta que ese objeto esté encendido y no quede nada cargando
//   fuera:PANEL[:limite]         hasta que deje de estarlo
//   hasta:PANEL:BOTON[:pausa]    aprieta el botón, con esa pausa entre veces, hasta que el objeto esté encendido
//   si:PANEL:BOTON               aprieta el botón solo si el objeto está encendido: para avisos que no siempre salen
//   carga[:limite]               hasta que no quede nada cargando
//   foto[:nombre]                guarda la imagen; el registro dice qué nombre lleva cada fotograma
//   30                           espera esos fotogramas
//   A, LB*60                     aprieta el botón, ocho fotogramas o los que se digan
// PANEL es el nombre del objeto; con PnlRole/NavigationShow se pide además el del padre. Con @ delante, en vez de encendido tiene que ser
// el botón elegido: hasta:@BtnVolume:DERECHA llega a él aunque el juego esconda alguno del camino. Si algo no llega se anota y se sigue,
// pero sin apretar nada hasta que otro espera o hasta se cumpla: a ciegas, A podría aceptar una compra o cambiar la partida. Un hasta con
// otro botón sí aprieta, porque es la forma de volver a situarse.
namespace
{
enum StepKind { STEP_WAIT, STEP_GONE, STEP_UNTIL, STEP_WHEN, STEP_LOADED, STEP_PICTURE, STEP_PAUSE, STEP_BUTTON };
enum { MAX_STEPS = 240, REST = 12, LOOK_EVERY = 4, STEADY = 4, LIMIT = 1800, LOST_LIMIT = 240, REPEAT = 40, REPEATS = 24 };
struct Step { uint8_t kind; uint16_t button, frames, amount; char name[48]; };       // amount: límite, pausa o espera, según el paso
Step script[MAX_STEPS];
uint32_t step_count, step_at, step_since, step_tries, steady, missed, pictures, picture_errors;
bool script_broken, script_over, astray;                 // astray: no se sabe qué hay delante

bool named(const MuseGameObject* g, const char* name, size_t size)
{
	const char* own = muse_object_name(g);
	return !strncmp(own, name, size) && (own[size] == 0 || !strcmp(own + size, "(Clone)"));
}
bool on_path(const MuseTransform* t, const char* path)
{
	for (const char* end = path + strlen(path);; t = t->parent)
	{
		const char* start = end;
		while (start > path && start[-1] != '/') start--;
		if (t == NULL || t->game_object == NULL || !named(t->game_object, start, (size_t)(end - start))) return false;
		if (start == path) return true;
		end = start - 1;
	}
}
// El que tiene la selección de la interfaz, o NULL.
const MuseGameObject* chosen()
{
	static Il2CppClass* k;
	if (k == NULL) k = muse_script_find("UnityEngine.UI", "UnityEngine.EventSystems", "EventSystem");
	Il2CppObject* events = call(NULL, k, "get_current", NULL, 0);
	Il2CppObject* object = events != NULL ? call(events, k, "get_currentSelectedGameObject", NULL, 0) : NULL;
	return object != NULL ? (const MuseGameObject*)muse_native(object) : NULL;
}
bool in_view(const char* path)
{
	if (*path == '@') { const MuseGameObject* g = chosen(); return g != NULL && g->active_in_hierarchy && on_path(g->transform, path + 1); }
	// El de los resultados tiene dentro otro con su nombre: solo look sabe cuál cuenta.
	if (!strcmp(path, "PnlVictory")) return look() == RESULTS;
	struct Search { const char* path; bool found; } search = { path, false };
	muse_object_each(1, [](MuseObject* object, void* user) {
		const MuseGameObject* g = (const MuseGameObject*)object;
		Search* s = (Search*)user;
		if (g->active_in_hierarchy && on_path(g->transform, s->path)) s->found = true;
		return !s->found;
	}, &search);
	return search.found;
}

// BOTON o BOTON*fotogramas
bool read_button(char* text, Step* step)
{
	char* frames = strchr(text, '*');
	if (frames != NULL) *frames++ = 0;
	step->button = muse_button_named(text);
	step->frames = (uint16_t)(frames != NULL ? strtoul(frames, NULL, 10) : (unsigned long)PRESS);
	return step->button != 0 && step->frames != 0;
}
bool read_number(const char* text, uint16_t* number)
{
	char* end = NULL;
	const unsigned long v = strtoul(text, &end, 10);
	if (*text < '0' || *text > '9' || *end != 0 || v > 0xFFFF) return false;
	*number = (uint16_t)v;
	return true;
}
bool read_step(char* text, Step* step)
{
	static const struct { const char* name; uint8_t kind; uint16_t amount; } kinds[] = {
		{ "espera", STEP_WAIT, LIMIT }, { "fuera", STEP_GONE, LIMIT }, { "hasta", STEP_UNTIL, REPEAT }, { "si", STEP_WHEN, 0 }, { "carga", STEP_LOADED, LIMIT }, { "foto", STEP_PICTURE, 0 } };
	memset(step, 0, sizeof(*step));
	if (read_number(text, &step->amount)) { step->kind = STEP_PAUSE; return true; }
	char* part[4] = { text, NULL, NULL, NULL };
	int parts = 1;
	for (char* p = text; (p = strchr(p, ':')) != NULL;) { *p++ = 0; if (parts == 4) return false; part[parts++] = p; }
	for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++)
	{
		if (strcmp(kinds[i].name, text)) continue;
		step->kind = kinds[i].kind;
		step->amount = kinds[i].amount;
		if (step->kind == STEP_LOADED) return parts == 1 || (parts == 2 && read_number(part[1], &step->amount));
		if (step->kind == STEP_PICTURE && parts == 1) return true;
		if (parts < 2 || part[1][0] == 0 || strlen(part[1]) >= sizeof(step->name)) return false;
		strcpy(step->name, part[1]);
		if (step->kind == STEP_PICTURE) return parts == 2;
		if (step->kind == STEP_WAIT || step->kind == STEP_GONE) return parts == 2 || (parts == 3 && read_number(part[2], &step->amount));
		if (parts < 3 || !read_button(part[2], step)) return false;
		return parts == 3 || (step->kind == STEP_UNTIL && read_number(part[3], &step->amount));
	}
	step->kind = STEP_BUTTON;
	return parts == 1 && read_button(text, step);
}

// Con A se compra, se va a la tienda o se sale del juego: si lo que oye el mando es uno de esos paneles, el guion no la aprieta aunque lo pida.
bool risky(uint16_t button)
{
	static const char* const words[] = { "Purchase", "Buy", "Shop", "Dlc", "JustAsPlan", "MusePlus", "Vip", "QuitGame" };
	char panels[160];
	if (!(button & INPUT_GAMEPAD_A)) return false;
	const char* top = muse_panels_line(panels, sizeof(panels));
	if (const char* comma = strrchr(top, ',')) top = comma + 1;
	for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) if (strstr(top, words[i]) != NULL) return true;
	return false;
}

void next_step() { step_at++; step_since = muse_clock.frame; step_tries = steady = 0; }
void miss(const Step& step, const char* why)
{
	char line[320], panels[160];
	snprintf(line, sizeof(line), "guion: paso %u, %s %s; fotograma %u; paneles %s", (unsigned)step_at + 1, step.name, why, (unsigned)muse_clock.frame, muse_panels_line(panels, sizeof(panels)));
	muse_fault_note(line);
	missed++;
	next_step();
}
void one_step(const char** picture)
{
	const uint32_t f = muse_clock.frame;
	if (step_at >= step_count)
	{
		char line[160];
		script_over = true;
		snprintf(line, sizeof(line), "guion: %s, %u pasos, %u sin llegar, %u fotos; fotograma %u", script_broken ? "no se entiende y no se ejecuta" : "fin", (unsigned)step_at, (unsigned)missed, (unsigned)pictures, (unsigned)f);
		muse_fault_note(line);
		muse_player_quit(0);
		return;
	}
	const Step& step = script[step_at];
	const bool repeats = step.kind == STEP_UNTIL && !astray && (step_tries == 0 || f >= released + step.amount);
	if ((repeats || step.kind == STEP_WHEN || (step.kind == STEP_BUTTON && !astray)) && risky(step.button)) { astray = true; miss(step, "pide A sobre un panel de compra o de salida: no se aprieta"); return; }
	const uint32_t passed = f - step_since, limit = astray && step.amount > LOST_LIMIT ? (uint32_t)LOST_LIMIT : step.amount;
	switch (step.kind)
	{
	case STEP_PAUSE: if (passed >= step.amount) next_step(); break;
	case STEP_BUTTON:
		MUSE_LOG("guion: fotograma %u, paso %u, botones 0x%04X%s", (unsigned)f, (unsigned)step_at + 1, (unsigned)step.button, astray ? " sin apretar: no se sabe qué hay delante" : "");
		if (!astray) press(step.button, step.frames);
		next_step();
		break;
	case STEP_WHEN:
	{
		const bool seen = in_view(step.name);
		MUSE_LOG("guion: fotograma %u, paso %u, %s %s", (unsigned)f, (unsigned)step_at + 1, step.name, seen ? "está: se aprieta" : "no está");
		if (seen) press(step.button, step.frames);
		next_step();
		break;
	}
	case STEP_PICTURE:
	{
		const uint32_t errors = muse_exception_count();
		char panels[160];
		// La imagen se guarda al empezar el fotograma siguiente, que es el número que lleva el archivo.
		const MuseGameObject* g = chosen();
		MUSE_LOG("guion: foto %s; excepciones desde la anterior=%u; paneles %s; elegido %s", step.name, (unsigned)(errors - picture_errors), muse_panels_line(panels, sizeof(panels)), g != NULL ? muse_object_name(g) : "ninguno");
		picture_errors = errors;
		pictures++;
		*picture = step.name;
		next_step();
		break;
	}
	case STEP_LOADED: case STEP_WAIT: case STEP_GONE:
	{
		if (f % LOOK_EVERY != 0) break;
		const bool there = step.kind == STEP_LOADED || in_view(step.name) == (step.kind == STEP_WAIT);
		steady = there && muse_async_pending() == 0 ? steady + 1 : 0;
		const bool arrived = steady >= STEADY;
		if (!arrived && passed < limit) break;
		// Que algo no esté no dice dónde se está: solo situarse de nuevo devuelve los botones.
		if (step.kind == STEP_WAIT && there) astray = false;
		if (!there) astray = true;
		if (arrived) { MUSE_LOG("guion: fotograma %u, paso %u, %s %s en %u fotogramas", (unsigned)f, (unsigned)step_at + 1, step.name, step.kind == STEP_WAIT ? "está" : step.kind == STEP_GONE ? "ya no está" : "sin cargas", (unsigned)passed); next_step(); }
		else miss(step, there ? "sigue con cargas pendientes" : step.kind == STEP_WAIT ? "no llegó" : "no se fue");
		break;
	}
	case STEP_UNTIL:
		if (f % LOOK_EVERY != 0) break;
		if (in_view(step.name))
		{
			if (++steady < STEADY) break;
			MUSE_LOG("guion: fotograma %u, paso %u, %s está tras %u pulsaciones", (unsigned)f, (unsigned)step_at + 1, step.name, (unsigned)step_tries);
			astray = false;
			next_step();
			break;
		}
		steady = 0;
		if (step_tries != 0 && f < released + step.amount) break;
		if (astray && (step.button & INPUT_GAMEPAD_A) != 0) { if (passed >= LOST_LIMIT) miss(step, "no se sabe qué hay delante: no se aprieta A"); break; }
		if (step_tries >= REPEATS) { astray = true; miss(step, "no llegó con ese botón"); break; }
		step_tries++;
		press(step.button, step.frames);
		break;
	}
}
}

uint16_t muse_button_named(const char* name)
{
	static const struct { const char* name; uint16_t mask; } names[] = {
		{ "A", INPUT_GAMEPAD_A }, { "B", INPUT_GAMEPAD_B }, { "X", INPUT_GAMEPAD_X }, { "Y", INPUT_GAMEPAD_Y }, { "START", INPUT_GAMEPAD_START }, { "BACK", INPUT_GAMEPAD_BACK },
		{ "LB", INPUT_GAMEPAD_LEFT_SHOULDER }, { "RB", INPUT_GAMEPAD_RIGHT_SHOULDER }, { "ARRIBA", INPUT_GAMEPAD_DPAD_UP }, { "ABAJO", INPUT_GAMEPAD_DPAD_DOWN },
		{ "IZQUIERDA", INPUT_GAMEPAD_DPAD_LEFT }, { "DERECHA", INPUT_GAMEPAD_DPAD_RIGHT }, { "IZQ3", INPUT_GAMEPAD_LEFT_THUMB }, { "DER3", INPUT_GAMEPAD_RIGHT_THUMB },
		{ "PALANCAS", INPUT_GAMEPAD_LEFT_THUMB | INPUT_GAMEPAD_RIGHT_THUMB } };
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) if (!strcmp(names[i].name, name)) return names[i].mask;
	return 0;
}

// Varias líneas de guion se suman. Un paso que no se entiende anula todo: saltárselo cambiaría lo que hacen los demás.
void muse_walk_add(char* text)
{
	char* rest = NULL;
	for (char* one = strtok_r(text, ";", &rest); one != NULL; one = strtok_r(NULL, ";", &rest))
	{
		while (*one == ' ' || *one == '\t') one++;
		for (size_t n = strlen(one); n > 0 && (one[n - 1] == ' ' || one[n - 1] == '\t'); n--) one[n - 1] = 0;
		if (*one == 0) continue;
		char copy[64];
		snprintf(copy, sizeof(copy), "%s", one);
		if (step_count >= MAX_STEPS) MUSE_LOG("guion: demasiados pasos, desde %s", copy);
		else if (!read_step(one, &script[step_count])) MUSE_LOG("guion: no se entiende %s", copy);
		else { step_count++; continue; }
		script_broken = true;
		break;
	}
	if (script_broken) step_count = 0;
	else MUSE_LOG("guion: %u pasos", (unsigned)step_count);
}

// Botones de este fotograma; false si no hay guion. picture: nombre de la imagen que hay que guardar en el siguiente, o NULL.
bool muse_walk_frame(uint16_t* buttons, const char** picture)
{
	*picture = NULL;
	if (step_count == 0 && !script_broken) return false;
	const uint32_t f = muse_clock.frame;
	if (held != 0 && f >= released) held = 0;
	if (!script_over && held == 0 && f >= released + REST) one_step(picture);
	*buttons = held;
	return true;
}
