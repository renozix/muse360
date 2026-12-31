// Lo que C# pregunta sobre el programa y el equipo: Application, Debug, Screen, SystemInfo, Cursor, Display, Profiler y sueltos.
//
// El juego y sus datos se compilaron para Windows de 64 bits, y Addressables, Rewired y otros eligen datos y ramas por la
// plataforma. Por eso Application.platform y la familia del sistema dicen Windows, y el modelo del equipo dice lo que es.
#include "player.h"
#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
extern "C" uint32_t xsdk_system_language(void);

enum { PLATFORM_WINDOWS_PLAYER = 2, FAMILY_WINDOWS = 2, DEVICE_DESKTOP = 3, GRAPHICS_DIRECT3D11 = 2 };

void only_main(const char* function)
{
	char text[160];
	snprintf(text, sizeof(text), "%s can only be called from the main thread.", function);
	muse_warn_once("fuera del hilo principal", function);
	muse_throw("UnityEngine", "UnityException", text);
}

// ---- Rutas. "/game:/Data" empieza por barra, así que C# la da por absoluta, y xsdk vuelve a empezar en el nombre de la
// unidad, así que el archivo es game:\Data.
static const char data_path[] = "/game:/Data", streaming_path[] = "/game:/Data/StreamingAssets";
static char persistent_path[32] = "/game:/save";

static bool writable(const char* folder)
{
	char file[64];
	if (mkdir(folder, 0755) != 0 && errno != EEXIST) return false;
	snprintf(file, sizeof(file), "%s/.prueba", folder);
	FILE* f = fopen(file, "wb");
	if (f == NULL) return false;
	const bool ok = fputc('x', f) != EOF;
	const bool closed = fclose(f) == 0;
	unlink(file);
	return ok && closed;
}

void paths_open()
{
	static const char* const folders[] = { "/game:/save", "/cache:/save" };
	for (int i = 0; i < 2; i++)
		if (writable(folders[i])) { strcpy(persistent_path, folders[i]); MUSE_LOG("partida en %s", persistent_path); return; }
	muse_warn_once("sin sitio donde escribir la partida", NULL);
}

const char* muse_path_data() { return data_path; }
const char* muse_path_streaming() { return streaming_path; }
const char* muse_path_persistent() { return persistent_path; }

// ---- Application
void muse_Application_Quit(int32_t exitCode) { ONLY_MAIN(); muse_player_quit(exitCode); }
Il2CppString* muse_Application_get_dataPath() { return muse_string_new(data_path); }
Il2CppString* muse_Application_get_streamingAssetsPath() { return muse_string_new(streaming_path); }
Il2CppString* muse_Application_get_persistentDataPath() { return muse_string_new(persistent_path); }
// Lo temporal va con la partida: es lo único escribible que no se vacía por su cuenta.
Il2CppString* muse_Application_get_temporaryCachePath() { return muse_string_new(persistent_path); }
Il2CppString* muse_Application_get_productName() { return muse_string_new(muse_settings.product); }
// Los datos no traen el identificador del programa: se compone como el que propone Unity.
Il2CppString* muse_Application_get_identifier()
{
	char text[160];
	snprintf(text, sizeof(text), "com.%s.%s", muse_settings.company ? muse_settings.company : "", muse_settings.product ? muse_settings.product : "");
	return muse_string_new(text);
}
Il2CppString* muse_Application_get_companyName() { return muse_string_new(muse_settings.company); }
Il2CppString* muse_Application_get_version() { return muse_string_new(muse_settings.version); }
Il2CppString* muse_Application_get_unityVersion() { return muse_string_new(muse_settings.unity_version); }
Il2CppString* muse_Application_get_cloudProjectId() { return muse_string_new(""); }
bool muse_Application_get_isFocused() { return input_focus(); }
bool muse_Application_get_isPlaying() { return true; }
bool muse_Application_get_isBatchMode() { return false; }
int32_t muse_Application_get_platform() { return PLATFORM_WINDOWS_PLAYER; }
bool muse_Application_get_runInBackground() { return muse_settings.run_in_background; }
void muse_Application_set_runInBackground(bool value) { ONLY_MAIN(); muse_settings.run_in_background = value; }
void muse_Application_set_backgroundLoadingPriority(int32_t value) { ONLY_MAIN(); muse_settings.loading_priority = value; muse_step(7, "Start ejecutado y prioridad de carga cambiada"); }
int32_t muse_Application_get_targetFrameRate() { return muse_settings.target_frame_rate; }
void muse_Application_set_targetFrameRate(int32_t value) { ONLY_MAIN(); muse_settings.target_frame_rate = value; }
int32_t muse_Application_get_internetReachability() { return 0; }      // NotReachable
void muse_Application_OpenURL(Il2CppString*) { muse_warn_once("Application.OpenURL", "la consola no tiene navegador"); }

int32_t muse_Application_get_systemLanguage()
{
	// Idioma de la consola a SystemLanguage: inglés, japonés, alemán, francés, español, italiano, coreano, chino
	// tradicional, portugués, chino simplificado, polaco y ruso.
	static const uint8_t to_unity[] = { 10, 10, 22, 15, 14, 34, 21, 23, 41, 28, 40, 27, 30 };
	const uint32_t language = xsdk_system_language();
	return language < sizeof(to_unity) ? to_unity[language] : 10;
}

// ---- Registro. Los textos son del juego: aquí solo se cuentan. Application.logMessageReceived sí los recibe.
static bool log_callback;
static uint32_t log_count[5], log_missing;               // LogType: Error, Assert, Warning, Log, Exception
void muse_Application_SetLogCallbackDefined(bool defined) { log_callback = defined; }

void log_report() { MUSE_LOG("Debug: errores=%u (biblioteca ausente=%u) afirmaciones=%u avisos=%u textos=%u excepciones=%u", log_count[0], log_missing, log_count[1], log_count[2], log_count[3], log_count[4]); }

void muse_DebugLogHandler_Internal_Log(int32_t level, int32_t options, Il2CppString* msg, Il2CppObject*)
{
	if (level < 0 || level > 4) level = 3;
	__atomic_fetch_add(&log_count[level], 1u, __ATOMIC_RELAXED);
	if (level == 0)
	{
		// El texto es del juego y no se escribe, pero un error por una biblioteca que no existe aquí conviene distinguirlo.
		char* text = muse_string_dup(msg, MUSE_MEM_MISC);
		if (strstr(text, "DllNotFoundException") != NULL) __atomic_fetch_add(&log_missing, 1u, __ATOMIC_RELAXED);
		muse_free(text);
	}
	if (level == 0 || level == 1) muse_trace("Debug.LogError");
	if (!log_callback) return;
	// Quien escuche puede volver a escribir en el registro.
	static __thread bool inside;
	if (inside) return;
	inside = true;
	muse_guard("Application.logMessageReceived", [&]
	{
		Il2CppString* trace = level <= 1 && !(options & 1) ? muse_call_StackTraceUtility_ExtractStackTrace() : muse_string_new("");
		muse_call_Application_CallLogCallback(msg, trace, level, muse_is_main_thread());
	});
	inside = false;
}
void muse_DebugLogHandler_Internal_LogException(Il2CppException* exception, Il2CppObject*)
{
	__atomic_fetch_add(&log_count[4], 1u, __ATOMIC_RELAXED);
	if (exception != NULL) muse_report_exception("Debug.LogException", exception);
}
void muse_UnityLogWriter_WriteStringToUnityLogImpl(Il2CppString*) { __atomic_fetch_add(&log_count[3], 1u, __ATOMIC_RELAXED); }
bool muse_Debug_get_isDebugBuild() { return false; }
void muse_Debug_DrawLine_Injected(MuseVector3*, MuseVector3*, MuseColor*, float, bool) {}       // solo se ve en el editor
int32_t muse_Debug_ExtractStackTraceNoAlloc(uint8_t* buffer, int32_t bufferMax, Il2CppString*) { if (bufferMax > 0) buffer[0] = 0; return 0; }

// ---- Pantalla. La salida es fija: la elige la consola.
void muse_Screen_SetResolution(int32_t width, int32_t height, int32_t, int32_t)
{
	if (width != muse_settings.width || height != muse_settings.height) muse_warn_once("Screen.SetResolution", "la salida es fija");
}
void muse_Screen_get_currentResolution_Injected(MuseResolution* ret) { ret->m_Width = muse_settings.width; ret->m_Height = muse_settings.height; ret->m_RefreshRate = muse_settings.refresh; }
Il2CppArray* muse_Screen_get_resolutions()
{
	static Il2CppClass* element;
	if (element == NULL) element = il2cpp_class_from_name(il2cpp_assembly_get_image(il2cpp_domain_assembly_open(il2cpp_domain_get(), "UnityEngine.CoreModule")), "UnityEngine", "Resolution");
	Il2CppArray* a = il2cpp_array_new(element, 1);
	muse_Screen_get_currentResolution_Injected(muse_items<MuseResolution>(a));
	return a;
}
int32_t muse_Screen_get_width() { return muse_settings.width; }
int32_t muse_Screen_get_height() { return muse_settings.height; }
float muse_Screen_get_dpi() { return 96; }              // el valor de Windows sin escalado
bool muse_Screen_get_fullScreen() { return true; }
int32_t muse_Screen_get_fullScreenMode() { return 1; }  // FullScreenWindow
int32_t muse_Screen_GetScreenOrientation() { return 3; }                // LandscapeLeft
void muse_Screen_RequestOrientation(int32_t) {}         // sin sensores: no tiene efecto en un equipo de mesa
void muse_Screen_SetOrientationEnabled(int32_t, bool) {}
void muse_Screen_set_sleepTimeout(int32_t) {}           // solo dispositivos móviles

void muse_Display_GetRenderingExtImpl(intptr_t, int32_t* w, int32_t* h) { *w = muse_settings.width; *h = muse_settings.height; }
void muse_Display_GetSystemExtImpl(intptr_t, int32_t* w, int32_t* h) { *w = muse_settings.width; *h = muse_settings.height; }
int32_t muse_Display_RelativeMouseAtImpl(int32_t, int32_t, int32_t* rx, int32_t* ry) { *rx = *ry = 0; return 0; }     // todo cero: una sola pantalla
bool muse_Display_RequiresBlitToBackbufferImpl(intptr_t) { return false; }
bool muse_Display_RequiresSrgbBlitToBackbufferImpl(intptr_t) { return false; }

static int32_t cursor_lock;
static bool cursor_visible = true;
void muse_Cursor_SetCursor_Injected(Il2CppObject* texture, MuseVector2* hotspot, int32_t) { MuseObject* t = muse_native(texture); input_cursor(t ? t->id : 0, hotspot); }
int32_t muse_Cursor_get_lockState() { return cursor_lock; }
void muse_Cursor_set_lockState(int32_t value) { cursor_lock = value; }
bool muse_Cursor_get_visible() { return cursor_visible; }
void muse_Cursor_set_visible(bool value) { cursor_visible = value; }

// ---- Equipo
Il2CppString* muse_SystemInfo_GetDeviceModel() { return muse_string_new("Xbox 360"); }
Il2CppString* muse_SystemInfo_GetDeviceName() { return muse_string_new("Xbox 360"); }
Il2CppString* muse_SystemInfo_GetDeviceUniqueIdentifier() { return muse_string_new("n/a"); }    // SystemInfo.unsupportedIdentifier
Il2CppString* muse_SystemInfo_GetProcessorType() { return muse_string_new("IBM Xenon"); }
Il2CppString* muse_SystemInfo_GetOperatingSystem() { return muse_string_new("Xbox 360"); }
int32_t muse_SystemInfo_GetProcessorCount() { return 6; }
int32_t muse_SystemInfo_GetPhysicalMemoryMB() { return 512; }
Il2CppString* muse_SystemInfo_GetGraphicsDeviceName() { return muse_string_new("Xenos"); }
Il2CppString* muse_SystemInfo_GetGraphicsDeviceVendor() { return muse_string_new("ATI"); }
Il2CppString* muse_SystemInfo_GetGraphicsDeviceVersion() { return muse_string_new("Direct3D 9 [Xenos]"); }
bool muse_SystemInfo_GetGraphicsMultiThreaded() { return false; }
int32_t muse_SystemInfo_GetMaxTextureSize() { return 8192; }
int32_t muse_SystemInfo_GetMaxCubemapSize() { return 8192; }
bool muse_SystemInfo_SupportsAccelerometer() { return false; }
bool muse_SystemInfo_IsGyroAvailable() { return false; }
bool muse_SystemInfo_SupportsLocationService() { return false; }
bool muse_SystemInfo_SupportsInstancing() { return false; }
bool muse_SystemInfo_Supports2DArrayTextures() { return true; }
bool muse_SystemInfo_Supports3DTextures() { return true; }
bool muse_SystemInfo_Supports3DRenderTextures() { return false; }
bool muse_SystemInfo_SupportsCubemapArrayTextures() { return false; }
int32_t muse_SystemInfo_GetOperatingSystemFamily() { return FAMILY_WINDOWS; }
int32_t muse_SystemInfo_GetDeviceType() { return DEVICE_DESKTOP; }
int32_t muse_SystemInfo_GetGraphicsDeviceType() { return GRAPHICS_DIRECT3D11; }   // la única API de los datos
int32_t muse_SystemInfo_GetGraphicsMemorySize() { return 256; }                   // compartida: no hay una cifra propia
int32_t muse_SystemInfo_GetGraphicsShaderLevel() { return 30; }
bool muse_SystemInfo_GetGraphicsUVStartsAtTop() { return true; }
bool muse_SystemInfo_UsesReversedZBuffer() { return false; }
bool muse_SystemInfo_HasHiddenSurfaceRemovalOnGPU() { return false; }
int32_t muse_SystemInfo_SupportedRenderTargetCount() { return 1; }
int32_t muse_SystemInfo_GetCopyTextureSupport() { return 0; }
bool muse_SystemInfo_SupportsComputeShaders() { return false; }
bool muse_SystemInfo_SupportsMotionVectors() { return false; }
bool muse_SystemInfo_SupportsMultisampleAutoResolve() { return false; }
int32_t muse_SystemInfo_SupportsMultisampledTextures() { return 0; }
bool muse_SystemInfo_SupportsShadows() { return false; }

// Los formatos que sabe leer o escribir engine_render.h, dichos con las tres enumeraciones de Unity.
bool muse_SystemInfo_HasRenderTextureNative(int32_t format)
{
	switch (format) { case 0: case 1: case 2: case 7: case 9: case 14: case 20: return true; default: return false; }      // ARGB32, Depth, ARGBHalf, Default, DefaultHDR, RFloat, BGRA32
}
bool muse_SystemInfo_SupportsTextureFormatNative(int32_t format)
{
	// Alpha8, ARGB4444, RGB24, RGBA32, ARGB32, RGB565, DXT1, DXT5, RGBA4444, BGRA32, RGBAHalf, RFloat, R8
	switch (format) { case 1: case 2: case 3: case 4: case 5: case 7: case 10: case 12: case 13: case 14: case 17: case 18: case 63: return true; default: return false; }
}
static bool format_supported(int32_t format, int32_t usage)
{
	switch (usage)
	{
	case 4: case 5:                                       // Render y Blend
		if (format == 48 || format == 49) return usage == 4;
		return format == 4 || format == 8 || format == 57 || format == 59;
	case 0: case 1: case 6: case 7: case 8: case 9:
		switch (format) { case 1: case 4: case 5: case 8: case 48: case 49: case 57: case 59: case 66: case 68: case 96: case 97: case 100: case 101: return true; default: return false; }
	default: return false;
	}
}
bool muse_SystemInfo_IsFormatSupported(int32_t format, int32_t usage) { return format_supported(format, usage); }
int32_t muse_SystemInfo_GetCompatibleFormat(int32_t format, int32_t usage)
{
	if (format == 0 || format_supported(format, usage)) return format;
	// De coma flotante y HDR empaquetado, a media precisión; lo demás, a cuatro canales de 8 bits.
	const int32_t to = (format >= 45 && format <= 52) || format == 73 || format == 74 ? 48 : (format >= 1 && format <= 3) || format == 56 ? 4 : 8;
	return format_supported(to, usage) ? to : usage == 5 ? 8 : 0;
}
int32_t muse_SystemInfo_GetGraphicsFormat(int32_t format) { return format == 1 ? 48 : 8; }       // DefaultFormat: HDR y LDR

int64_t muse_Profiler_GetMonoUsedSizeLong() { return il2cpp_gc_get_used_size(); }
intptr_t muse_ProfilerMarker_Internal_Create(Il2CppString*, uint16_t) { return 0; }
void muse_ProfilerMarker_Internal_Begin(intptr_t) {}
void muse_ProfilerMarker_Internal_End(intptr_t) {}
intptr_t muse_CustomSampler_CreateInternal(Il2CppString*) { return 0; }
void muse_JobHandle_ScheduleBatchedJobs() {}            // no hay cola de trabajos que despachar
bool muse_SplashScreen_get_isFinished() { return true; }
// Los rayos de OnMouseDown buscan un colisionador, y este motor no tiene física.
Il2CppObject* muse_CameraRaycastHelper_RaycastTry_Injected(Il2CppObject*, MuseRay*, float, int32_t) { return NULL; }
Il2CppObject* muse_CameraRaycastHelper_RaycastTry2D_Injected(Il2CppObject*, MuseRay*, float, int32_t) { return NULL; }

// ---- Teclado en pantalla: en Windows no existe, y así responde.
intptr_t muse_TouchScreenKeyboard_TouchScreenKeyboard_InternalConstructorHelper(MuseTouchScreenKeyboard_InternalConstructorHelperArguments*, Il2CppString*, Il2CppString*) { return 0; }
void muse_TouchScreenKeyboard_Internal_Destroy(intptr_t) {}
void muse_TouchScreenKeyboard_GetSelection(int32_t* start, int32_t* length) { *start = *length = 0; }
void muse_TouchScreenKeyboard_SetSelection(int32_t, int32_t) {}
bool muse_TouchScreenKeyboard_get_active(Il2CppObject*) { return false; }
void muse_TouchScreenKeyboard_set_active(Il2CppObject*, bool) {}
bool muse_TouchScreenKeyboard_get_canGetSelection(Il2CppObject*) { return false; }
bool muse_TouchScreenKeyboard_get_canSetSelection(Il2CppObject*) { return false; }
int32_t muse_TouchScreenKeyboard_get_status(Il2CppObject*) { return 2; }          // Canceled
Il2CppString* muse_TouchScreenKeyboard_get_text(Il2CppObject*) { return muse_string_new(""); }
void muse_TouchScreenKeyboard_set_text(Il2CppObject*, Il2CppString*) {}
void muse_TouchScreenKeyboard_set_hideInput(bool) {}
void muse_TouchScreenKeyboard_set_characterLimit(Il2CppObject*, int32_t) {}
bool muse_TouchScreenKeyboard_IsRequiredToForceOpen() { return false; }
