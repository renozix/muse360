// Lo que comparten los archivos de este paquete y nadie más ve.
#pragma once
#include "muse_game.h"
#include "muse_player.h"
#include "muse_value.h"
#include "muse_icalls.gen.h"

// Las llamadas que tocan estado solo valen en el hilo principal, como en Unity. Se usa con __func__, que empieza por "muse_".
void only_main(const char* function);
#define ONLY_MAIN() do { if (!muse_is_main_thread()) only_main(__func__ + 5); } while (0)

// ---- Tiempo
void time_reset();                                       // pone a cero realtimeSinceStartup
void time_frame();                                       // empieza un fotograma
bool time_fixed_begin();                                 // true si toca otro paso fijo; Time pasa a dar los suyos
void time_fixed_end();
void time_wait();                                        // espera hasta el fotograma siguiente según targetFrameRate

// ---- Ajustes
bool settings_read();                                    // false si faltan los datos; quedan los valores por omisión
int32_t settings_antialiasing(int32_t set);              // -1 solo consulta

// ---- Rutas: elige dónde se guarda la partida. Antes de la primera lectura de preferencias.
void paths_open();

// ---- Sistemas que C# añade con PlayerLoop.SetPlayerLoop
void player_loop_before(int phase);
void player_loop_after(int phase);

void input_update();
void input_event_frame();                                // aviso al sistema de entrada nuevo, si algún guion lo usa
void input_cursor(MuseId texture, const MuseVector2* hot);   // imagen del puntero; 0 pone una flecha
// Teclado de la consola (keyboard.cpp). writing: un campo de texto escucha; pressed_by: mando que acaba de pulsar A, o -1;
// held: un bit por cada mando con A apretado. false si en realidad no escucha ninguno.
struct KeyboardEvent { int32_t type, key; uint16_t character; const char* command; };
bool keyboard_update(bool writing, int pressed_by, uint32_t held);
const KeyboardEvent* keyboard_next();                    // siguiente suceso para Event.PopEvent; NULL si no queda ninguno
bool input_focus();                                      // false mientras la consola tiene abierta su propia interfaz
void hash_spooky(const void* data, uint32_t size, uint64_t* first, uint64_t* second);        // SpookyHash V2; los dos traen la semilla
void log_report();                                       // cuentas de Debug.Log por tipo
void web_update();
void web_close();
bool start_game_scene(const char* key, bool ask_save);   // pantalla de carga y la escena ya activa; ask_save: preguntar en la bienvenida
void prefs_hold(bool on);                                // no escribir nada hasta saber dónde
void prefs_second_look();                                // ya se eligió dónde: empieza a leer lo que haya allí
bool prefs_second_done(bool* changed);                   // false mientras lee; changed: el juego tiene que volver a cargar la partida
bool prefs_import();                                     // trae el progreso de importar.sav, una sola vez; true si cambió algo
void prefs_close();                                      // escribe lo pendiente y espera al hilo
