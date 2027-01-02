// Programa del juego para la consola. Las opciones van en muse360.txt, junto al programa, una por línea y con # para comentar:
//   datos=datos        carpeta de los datos horneados
//   fotogramas=600     sale al llegar a esa cuenta (0: sin límite)
//   estricto=1         una llamada interna sin escribir lanza MissingMethodException en vez de devolver cero
//   escena=0           empieza en la escena 0 de los datos; sin esta línea, en la que diga <datos>/inicio.txt
//   preguntar=0        no pide perfil ni lugar de guardado
//   capturas=60,600    guarda esos fotogramas en captura<ensayo>_<n>.bmp, junto al programa, y anota las cuentas de cada pieza
//   cada=1800          guarda uno de cada tantos, en vez de los de capturas
//   auto=2700          prueba: desde ese fotograma el juego toca solo las canciones, con su propio modo automático
//   larga=20           guarda un fotograma de cada tantos mientras haya una nota larga en pantalla
//   foto=1             guarda también el fotograma en que se suelta la palanca izquierda si se pulsó sola
//   perfil=1           con los tirones anota también qué se estaba haciendo (engine/player/profiler.cpp)
//   suelta=120         prueba: suelta todas las texturas que se pueden volver a traer cada tantos fotogramas
//   rastro=1           anota la pila de cada excepción o error nuevo, también los que el juego captura
// Según el nombre del programa se prueba un camino: default.xex, el normal; default_2.xex, con tres imágenes de pantalla;
// default_3.xex, sin pregunta.
//   vigila=texto       con rastro=1, anota la pila al encenderse un objeto cuyo nombre contenga ese texto
//   relee=1            prueba: tras elegir lugar el juego vuelve a cargar la partida aunque sea la misma
//   solo=1             en Xenia, que contesta sus ventanas sin nadie delante: elige seguir sin perfil
//   pulsa=700:A,900:Y:3  mando simulado: aprieta ese botón durante ocho fotogramas, o los que se digan detrás
//   guion=hasta:PnlHome:A:120;A;espera:PnlStage;foto:lista  prueba: visita paneles esperando por lo que hay en pantalla y sale al acabar;
//                      varias líneas se suman y manda sobre pulsa y recorre (los pasos se explican en tour.cpp)
//   portada=12         prueba: pantalla de bienvenida que se enseña, por su índice (el recurso lleva uno más: 38 es la welcome_39), en vez de la del juego
//   teclado=texto      prueba: el teclado de la consola sale ya con ese texto; Xenia, sin nadie delante, lo acepta
//   golpea=2700-3700:20:14  de un fotograma a otro, aprieta las dos notas cada 20 durante 14: para ver una canción sin jugarla
//   machaca=1300:3     prueba: con recorre, desde ese fotograma de la canción apaga el modo automático y alterna A y arriba cada tantos
//   tiron=30           anota como tirón los fotogramas desde esos milisegundos (120 si no se dice)
//   recorre=0-48:12,0-1:3  prueba: toca esas canciones y dificultades una tras otra, por los menús, y sale (tour.cpp)
//   ventana=640-900:10 prueba: con recorre, entre esos fotogramas de la canción guarda uno de cada diez y anota lo que tarda cada uno
//   monton=1           prueba: con recorre, anota qué objetos de C# hay vivos en la lista y en cada canción
//   arbol=1            con cada captura anota los objetos activos y los botones de la pantalla
//   cuota=128          ensayo: bloques que el recolector marca por fotograma; con memoria de sobra, en las cargas no trabaja
//   hiz=0              apaga el descarte de píxeles tapados de la GPU, por si dejara huecos en la pantalla
//   imagenes=3         tres imágenes de pantalla en vez de dos: el dibujo puede pasar de un barrido sin caer a la mitad de velocidad
//   limpia=1           prueba: cada limpieza de recursos se compara con el recorrido lento de il2cpp
//   tope=235           cuenta la memoria libre contra esos MiB, para ver en Xenia qué pasa con la de la consola
//   vacia=1            escena vacía, sin tocar ninguna de los datos: para comprobar el bucle
#include "musedash.h"
#include "muse_player.h"
#include "muse_script.h"
#include "engine_render.h"
#include "muse_render.h"
#include "player/save.h"
#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/present.h"
#include "xsdk/thread.h"
#include "xsdk/xam.h"
#include <stdio.h>
#include <stdlib.h>

static uint32_t captures[32], capture_count, capture_every;
static bool photo;
static char game_scene[256];
static int trial = 1;
static struct { uint32_t frame, frames; uint16_t buttons; } presses[96];
static uint32_t press_count;
static uint32_t auto_from;
static bool tour;
static uint32_t long_every, long_seen, long_next;
static uint32_t beat_from, beat_to, beat_every, beat_hold;
static uint32_t mash_from, mash_every, song_frames;
static uint32_t look_from, look_to, look_every;
static int tree;
static bool tour_shot;
static const char* walk_shot;                            // nombre de la imagen que pide el guion

static void read_presses(char* text)
{
	for (char* one = text; one != NULL && *one && press_count < 96;)
	{
		char* next = strchr(one, ',');
		if (next != NULL) *next++ = 0;
		char* name = strchr(one, ':');
		char* frames = name != NULL ? strchr(name + 1, ':') : NULL;
		if (frames != NULL) *frames++ = 0;
		const uint16_t mask = name != NULL ? muse_button_named(name + 1) : 0;
		if (mask != 0)
		{
			presses[press_count].frame = (uint32_t)strtoul(one, NULL, 10);
			presses[press_count].frames = frames != NULL ? (uint32_t)strtoul(frames, NULL, 10) : 8;
			presses[press_count++].buttons = mask;
		}
		else MUSE_LOG("pulsa: no se entiende %s", one);
		one = next;
	}
}

static void press()
{
	uint16_t buttons = 0;
	if (muse_walk_frame(&buttons, &walk_shot)) { muse_input_script(buttons); return; }
	if (muse_tour_frame(&buttons, &tour_shot))
	{
		song_frames = muse_tour_in_song() ? song_frames + 1 : 0;
		if (look_every != 0 && song_frames == look_from) muse_hitch_threshold(4);
		if (look_every != 0 && song_frames == look_to) muse_hitch_threshold(30);
		if (mash_every != 0 && song_frames > mash_from) { const uint32_t beat = song_frames / mash_every; if (song_frames % mash_every == 0) buttons |= beat & 1 ? INPUT_GAMEPAD_A : INPUT_GAMEPAD_DPAD_UP; }
		muse_input_script(buttons);
		return;
	}
	if (press_count == 0 && beat_every == 0) return;
	if (beat_every != 0 && muse_clock.frame >= beat_from && muse_clock.frame < beat_to && (muse_clock.frame - beat_from) % beat_every < beat_hold) buttons |= INPUT_GAMEPAD_A | INPUT_GAMEPAD_DPAD_UP;
	for (uint32_t i = 0; i < press_count; i++)
	{
		if (muse_clock.frame >= presses[i].frame && muse_clock.frame < presses[i].frame + presses[i].frames) buttons |= presses[i].buttons;
		if (muse_clock.frame == presses[i].frame) MUSE_LOG("pulsa: fotograma %u, botones 0x%04X", (unsigned)muse_clock.frame, (unsigned)presses[i].buttons);
	}
	muse_input_script(buttons);
}

static void read_options(MuseStart* start, char* folder, size_t folder_size)
{
	static const char name[] = "muse360.txt";
	static char text[16384];                             // un guion largo no cabe en la pila
	FILE* f = fopen(name, "rb");
	if (f == NULL) { MUSE_LOG("sin %s: opciones por omision", name); return; }
	const size_t n = fread(text, 1, sizeof(text) - 1, f);
	const bool whole = fgetc(f) == EOF;
	fclose(f);
	text[n] = 0;
	if (!whole) { MUSE_LOG("aviso: %s pasa de %u bytes; se ignora", name, (unsigned)sizeof(text) - 1); return; }
	if (memchr(text, 0, n) != NULL) { MUSE_LOG("aviso: %s esta en UTF-16; se ignora", name); return; }
	// El Bloc de notas puede dejar delante la marca de UTF-8.
	char* p = text + (n >= 3 && !memcmp(text, "\xEF\xBB\xBF", 3) ? 3 : 0);
	// Algunas opciones trocean su valor: con strtok, que solo lleva una cuenta, las líneas de detrás se perdían.
	char* rest = NULL;
	for (char* line = strtok_r(p, "\r\n", &rest); line != NULL; line = strtok_r(NULL, "\r\n", &rest))
	{
		while (*line == ' ' || *line == '\t') line++;
		if (*line == 0 || *line == '#') continue;
		char* value = strchr(line, '=');
		if (value == NULL) { MUSE_LOG("aviso: linea sin '=' en %s", name); continue; }
		*value++ = 0;
		if (!strcmp(line, "datos")) { snprintf(folder, folder_size, "%s", value); start->data = *folder ? folder : NULL; }
		else if (!strcmp(line, "fotogramas")) start->frames = (uint32_t)strtoul(value, NULL, 10);
		else if (!strcmp(line, "estricto")) start->strict = atoi(value) != 0;
		else if (!strcmp(line, "escena")) start->game_scene = atoi(value) != 0 ? start->game_scene : NULL;
		else if (!strcmp(line, "rastro")) { if (atoi(value) != 0) muse_trace_start(); }
		else if (!strcmp(line, "vigila")) snprintf(muse_watch, sizeof(muse_watch), "%s", value);
		else if (!strcmp(line, "solo")) muse_save_focus = atoi(value) != 0;
		else if (!strcmp(line, "relee")) muse_save_reread = atoi(value) != 0;
		else if (!strcmp(line, "preguntar")) start->ask_save = atoi(value) != 0;
		else if (!strcmp(line, "capturas")) for (char* n = value; n != NULL && capture_count < 32; n = strchr(n, ',') ? strchr(n, ',') + 1 : NULL) captures[capture_count++] = (uint32_t)strtoul(n, NULL, 10);
		else if (!strcmp(line, "perfil")) { if (atoi(value) != 0) muse_profile_start(); }
		else if (!strcmp(line, "teclado")) { static char answer[128]; snprintf(answer, sizeof(answer), "%s", value); muse_keyboard_answer = answer; }
		else if (!strcmp(line, "golpea")) { unsigned v[4] = { 0, 0, 0, 0 }; if (sscanf(value, "%u-%u:%u:%u", &v[0], &v[1], &v[2], &v[3]) == 4) { beat_from = v[0]; beat_to = v[1]; beat_every = v[2]; beat_hold = v[3]; } }
		else if (!strcmp(line, "foto")) photo = atoi(value) != 0;
		else if (!strcmp(line, "machaca")) { unsigned v[2] = { 0, 0 }; if (sscanf(value, "%u:%u", &v[0], &v[1]) == 2) { mash_from = v[0]; mash_every = v[1]; } }
		else if (!strcmp(line, "cuota")) muse_gc_quota = atoi(value);
		else if (!strcmp(line, "tiron")) muse_hitch_threshold((uint32_t)strtoul(value, NULL, 10));
		else if (!strcmp(line, "auto")) auto_from = (uint32_t)strtoul(value, NULL, 10);
		else if (!strcmp(line, "ventana")) { unsigned v[3] = { 0, 0, 0 }; if (sscanf(value, "%u-%u:%u", &v[0], &v[1], &v[2]) == 3) { look_from = v[0]; look_to = v[1]; look_every = v[2]; } }
		else if (!strcmp(line, "larga")) long_every = (uint32_t)strtoul(value, NULL, 10);
		else if (!strcmp(line, "cada")) capture_every = (uint32_t)strtoul(value, NULL, 10);
		else if (!strcmp(line, "suelta")) muse_texture_stress((uint32_t)strtoul(value, NULL, 10));
		else if (!strcmp(line, "pulsa")) read_presses(value);
		else if (!strcmp(line, "guion")) muse_walk_add(value);
		else if (!strcmp(line, "portada")) { if (*value >= '0' && *value <= '9') test_welcome = atoi(value); }
		else if (!strcmp(line, "recorre")) { muse_tour_add(value); tour = true; }
		else if (!strcmp(line, "monton")) { muse_heap_watch = atoi(value) != 0; muse_heap_holders = atoi(value) == 2; muse_heap_buttons = atoi(value) == 3; }
		else if (!strcmp(line, "corta")) muse_tour_cut = (uint32_t)atoi(value);
		else if (!strcmp(line, "quien")) { muse_heap_watch = true; snprintf(muse_heap_names, sizeof(muse_heap_names), "%s", value); }
		else if (!strcmp(line, "arbol")) tree = atoi(value);
		else if (!strcmp(line, "tope")) muse_memory_limit((size_t)strtoul(value, NULL, 10) << 20);
		else if (!strcmp(line, "limpia")) muse_unload_check = atoi(value) != 0;
		else if (!strcmp(line, "hiz")) render_hiz = atoi(value) != 0;
		else if (!strcmp(line, "imagenes")) muse_screen_buffers = (uint32_t)strtoul(value, NULL, 10);
		else if (!strcmp(line, "vacia")) start->test_scene = atoi(value) != 0 ? "vacia" : NULL;
		else MUSE_LOG("aviso: opcion desconocida en %s: %s", name, line);
	}
}

static void read_game_scene(const char* folder)
{
	char path[160];
	snprintf(path, sizeof(path), "%s/inicio.txt", folder);
	FILE* f = fopen(path, "rb");
	if (f == NULL || fgets(game_scene, sizeof(game_scene), f) == NULL) MUSE_LOG("aviso: falta %s; se empieza en la escena 0", path);
	if (f != NULL) fclose(f);
	game_scene[strcspn(game_scene, "\r\n")] = 0;
}

// El modo automático que el juego trae para sus pruebas. Cada canción lo apaga al empezar, así que se insiste. Se pone el dato y no se
// llama a su función, que además lo guardaría en la partida.
static void play_alone()
{
	static Il2CppClass* owner;
	if (muse_clock.frame % 30 != 0 || !(tour ? muse_tour_in_song() : auto_from != 0 && muse_clock.frame >= auto_from)) return;
	if (owner == NULL) owner = muse_script_find("Assembly-CSharp", "Assets.Scripts.Database", "GlobalDataBase");
	Il2CppException* thrown = NULL;
	// En el tutorial el juego enciende y apaga el automático por su cuenta, y con él encendido no cuenta los golpes.
	const MethodInfo* stage = owner != NULL ? il2cpp_class_get_method_from_name(owner, "get_dbBattleStage", 0) : NULL;
	Il2CppObject* battle = stage != NULL ? il2cpp_runtime_invoke(stage, NULL, NULL, &thrown) : NULL;
	const MethodInfo* tutorial = battle != NULL && thrown == NULL ? il2cpp_class_get_method_from_name(il2cpp_object_get_class(battle), "get_isTutorial", 0) : NULL;
	Il2CppObject* yes = tutorial != NULL ? il2cpp_runtime_invoke(tutorial, battle, NULL, &thrown) : NULL;
	if (yes != NULL && thrown == NULL && *(bool*)il2cpp_object_unbox(yes)) return;
	thrown = NULL;
	const MethodInfo* get = owner != NULL ? il2cpp_class_get_method_from_name(owner, "get_dbSkill", 0) : NULL;
	Il2CppObject* o = get != NULL ? il2cpp_runtime_invoke(get, NULL, NULL, &thrown) : NULL;
	FieldInfo* field = o != NULL && thrown == NULL ? il2cpp_class_get_field_from_name(il2cpp_object_get_class(o), "m_IsAutoPlay") : NULL;
	bool on = mash_every == 0 || song_frames <= mash_from;
	if (field != NULL) il2cpp_field_set_value(o, field, &on);
	else { MUSE_LOG("prueba: no se pudo encender el modo automático"); auto_from = 0; }
}

static void save_capture()
{
	char path[64];
	// Xenia no deja escribir junto al programa: allí van a la caché.
	snprintf(path, sizeof(path), "cache:/captura%d_%u.bmp", trial, muse_clock.frame);
	const bool saved = render_capture(path + 7) || render_capture(path);
	MUSE_LOG("captura del fotograma %u: %s%s%s", muse_clock.frame, saved ? "guardada" : "no se pudo guardar", walk_shot != NULL && *walk_shot ? ", " : "", walk_shot != NULL ? walk_shot : "");
	muse_player_report();
	muse_memory_report("captura");
	muse_ui_dump_detail = tree > 1;
	if (tree) muse_ui_dump();
	if (tree > 1) render_trace();
}

static void capture()
{
	play_alone();
	if (photo)
	{
		// Con la derecha a la vez es el puntero, no una foto.
		enum { LEFT = 330 + 8, RIGHT = 330 + 9 };
		static bool alone;
		if (muse_input.key_down[LEFT]) alone = true;
		if (muse_input.key_held[RIGHT]) alone = false;
		if (muse_input.key_up[LEFT] && alone) { captures[capture_count < 32 ? capture_count++ : 31] = muse_clock.frame; alone = false; }
	}
	if (long_every != 0 && render_local_sprites() != long_seen)
	{
		long_seen = render_local_sprites();
		if (muse_clock.frame >= long_next) { long_next = muse_clock.frame + long_every; capture_count = 1; captures[0] = muse_clock.frame; }
	}
	if (capture_every != 0 && muse_clock.frame % capture_every == 0) { capture_count = 1; captures[0] = muse_clock.frame; }
	if (look_every != 0 && song_frames >= look_from && song_frames < look_to && song_frames % look_every == 0) { capture_count = 1; captures[0] = muse_clock.frame; }
	if (tour_shot) { capture_count = 1; captures[0] = muse_clock.frame; tour_shot = false; }
	bool wanted = walk_shot != NULL;
	for (uint32_t i = 0; i < capture_count; i++) wanted |= captures[i] == muse_clock.frame;
	if (wanted) save_capture();
	walk_shot = NULL;
}

// Cada ensayo es una copia del programa con su número en el nombre, y así conserva su registro: default_2.xex, default_3.xex.
static int trial_of_name()
{
	const char* image = ExLoadedImageName ? ExLoadedImageName : "";
	const size_t n = strlen(image);
	return n > 6 && image[n - 6] == '_' && image[n - 5] >= '1' && image[n - 5] <= '9' ? image[n - 5] - '0' : 1;
}

// Una línea sin caché cada diez segundos: si la consola se queda parada, se sabe hasta dónde llegó y con cuánta memoria.
static void pulse()
{
	static int64_t last;
	static uint32_t frame;
	const int64_t now = muse_time_us();
	if (last != 0 && now - last < 10000000) return;
	char line[640], memory[320], panels[80];
	uint32_t loaded, us, dropped, missing, ring;
	muse_texture_traffic(&loaded, &us, &dropped);
	render_health(&missing, &ring);
	snprintf(line, sizeof(line), "vivo: fotograma %u, %u por segundo, %s; texturas traidas=%u en %u ms soltadas=%u grises=%u; anillo=%u; paneles %s", (unsigned)muse_clock.frame,
		last != 0 ? (unsigned)((muse_clock.frame - frame) * 1000000ull / (uint64_t)(now - last)) : 0, muse_memory_line(memory, sizeof(memory)),
		(unsigned)loaded, (unsigned)(us / 1000), (unsigned)dropped, (unsigned)missing, (unsigned)ring, muse_panels_line(panels, sizeof(panels)));
	muse_fault_note(line);
	if (last != 0) muse_fault_note(muse_phases_line(line, sizeof(line)));
	last = now;
	frame = muse_clock.frame;
}

int main()
{
	static char folder[128] = "datos";
	MuseStart start = { folder, NULL, 0, false, game_scene, true };
	read_options(&start, folder, sizeof(folder));
	trial = trial_of_name();
	char line[40];
	snprintf(line, sizeof(line), "game:\\fallo_%d.txt", trial);
	muse_fault_open(line);
	snprintf(line, sizeof(line), "ensayo %d", trial);
	muse_fault_note(line);
	// Con salida entrelazada las ventanas de la consola no se ven sobre el juego: nadie podría contestarlas.
	VIDEO_MODE video;
	memset(&video, 0, sizeof(video));
	VdQueryVideoMode(&video);
	if (video.is_interlaced && start.ask_save) { MUSE_LOG("salida entrelazada: no se pregunta por perfil ni lugar"); start.ask_save = false; }
	if (trial == 2) muse_screen_buffers = 3;
	if (trial == 3) start.ask_save = false;
	if (start.game_scene != NULL) read_game_scene(folder);
	if (*game_scene == 0) start.game_scene = NULL;
	if (!muse_player_start(&start)) { MUSE_LOG("el juego no puede empezar"); muse_player_stop(); muse_log_stop(); return 1; }
	while (muse_player_frame()) { capture(); pulse(); press(); }
	const int code = muse_player_stop();
	MUSE_LOG("fin con codigo %d", code);
	muse_log_stop();
	return code;
}
