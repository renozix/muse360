// Prueba: recorre las canciones de una lista sin nadie delante, con el mando simulado y por los mismos menús que una persona.
// La lista es «uid:dificultades» separados por comas, por ejemplo 0-48:12,0-1:123. Se avanza con la derecha por la lista del juego;
// lo que no esté en la lista se salta, y lo que el juego no deje abrir se anota y se salta también. Al acabar pide salir.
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
char last[12];
bool over;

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
		s->battle |= !strcmp(n, "PnlBattle"); s->victory |= !strcmp(n, "PnlVictory"); s->fail |= !strcmp(n, "PnlFail");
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
void press(uint16_t button) { held = button; released = muse_clock.frame + PRESS; }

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
	if (at < 0) { steps++; press(INPUT_GAMEPAD_DPAD_RIGHT); return; }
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
	for (char* one = strtok(text, ","); one != NULL && song_count < MAX_SONGS; one = strtok(NULL, ","))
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
