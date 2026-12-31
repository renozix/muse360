// Lo que cada juego añade al motor. Es opcional: sin una definición de muse_game, el motor corre con lo suyo.
// Cualquier función puede quedar en NULL.
#pragma once
#include "muse_script.h"

struct MuseGame
{
	const char* title;                                   // nombre del juego en las ventanas de guardado de la consola

	// Pantalla de bienvenida: antes de pasarla se piden perfil y lugar de guardado. Si no hay `ask`, no se pregunta nada.
	void (*ask)(bool on);
	bool (*waiting)();                                   // todavía no se ha preguntado y la bienvenida está a la vista
	bool (*busy)();                                      // preguntando o leyendo la partida: el mando no llega al juego
	void (*press)();                                     // A o Start
	void (*update)(bool released);                       // cada fotograma; released: ningún botón apretado
	bool (*overlay)(bool close);                         // si hay una ventana del juego que solo se cierra con el ratón; close la cierra

	// Guiones que hay que dar de baja al destruirlos. `holds` se consulta antes de OnDestroy y `release` se llama después.
	bool (*holds)(const MuseMonoBehaviour* script);
	void (*release)(MuseMonoBehaviour* script);

	void (*unloaded)();                                  // después de soltar una escena y destruir lo suyo

	// Diagnóstico
	const char* (*status)(char* out, size_t size);       // una línea corta con lo que hay en pantalla
	void (*dump)();                                      // lo propio del juego, detrás de muse_ui_dump
};
extern const MuseGame muse_game __attribute__((weak));

// Llama a una función del juego si existe; si no, vale `none`.
#define MUSE_GAME(function, none, ...) (&muse_game != NULL && muse_game.function != NULL ? muse_game.function(__VA_ARGS__) : (none))
#define MUSE_GAME_DO(function, ...) do { if (&muse_game != NULL && muse_game.function != NULL) muse_game.function(__VA_ARGS__); } while (0)
