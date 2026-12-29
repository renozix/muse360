// Lector de fuentes TrueType y OpenType y dibujante de contornos. No depende del motor: tambien compila en el PC para compararlo.
// Todo acceso al archivo comprueba el tamano; una tabla danada da un caracter vacio, nunca una lectura fuera.
#pragma once
#include <stddef.h>
#include <stdint.h>

// Un archivo grande no se tiene entero: se pide por tramos de 64 KiB. Lo que da block vale hasta que cambie *epoch; NULL si no se puede leer.
struct TtfPages { const uint8_t* (*block)(TtfPages* self, uint32_t index); const uint32_t* epoch; };
struct TtfFace
{
	const uint8_t* data; uint32_t size;              // data es NULL si va por tramos
	TtfPages* pages; mutable const uint8_t* near; mutable uint32_t near_index, near_epoch;
	uint32_t glyf, glyf_size, loca, loca_size, hmtx, hmtx_size, cmap, cmap_format, kern, kern_pairs;
	uint32_t units, glyphs, metrics;                 // unidades por cuadratin, glifos y avances distintos
	int32_t ascent, descent, gap, cap_height, x_height, underline, underline_size;   // en unidades
	int32_t super_offset, super_size, sub_offset, sub_size, strike, strike_size;
	bool long_loca, symbol, is_cff;
	uint32_t cff, cff_size, charstrings, global_subrs, local_subrs, fd_select, fd_array;
};
bool ttf_open(TtfFace* face, const uint8_t* data, uint32_t size);
bool ttf_open_paged(TtfFace* face, TtfPages* pages, uint32_t size);
uint32_t ttf_glyph(const TtfFace* face, uint32_t character);             // 0 si no lo tiene
int32_t ttf_advance(const TtfFace* face, uint32_t glyph, int32_t size);  // 1/64 de pixel, sin redondear a pixel
int32_t ttf_kerning(const TtfFace* face, uint32_t left, uint32_t right); // en unidades
int32_t ttf_scale(const TtfFace* face, int32_t size);                    // 16.16: de unidades a 1/64 de pixel
int32_t ttf_apply(int32_t units, int32_t scale);                         // 1/64 de pixel, redondeado

// Contorno en pixeles, con y hacia arriba. Las matrices se reutilizan de un glifo a otro.
enum { TTF_ON, TTF_QUADRATIC, TTF_CUBIC };
struct TtfPoint { float x, y; int kind; };
struct TtfLine { float x0, y0, x1, y1; };
struct TtfShape
{
	TtfPoint* points; uint32_t count, room;
	uint32_t* ends; uint32_t contours, contour_room;
	TtfLine* lines; uint32_t line_count, line_room;
	bool failed;
};
void ttf_shape_free(TtfShape* shape);
bool ttf_shape(const TtfFace* face, uint32_t glyph, int32_t size, TtfShape* shape);   // false si esta danado; vacio es correcto
void ttf_embolden(TtfShape* shape, float strength);                      // engorda conservando el borde izquierdo y el inferior
void ttf_slant(TtfShape* shape, float shear);
bool ttf_box(const TtfShape* shape, float box[4]);                       // de los puntos de control: x0, y0, x1, y1; false si esta vacio
void ttf_flatten(TtfShape* shape);                                       // llena lines
// Cobertura exacta de w por h pixeles desde (x, y). La fila 0 es la de abajo.
void ttf_raster(const TtfShape* shape, int32_t x, int32_t y, uint32_t w, uint32_t h, bool mono, uint8_t* out, uint32_t pitch);
// Distancia con signo al contorno: 0,5 en el borde y 0 o 1 a spread pixeles.
void ttf_distance(const TtfShape* shape, int32_t x, int32_t y, uint32_t w, uint32_t h, float spread, uint8_t* out, uint32_t pitch);

// La memoria la da quien enlaza: como realloc, con 0 bytes libera.
void* ttf_memory(void* memory, size_t bytes);
