// Lo que comparten los archivos de este juego.
#pragma once
#include "muse_game.h"

// ---- welcome.cpp
void welcome_ask(bool on);                               // antes de pasarla se piden perfil y lugar de guardado
bool welcome_waiting();                                  // todavía no se ha preguntado y la bienvenida está a la vista
bool welcome_busy();                                     // preguntando o leyendo la partida: el mando no llega al juego
void welcome_press();                                    // A o Start en la pantalla de bienvenida
void welcome_update(bool released);                      // un fotograma de la pregunta; released: ningún botón apretado
bool account_window(bool close);                         // si la ventana de cuentas está abierta; close la cierra

// ---- tour.cpp: prueba que toca una lista de canciones sin nadie delante
void muse_tour_add(char* text);
bool muse_tour_frame(uint16_t* buttons, bool* shot);
bool muse_tour_in_song();                                // eligiendo o tocando una canción

// ---- game.cpp
const char* muse_panels_line(char* out, size_t size);    // pila de paneles del juego
