// Arranque, fases del fotograma y cierre. Es el único que llama a los demás módulos en un orden fijo.
#include "player.h"
#include "muse_render.h"
#include "muse_ui.h"
#include "muse_media.h"
#include "xsdk/thread.h"

extern "C" __attribute__((weak)) volatile unsigned xenon_gc_stops, xenon_gc_stopped_us, xenon_gc_by_growth, xenon_gc_by_finish;      // compat/xenon_gc.c
extern "C" __attribute__((weak)) volatile int xenon_gc_may_grow, xenon_gc_slices;
extern "C" __attribute__((weak)) volatile unsigned xenon_gc_slice_ticks;
int muse_gc_quota = 0;

namespace
{
const MuseModule* const modules[] = {
#define X(name) &muse_module_##name,
	MUSE_MODULES(X)
#undef X
};
enum { MODULES = sizeof(modules) / sizeof(modules[0]) };

bool started, tasks_ready, quit_asked, focused = true, focus_sent;
int quit_code;
uint32_t frame_limit, cleaned_frame;

// Tirones: un fotograma más largo que esto se anota con lo que tardó cada fase, sin contar la espera de la pantalla.
enum { HITCHES = 200 };
uint32_t hitch_us = 120000;
int64_t phase_us[MUSE_PHASE_COUNT], phase_sum[MUSE_PHASE_COUNT];
uint32_t phase_frames;
const char* const phase_names[MUSE_PHASE_COUNT] = { "tiempo", "red", "carga", "entrada", "start", "fijo", "animacion fija", "fisica", "corrutinas fijas", "raton", "update", "corrutinas", "tareas", "animacion", "particulas",
	"late", "destruir", "rect", "lienzos", "sonido", "dibujo", "fin", "presentar", "memoria" };
// Limpiar para la partida un cuarto de segundo. Al cambiar de escena no se nota y se hace con margen; dentro de una canción casi nunca
// recuperaba nada, así que ahí se espera a que falte de verdad. Si no sirvió de mucho, se espera el doble cada vez.
enum { GROW_MEMORY = 24 << 20, LOAD_MEMORY = 40 << 20, SCENE_MEMORY = 24 << 20, LOW_MEMORY = 8 << 20, CLEAN_EVERY = 600, CLEAN_LATEST = 9600, CLEAN_WORTH = 2 << 20 };
uint32_t clean_wait = CLEAN_EVERY;

template<class F> bool each_module(F call)
{
	for (int i = 0; i < MODULES; i++) if (modules[i] != NULL && !call(modules[i])) return false;
	return true;
}

int64_t loading_budget()
{
	// Application.backgroundLoadingPriority: los milisegundos por fotograma que documenta Unity.
	static const uint8_t ms[] = { 2, 4, 10, 10, 50 };
	const int32_t p = muse_settings.loading_priority;
	return ms[p >= 0 && p <= 4 ? p : 1] * 1000;
}

// La interfaz de la consola encima del juego equivale a perder el foco. El bucle no se para: quien dibuja debajo de ella
// tiene que seguir presentando fotogramas.
void check_focus()
{
	const bool now = input_focus();
	if (focus_sent && now == focused) return;
	const bool first = !focus_sent;
	focus_sent = true;
	focused = now;
	bool value = focused;
	muse_guard("Application.focusChanged", [&] { muse_call_Application_InvokeFocusChanged(value); });
	muse_broadcast(MUSE_MSG_OnApplicationFocus, &value);
	if (muse_settings.run_in_background || (first && focused)) return;
	bool paused = !focused;
	muse_broadcast(MUSE_MSG_OnApplicationPause, &paused);
}

void maintain_memory()
{
	il2cpp_gc_collect_a_little();
	// Con cuota= el recolector no trabaja en las cargas mientras quede memoria. Apagado: ganaba un 5 % a cambio de 25 MB, y Xenia se paró una vez.
	const size_t spare = muse_memory_free();
	if (&xenon_gc_may_grow) xenon_gc_may_grow = spare < (size_t)GROW_MEMORY ? 0 : muse_gc_quota == 0 || spare < (size_t)LOAD_MEMORY ? 2 : 2 + (int)((spare - LOAD_MEMORY) >> 22);
	if (&xenon_gc_slices) xenon_gc_slices = muse_gc_quota > 0 ? muse_gc_quota : 1 << 30;
	muse_texture_maintain();
	const uint32_t frame = muse_clock.frame;
	// Otra escena es otro reparto: lo que no sirvió en la anterior puede servir ahora.
	static int32_t cleaned_scene;
	const MuseSceneInfo* scene = muse_scene_active();
	const bool changed = scene != NULL && scene->handle != cleaned_scene;
	if (changed) { cleaned_scene = scene->handle; clean_wait = CLEAN_EVERY; cleaned_frame = 0; }
	else if (frame % 60 != 0) return;
	const size_t before = muse_memory_free();
	if (before >= (size_t)(changed ? SCENE_MEMORY : LOW_MEMORY)) { clean_wait = CLEAN_EVERY; return; }
	if (cleaned_frame != 0 && frame - cleaned_frame < clean_wait) return;
	cleaned_frame = frame;
	muse_guard("Application.lowMemory", [] { muse_call_Application_CallLowMemory(); });
	const uint32_t loose = muse_object_unload_unused();
	il2cpp_gc_collect(2);
	render_memory_reclaim();
	const size_t after = muse_memory_free();
	if (after >= before + CLEAN_WORTH) clean_wait = CLEAN_EVERY;
	else if (clean_wait < CLEAN_LATEST) clean_wait *= 2;
	MUSE_LOG("memoria baja: %u recursos sueltos; libre=%u KiB, antes %u; la próxima, en %u fotogramas", loose, (unsigned)(after >> 10), (unsigned)(before >> 10), (unsigned)clean_wait);
}

void do_phase(int phase)
{
	switch (phase)
	{
	case MUSE_PHASE_TIME: time_frame(); muse_defer_run(); muse_object_destroy_pending(muse_clock.time); break;
	case MUSE_PHASE_WEB: web_update(); break;
	case MUSE_PHASE_PRELOADING: muse_async_update(loading_budget()); break;
	case MUSE_PHASE_INPUT: input_update(); input_event_frame(); check_focus(); break;
	case MUSE_PHASE_START_EARLY: muse_start_pending(); break;
	case MUSE_PHASE_FIXED_UPDATE: muse_start_pending(); muse_tick(MUSE_TICK_FIXED); break;
	case MUSE_PHASE_FIXED_ANIMATION: muse_animator_update(muse_clock.fixed_delta, true); break;
	case MUSE_PHASE_FIXED_COROUTINES: muse_coroutine_resume(MUSE_RESUME_FIXED); break;
	case MUSE_PHASE_MOUSE: if (muse_input.mouse_present) muse_guard("SendMouseEvents", [] { muse_call_SendMouseEvents_DoSendMouseEvents(0); }); break;
	case MUSE_PHASE_UPDATE: muse_start_pending(); muse_tick(MUSE_TICK_UPDATE); break;
	case MUSE_PHASE_COROUTINES: muse_invoke_run(muse_clock.time); muse_coroutine_resume(MUSE_RESUME_UPDATE); break;
	case MUSE_PHASE_TASKS: if (tasks_ready) muse_guard("UnitySynchronizationContext.ExecuteTasks", [] { muse_call_UnitySynchronizationContext_ExecuteTasks(); }); break;
	case MUSE_PHASE_ANIMATION: muse_animator_update(muse_clock.delta, false); break;
	case MUSE_PHASE_LATE_UPDATE: muse_start_pending(); muse_tick(MUSE_TICK_LATE); break;
	case MUSE_PHASE_DESTROY: muse_object_destroy_pending(muse_clock.time); break;
	case MUSE_PHASE_RECT: muse_rect_flush(); break;
	case MUSE_PHASE_CANVAS: muse_font_frame(); muse_canvas_update(); break;
	case MUSE_PHASE_RENDER: muse_canvas_submit(); muse_render_frame(); muse_clock.rendered_frame++; break;
	case MUSE_PHASE_END_OF_FRAME: muse_coroutine_resume(MUSE_RESUME_END_OF_FRAME); break;
	case MUSE_PHASE_MEMORY: maintain_memory(); break;
	default: break;
	}
	each_module([phase](const MuseModule* m) { if (m->phase != NULL) m->phase(phase); return true; });
	if (phase == MUSE_PHASE_PRESENT) time_wait();
}
void run_phase(int phase)
{
	const int64_t from = muse_time_us();
	player_loop_before(phase);
	do_phase(phase);
	player_loop_after(phase);
	phase_us[phase] += muse_time_us() - from;
}

void note_hitch()
{
	static uint32_t noted, loaded, late, dropped, stops, stopped, grown, finished, sliced;
	const uint32_t slices = &xenon_gc_slice_ticks ? xenon_gc_slice_ticks : 0;
	uint32_t l, u, d;
	muse_texture_traffic(&l, &u, &d);
	const uint32_t s = &xenon_gc_stops ? xenon_gc_stops : 0, w = &xenon_gc_stopped_us ? xenon_gc_stopped_us : 0;
	const uint32_t g = &xenon_gc_by_growth ? xenon_gc_by_growth : 0, f = &xenon_gc_by_finish ? xenon_gc_by_finish : 0;
	int64_t total = 0;
	for (int i = 0; i < MUSE_PHASE_COUNT; i++) if (i != MUSE_PHASE_PRESENT) total += phase_us[i];
	if (total >= hitch_us && (noted < HITCHES || hitch_us < 10000))
	{
		char line[400];
		int n = snprintf(line, sizeof(line), "tiron: fotograma %u, %u ms:", (unsigned)muse_clock.frame, (unsigned)(total / 1000));
		for (int i = 0; i < MUSE_PHASE_COUNT; i++) if (phase_us[i] >= 5000 && n < 280) n += snprintf(line + n, sizeof(line) - n, " %s=%u", phase_names[i], (unsigned)(phase_us[i] / 1000));
		snprintf(line + n, sizeof(line) - n, " | texturas traidas=%u en %u ms, soltadas=%u; recolector paradas=%u en %u ms (crecer %u, cerrar %u), por partes %u ms, de %u KiB; libre=%u", (unsigned)(l - loaded), (unsigned)((u - late) / 1000), (unsigned)(d - dropped),
			(unsigned)(s - stops), (unsigned)((w - stopped) / 1000), (unsigned)(g - grown), (unsigned)(f - finished), (unsigned)((slices - sliced) / 49875), (unsigned)(il2cpp_gc_get_heap_size() >> 10), (unsigned)(muse_memory_free() >> 10));
		muse_fault_note(line);
		noted++;
		if (hitch_us < 10000)              // midiendo un tramo fotograma a fotograma: todas las fases, en microsegundos
		{
			n = snprintf(line, sizeof(line), "tramo: %u", (unsigned)muse_clock.frame);
			for (int i = 0; i < MUSE_PHASE_COUNT && n < 360; i++) if (i != MUSE_PHASE_PRESENT) n += snprintf(line + n, sizeof(line) - n, " %s=%u", phase_names[i], (unsigned)phase_us[i]);
			MUSE_LOG("%s", line);
		}
	}
	muse_profile_frame(total >= hitch_us);
	loaded = l; late = u; dropped = d; stops = s; stopped = w; grown = g; finished = f; sliced = slices;
	for (int i = 0; i < MUSE_PHASE_COUNT; i++) phase_sum[i] += phase_us[i];
	phase_frames++;
	memset(phase_us, 0, sizeof(phase_us));
}

bool load_first_scene()
{
	const char* path = muse_build_scene_path(0);
	if (path == NULL) { MUSE_LOG("error: los datos no tienen escena inicial"); return false; }
	if (muse_scene_load(path, 0, 0, false) == NULL) { MUSE_LOG("error: no se pudo pedir la escena inicial"); return false; }
	// Todavía no hay fotogramas: se integra sin reparto hasta que esté despierta.
	for (int idle = 0;;)
	{
		const MuseSceneInfo* s = muse_scene_active();
		if (s != NULL && s->state == MUSE_SCENE_LOADED && s->build_index == 0) return true;
		idle = muse_async_pending() == 0 ? idle + 1 : 0;
		if (idle > 10) { MUSE_LOG("error: la escena inicial no llegó a cargarse"); return false; }
		muse_fatal_check();
		muse_defer_run();
		muse_async_update(50000);
		xsdk_thread_sleep(1);
	}
}
}

bool muse_player_start(const MuseStart* start)
{
	if (started) return false;
	time_reset();
	frame_limit = start->frames;
	il2cpp_set_data_dir("Data");
	il2cpp_set_config_dir("Data/etc");
	if (!il2cpp_init("muse360")) { MUSE_LOG("error: il2cpp no arranca; falta Data/Metadata"); return false; }
	muse_icalls_register(!start->strict);
	const unsigned fields = muse_fields_check(), calls = muse_calls_missing();
	if (fields != 0 || calls != 0) { MUSE_LOG("error: campos distintos=%u metodos ausentes=%u", fields, calls); return false; }
	started = true;
	paths_open();
	bool ok = each_module([](const MuseModule* m) { if (m->init == NULL || m->init()) return true; MUSE_LOG("error: el modulo %s no arranca", m->name); return false; });
	if (!ok) return false;
	muse_guard("ClassLibraryInitializer.Init", [] { muse_call_ClassLibraryInitializer_Init(); });
	muse_guard("UnhandledExceptionHandler.RegisterUECatcher", [] { muse_call_UnhandledExceptionHandler_RegisterUECatcher(); });
	tasks_ready = muse_guard("UnitySynchronizationContext", [] { muse_call_UnitySynchronizationContext_InitializeSynchronizationContext(); });
	muse_step(1, "il2cpp iniciado");

	if (start->data != NULL)
	{
		if (!muse_file_mount(start->data) || !muse_player_data_open()) { MUSE_LOG("error: no se pueden abrir los datos en %s", start->data); return false; }
		if (!settings_read()) { MUSE_LOG("error: faltan ajustes en los datos"); return false; }
		muse_step(2, "ajustes leidos");
	}
	ok = each_module([](const MuseModule* m) { if (m->settings == NULL || m->settings()) return true; MUSE_LOG("error: el modulo %s no acepta los ajustes", m->name); return false; });
	if (!ok) return false;

	if (start->test_scene != NULL)
	{
		// Escena vacía con ese nombre: la llena quien llama. No toca ninguna escena de los datos.
		muse_scene_set_active(muse_scene_new(start->test_scene, -1));
		return true;
	}
	if (start->data == NULL) { MUSE_LOG("error: sin datos solo vale una escena de prueba"); return false; }
	muse_run_initializers(4); muse_run_initializers(2); muse_run_initializers(3); muse_run_initializers(1);
	muse_step(3, "inicializadores previos ejecutados");
	if (start->game_scene != NULL) return start_game_scene(start->game_scene, start->ask_save);
	if (!load_first_scene()) return false;
	muse_step(4, "escena inicial leida");
	muse_step(5, "Awake y OnEnable");
	muse_run_initializers(0);
	muse_step(6, "sceneLoaded e inicializadores posteriores");
	return true;
}

// Microsegundos por fotograma de cada fase desde la última vez que se preguntó.
const char* muse_phases_line(char* out, size_t size)
{
	int n = snprintf(out, size, "fases en us:");
	for (int i = 0; i < MUSE_PHASE_COUNT; i++)
	{
		const uint32_t mean = phase_frames ? (uint32_t)(phase_sum[i] / phase_frames) : 0;
		if (mean >= 50 && n > 0 && (size_t)n + 32 < size) n += snprintf(out + n, size - (size_t)n, " %s=%u", phase_names[i], (unsigned)mean);
		phase_sum[i] = 0;
	}
	phase_frames = 0;
	return out;
}
bool muse_player_frame()
{
	if (!started) return false;
	muse_fatal_check();
	for (int phase = 0; phase < MUSE_PHASE_COUNT; phase++)
	{
		if (phase == MUSE_PHASE_FIXED_UPDATE)
		{
			while (time_fixed_begin())
			{
				for (int p = MUSE_PHASE_FIXED_UPDATE; p <= MUSE_PHASE_FIXED_COROUTINES; p++) run_phase(p);
				time_fixed_end();
			}
			phase = MUSE_PHASE_FIXED_COROUTINES;
			continue;
		}
		run_phase(phase);
	}
	note_hitch();
	if (frame_limit != 0 && muse_clock.frame >= frame_limit) return false;
	if (!quit_asked) return true;
	bool agreed = true;
	muse_guard("Application.wantsToQuit", [&] { agreed = muse_call_Application_Internal_ApplicationWantsToQuit(); });
	if (!agreed) quit_asked = false;
	return !agreed;
}

void muse_player_report() { each_module([](const MuseModule* m) { if (m->report != NULL) m->report(); return true; }); }

void muse_player_quit(int code)
{
	if (!quit_asked) MUSE_LOG("salida pedida con codigo %d en el fotograma %u", code, muse_clock.frame);
	muse_step(8, "el programa pide salir");
	quit_asked = true;
	quit_code = code;
}

int muse_player_stop()
{
	if (!started) return quit_code;
	started = false;
	muse_broadcast(MUSE_MSG_OnApplicationQuit, NULL);
	muse_guard("Application.quitting", [] { muse_call_Application_Internal_ApplicationQuit(); });
	// Las raíces se apuntan antes de destruir la primera: un OnDestroy puede cambiar las listas.
	MuseArray<MuseId> roots = { NULL, 0, 0 };
	for (uint32_t i = 0; i < muse_scene_count(); i++)
	{
		const MuseSceneInfo* s = muse_scene_at(i);
		for (uint32_t k = 0; s != NULL && k < s->roots.count; k++) roots.push(s->roots[k]->game_object->id, MUSE_MEM_MISC);
	}
	if (const MuseSceneInfo* s = muse_scene_get(muse_scene_persistent()))
		for (uint32_t k = 0; k < s->roots.count; k++) roots.push(s->roots[k]->game_object->id, MUSE_MEM_MISC);
	for (uint32_t i = 0; i < roots.count; i++) if (MuseObject* o = muse_object_find(roots[i])) muse_object_destroy_now(o, false);
	MUSE_LOG("cierre: raices=%u fotogramas=%u excepciones=%u", roots.count, muse_clock.frame, muse_exception_count());
	roots.clear();
	muse_defer_run();
	web_close();
	prefs_close();
	log_report();
	muse_player_report();
	for (int i = MODULES; i-- > 0;) if (modules[i] != NULL && modules[i]->shutdown != NULL) modules[i]->shutdown();
	muse_icalls_report();
	muse_warn_report();
	muse_memory_report("cierre");
	return quit_code;
}

uint32_t muse_fast_frame();                                // para los atajos que van dentro del código convertido del juego
uint32_t muse_fast_frame() { return muse_clock.frame; }
void muse_hitch_threshold(uint32_t ms) { if (ms != 0) hitch_us = ms * 1000; }
