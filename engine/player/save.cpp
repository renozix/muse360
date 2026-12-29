// El paquete solo está montado mientras se lee o se escribe: al cerrarlo, la consola confirma su contenido.
// Dentro hay dos copias, a.sav y b.sav, con número de orden y suma. Se escribe siempre la más vieja, así que un corte de
// corriente deja entera la otra. No se renombra nada dentro del paquete: no está comprobado que ese sistema de archivos lo admita.
#include "muse_game.h"
#include "save.h"
#include "xsdk/system.h"
#include "xsdk/thread.h"
#include "xsdk/xam.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>

const char* muse_save_package = "muse360";
uint32_t muse_save_focus;
bool muse_save_reread;

// XamShowDeviceSelectorUI: xsdk no la importa. Es la misma ficha que genera su tools/gen_imports.py, con el ordinal 0x2CB de xam.xex.
extern "C" uint32_t XamShowDeviceSelectorUI(uint32_t user_index, uint32_t content_type, uint32_t content_flags, uint64_t total_requested, uint32_t* device_id, XAM_OVERLAPPED* overlapped);
__asm__(
	".section .rodata.xsdk_imp_XamShowDeviceSelectorUI, \"aR\"\n.balign 4\n.globl xsdk_imp_XamShowDeviceSelectorUI\nxsdk_imp_XamShowDeviceSelectorUI: .long 0x000002cb\n"
	".section .text.xsdk_thunk_XamShowDeviceSelectorUI, \"axR\"\n.balign 16\n.globl XamShowDeviceSelectorUI\n.type XamShowDeviceSelectorUI, @function\n"
	"XamShowDeviceSelectorUI: .long 0x010002cb\n.long 0x020002cb\nmtctr 11\nbctr\n.size XamShowDeviceSelectorUI, . - XamShowDeviceSelectorUI\n"
	".section .xsdk.imports, \"\"\n.long xsdk_imp_XamShowDeviceSelectorUI\n.long XamShowDeviceSelectorUI\n.long 0x2cb\n.long 0\n.ascii \"xam.xex\\0\\0\\0\\0\\0\\0\\0\\0\\0\"\n.previous\n");

namespace
{
enum { SAVED_GAME = 1, OPEN_EXISTING = 3, OPEN_ALWAYS = 4, DEVICE_HDD = 1, MAX_DEVICES = 8, HEADER = 12, MAX_SIZE = 16 << 20, WAIT_MS = 20000 };

// Estático: XAM escribe en estas estructuras mientras dura una llamada, también si aquí se deja de esperar.
XAM_OVERLAPPED call;
XCONTENT_DATA content;
uint32_t user = XSDK_XAM_USER_NONE, disposition, license, devices[MAX_DEVICES], device_count, sequence;
uint32_t types[MAX_DEVICES];                            // tipo de cada dispositivo, en el orden en que los dio el sistema
uint32_t ids[MAX_DEVICES], id_count, reported;
bool ready, stuck, asked, declined;
bool known;                                               // se sabe qué hay en el paquete: sin leerlo no se escribe encima
int newest = 1;                                           // la primera escritura va a a.sav
pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

const char* path_of(int slot) { return slot == 0 ? "save:\\a.sav" : "save:\\b.sav"; }

uint32_t finish(uint32_t returned)
{
	uint32_t result = xsdk_xam_returned(&call, returned);
	if (result == ERROR_IO_PENDING)
	{
		// Con el sonido en marcha, la consola puede dar por vencida una espera antes de tiempo: el plazo lo lleva el reloj.
		const int64_t begin = muse_time_us();
		while ((result = xsdk_xam_wait(&call, 50, NULL)) == ERROR_IO_INCOMPLETE && muse_time_us() - begin < (int64_t)WAIT_MS * 1000) xsdk_thread_sleep(1);
	}
	if (result == ERROR_IO_INCOMPLETE) { stuck = true; MUSE_LOG("partida: el sistema no contesta"); }
	return result;
}

// Los discos internos primero; después, memorias y unidades USB que la consola tenga preparadas.
void find_devices()
{
	uint32_t bytes = 0, count = 0;
	HANDLE list = 0;
	device_count = id_count = reported = 0;
	if (XamContentCreateDeviceEnumerator(SAVED_GAME, 0, MAX_DEVICES, &bytes, &list) != ERROR_SUCCESS) return;
	static CONTENT_DEVICE_DATA found[MAX_DEVICES];
	uint32_t others[MAX_DEVICES], other_count = 0;
	while (XamEnumerate(list, 0, found, sizeof(found), &count, NULL) == ERROR_SUCCESS && count != 0)
		for (uint32_t i = 0; i < count && i < MAX_DEVICES; i++)
		{
			if (device_count + other_count == MAX_DEVICES) break;
			ids[id_count] = found[i].device_id;
			types[id_count++] = found[i].device_type;
			if (found[i].device_type == DEVICE_HDD) devices[device_count++] = found[i].device_id;
			else others[other_count++] = found[i].device_id;
		}
	NtClose(list);
	for (uint32_t i = 0; i < other_count; i++) devices[device_count++] = others[i];
}

// Una línea la primera vez y otra cada vez que cambie: 0x1 es el disco duro y 0x10 una unidad USB.
void report(uint32_t device)
{
	if (device == reported) return;
	reported = device;
	for (uint32_t i = 0; i < id_count; i++)
		if (ids[i] == device) MUSE_LOG("partida: en el dispositivo %u, tipo 0x%X", (unsigned)device, (unsigned)types[i]);
}

uint32_t mount(uint32_t device, uint32_t mode)
{
	if (stuck) return ERROR_IO_INCOMPLETE;
	content.device_id = device;
	xsdk_xam_prepare(&call);
	const uint32_t result = finish(XamContentCreateEx(user, "save", &content, mode, &disposition, &license, 0, 0, &call));
	if (result == ERROR_SUCCESS) report(device);
	return result;
}

// true si el sistema confirmó el contenido.
bool unmount(bool flush)
{
	uint32_t flushed = ERROR_SUCCESS;
	if (flush) { xsdk_xam_prepare(&call); flushed = finish(XamContentFlush("save", &call)); }
	if (stuck) return false;
	xsdk_xam_prepare(&call);
	const uint32_t closed = finish(XamContentClose("save", &call));
	if (flushed != ERROR_SUCCESS || closed != ERROR_SUCCESS) MUSE_LOG("partida: vaciar=0x%X cerrar=0x%X", (unsigned)flushed, (unsigned)closed);
	return flushed == ERROR_SUCCESS && closed == ERROR_SUCCESS;
}

void put_u32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (24 - 8 * i)); }
uint32_t get_u32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

// "MSV1", orden, tamaño, datos y FNV-1a de 64 bits de todo lo anterior.
bool read_slot(int slot, MuseArray<uint8_t>* out, uint32_t* order, bool* exists, bool* unread)
{
	FILE* f = fopen(path_of(slot), "rb");
	*exists = f != NULL;
	*unread = f == NULL && errno != ENOENT;
	if (f == NULL) return false;
	fseek(f, 0, SEEK_END);
	const long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	bool ok = size >= HEADER + 8 && size <= MAX_SIZE;
	if (ok)
	{
		out->resize((uint32_t)size, MUSE_MEM_FILE);
		*unread = fread(out->data, 1, (size_t)size, f) != (size_t)size;
		ok = !*unread && memcmp(out->data, "MSV1", 4) == 0 && get_u32(out->data + 8) == (uint32_t)size - HEADER - 8;
		if (ok)
		{
			const uint64_t sum = muse_hash64((const char*)out->data, (uint32_t)size - 8, false);
			ok = get_u32(out->data + size - 8) == (uint32_t)(sum >> 32) && get_u32(out->data + size - 4) == (uint32_t)sum;
		}
	}
	fclose(f);
	if (ok) *order = get_u32(out->data + 4);
	return ok;
}

bool read_locked(MuseArray<uint8_t>* out, bool* damaged)
{
	// Con la partida en un dispositivo que no es el primero, ese es el que se usa desde entonces.
	uint32_t at = 0;
	for (int tries = 0; at < device_count; tries++)
	{
		const uint32_t r = mount(devices[at], OPEN_EXISTING), why = call.extended_error;
		if (r == ERROR_SUCCESS) break;
		// 2 y 3: no está ahí. Cualquier otra cosa puede ser pasajera.
		const bool absent = why == 0x80070002 || why == 0x80070003 || r == 2 || r == 3;
		if (!absent) MUSE_LOG("partida: el dispositivo %u no abre el paquete (0x%X, 0x%X)", (unsigned)devices[at], (unsigned)r, (unsigned)why);
		if (!absent && !stuck && tries < 3) { xsdk_thread_sleep(200); continue; }
		tries = -1;
		at++;
	}
	if (at == device_count) return false;
	const uint32_t chosen = devices[at];
	devices[at] = devices[0];
	devices[0] = chosen;
	MuseArray<uint8_t> copy[2] = { { NULL, 0, 0 }, { NULL, 0, 0 } };
	uint32_t order[2] = { 0, 0 };
	bool ok[2], exists[2], unread[2];
	for (int i = 0; i < 2; i++) ok[i] = read_slot(i, &copy[i], &order[i], &exists[i], &unread[i]);
	unmount(false);
	known = !unread[0] && !unread[1];
	*damaged = !ok[0] && !ok[1] && (exists[0] || exists[1]);
	const int best = ok[0] && ok[1] ? (int32_t)(order[1] - order[0]) > 0 : ok[1] ? 1 : 0;
	if (exists[best ^ 1] && !ok[best ^ 1] && ok[best]) MUSE_LOG("partida: una copia dañada; se usa la otra");
	if (ok[best])
	{
		newest = best;
		sequence = order[best];
		const uint32_t size = copy[best].count - HEADER - 8;
		out->resize(size, MUSE_MEM_FILE);
		memcpy(out->data, copy[best].data + HEADER, size);
	}
	copy[0].clear();
	copy[1].clear();
	return ok[best];
}

bool write_locked(const uint8_t* data, uint32_t size)
{
	uint8_t header[HEADER], sum[8];
	MuseArray<uint8_t> all = { NULL, 0, 0 };
	all.resize(HEADER + size + 8, MUSE_MEM_FILE);
	memcpy(header, "MSV1", 4);
	put_u32(header + 4, sequence + 1);
	put_u32(header + 8, size);
	memcpy(all.data, header, HEADER);
	memcpy(all.data + HEADER, data, size);
	const uint64_t h = muse_hash64((const char*)all.data, HEADER + size, false);
	put_u32(sum, (uint32_t)(h >> 32));
	put_u32(sum + 4, (uint32_t)h);
	memcpy(all.data + HEADER + size, sum, 8);

	uint32_t result = ERROR_DEVICE_NOT_CONNECTED;
	for (uint32_t i = 0; i < device_count && result != ERROR_SUCCESS && !stuck; i++)
	{
		result = mount(devices[i], OPEN_ALWAYS);
		if (result == ERROR_SUCCESS && i != 0) { const uint32_t d = devices[i]; devices[i] = devices[0]; devices[0] = d; }
	}
	if (result != ERROR_SUCCESS)
	{
		MUSE_LOG("partida: no se pudo abrir el paquete (0x%X, 0x%X)", (unsigned)result, (unsigned)call.extended_error);
		all.clear();
		return false;
	}
	if (!known && disposition == 2)
	{
		MUSE_LOG("partida: el paquete ya existía y no se pudo leer; no se escribe encima");
		unmount(false);
		all.clear();
		return false;
	}
	known = true;
	const int slot = newest ^ 1;
	FILE* f = fopen(path_of(slot), "wb");
	bool ok = f != NULL && fwrite(all.data, 1, all.count, f) == all.count && fflush(f) == 0;
	if (f != NULL) { ok = fsync(fileno(f)) == 0 && ok; ok = fclose(f) == 0 && ok; }
	ok = unmount(true) && ok;
	all.clear();
	if (ok) { newest = slot; sequence++; }
	return ok;
}
}

static bool prepare(const char* package, const char* title)
{
	if (strlen(package) >= sizeof(content.file_name)) return false;
	memset(&content, 0, sizeof(content));
	content.content_type = SAVED_GAME;
	strcpy(content.file_name, package);
	for (int i = 0; title[i] && i < 127; i++) content.display_name[i] = (uint8_t)title[i];
	return true;
}
static bool find_user()
{
	char gamertag[XSDK_XAM_GAMERTAG_BYTES];
	xsdk_xam_signed_in_user(&user, gamertag);             // el nombre no se anota: es un dato personal
	return user != XSDK_XAM_USER_NONE;
}
static void log_devices()
{
	for (uint32_t i = 0; i < id_count; i++) MUSE_LOG("partida: dispositivo %u, tipo 0x%X", (unsigned)ids[i], (unsigned)types[i]);
	MUSE_LOG("partida: %s, dispositivos=%u", user == XSDK_XAM_USER_NONE ? "sin perfil conectado" : "con perfil", (unsigned)device_count);
}

bool muse_save_open(const char* package, const char* title)
{
	if (asked) return true;
	if (!prepare(package, title)) return false;
	find_user();
	find_devices();
	ready = device_count != 0;
	log_devices();
	return ready;
}

// ---- Preguntar. Cada paso abre una ventana o mira si ya se cerró; ninguno espera.
namespace
{
enum Step { STEP_PROFILE, STEP_PROFILE_WAIT, STEP_NO_PROFILE, STEP_NO_PROFILE_WAIT, STEP_LOOK, STEP_DEVICE, STEP_DEVICE_WAIT, STEP_NO_DEVICE, STEP_NO_DEVICE_WAIT, STEP_DONE };
enum { ACCESS_DENIED = 5, CANCELLED = 0x4C7, ANY_USER = 0xFF, LANGUAGE_SPANISH = 5, NEEDED = 4 << 20 };
enum { OPEN_US = 5000000, SIGN_IN_US = 1500000 };       // lo que se espera a que se abra la ventana, y al perfil una vez cerrada
// En la consola, la primera ventana pedida nada más arrancar se cierra sola: la de perfil a los 2,7 s y la de lugar a 1,2 s, como
// si alguien la hubiera cancelado. Por eso se deja pasar un poco antes de pedir ninguna, y la que dure tan poco se abre otra vez,
// solo una, antes de dar por hecho que no se quiere.
enum { SETTLE_US = 1000000, SHORT_US = 5000000 };
Step step;
// Con un solo dispositivo la consola puede elegirlo sin abrir la ventana; 0x200 le pediría abrirla siempre. El valor no está
// comprobado: si lo rechaza, se repite sin él.
uint32_t selector_flags = 0x200;
XAM_OVERLAPPED window;                                   // aparte de call: una ventana queda abierta mientras pasan fotogramas
uint32_t pressed, picked;
int64_t since, first_look, opened_at;
bool seen, reopened, device_reopened, box_as_first;

void to_utf16(uint16_t* out, uint32_t size, const char* text)
{
	uint32_t n = 0;
	for (const uint8_t* p = (const uint8_t*)text; *p && n + 1 < size; p++)
		if (*p < 0x80) out[n++] = *p;
		else if (p[1]) { out[n++] = (uint16_t)((*p & 0x1F) << 6 | (p[1] & 0x3F)); p++; }      // bastan dos bytes: español e inglés
	out[n] = 0;
}

// Aviso con dos botones: volver a elegir o seguir sin ello.
void show_box(Step wait, Step after, const char* const* spanish, const char* const* english)
{
	static uint16_t title[32], text[256], first[40], second[40];
	const char* const* t = xsdk_system_language() == LANGUAGE_SPANISH ? spanish : english;
	to_utf16(title, 32, &muse_game != NULL && muse_game.title != NULL ? muse_game.title : "muse360"); to_utf16(text, 256, t[0]); to_utf16(first, 40, t[1]); to_utf16(second, 40, t[2]);
	const uint16_t* const buttons[] = { first, second };
	const uint32_t who = user != XSDK_XAM_USER_NONE ? user : box_as_first ? 0 : (uint32_t)ANY_USER;
	pressed = 0;
	xsdk_xam_prepare(&window);
	const uint32_t r = xsdk_xam_returned(&window, XamShowMessageBoxUI(who, title, text, 2, buttons, muse_save_focus, 0, &pressed, &window));
	if (r == ERROR_IO_PENDING) { step = wait; return; }
	if (r == ACCESS_DENIED) return;                       // otra ventana sin cerrar del todo: se repite en el fotograma siguiente
	MUSE_LOG("partida: el aviso no se abre (0x%X, usuario 0x%X)", (unsigned)r, (unsigned)who);
	if (who == ANY_USER) { box_as_first = true; return; }
	step = after;
}

// -1 mientras siga abierto; después, el botón. Cerrarlo con B es volver a elegir; un fallo, seguir, para no quedarse aquí.
int box_answer()
{
	const uint32_t r = xsdk_xam_wait(&window, 0, NULL);
	if (r == ERROR_IO_INCOMPLETE) return -1;
	if (r == ERROR_SUCCESS) return pressed == 1;
	if (r == CANCELLED || (window.extended_error & 0xFFFF) == CANCELLED) return 0;
	MUSE_LOG("partida: el aviso fallo (0x%X, 0x%X)", (unsigned)r, (unsigned)window.extended_error);
	return 1;
}

void finish_asking(uint32_t device)
{
	asked = true;
	step = STEP_DONE;
	ready = device != 0;
	declined = !ready;
	// Se guarda donde se eligió y en ningún otro sitio.
	device_count = ready;
	devices[0] = device;
	// Lo que se supiera de otro paquete, leído antes de elegir, ya no vale.
	pthread_mutex_lock(&lock);
	known = false; newest = 1; sequence = 0;
	pthread_mutex_unlock(&lock);
	MUSE_LOG("partida: %s", ready ? "lugar elegido" : "se juega sin guardar");
}

}

bool muse_save_asked() { return asked; }
bool muse_save_profile_is(uint64_t name)
{
	char gamertag[XSDK_XAM_GAMERTAG_BYTES];
	uint32_t who;
	xsdk_xam_signed_in_user(&who, gamertag);
	if (who == XSDK_XAM_USER_NONE || who != user) return false;
	uint32_t n = 0;
	for (; n < sizeof(gamertag) && gamertag[n]; n++) if (gamertag[n] >= 'A' && gamertag[n] <= 'Z') gamertag[n] += 'a' - 'A';
	return muse_hash64(gamertag, n, false) == name;
}
void muse_save_ready_to_ask() { if (first_look == 0) first_look = muse_time_us() - SETTLE_US; }

MuseSaveState muse_save_ask(const char* package, const char* title)
{
	static const char* const no_profile_es[] = { "No hay ningún perfil conectado. Sin perfil, la partida se guarda en la consola sin dueño y no aparecerá cuando entres con tu perfil.", "Elegir perfil", "Seguir sin perfil" };
	static const char* const no_profile_en[] = { "No profile is signed in. Without one, progress is saved on this console with no owner and won't show up when you sign in.", "Choose a profile", "Continue without one" };
	static const char* const no_device_es[] = { "No has elegido dónde guardar. Si sigues así, el progreso se perderá al salir.", "Elegir lugar", "Jugar sin guardar" };
	static const char* const no_device_en[] = { "No storage device was chosen. If you continue, your progress will be lost when you quit.", "Choose a device", "Play without saving" };
	if (step == STEP_DONE) return ready ? MUSE_SAVE_READY : MUSE_SAVE_DECLINED;
	if (content.content_type == 0 && !prepare(package, title)) { finish_asking(0); return MUSE_SAVE_DECLINED; }
	const bool ui = xsdk_system_ui_open();
	const int64_t now = muse_time_us();
	if (first_look == 0) first_look = now;
	switch (step)
	{
	case STEP_PROFILE:
	{
		if (find_user()) { step = STEP_LOOK; break; }
		if (ui || now - first_look < SETTLE_US) break;
		const uint32_t r = XamShowSigninUI(1, 0);
		if (r == ACCESS_DENIED) break;
		MUSE_LOG("partida: se pide perfil (0x%X)", (unsigned)r);
		since = now;
		seen = false;
		step = r == ERROR_SUCCESS || r == ERROR_IO_PENDING ? STEP_PROFILE_WAIT : STEP_NO_PROFILE;
		break;
	}
	case STEP_PROFILE_WAIT:
		if (ui) { if (!seen) opened_at = now; seen = true; since = now; break; }
		if (seen && find_user()) { step = STEP_LOOK; break; }
		// El perfil puede tardar un poco en constar después de cerrarse la ventana.
		if (now - since < (seen ? SIGN_IN_US : OPEN_US)) break;
		if (find_user()) { step = STEP_LOOK; break; }
		MUSE_LOG("partida: ventana de perfil cerrada sin perfil, abierta %lld ms", seen ? (long long)((since - opened_at) / 1000) : -1ll);
		step = STEP_NO_PROFILE;
		if (!reopened && (!seen || since - opened_at < SHORT_US)) { reopened = true; step = STEP_PROFILE; }
		break;
	case STEP_NO_PROFILE: if (!ui) show_box(STEP_NO_PROFILE_WAIT, STEP_LOOK, no_profile_es, no_profile_en); break;
	case STEP_NO_PROFILE_WAIT:
	{
		const int answer = box_answer();
		if (answer >= 0) { MUSE_LOG("partida: sin perfil, respuesta=%d", answer); step = answer == 1 ? STEP_LOOK : STEP_PROFILE; }
		break;
	}
	case STEP_LOOK: find_devices(); log_devices(); step = STEP_DEVICE; break;
	case STEP_DEVICE:
	{
		if (ui || now - first_look < SETTLE_US) break;
		opened_at = now;
		picked = 0;
		xsdk_xam_prepare(&window);
		const uint32_t r = xsdk_xam_returned(&window, XamShowDeviceSelectorUI(user != XSDK_XAM_USER_NONE ? user : (uint32_t)ANY_USER, SAVED_GAME, selector_flags, NEEDED, &picked, &window));
		if (r == ACCESS_DENIED) break;
		if (r == ERROR_INVALID_PARAMETER && selector_flags != 0) { MUSE_LOG("partida: la consola no acepta forzar la ventana"); selector_flags = 0; break; }
		MUSE_LOG("partida: se pide lugar (0x%X)", (unsigned)r);
		if (r == ERROR_IO_PENDING) { step = STEP_DEVICE_WAIT; break; }
		if (r == ERROR_SUCCESS && picked != 0) finish_asking(picked);
		else step = STEP_NO_DEVICE;
		break;
	}
	case STEP_DEVICE_WAIT:
	{
		const uint32_t r = xsdk_xam_wait(&window, 0, NULL);
		if (r == ERROR_IO_INCOMPLETE) break;
		if (selector_flags != 0 && (r == ERROR_INVALID_PARAMETER || (window.extended_error & 0xFFFF) == ERROR_INVALID_PARAMETER)) { MUSE_LOG("partida: la consola no acepta forzar la ventana"); selector_flags = 0; step = STEP_DEVICE; break; }
		MUSE_LOG("partida: lugar 0x%X, 0x%X, dispositivo=%u, abierta %lld ms", (unsigned)r, (unsigned)window.extended_error, (unsigned)picked, (long long)((now - opened_at) / 1000));
		if (r == ERROR_SUCCESS && picked != 0) finish_asking(picked);
		else if (!device_reopened && now - opened_at < SHORT_US) { device_reopened = true; step = STEP_DEVICE; }
		else step = STEP_NO_DEVICE;
		break;
	}
	case STEP_NO_DEVICE: if (!ui) show_box(STEP_NO_DEVICE_WAIT, STEP_DONE, no_device_es, no_device_en); if (step == STEP_DONE) finish_asking(0); break;
	case STEP_NO_DEVICE_WAIT:
	{
		const int answer = box_answer();
		if (answer == 1) finish_asking(0);
		else if (answer == 0) step = STEP_DEVICE;
		break;
	}
	case STEP_DONE: break;
	}
	return step != STEP_DONE ? MUSE_SAVE_ASKING : ready ? MUSE_SAVE_READY : MUSE_SAVE_DECLINED;
}

bool muse_save_read(MuseArray<uint8_t>* out, bool* damaged)
{
	*damaged = false;
	if (!ready) return false;
	pthread_mutex_lock(&lock);
	const bool ok = read_locked(out, damaged);
	pthread_mutex_unlock(&lock);
	return ok;
}

bool muse_save_write(const uint8_t* data, uint32_t size)
{
	if (declined) return true;                            // se eligió jugar sin guardar: no es un fallo
	if (!ready || size > MAX_SIZE - HEADER - 8) return false;
	pthread_mutex_lock(&lock);
	const bool ok = write_locked(data, size);
	pthread_mutex_unlock(&lock);
	return ok;
}
