// Usos repetidos de un recurso (edits/16-repeated-uses.json). Cada petición suma un uso, pero el gestor de recursos solo apunta la primera de cada
// nombre y al cambiar de escena devuelve una: las demás no se soltaban nunca. No se puede devolver en el acto, porque muchas pantallas guardan
// lo que piden y lo devuelven ellas al cerrarse. Se espera al cambio de escena, cuando la escena vieja ya no existe, y entonces se devuelve
// todo lo que se pidió antes de empezar a cargar la nueva. Lo que ha pedido la nueva se cuenta aparte y no se toca.
//
// Los cuerpos los añade ese archivo al final del C++ de sus bibliotecas, que es donde están los nombres que necesitan. Solo hilo principal.
#pragma once
#include "il2cpp-api.h"
#include <string.h>

uint32_t muse_fast_frame();

// Empieza la carga de una escena: la cuenta de lo pedido vuelve a cero.
extern "C" void muse_uses_begin();
// Se ha pedido un recurso. Las operaciones solo se comparan, nunca se leen desde aquí: si una se recicla, se cuenta de más y se devuelve de menos.
extern "C" void muse_use_taken(void* operation);
// Devuelve los usos anteriores a la escena nueva. Falso: queda uno y lo devuelve el juego, como siempre. Verdadero: la escena nueva lo está
// usando y ya se ha devuelto lo que tocaba; el apunte se queda para el siguiente cambio.
extern "C" bool muse_return_uses(void* result);
// La operación que carga un recurso, o NULL si ya no tiene usos.
extern "C" void* muse_operation_of(void* result);
// Quita el apunte de un nombre si su recurso ya se soltó: con él puesto, la carga siguiente no se apuntaba y no la devolvía nadie.
extern "C" void muse_forget_dead(void* loaded, void* name);
