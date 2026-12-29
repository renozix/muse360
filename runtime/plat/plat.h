// Capa de plataforma: lo único que cambia entre PC, consola y pruebas.
//
// El núcleo y la aplicación solo usan estas funciones. Cada backend
// (plat/pc, plat/null y, más adelante, plat/x360) las implementa todas.
// Ningún #ifdef de plataforma sale de runtime/plat.
#ifndef PLAT_H
#define PLAT_H

#include "../core/muse_types.h"

// ---- plat_time -------------------------------------------------------------

// Contador monótono en microsegundos. Es el reloj de pared de todo el runtime:
// las marcas de la entrada y las lecturas del audio se toman con él.
u64 plat_time_us(void);

// ---- plat_log --------------------------------------------------------------

// Una línea de registro. El backend decide dónde acaba (consola, archivo).
void plat_log(const char* text);

// ---- plat_mem --------------------------------------------------------------

// Bloque alineado a 16 bytes como mínimo. Solo se reserva al cargar.
void* plat_mem_alloc(u32 size);
void plat_mem_free(void* block);

// ---- plat_fs ---------------------------------------------------------------

struct PlatFile;

PlatFile* plat_fs_open(const char* path);
u64 plat_fs_size(PlatFile* file);
// Lee `size` bytes desde `offset`. Devuelve 1 solo si los leyó todos.
int plat_fs_read(PlatFile* file, u64 offset, void* dst, u32 size);
void plat_fs_close(PlatFile* file);
// Escribe un archivo pequeño entero (ajustes). Devuelve 1 si lo escribió.
int plat_fs_write_all(const char* path, const void* data, u32 size);

// ---- plat_gfx --------------------------------------------------------------

// El dibujo es una lista de rectángulos en un lienzo virtual de 1280x720 con el
// origen arriba a la izquierda. El backend lo escala a la salida real.
enum {
    PLAT_CANVAS_WIDTH = 1280,
    PLAT_CANVAS_HEIGHT = 720
};

struct PlatRect {
    float x;
    float y;
    float w;
    float h;
    u32 rgba;      // 0xRRGGBBAA, sin premultiplicar
    u32 texture;   // 0 = color liso; otro valor = textura creada con plat_gfx_texture_create
};

enum {
    PLAT_TEXTURE_DXT1 = 1,
    PLAT_TEXTURE_DXT5 = 3
};

enum {
    PLAT_TEXTURE_SWAP16 = 1   // los datos traen cada palabra de 16 bits invertida (orden de la consola)
};

struct PlatTextureDesc {
    u16 width;
    u16 height;
    u16 format;      // PLAT_TEXTURE_*
    u16 flags;       // PLAT_TEXTURE_SWAP16
    const u8* data;  // bloques DXT en orden lineal
    u32 size;
};

// Preferencias para la salida de vídeo; se llama antes de plat_gfx_open. `display`
// cuenta desde 1 (la pantalla principal). Con `take_focus` a 0 la aplicación se
// muestra sin quitarle el foco a lo que el usuario tenga delante. Un backend sin
// varias pantallas o sin ventanas lo ignora.
void plat_gfx_placement(int display, int take_focus);
int plat_gfx_open(const char* title);
// Devuelve un identificador mayor que 0, o 0 si no se pudo crear.
u32 plat_gfx_texture_create(const PlatTextureDesc* desc);
void plat_gfx_texture_destroy(u32 texture);
// Dibuja la lista sobre un fondo liso y espera al refresco vertical.
void plat_gfx_present(const PlatRect* rects, u32 count, u32 clear_rgba);
// Guarda el siguiente fotograma presentado en un archivo BMP. Devuelve 0 si el
// backend no sabe capturar. Si sabe pero el archivo no se puede escribir, lo avisa
// por plat_log al presentar.
int plat_gfx_capture(const char* path);
void plat_gfx_close(void);

// ---- plat_audio ------------------------------------------------------------

// El backend pide muestras desde su propio hilo: estéreo intercalado de 16 bits
// en el orden de bytes de la máquina. `fill` no puede bloquear ni reservar memoria.
typedef void (*PlatAudioFill)(void* user, s16* frames, u32 frame_count);

int plat_audio_open(u32 sample_rate, PlatAudioFill fill, void* user);
void plat_audio_start(void);
// Frames que el dispositivo ya ha reproducido desde plat_audio_start. Avanza a
// saltos del tamaño del bloque del dispositivo. Después de plat_audio_close vale 0.
u64 plat_audio_frames_played(void);
// Para el sonido y deja de pedir muestras. Se puede llamar más de una vez.
void plat_audio_close(void);

// ---- plat_input ------------------------------------------------------------

enum {
    PLAT_BUTTON_LANE0 = 0,   // carril base
    PLAT_BUTTON_LANE1 = 1,   // carril alto
    PLAT_BUTTON_CONFIRM = 2,
    PLAT_BUTTON_BACK = 3,
    PLAT_BUTTON_LEFT = 4,
    PLAT_BUTTON_RIGHT = 5,
    PLAT_BUTTON_UP = 6,
    PLAT_BUTTON_DOWN = 7,
    PLAT_BUTTON_QUIT = 8,    // cerrar la ventana o señal del sistema
    PLAT_BUTTON_COUNT = 9
};

struct PlatInputEvent {
    u64 time_us;   // plat_time_us() en el instante de la pulsación
    u8 button;     // PLAT_BUTTON_*
    u8 down;       // 1 pulsar, 0 soltar
};

// Copia los eventos pendientes, en orden de tiempo. Devuelve cuántos.
u32 plat_input_poll(PlatInputEvent* out, u32 max_events);
// 1 si hay una persona que puede pulsar (teclado o mando). El backend de pruebas
// devuelve 0: una partida que espere una pulsación no terminaría nunca.
int plat_input_interactive(void);

// Entrada guionizada para pruebas: cada evento ocurre cuando el dispositivo de
// audio reproduce la posición `audio_us` (microsegundos desde plat_audio_start).
// Solo el backend de pruebas la admite; los demás devuelven 0.
struct PlatScriptEvent {
    s64 audio_us;
    u8 button;
    u8 down;
};

// Nombre corto, en mayúsculas ASCII, de los controles físicos de un botón lógico
// (por ejemplo "ENTER / START"). Sirve para las ayudas en pantalla.
const char* plat_input_label(int button);
int plat_input_script(const PlatScriptEvent* events, u32 count);

#endif
