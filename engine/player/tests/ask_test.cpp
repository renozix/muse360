// Pide perfil y lugar de guardado como lo hará el juego, y comprueba la partida de la prueba anterior. Pantalla azul mientras
// pregunta; al acabar, tres segundos de verde si todo va bien o de rojo si algo falla.
#include "player/save.h"
#include "xsdk/gpu.h"
#include "xsdk/present.h"
#include "xsdk/thread.h"
#include "xsdk/xam.h"
#include <stdio.h>

static int passed, failed;
static void check(const char* what, bool ok) { MUSE_LOG("%s: %s", ok ? "PASS" : "FAIL", what); ok ? passed++ : failed++; }
static void fill(uint8_t* p, uint32_t n, uint32_t seed) { for (uint32_t i = 0; i < n; i++) { seed = seed * 1664525 + 1013904223; p[i] = (uint8_t)(seed >> 24); } }

static uint32_t width, height;
static bool presenting;
static bool frame(uint32_t color)
{
	if (!presenting) { xsdk_thread_sleep(16); return true; }
	static uint32_t painted[XSDK_PRESENT_MAX_BUFFERS][2];
	uint32_t address;
	if (!NT_SUCCESS(xsdk_present_begin(&address, 5000))) return false;
	for (int i = 0; i < XSDK_PRESENT_MAX_BUFFERS; i++)
	{
		if (painted[i][0] != address && painted[i][0] != 0) continue;
		if (painted[i][0] == address && painted[i][1] == color) break;
		painted[i][0] = address;
		painted[i][1] = color;
		volatile uint32_t* p = xsdk_present_pixels(address);
		for (uint32_t k = 0; k < width * height; k++) p[k] = color;
		__asm__ volatile("sync" ::: "memory");
		break;
	}
	xsdk_present_end();
	return true;
}

int main()
{
	enum { BIG = 300000, BLUE = 0x602000FF, GREEN = 0x208020FF, RED = 0x2020A0FF };      // los bytes van en orden B, G, R, A
	static uint8_t want[BIG];
	if (FILE* f = fopen("sin_nadie.txt", "rb")) { fclose(f); muse_save_focus = 1; MUSE_LOG("prueba sin nadie delante"); }
	presenting = NT_SUCCESS(xsdk_gpu_open()) && NT_SUCCESS(xsdk_present_open(XSDK_DISPLAY_720P, 3, 1, &width, &height));
	// El emulador no imita la salida de vídeo: ahí se sigue sin pantalla.
	if (presenting || muse_save_focus == 0) check("abre la pantalla", presenting);
	if (!presenting && muse_save_focus == 0) return 1;
	bool ui = xsdk_system_ui_open();
	uint32_t frames = 0, missed = 0, windows = 0;
	const int64_t start = muse_time_us();
	MuseSaveState state;
	do
	{
		if (!frame(BLUE)) missed++;
		state = muse_save_ask("muse360_paquete", "muse360 (prueba)");
		const bool now = xsdk_system_ui_open();
		if (now != ui) { ui = now; windows += ui; MUSE_LOG("ventana de la consola %s, fotograma %u", ui ? "abierta" : "cerrada", (unsigned)frames); }
		frames++;
	} while (state == MUSE_SAVE_ASKING);
	MUSE_LOG("respuesta=%d ventanas=%u fotogramas=%u sin hueco=%u ms=%lld", (int)state, (unsigned)windows, (unsigned)frames, (unsigned)missed, (long long)((muse_time_us() - start) / 1000));
	check("no vuelve a preguntar", muse_save_ask("muse360_paquete", "x") == state);
	check("abrir despues respeta lo elegido", muse_save_open("otro", "x"));
	MuseArray<uint8_t> before = { NULL, 0, 0 };
	bool damaged;
	uint32_t starts = 0;
	const bool had = muse_save_read(&before, &damaged);
	if (had && before.count >= 4) memcpy(&starts, before.data, 4);
	MUSE_LOG("arranques anteriores=%u bytes=%u", (unsigned)starts, (unsigned)before.count);
	check("no dice dañada", !damaged);
	if (state == MUSE_SAVE_DECLINED) check("sin guardar: no lee nada y escribir no es un fallo", !had && muse_save_write(want, 16) && !muse_save_read(&before, &damaged));
	else
	{
		if (had)
		{
			fill(want, BIG, starts);
			check("la partida del arranque anterior sigue igual", before.count == BIG && memcmp(before.data + 4, want + 4, BIG - 4) == 0);
		}
		starts++;
		fill(want, BIG, starts);
		memcpy(want, &starts, 4);
		check("guarda", muse_save_write(want, BIG));
		check("relee lo guardado", muse_save_read(&before, &damaged) && before.count == BIG && memcmp(before.data, want, BIG) == 0);
	}
	before.clear();
	const int64_t end = muse_time_us() + 3000000;
	while (muse_time_us() < end) frame(failed ? RED : GREEN);
	if (presenting) xsdk_present_close();
	xsdk_gpu_close();
	MUSE_LOG("PRUEBA preguntar %s: %d correctas, %d fallos", failed ? "FALLO" : "correcto", passed, failed);
	return failed != 0;
}
