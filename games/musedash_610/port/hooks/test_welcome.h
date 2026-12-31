// La portada que sale al arrancar, para las pruebas (edits/28-test-welcome.json). La define el programa del juego: devuelve el número que
// recibe si no se ha pedido otra. El recurso que se carga lleva el número siguiente al índice.
#pragma once
#include <stdint.h>

extern "C" int32_t muse_test_welcome(int32_t index);
