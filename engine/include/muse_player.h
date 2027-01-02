// Arranque, bucle del fotograma, tiempo, ajustes, entrada y preferencias. Dueño: jugador.
#pragma once
#include "muse_scene.h"
#include "muse_async.h"

// ---- Fases, en orden. Los nombres son los de UnityEngine.PlayerLoop que hacen falta; ver el orden completo en docs/ENGINE.md.
enum MusePhase
{
	MUSE_PHASE_TIME,                 // PlayerUpdateTime; vacía muse_defer
	MUSE_PHASE_WEB,                  // UnityWebRequestUpdate
	MUSE_PHASE_PRELOADING,           // UpdatePreloading: muse_async_update
	MUSE_PHASE_INPUT,                // UpdateInputManager
	MUSE_PHASE_START_EARLY,          // ScriptRunDelayedStartupFrame
	MUSE_PHASE_FIXED_UPDATE,         // cero o más veces por fotograma, con las tres siguientes
	MUSE_PHASE_FIXED_ANIMATION,
	MUSE_PHASE_FIXED_PHYSICS,
	MUSE_PHASE_FIXED_COROUTINES,     // WaitForFixedUpdate
	MUSE_PHASE_MOUSE,                // SendMouseEvents
	MUSE_PHASE_UPDATE,               // ScriptRunBehaviourUpdate, con Start antes
	MUSE_PHASE_COROUTINES,           // ScriptRunDelayedDynamicFrameRate: Invoke, yield null, WaitForSeconds
	MUSE_PHASE_TASKS,                // ScriptRunDelayedTasks: UnitySynchronizationContext.ExecuteTasks
	MUSE_PHASE_ANIMATION,            // DirectorUpdateAnimationBegin y End
	MUSE_PHASE_PARTICLES,
	MUSE_PHASE_LATE_UPDATE,          // ScriptRunBehaviourLateUpdate, con Start antes
	MUSE_PHASE_DESTROY,              // Destroy pendientes: después de LateUpdate y antes de dibujar
	MUSE_PHASE_RECT,                 // UpdateRectTransform
	MUSE_PHASE_CANVAS,               // PlayerUpdateCanvases: willRenderCanvases
	MUSE_PHASE_AUDIO,                // UpdateAudio: órdenes al hilo de sonido
	MUSE_PHASE_RENDER,               // FinishFrameRendering
	MUSE_PHASE_END_OF_FRAME,         // PlayerSendFrameComplete: WaitForEndOfFrame
	MUSE_PHASE_PRESENT,              // PresentAfterDraw
	MUSE_PHASE_MEMORY,               // MemoryFrameMaintenance: trozo de recolección, cuentas
	MUSE_PHASE_COUNT
};

// ---- Tiempo
struct MuseClock
{
	uint32_t frame, rendered_frame;                  // el primer fotograma es el 1
	double time, unscaled_time, fixed_time, fixed_unscaled_time, level_time, realtime;
	float delta, unscaled_delta, smooth_delta, scale, fixed_delta, maximum_delta, maximum_particle_delta;
	int32_t capture_rate;
	bool in_fixed_step;                              // Time.time y deltaTime dan entonces los del paso fijo
};
extern MuseClock muse_clock;

// ---- Ajustes leídos de globalgamemanagers
struct MuseSettings
{
	char *product, *company, *version, *unity_version;
	bool run_in_background, multithreaded_rendering;
	int32_t target_frame_rate, vsync, quality;
	int32_t width, height, refresh;                  // lo que se declara a C#
	// Etiquetas propias del proyecto. Su valor en los datos y en MuseGameObject::tag es 20000 + índice. Las de Unity son fijas:
	// 0 Untagged, 1 Respawn, 2 Finish, 3 EditorOnly, 5 MainCamera, 6 Player, 7 GameController.
	char* tags[64]; int32_t tag_count;
	char* layers[32];
	struct SortingLayer { char* name; int32_t id; } sorting_layers[16]; int32_t sorting_layer_count;   // en orden de dibujo
	int32_t loading_priority;                        // Application.backgroundLoadingPriority
	float splash_color[4];                           // fondo de la pantalla de arranque
};
extern MuseSettings muse_settings;
int32_t muse_tag_find(const char* name);             // valor de la etiqueta, propia o de Unity; -1 si no existe
int32_t muse_sorting_layer_value(int32_t id);        // posición menos la de la predeterminada (id 0), como m_SortingLayer en los datos: puede ser negativa
void muse_quality_set(int32_t level);

// ---- Rutas: las que ve C# y dónde están de verdad
const char* muse_path_data();
const char* muse_path_streaming();
const char* muse_path_persistent();

// ---- Entrada: foto del fotograma. La escribe el módulo input con el mando de la consola.
struct MuseInput
{
	uint8_t key_held[512], key_down[512], key_up[512];                   // KeyCode; incluye JoystickNButtonM
	float axes[4][10];
	bool connected[4];
	MuseVector2 mouse, wheel;
	bool any, any_down, mouse_present;
};
extern MuseInput muse_input;
extern bool muse_heap_buttons;                           // y los botones de la interfaz, por panel
extern bool muse_heap_holders;                           // y qué sostiene a los sonidos grandes
extern int muse_gc_quota;                                // bloques que el recolector puede marcar por fotograma si sobra memoria; 0: sin cuota
void muse_hitch_threshold(uint32_t ms);                  // desde cuántos ms se anota un fotograma como tirón
extern bool muse_heap_watch;                             // prueba: censo de los objetos de C# vivos (player/heap.cpp)
extern char muse_heap_names[160];                        // y de estas clases, separadas por comas, el camino más corto hasta la raíz
void muse_heap_census(const char* when);
void muse_who(int mode);                                 // prueba: quién tiene la memoria de malloc (player/allocations.cpp)
void muse_input_script(uint16_t buttons);                // diagnóstico: mando simulado en el primer puerto
extern const char* muse_keyboard_answer;                // prueba: lo que trae ya escrito el teclado de la consola
extern bool muse_ui_dump_detail;                         // además, de cada botón, sus campos y quién lo usa: segundos por botón en la consola
void muse_ui_dump();                                     // diagnóstico: raíces activas y botones que se podrían pulsar

// ---- PlayerPrefs: archivo propio; escribe otro hilo, a un temporal que luego se renombra
bool muse_prefs_has(const char* key);
const char* muse_prefs_get(const char* key);         // texto; los números se guardan como texto con su tipo delante
void muse_prefs_set(const char* key, char type, const char* value);
void muse_prefs_delete(const char* key);             // NULL borra todo
void muse_prefs_save();

// ---- Programa
// frames 0: sin límite. game_scene: clave de Addressables de la escena con la que empieza; NULL, la 0 de los datos.
struct MuseStart { const char* data; const char* test_scene; uint32_t frames; bool strict; const char* game_scene; bool ask_save; };
// Antes de ejecutar código del juego: ClassLibraryInitializer.Init, UnhandledExceptionHandler.RegisterUECatcher y
// UnitySynchronizationContext.InitializeSynchronizationContext (muse_calls.gen.h).
// Inicio completo hasta la escena 0 ya despierta (docs/ENGINE.md, "Arranque"). false si algo impide seguir.
bool muse_player_start(const MuseStart* start);
bool muse_player_frame();                            // false cuando hay que salir
void muse_player_quit(int code);                     // Application.Quit: pregunta con WantsToQuit y sale al acabar el fotograma
int muse_player_stop();                              // OnApplicationQuit, OnDisable, OnDestroy, informes
void muse_player_report();                           // cuentas de todos los módulos, al registro
// Fallos del procesador: los anota en el registro y en ese archivo antes de que la consola cierre el programa.
void muse_fault_open(const char* path);          // de la consola: game:\\fallo.txt
extern volatile bool muse_sample_due;                // perfil.cpp: toca anotar la pila en la próxima petición de memoria
void muse_sample();
void muse_profile_start();
// Con perfil=1, tiempo por clase y mensaje: lo que dura el mensaje sin contar los que lanza dentro.
struct MuseSpan
{
	const void* klass; int message; int64_t from, outer;
	MuseSpan(const void* k, int m) : klass(k), message(m), from(0) { if (muse_profiling) begin(); }
	~MuseSpan() { if (from != 0) end(); }
	void begin(); void end();
	static bool muse_profiling;
};
void muse_profile_frame(bool slow);
void muse_fault_note(const char* text);              // una línea más en los dos sitios, sin caché
// registro.cpp: las líneas las escribe un hilo aparte, a bloques. notes_to es el archivo de los fallos.
void muse_log_start(uint32_t notes_to);
bool muse_log_running();
void muse_log_note(const char* line, uint32_t bytes);
void muse_log_flush();                               // antes de cerrar por un fallo
void muse_log_stop();
const char* muse_phases_line(char* out, size_t size);
void muse_run_initializers(int load_type);           // RuntimeInitializeLoadType, con la lista de los datos
