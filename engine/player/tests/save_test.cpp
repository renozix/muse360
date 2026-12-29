// Guarda, relee, daña una copia y cuenta arranques: la segunda pasada comprueba que la partida sobrevivió al reinicio.
#include "player/save.h"
#include "xsdk/xam.h"
#include <stdio.h>

static int passed, failed;
static void check(const char* what, bool ok) { MUSE_LOG("%s: %s", ok ? "PASS" : "FAIL", what); ok ? passed++ : failed++; }
static void fill(uint8_t* p, uint32_t n, uint32_t seed) { for (uint32_t i = 0; i < n; i++) { seed = seed * 1664525 + 1013904223; p[i] = (uint8_t)(seed >> 24); } }
static bool reads(const uint8_t* want, uint32_t n)
{
	MuseArray<uint8_t> got = { NULL, 0, 0 };
	bool damaged;
	const bool ok = muse_save_read(&got, &damaged) && got.count == n && memcmp(got.data, want, n) == 0;
	got.clear();
	return ok;
}
// Dana la copia con el numero de orden mayor o la otra.
static uint32_t order_of(const char* path)
{
	uint8_t h[8] = { 0 };
	if (FILE* f = fopen(path, "rb")) { if (fread(h, 1, 8, f) != 8) h[7] = 0; fclose(f); }
	return (uint32_t)h[4] << 24 | (uint32_t)h[5] << 16 | (uint32_t)h[6] << 8 | h[7];
}
static bool damage(bool last)
{
	static XsdkSave s;
	static const uint16_t title[] = { 'M', 0 };
	uint32_t user;
	char tag[XSDK_XAM_GAMERTAG_BYTES];
	xsdk_xam_signed_in_user(&user, tag);
	if (xsdk_save_mount(&s, user, "save", "muse360_paquete", title) == ERROR_IO_PENDING) xsdk_save_wait(&s, 20000);
	const bool b_is_last = order_of("save:\\b.sav") > order_of("save:\\a.sav");
	FILE* f = fopen(b_is_last == last ? "save:\\b.sav" : "save:\\a.sav", "r+b");
	bool ok = f != NULL && fseek(f, 100, SEEK_SET) == 0 && fwrite("roto", 1, 4, f) == 4;
	if (f) ok = fclose(f) == 0 && ok;
	if (xsdk_save_unmount(&s) == ERROR_IO_PENDING) xsdk_save_wait(&s, 20000);
	return ok;
}

int main()
{
	enum { BIG = 300000 };
	static uint8_t one[BIG], two[BIG];
	check("abre", muse_save_open("muse360_paquete", "muse360 (prueba)"));
	MuseArray<uint8_t> before = { NULL, 0, 0 };
	bool damaged;
	uint32_t starts = 0;
	if (muse_save_read(&before, &damaged) && before.count >= 4) memcpy(&starts, before.data, 4);
	MUSE_LOG("arranques anteriores=%u bytes=%u", (unsigned)starts, (unsigned)before.count);
	if (starts != 0)
	{
		fill(one, BIG, starts);
		check("la partida del arranque anterior sigue igual", before.count == BIG && memcmp(before.data + 4, one + 4, BIG - 4) == 0);
	}
	before.clear();
	check("no dice dañada", !damaged);
	fill(one, BIG, 7); fill(two, 5000, 8);
	int64_t t = muse_time_us();
	check("escribe 300 000 bytes", muse_save_write(one, BIG));
	MUSE_LOG("escritura us=%lld", (long long)(muse_time_us() - t));
	t = muse_time_us();
	check("relee", reads(one, BIG));
	MUSE_LOG("lectura us=%lld", (long long)(muse_time_us() - t));
	check("escribe otra mas corta", muse_save_write(two, 5000));
	check("vale la ultima", reads(two, 5000));
	check("dana la ultima copia", damage(true));
	check("usa la anterior", reads(one, BIG));
	check("dana la otra", damage(false));
	MuseArray<uint8_t> none = { NULL, 0, 0 };
	check("con las dos danadas no devuelve nada y avisa", !muse_save_read(&none, &damaged) && damaged && none.count == 0);
	bool all = true;
	for (uint32_t i = 0; i < 6; i++) { fill(two, 5000, i); all = muse_save_write(two, 5000) && reads(two, 5000) && all; }
	check("seis escrituras seguidas", all);
	starts++;
	fill(one, BIG, starts);
	memcpy(one, &starts, 4);
	check("deja la partida para el proximo arranque", muse_save_write(one, BIG));
	muse_memory_report("final");
	MUSE_LOG("PRUEBA partida %s: %d correctas, %d fallos", failed ? "FALLO" : "correcto", passed, failed);
	return failed != 0;
}
