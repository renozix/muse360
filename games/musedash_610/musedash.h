// Lo que comparten los archivos de este juego.
#pragma once
#include "muse_game.h"

// ---- welcome.cpp
void welcome_ask(bool on);                               // antes de pasarla se piden perfil y lugar de guardado
bool welcome_waiting();                                  // todavía no se ha preguntado y la bienvenida está a la vista
bool welcome_busy();                                     // preguntando o leyendo la partida: el mando no llega al juego
void welcome_press();                                    // A o Start en la pantalla de bienvenida
void welcome_update(bool released);                      // un fotograma de la pregunta; released: ningún botón apretado
bool account_window(bool close);                         // close: cierra la ventana de cuentas que solo oye el teclado; si la había
extern int32_t test_welcome;                             // prueba: índice de portada que se fuerza; -1, ninguno
extern "C" int32_t muse_test_welcome(int32_t index);     // la que hay que enseñar cuando el juego ha elegido index

// ---- listeners.cpp
void listeners_clean();                                  // quita de los gestores de sucesos a los oyentes ya destruidos

// ---- tour.cpp: pruebas con el mando simulado y sin nadie delante: una lista de canciones y un guion que visita paneles
void muse_tour_add(char* text);
extern uint32_t muse_tour_cut;                           // sale de cada canción por la pausa tras estos fotogramas; 0, la toca entera
bool muse_tour_frame(uint16_t* buttons, bool* shot);
bool muse_tour_in_song();                                // eligiendo o tocando una canción
uint16_t muse_button_named(const char* name);            // 0 si no hay un botón con ese nombre
void muse_walk_add(char* text);
bool muse_walk_frame(uint16_t* buttons, const char** picture);

// ---- game.cpp
const char* muse_panels_line(char* out, size_t size);    // pila de paneles del juego
