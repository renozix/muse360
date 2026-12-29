// Lista de dibujo: rectángulos de color o con textura sobre el lienzo de 1280x720.
//
// El núcleo solo rellena la lista; el backend la pinta. Las formas y el tipo de
// letra son propios del proyecto y se generan aquí, sin archivos de arte.
#ifndef MUSE_DRAW_H
#define MUSE_DRAW_H

#include "../plat/plat.h"

struct MuseDrawList {
    PlatRect* rects;
    u32 count;
    u32 capacity;
    u32 dropped;   // rectángulos que no cupieron
};

void muse_draw_init(MuseDrawList* list, PlatRect* storage, u32 capacity);
void muse_draw_reset(MuseDrawList* list);
void muse_draw_rect(MuseDrawList* list, float x, float y, float w, float h, u32 rgba);
// Marco hueco de grosor `t`.
void muse_draw_frame(MuseDrawList* list, float x, float y, float w, float h, float t, u32 rgba);
void muse_draw_image(MuseDrawList* list, float x, float y, float w, float h, u32 texture);
// Texto UTF-8 con el tipo de letra interno de 5x7. `scale` es el lado de cada punto.
// Devuelve el ancho dibujado.
float muse_draw_text(MuseDrawList* list, float x, float y, float scale, u32 rgba, const char* text);
// Como muse_draw_text, pero sin pasar de `max_width`. Si el texto no cabe se corta en
// el último carácter que entra y acaba en "...". Devuelve el ancho dibujado.
float muse_draw_text_fit(MuseDrawList* list, float x, float y, float scale, u32 rgba, const char* text,
                       float max_width);
float muse_draw_text_width(const char* text, float scale);
// Cuántos caracteres del texto tienen forma propia (los demás salen como recuadro).
u32 muse_draw_text_drawable(const char* text);
// Texto centrado en `cx`.
void muse_draw_text_centered(MuseDrawList* list, float cx, float y, float scale, u32 rgba,
                           const char* text);
// Cambia el canal alfa de un color.
u32 muse_color_alpha(u32 rgba, u32 alpha);

#endif
