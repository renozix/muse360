// Partida en el sistema de contenidos de la consola: un paquete que el panel lista en Almacenamiento, por perfil.
#pragma once
#include "muse_base.h"

// Pide perfil y lugar de guardado con las ventanas de la consola. Se llama una vez por fotograma, desde el hilo principal y sin
// dejar de presentar fotogramas (sin ellos la consola no dibuja sus ventanas), hasta que deja de decir ASKING.
// Si ya hay un perfil conectado no lo pide. El lugar lo pregunta siempre.
enum MuseSaveState { MUSE_SAVE_ASKING, MUSE_SAVE_READY, MUSE_SAVE_DECLINED };
MuseSaveState muse_save_ask(const char* package, const char* title);
void muse_save_ready_to_ask();                          // el juego lleva un rato en marcha: no hace falta esperar a que la consola se asiente
bool muse_save_profile_is(uint64_t name);               // el perfil elegido se llama así: FNV-1a de 64 bits del nombre en minúsculas
bool muse_save_asked();                                  // ya se eligió, sea lo que sea
// Botón marcado al abrir los avisos: 0, volver a elegir. Solo lo cambian las pruebas sin nadie delante.
extern uint32_t muse_save_focus;
extern bool muse_save_reread;                            // prueba: tratar la partida elegida como si no fuera la leída al arrancar

// Sin haber preguntado antes: elige perfil (el primero conectado o, si no hay, uno sin dueño) y dispositivo. false si no hay dónde guardar.
// package: nombre del archivo, hasta 41 caracteres; title: lo que muestra el panel.
bool muse_save_open(const char* package, const char* title);
// Lee la copia válida más reciente. false si no hay partida; damaged dice si había archivos pero ninguno valía.
bool muse_save_read(MuseArray<uint8_t>* out, bool* damaged);
// Escribe en la copia más vieja, vacía el paquete al disco y lo cierra. Bloquea: se llama desde el hilo que escribe.
bool muse_save_write(const uint8_t* data, uint32_t size);
// Nombre del paquete de la partida de verdad. Las pruebas ponen otro para no tocarla.
extern const char* muse_save_package;
