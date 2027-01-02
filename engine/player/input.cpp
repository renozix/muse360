// Entrada: el mando de la consola visto como lo ve Unity en Windows, los ejes con nombre de los datos, Event y el puente del
// sistema de entrada nuevo. No hay pantalla táctil, y nada la finge. El teclado es el de
// la consola (keyboard.cpp) y solo sirve a los campos de texto. El ratón es un puntero que mueve el mando.
#include "player.h"
#include "muse_object.h"
#include "muse_render.h"
#include "xsdk/kernel.h"
#include "xsdk/thread.h"
#include "xsdk/xam.h"
#include <math.h>
#include <pthread.h>

MuseInput muse_input;

namespace
{
enum { PADS = 4, BUTTONS = 10, KEY_JOYSTICK = 330, KEYS_PER_JOYSTICK = 20, KEY_MOUSE = 323, KEYS = 512 };
// Botones 0 a 9 de Unity en Windows: A, B, X, Y, LB, RB, Back, Start y las dos palancas.
const uint16_t button_masks[BUTTONS] = { INPUT_GAMEPAD_A, INPUT_GAMEPAD_B, INPUT_GAMEPAD_X, INPUT_GAMEPAD_Y, INPUT_GAMEPAD_LEFT_SHOULDER, INPUT_GAMEPAD_RIGHT_SHOULDER, INPUT_GAMEPAD_BACK, INPUT_GAMEPAD_START, INPUT_GAMEPAD_LEFT_THUMB, INPUT_GAMEPAD_RIGHT_THUMB };

// Un hilo propio mira los mandos más a menudo que los fotogramas, para no perder una pulsación corta en uno lento.
struct Pad { INPUT_GAMEPAD state; uint16_t pressed, released; bool connected; };
Pad pads[PADS];
pthread_mutex_t pad_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_t pad_thread;
volatile bool pad_stop;
bool pad_running, focus = true;

// Unity en Windows numera los mandos por orden de llegada, no por el puerto: uno solo en el puerto 3 es el Joystick 1.
int slot_of[PADS] = { -1, -1, -1, -1 }, slots_seen;

// Lo que ya estaba apretado al llegar el mando o al cerrarse la interfaz de la consola no cuenta hasta que se suelta.
enum { LEFT_STICK = 1, RIGHT_STICK = 2, LEFT_TRIGGER = 4, RIGHT_TRIGGER = 8, ANALOG = 15, BUTTONS_ALL = 0xFFFF };
struct Hold { uint16_t buttons; uint8_t analog; };
Hold holds[PADS];
int64_t settled_at;

void poll_pads(uint32_t absent_too)
{
	for (uint32_t i = 0; i < PADS; i++)
	{
		// Preguntar por un mando ausente es lento: se mira de vez en cuando.
		if (!pads[i].connected && !absent_too) continue;
		INPUT_STATE s;
		memset(&s, 0, sizeof(s));
		const bool ok = XamInputGetState(i, 0, &s) == 0;
		pthread_mutex_lock(&pad_lock);
		Pad& p = pads[i];
		if (!ok) memset(&s, 0, sizeof(s));
		p.pressed |= s.gamepad.buttons & ~p.state.buttons;
		p.released |= p.state.buttons & ~s.gamepad.buttons;
		p.state = s.gamepad;
		p.connected = ok;
		pthread_mutex_unlock(&pad_lock);
	}
}

void* pad_main(void*)
{
	for (uint32_t n = 0; !pad_stop; n++) { poll_pads(n % 128 == 0); xsdk_thread_sleep(4); }
	return NULL;
}

void assign_slots(const Pad* now)
{
	bool* taken = muse_input.connected;
	for (int i = 0; i < PADS; i++) if (!now[i].connected && slot_of[i] >= 0) { taken[slot_of[i]] = false; slot_of[i] = -1; }
	for (int i = 0; i < PADS; i++)
	{
		if (!now[i].connected || slot_of[i] >= 0) continue;
		int s = 0;
		while (taken[s]) s++;
		taken[s] = true;
		slot_of[i] = s;
		holds[i].buttons = BUTTONS_ALL; holds[i].analog = ANALOG;
		if (s >= slots_seen) slots_seen = s + 1;
	}
}

inline bool away(int16_t x, int16_t y) { enum { REST = 8689 }; return x > REST || x < -REST || y > REST || y < -REST; }

void withhold(Pad& p, Hold& h, bool settled)
{
	enum { REST = 30 };
	INPUT_GAMEPAD& g = p.state;
	if (settled)
	{
		h.buttons &= g.buttons;
		h.analog &= (away(g.thumb_lx, g.thumb_ly) ? LEFT_STICK : 0) | (away(g.thumb_rx, g.thumb_ry) ? RIGHT_STICK : 0) | (g.left_trigger > REST ? LEFT_TRIGGER : 0) | (g.right_trigger > REST ? RIGHT_TRIGGER : 0);
	}
	g.buttons &= ~h.buttons;
	p.pressed &= ~h.buttons;
	if (h.analog & LEFT_STICK) g.thumb_lx = g.thumb_ly = 0;
	if (h.analog & RIGHT_STICK) g.thumb_rx = g.thumb_ry = 0;
	if (h.analog & LEFT_TRIGGER) g.left_trigger = 0;
	if (h.analog & RIGHT_TRIGGER) g.right_trigger = 0;
}

// ---- Puntero. Algunos botones del juego solo responden al ratón o a Intro. Pulsar las dos palancas a la vez, que el juego no
// usa, lo saca: la derecha lo mueve y A es el botón izquierdo. Cualquier otro mando lo guarda, y también unos segundos quieto,
// para que no se quede con botones que ya son de la partida. Guardado está fuera de la pantalla y no roza nada.
struct Pointer { bool on, down, both[PADS]; int owner; MuseVector2 at, delta; int64_t used; MuseId texture; MuseVector2 hot; bool drawn; RCanvas canvas; RCanvasItem item; };
Pointer pointer;

inline float screen_width() { return muse_settings.width > 0 ? (float)muse_settings.width : 1280; }
inline float screen_height() { return muse_settings.height > 0 ? (float)muse_settings.height : 720; }
inline float clamp(float v, float most) { return v < 0 ? 0 : v > most ? most : v; }
inline float pointer_step(int16_t v, float delta)
{
	const float size = (fabsf((float)v) - 8689) / (32767 - 8689);
	return size <= 0 ? 0 : (v < 0 ? -1 : 1) * size * size * 1100 * delta;
}

void pointer_update(Pad* now, int64_t time, float delta)
{
	enum { STICKS = INPUT_GAMEPAD_LEFT_THUMB | INPUT_GAMEPAD_RIGHT_THUMB, IDLE_US = 4000000 };
	pointer.down = false;
	pointer.delta.x = pointer.delta.y = 0;
	if (pointer.on && (!focus || slot_of[pointer.owner] < 0)) pointer.on = false;
	for (int i = 0; i < PADS; i++)
	{
		INPUT_GAMEPAD& g = now[i].state;
		const bool both = slot_of[i] >= 0 && (g.buttons & STICKS) == STICKS, mine = pointer.on && pointer.owner == i;
		bool change = both && !pointer.both[i];
		pointer.both[i] = both;
		if (mine && !change)
			change = (g.buttons & ~(STICKS | INPUT_GAMEPAD_A)) != 0 || away(g.thumb_lx, g.thumb_ly) || g.left_trigger > 30 || g.right_trigger > 30 || (time - pointer.used > IDLE_US && !(g.buttons & INPUT_GAMEPAD_A));
		if (change)
		{
			pointer.on = !mine;
			pointer.owner = i;
			pointer.used = time;
			if (pointer.on && pointer.at.x == 0 && pointer.at.y == 0) { pointer.at.x = screen_width() / 2; pointer.at.y = screen_height() / 2; }
			holds[i].buttons |= INPUT_GAMEPAD_A;
			holds[i].analog |= RIGHT_STICK;
			withhold(now[i], holds[i], false);
		}
		if (!pointer.on || pointer.owner != i) continue;
		const MuseVector2 old = pointer.at;
		pointer.at.x = clamp(old.x + pointer_step(g.thumb_rx, delta), screen_width() - 1);
		pointer.at.y = clamp(old.y + pointer_step(g.thumb_ry, delta), screen_height() - 1);
		pointer.delta.x = pointer.at.x - old.x; pointer.delta.y = pointer.at.y - old.y;
		pointer.down = ((g.buttons | now[i].pressed) & INPUT_GAMEPAD_A) != 0;
		if (pointer.down || pointer.delta.x != 0 || pointer.delta.y != 0) pointer.used = time;
		g.buttons &= ~INPUT_GAMEPAD_A;
		now[i].pressed &= ~INPUT_GAMEPAD_A;
		g.thumb_rx = g.thumb_ry = 0;
	}
	MuseInput& in = muse_input;
	in.mouse_present = true;                         // como en cualquier equipo con Windows
	in.mouse.x = pointer.on ? pointer.at.x : -1;
	in.mouse.y = pointer.on ? pointer.at.y : -1;
}

void pointer_draw()
{
	if (!pointer.on) { if (pointer.drawn) render_canvas_item_clear(pointer.item); pointer.drawn = false; return; }
	RMatrix identity;
	memset((void*)&identity, 0, sizeof(identity));
	for (int i = 0; i < 4; i++) identity.m[i * 5] = 1;
	if (pointer.canvas == 0)
	{
		if ((pointer.canvas = render_canvas_create()) == 0) return;
		RCanvasState s;
		memset((void*)&s, 0, sizeof(s));
		s.enabled = 1; s.mode = RCANVAS_OVERLAY; s.order = 32767; s.layer_value = 0x3FFF; s.scale_factor = 1; s.local_to_world = identity;
		render_canvas_set(pointer.canvas, &s);
		pointer.item = render_canvas_item_create(NULL);
	}
	MuseMaterial* material = muse_material_builtin(1);
	MuseTexture* image = muse_ref<MuseTexture>(pointer.texture), *white = muse_texture_builtin(0);
	if (pointer.item == 0 || material == NULL || (image == NULL && white == NULL)) return;
	RUiVertex v[8];
	uint16_t x[12];
	uint32_t vertices = 0, indices = 0;
	memset((void*)v, 0, sizeof(v));
	if (image != NULL)
	{
		// El punto activo se mide desde la esquina de arriba a la izquierda.
		const float left = pointer.at.x - pointer.hot.x, top = pointer.at.y + pointer.hot.y;
		static const uint16_t order[6] = { 0, 1, 2, 2, 3, 0 };
		for (int i = 0; i < 4; i++)
		{
			const bool right = i == 2 || i == 3, up = i == 1 || i == 2;
			v[i].position[0] = left + (right ? image->width : 0); v[i].position[1] = top - (up ? 0 : image->height);
			v[i].uv0.x = right; v[i].uv0.y = up;
			memset(&v[i].color, 255, sizeof(v[i].color));
		}
		memcpy(x, order, sizeof(order));
		vertices = 4; indices = 6;
	}
	else
	{
		// Flecha negra y, dentro, otra blanca.
		static const float shape[8][2] = { { 0, 0 }, { 0, -28 }, { 8, -21 }, { 20, -20 }, { 2, -5 }, { 2, -23 }, { 7.5f, -18.5f }, { 15, -18 } };
		static const uint16_t order[12] = { 0, 2, 1, 0, 3, 2, 4, 6, 5, 4, 7, 6 };
		for (int i = 0; i < 8; i++)
		{
			v[i].position[0] = pointer.at.x + shape[i][0]; v[i].position[1] = pointer.at.y + shape[i][1];
			v[i].uv0.x = v[i].uv0.y = 0.5f;
			v[i].color.r = v[i].color.g = v[i].color.b = i < 4 ? 0 : 255; v[i].color.a = 255;
		}
		memcpy(x, order, sizeof(order));
		vertices = 8; indices = 12;
	}
	const RMaterial handle = muse_material_handle(material->id);
	const float white_color[4] = { 1, 1, 1, 1 };
	render_canvas_item_place(pointer.item, pointer.canvas, 0, &identity);
	render_canvas_item_mesh(pointer.item, v, vertices, x, indices);
	render_canvas_item_materials(pointer.item, &handle, 1);
	render_canvas_item_textures(pointer.item, muse_texture_handle(image ? image->id : white->id), 0);
	render_canvas_item_color(pointer.item, white_color, 1);
	pointer.drawn = true;
}

void set_key(int key, bool on)
{
	MuseInput& in = muse_input;
	const bool old = in.key_held[key] != 0;
	in.key_held[key] = on; in.key_down[key] = on && !old; in.key_up[key] = old && !on;
	in.any |= on;
	in.any_down |= on && !old;
}

// ---- Ejes con nombre
enum { AXIS_KEY, AXIS_MOUSE, AXIS_JOYSTICK };
struct Axis { uint32_t name; uint16_t negative, positive, alt_negative, alt_positive; float gravity, dead, sensitivity, value; bool snap, invert; int32_t type, axis, joystick; };
MuseArray<Axis> axes;

uint16_t key_of(const char* name)
{
	static const struct { const char* name; uint16_t key; } named[] = {
		{ "backspace", 8 }, { "tab", 9 }, { "return", 13 }, { "pause", 19 }, { "escape", 27 }, { "space", 32 }, { "delete", 127 }, { "enter", 271 }, { "equals", 272 },
		{ "up", 273 }, { "down", 274 }, { "right", 275 }, { "left", 276 }, { "insert", 277 }, { "home", 278 }, { "end", 279 }, { "page up", 280 }, { "page down", 281 },
		{ "numlock", 300 }, { "caps lock", 301 }, { "scroll lock", 302 }, { "right shift", 303 }, { "left shift", 304 }, { "right ctrl", 305 }, { "left ctrl", 306 }, { "right alt", 307 }, { "left alt", 308 },
		{ "right cmd", 309 }, { "left cmd", 310 } };
	int a, b, used = 0;
	if (name[0] == 0) return 0;
	if (name[1] == 0) return (uint8_t)name[0];
	const int length = (int)strlen(name);
	if (sscanf(name, "joystick button %d%n", &a, &used) == 1 && used == length && a >= 0 && a < KEYS_PER_JOYSTICK) return (uint16_t)(KEY_JOYSTICK + a);
	if (sscanf(name, "joystick %d button %d%n", &a, &b, &used) == 2 && used == length && a >= 1 && a <= 8 && b >= 0 && b < KEYS_PER_JOYSTICK) return (uint16_t)(KEY_JOYSTICK + a * KEYS_PER_JOYSTICK + b);
	if (sscanf(name, "mouse %d%n", &a, &used) == 1 && used == length && a >= 0 && a < 7) return (uint16_t)(KEY_MOUSE + a);
	if (sscanf(name, "f%d%n", &a, &used) == 1 && used == length && a >= 1 && a <= 15) return (uint16_t)(281 + a);
	if (name[0] == '[' && name[2] == ']' && name[3] == 0)
	{
		if (name[1] >= '0' && name[1] <= '9') return (uint16_t)(256 + name[1] - '0');
		static const char signs[] = "./*-+";
		if (const char* s = strchr(signs, name[1])) return (uint16_t)(266 + (s - signs));
	}
	for (size_t i = 0; i < sizeof(named) / sizeof(named[0]); i++) if (!strcmp(named[i].name, name)) return named[i].key;
	return 0;
}

uint32_t name_hash(Il2CppString* name)
{
	char text[128];
	const uint32_t n = muse_string_utf8(name, text, sizeof(text));
	return muse_hash32(text, n < sizeof(text) ? n : (uint32_t)strlen(text), false);
}

inline bool held(uint16_t key) { return key != 0 && muse_input.key_held[key]; }

float joystick_axis(int32_t joystick, int32_t axis)
{
	if (axis < 0 || axis >= 10) return 0;
	if (joystick > 0) return joystick <= PADS ? muse_input.axes[joystick - 1][axis] : 0;
	float best = 0;
	for (int i = 0; i < PADS; i++) if (fabsf(muse_input.axes[i][axis]) > fabsf(best)) best = muse_input.axes[i][axis];
	return best;
}

// Joy1Axis1, Joy1Axis2...: así lee los mandos la biblioteca de entrada cuando no tiene la suya nativa, que es la que usa en
// Windows. Allí nadie pasa por estos ejes, y se nota: al mando 1 le falta el 29 y un nombre ausente es una excepción que deja
// el juego sin entrada; faltan los mandos 3 y 4; y dos tienen una zona muerta de la mitad del recorrido. Se quita esa zona y
// los que faltan se leen directos.
bool direct_axis(const char* name, int32_t* joystick, int32_t* number)
{
	int a, b, used = 0;
	if (sscanf(name, "Joy%dAxis%d%n", &a, &b, &used) != 2 || name[used] != 0 || a < 1 || b < 1) return false;
	*joystick = a; *number = b - 1;
	return true;
}

float raw_value(const Axis& a)
{
	float v = 0;
	if (a.type == AXIS_KEY) v = (float)(held(a.positive) || held(a.alt_positive)) - (float)(held(a.negative) || held(a.alt_negative));
	else if (a.type == AXIS_JOYSTICK)
	{
		v = joystick_axis(a.joystick, a.axis);
		const float size = fabsf(v);
		v = size <= a.dead || a.dead >= 1 ? 0 : (v < 0 ? -1 : 1) * (size - a.dead) / (1 - a.dead);
		v *= a.sensitivity;
		if (a.sensitivity > 0) v = v > 1 ? 1 : v < -1 ? -1 : v;
	}
	else if (a.type == AXIS_MOUSE)                   // píxeles por la mitad, como Unity en Windows
		v = (a.axis == 0 ? pointer.delta.x : a.axis == 1 ? pointer.delta.y : 0) * 0.5f * a.sensitivity;
	return a.invert ? -v : v;
}

// Los de teclas no saltan de golpe: suben con sensitivity y vuelven con gravity, en tiempo sin escala.
void smooth_axes(float delta)
{
	for (uint32_t i = 0; i < axes.count; i++)
	{
		Axis& a = axes[i];
		if (a.type != AXIS_KEY) continue;
		const float target = raw_value(a);
		if (a.snap && target * a.value < 0) a.value = 0;
		const float step = (target != 0 ? a.sensitivity : a.gravity) * delta;
		a.value = a.value < target ? (a.value + step < target ? a.value + step : target) : (a.value - step > target ? a.value - step : target);
		if (target == 0 && fabsf(a.value) < a.dead) a.value = 0;
	}
}

float axis_value(Il2CppString* name, bool raw)
{
	const uint32_t hash = name_hash(name);
	float best = 0;
	bool found = false;
	for (uint32_t i = 0; i < axes.count; i++)
	{
		const Axis& a = axes[i];
		if (a.name != hash) continue;
		found = true;
		const float v = a.type == AXIS_KEY && !raw ? a.value : raw_value(a);
		if (fabsf(v) > fabsf(best)) best = v;
	}
	if (found) return best;
	char text[32];
	int32_t joystick, number;
	if (muse_string_utf8(name, text, sizeof(text)) >= sizeof(text) || !direct_axis(text, &joystick, &number)) muse_throw_argument("Input Axis is not setup.");
	return joystick_axis(joystick, number);
}

bool button_value(Il2CppString* name, const uint8_t* keys)
{
	const uint32_t hash = name_hash(name);
	bool found = false, on = false;
	for (uint32_t i = 0; i < axes.count; i++)
	{
		const Axis& a = axes[i];
		if (a.name != hash) continue;
		found = true;
		on |= (a.positive && keys[a.positive]) || (a.alt_positive && keys[a.alt_positive]) || (a.negative && keys[a.negative]) || (a.alt_negative && keys[a.alt_negative]);
	}
	if (!found) muse_throw_argument("Input Button is not setup.");
	return on;
}

inline float stick(int16_t v) { return v < 0 ? v / 32768.0f : v / 32767.0f; }

bool read_axes()
{
	MuseReader r;
	memset((void*)&r, 0, sizeof(r));
	if (muse_settings_read(13, &r) == NULL) return true;
	const uint32_t n = muse_read_count(&r, 60);
	axes.count = 0;
	axes.reserve(n, MUSE_MEM_MISC);
	for (uint32_t i = 0; i < n && !r.failed; i++)
	{
		Axis a;
		memset(&a, 0, sizeof(a));
		char* text[7];
		for (int k = 0; k < 7; k++) text[k] = muse_read_string(&r, MUSE_MEM_MISC);
		a.name = muse_hash32(text[0], (uint32_t)strlen(text[0]), false);
		int32_t joystick, number;
		const bool direct = direct_axis(text[0], &joystick, &number);
		a.negative = key_of(text[3]); a.positive = key_of(text[4]); a.alt_negative = key_of(text[5]); a.alt_positive = key_of(text[6]);
		for (int k = 3; k < 7; k++) if (text[k][0] != 0 && key_of(text[k]) == 0) muse_warn_once("ajustes", "tecla desconocida en un eje");
		for (int k = 0; k < 7; k++) muse_free(text[k]);
		a.gravity = muse_read_f32(&r); a.dead = muse_read_f32(&r); a.sensitivity = muse_read_f32(&r);
		a.snap = muse_read_bool(&r); a.invert = muse_read_bool(&r); muse_read_align(&r);
		a.type = muse_read_i32(&r); a.axis = muse_read_i32(&r); a.joystick = muse_read_i32(&r);
		if (direct && a.type == AXIS_JOYSTICK) a.dead = 0;
		axes.push(a, MUSE_MEM_MISC);
	}
	if (r.failed) { axes.count = 0; MUSE_LOG("error: los ejes de entrada no cuadran"); }
	else MUSE_LOG("entrada: ejes con nombre=%u", axes.count);
	return !r.failed;
}

bool input_init()
{
	muse_unload_add_roots([](MuseVisitor* v) { muse_visit(v, pointer.texture); });
	poll_pads(1);
	pad_stop = false;
	pad_running = pthread_create(&pad_thread, NULL, pad_main, NULL) == 0;
	return true;
}
void input_shutdown()
{
	if (!pad_running) return;
	pad_stop = true;
	pthread_join(pad_thread, NULL);
	pad_running = false;
}
}

const MuseModule muse_module_input = { "input", input_init, read_axes, NULL, NULL, input_shutdown };

// Diagnóstico: un mando en el primer puerto con esos botones apretados, para repetir en Xenia lo que se hace en la consola.
static bool scripted;
static uint16_t scripted_buttons;
void muse_input_script(uint16_t buttons) { scripted = true; scripted_buttons = buttons; }

// Input.imeCompositionMode: un campo de texto pone ON al activarse y AUTO al cerrarse.
enum { IME_AUTO, IME_ON, IME_OFF };
static int32_t ime_mode = IME_AUTO;

bool input_focus() { return focus; }
void input_cursor(MuseId texture, const MuseVector2* hot) { pointer.texture = texture; pointer.hot = *hot; }

void input_update()
{
	focus = !xsdk_system_ui_open();
	if (!pad_running) poll_pads(muse_clock.frame % 60 == 0);
	Pad now[PADS];
	pthread_mutex_lock(&pad_lock);
	memcpy(now, pads, sizeof(now));
	for (int i = 0; i < PADS; i++) pads[i].pressed = pads[i].released = 0;
	pthread_mutex_unlock(&pad_lock);
	if (scripted)
	{
		// Con sus avisos de apretar y soltar, como un mando de verdad: si no, las pruebas no pasan por lo que cuesta una pulsación.
		static uint16_t before;
		now[0].connected = true; now[0].state.buttons |= scripted_buttons;
		now[0].pressed |= scripted_buttons & ~before; now[0].released |= before & ~scripted_buttons;
		before = scripted_buttons;
	}

	MuseInput& in = muse_input;
	memset(in.key_down, 0, sizeof(in.key_down));
	memset(in.key_up, 0, sizeof(in.key_up));
	in.any = in.any_down = false;
	assign_slots(now);
	// El aviso de que la interfaz se cerró puede llegar antes que el botón que la cerró: se espera un momento.
	enum { SETTLE_US = 200000 };
	const int64_t time = muse_time_us();
	if (!focus) settled_at = time + SETTLE_US;
	uint32_t held_buttons = 0;
	for (int i = 0; i < PADS; i++) held_buttons |= now[i].connected ? now[i].state.buttons : 0;
	MUSE_GAME_DO(update, focus && held_buttons == 0);
	if (MUSE_GAME(busy, false)) settled_at = time + SETTLE_US;
	int port_of[PADS] = { -1, -1, -1, -1 };
	for (int i = 0; i < PADS; i++)
	{
		if (slot_of[i] >= 0) port_of[slot_of[i]] = i;
		if (!focus || MUSE_GAME(busy, false)) { holds[i].buttons = BUTTONS_ALL; holds[i].analog = ANALOG; }
		withhold(now[i], holds[i], time >= settled_at);
	}
	// Una ventana del juego que no oye el mando: B la cierra, y con los demás botones decide el juego si llegan a lo que hay debajo.
	// El puntero funciona igual.
	for (int i = 0; i < PADS; i++)
		if (slot_of[i] >= 0 && now[i].pressed != 0 && !(pointer.on && pointer.owner == i) && MUSE_GAME(overlay, false, (now[i].pressed & INPUT_GAMEPAD_B) != 0))
		{
			holds[i].buttons |= now[i].pressed & ~(INPUT_GAMEPAD_LEFT_THUMB | INPUT_GAMEPAD_RIGHT_THUMB);
			withhold(now[i], holds[i], false);
		}
	int writer = -1;
	uint32_t writing_pads = 0;
	for (int i = 0; i < PADS; i++)
	{
		if (slot_of[i] < 0) continue;
		if (now[i].pressed & INPUT_GAMEPAD_A) writer = i;
		if (now[i].state.buttons & INPUT_GAMEPAD_A) writing_pads |= 1u << i;
	}
	if (ime_mode == IME_ON && !keyboard_update(true, writer, writing_pads)) ime_mode = IME_AUTO;
	else if (ime_mode != IME_ON) keyboard_update(false, writer, writing_pads);
	pointer_update(now, time, muse_clock.unscaled_delta);
	// Con el puntero también se puede pasar la bienvenida: la primera pulsación abre la pregunta en vez de llegar al juego.
	static bool swallowed;
	if (!pointer.down) swallowed = false;
	else if (!swallowed && !in.key_held[KEY_MOUSE] && MUSE_GAME(waiting, false)) { swallowed = true; MUSE_GAME_DO(press); }
	set_key(KEY_MOUSE, pointer.down && !swallowed && !MUSE_GAME(busy, false));
	bool any[BUTTONS] = { false };
	for (int s = 0; s < PADS; s++)
	{
		Pad none;
		memset(&none, 0, sizeof(none));
		const Pad& p = port_of[s] >= 0 ? now[port_of[s]] : none;
		for (int b = 0; b < BUTTONS; b++)
		{
			const int key = KEY_JOYSTICK + (s + 1) * KEYS_PER_JOYSTICK + b;
			const uint16_t mask = button_masks[b];
			const uint8_t old = in.key_held[key];
			// Pulsar y soltar entre dos fotogramas se reparte en dos: ninguno pierde su aviso.
			set_key(key, !old && (p.pressed & mask) ? true : old && (p.released & mask) ? false : (p.state.buttons & mask) != 0);
			any[b] |= in.key_held[key] != 0;
		}
		const INPUT_GAMEPAD& g = p.state;
		float* a = in.axes[s];
		const float left = g.left_trigger / 255.0f, right = g.right_trigger / 255.0f;
		a[0] = stick(g.thumb_lx); a[1] = -stick(g.thumb_ly);
		a[2] = left - right;
		a[3] = stick(g.thumb_rx); a[4] = -stick(g.thumb_ry);
		a[5] = (float)((g.buttons & INPUT_GAMEPAD_DPAD_RIGHT) != 0) - (float)((g.buttons & INPUT_GAMEPAD_DPAD_LEFT) != 0);
		a[6] = (float)((g.buttons & INPUT_GAMEPAD_DPAD_UP) != 0) - (float)((g.buttons & INPUT_GAMEPAD_DPAD_DOWN) != 0);
		a[7] = 0; a[8] = left; a[9] = right;
	}
	for (int b = 0; b < BUTTONS; b++) set_key(KEY_JOYSTICK + b, any[b]);
	if (!pointer.on && (in.key_down[KEY_JOYSTICK] || in.key_down[KEY_JOYSTICK + 7])) MUSE_GAME_DO(press);
	pointer_draw();
	smooth_axes(muse_clock.unscaled_delta);
}

// ---- Input
static inline bool key_in(const uint8_t* keys, int32_t key) { ONLY_MAIN(); return key > 0 && key < KEYS && keys[key]; }
static inline bool mouse_in(const uint8_t* keys, int32_t button) { return button >= 0 && button < 7 && keys[KEY_MOUSE + button]; }
bool muse_Input_GetKeyInt(int32_t key) { return key_in(muse_input.key_held, key); }
bool muse_Input_GetKeyDownInt(int32_t key) { return key_in(muse_input.key_down, key); }
bool muse_Input_GetKeyUpInt(int32_t key) { return key_in(muse_input.key_up, key); }
bool muse_Input_GetMouseButton(int32_t button) { return mouse_in(muse_input.key_held, button); }
bool muse_Input_GetMouseButtonDown(int32_t button) { return mouse_in(muse_input.key_down, button); }
bool muse_Input_GetMouseButtonUp(int32_t button) { return mouse_in(muse_input.key_up, button); }
float muse_Input_GetAxis(Il2CppString* axisName) { ONLY_MAIN(); return axis_value(axisName, false); }
float muse_Input_GetAxisRaw(Il2CppString* axisName) { ONLY_MAIN(); return axis_value(axisName, true); }
bool muse_Input_GetButton(Il2CppString* buttonName) { ONLY_MAIN(); return button_value(buttonName, muse_input.key_held); }
bool muse_Input_GetButtonDown(Il2CppString* buttonName) { ONLY_MAIN(); return button_value(buttonName, muse_input.key_down); }
bool muse_Input_GetButtonUp(Il2CppString* buttonName) { ONLY_MAIN(); return button_value(buttonName, muse_input.key_up); }
bool muse_Input_get_anyKey() { return muse_input.any; }
bool muse_Input_get_anyKeyDown() { return muse_input.any_down; }

Il2CppArray* muse_Input_GetJoystickNames()
{
	// El hueco de un mando que se fue conserva su sitio con un nombre vacío.
	const uint32_t n = (uint32_t)slots_seen;
	Il2CppArray* a = il2cpp_array_new(il2cpp_class_from_name(il2cpp_get_corlib(), "System", "String"), n);
	for (uint32_t i = 0; i < n; i++) il2cpp_gc_wbarrier_set_field((Il2CppObject*)a, (void**)&muse_items<Il2CppString*>(a)[i], muse_string_new(muse_input.connected[i] ? "Controller (XBOX 360 For Windows)" : ""));
	return a;
}
void muse_Input_get_mousePosition_Injected(MuseVector3* ret) { ret->x = muse_input.mouse.x; ret->y = muse_input.mouse.y; ret->z = 0; }
void muse_Input_get_mouseScrollDelta_Injected(MuseVector2* ret) { *ret = muse_input.wheel; }
bool muse_Input_get_mousePresent() { return muse_input.mouse_present; }
int32_t muse_Input_get_touchCount() { return 0; }
bool muse_Input_get_touchSupported() { return false; }
bool muse_Input_get_touchPressureSupported() { return false; }
void muse_Input_GetTouch_Injected(int32_t, MuseTouch*) { muse_throw_argument("there are no touches"); }
void muse_Input_get_acceleration_Injected(MuseVector3* ret) { ret->x = ret->y = ret->z = 0; }
// Sin giróscopo: se declara el primero, que nunca se mueve.
int32_t muse_Input_GetGyroInternal() { return 0; }
void muse_Gyroscope_setEnabled_Internal(int32_t, bool) {}
void muse_Gyroscope_gravity_Internal_Injected(int32_t, MuseVector3* ret) { ret->x = ret->y = 0; ret->z = -1; }
void muse_Gyroscope_rotationRateUnbiased_Internal_Injected(int32_t, MuseVector3* ret) { ret->x = ret->y = ret->z = 0; }
int32_t muse_Input_get_deviceOrientation() { return 0; }        // Unknown
Il2CppString* muse_Input_get_inputString() { return muse_string_new(""); }
Il2CppString* muse_Input_get_compositionString() { return muse_string_new(""); }
static bool simulate_mouse = true, multi_touch = true;
static MuseVector2 ime_cursor;
bool muse_Input_get_simulateMouseWithTouches() { return simulate_mouse; }
void muse_Input_set_simulateMouseWithTouches(bool value) { simulate_mouse = value; }
bool muse_Input_get_multiTouchEnabled() { return multi_touch; }
void muse_Input_set_multiTouchEnabled(bool value) { multi_touch = value; }
int32_t muse_Input_get_imeCompositionMode() { return ime_mode; }
void muse_Input_set_imeCompositionMode(int32_t value) { ime_mode = value; }
void muse_Input_get_compositionCursorPos_Injected(MuseVector2* ret) { *ret = ime_cursor; }
void muse_Input_set_compositionCursorPos_Injected(MuseVector2* value) { ime_cursor = *value; }

// ---- Event (OnGUI y los campos de texto de uGUI)
namespace
{
enum { EVENT_IGNORE = 11, EVENT_USED = 12 };
struct NativeEvent { int32_t type, raw_type, display, button, clicks, pointer, modifiers, key; MuseVector2 position, delta; uint16_t character; const char* command; };
NativeEvent current_event = { EVENT_IGNORE, EVENT_IGNORE, 0, 0, 0, 0, 0, 0, { 0, 0 }, { 0, 0 }, 0, "" };
NativeEvent* event_of(Il2CppObject* self)
{
	NativeEvent* e = self ? (NativeEvent*)muse_get<muse_fields::Event_m_Ptr>(self) : NULL;
	if (e == NULL) muse_throw_null(NULL);
	return e;
}
}
intptr_t muse_Event_Internal_Create(int32_t displayIndex)
{
	NativeEvent* e = (NativeEvent*)muse_alloc(sizeof(NativeEvent), MUSE_MEM_MISC);
	e->type = e->raw_type = EVENT_IGNORE;
	e->display = displayIndex;
	e->command = "";
	return (intptr_t)e;
}
intptr_t muse_Event_Internal_Copy(intptr_t otherPtr)
{
	NativeEvent* e = (NativeEvent*)muse_alloc(sizeof(NativeEvent), MUSE_MEM_MISC);
	if (otherPtr) *e = *(const NativeEvent*)otherPtr;
	return (intptr_t)e;
}
void muse_Event_Internal_Destroy(intptr_t ptr) { if (ptr) muse_defer(muse_free, (void*)ptr); }
void muse_Event_Internal_SetNativeEvent(intptr_t ptr) { if (ptr) current_event = *(const NativeEvent*)ptr; }
bool muse_Event_PopEvent(Il2CppObject* self)
{
	const KeyboardEvent* k = keyboard_next();
	if (k == NULL) return false;
	NativeEvent* e = event_of(self);
	const int32_t display = e->display;
	memset(e, 0, sizeof(*e));
	e->type = e->raw_type = k->type;
	e->display = display;
	e->key = k->key;
	e->character = k->character;
	e->command = k->command;
	return true;
}
void muse_Event_Internal_Use(Il2CppObject* self) { event_of(self)->type = EVENT_USED; }
int32_t muse_Event_get_type(Il2CppObject* self) { return event_of(self)->type; }
int32_t muse_Event_get_rawType(Il2CppObject* self) { return event_of(self)->raw_type; }
int32_t muse_Event_GetTypeForControl(Il2CppObject* self, int32_t) { return event_of(self)->type; }
void muse_Event_set_type(Il2CppObject* self, int32_t value) { NativeEvent* e = event_of(self); e->type = e->raw_type = value; }
void muse_Event_set_displayIndex(Il2CppObject* self, int32_t value) { event_of(self)->display = value; }
int32_t muse_Event_get_button(Il2CppObject* self) { return event_of(self)->button; }
int32_t muse_Event_get_clickCount(Il2CppObject* self) { return event_of(self)->clicks; }
int32_t muse_Event_get_pointerType(Il2CppObject* self) { return event_of(self)->pointer; }
int32_t muse_Event_get_modifiers(Il2CppObject* self) { return event_of(self)->modifiers; }
void muse_Event_set_modifiers(Il2CppObject* self, int32_t value) { event_of(self)->modifiers = value; }
int32_t muse_Event_get_keyCode(Il2CppObject* self) { return event_of(self)->key; }
void muse_Event_set_keyCode(Il2CppObject* self, int32_t value) { event_of(self)->key = value; }
Il2CppChar muse_Event_get_character(Il2CppObject* self) { return event_of(self)->character; }
void muse_Event_set_character(Il2CppObject* self, Il2CppChar value) { event_of(self)->character = value; }
Il2CppString* muse_Event_get_commandName(Il2CppObject* self) { return muse_string_new(event_of(self)->command); }
void muse_Event_get_mousePosition_Injected(Il2CppObject* self, MuseVector2* ret) { *ret = event_of(self)->position; }
void muse_Event_get_delta_Injected(Il2CppObject* self, MuseVector2* ret) { *ret = event_of(self)->delta; }

// ---- NativeInputSystem: solo pasa los sucesos que encola el propio C#; no declara ningún aparato.
namespace
{
struct EventBuffer { void* events; uint32_t high; int32_t count, bytes, capacity; };   // NativeInputEventBuffer: 8 bytes para el puntero
struct EventHead { uint32_t type; uint16_t size, device; };                    // principio de InputEvent
MuseArray<uint64_t> event_queue;
uint32_t event_bytes, event_count;
pthread_mutex_t event_lock = PTHREAD_MUTEX_INITIALIZER;
int32_t next_device;
}
void muse_NativeInputSystem_QueueInputEvent(intptr_t inputEvent)
{
	const EventHead* e = (const EventHead*)inputEvent;
	if (e == NULL || e->size < sizeof(EventHead)) return;
	const uint32_t size = (e->size + 3u) & ~3u;
	pthread_mutex_lock(&event_lock);
	event_queue.resize((event_bytes + size + 7) / 8, MUSE_MEM_MISC);
	memcpy((uint8_t*)event_queue.data + event_bytes, e, e->size);
	event_bytes += size;
	event_count++;
	pthread_mutex_unlock(&event_lock);
}
void muse_NativeInputSystem_Update(int32_t updateType)
{
	MuseArray<uint64_t> batch;
	pthread_mutex_lock(&event_lock);
	batch = event_queue;
	const uint32_t bytes = event_bytes, count = event_count;
	memset((void*)&event_queue, 0, sizeof(event_queue));
	event_bytes = event_count = 0;
	pthread_mutex_unlock(&event_lock);
	EventBuffer b;
	memset(&b, 0, sizeof(b));
	b.events = batch.data;
	b.count = (int32_t)count; b.bytes = (int32_t)bytes; b.capacity = (int32_t)(batch.capacity * 8);
	muse_guard("NativeInputSystem.NotifyUpdate", [&]
	{
		muse_call_NativeInputSystem_NotifyBeforeUpdate(updateType);
		muse_call_NativeInputSystem_NotifyUpdate(updateType, (intptr_t)&b);
	});
	batch.clear();
}
int32_t muse_NativeInputSystem_AllocateDeviceId() { return __atomic_add_fetch(&next_device, 1, __ATOMIC_RELAXED); }
int64_t muse_NativeInputSystem_IOCTL(int32_t, int32_t, intptr_t, int32_t) { return -1; }       // InputDeviceCommand.GenericFailure
void muse_NativeInputSystem_SetPollingFrequency(float) {}       // la consola se mira a ritmo fijo
double muse_NativeInputSystem_get_currentTime() { return muse_Time_get_realtimeSinceStartup(); }
double muse_NativeInputSystem_get_currentTimeOffsetToRealtimeSinceStartup() { return 0; }
void muse_NativeInputSystem_set_hasDeviceDiscoveredCallback(bool) {}

void input_event_frame()
{
	enum { UPDATE_DYNAMIC = 1 };
	bool run = false;
	muse_guard("NativeInputSystem.ShouldRunUpdate", [&] { muse_call_NativeInputSystem_ShouldRunUpdate(UPDATE_DYNAMIC, &run); });
	if (run) muse_NativeInputSystem_Update(UPDATE_DYNAMIC);
}
