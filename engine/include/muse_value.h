// Valores de C# con estado nativo (AnimationCurve, Gradient, RectOffset, GUIStyle) y cálculo. Dueño: jugador.
// Cada uno es un bloque nativo al que apunta su m_Ptr. Los libera C# (Dispose o finalizador): ese camino pasa por muse_defer.
#pragma once
#include "muse_serial.h"

struct MuseCurveKey { float time, value, in_slope, out_slope; int32_t weighted; float in_weight, out_weight; };
struct MuseCurve { MuseArray<MuseCurveKey> keys; int32_t pre_wrap, post_wrap, rotation_order; };
float muse_curve_evaluate(const MuseCurve* curve, float time);
MuseCurve* muse_curve_native(Il2CppObject* managed);
struct MuseGradient { MuseColor keys[8]; uint16_t color_times[8], alpha_times[8]; int32_t mode; uint8_t color_count, alpha_count; };
void muse_gradient_evaluate(const MuseGradient* gradient, float time, MuseColor* color);
struct MuseRectOffset { int32_t left, right, top, bottom; };

// Campo de tipo MUSE_FIELD_VALUE: crea el objeto gestionado, lo llena desde los datos y lo devuelve. NULL reader: valor vacío.
Il2CppObject* muse_value_read(Il2CppClass* klass, MuseReader* reader);
Il2CppObject* muse_value_clone(Il2CppObject* value);
// GUIStyle: su estado nativo es de interfaz (gui_style.cpp), que escribe esta función. Llena el nativo de un GUIStyle ya construido.
// false: no lo leyó; muse_value_read salta entonces sus bytes. La copia va por muse_GUIStyle_Internal_Copy.
bool muse_gui_style_read(Il2CppObject* style, MuseReader* reader);

// ---- Cálculo con las convenciones de Unity (columnas, mano izquierda, Euler en orden ZXY)
void muse_matrix_trs(MuseMatrix4x4* out, const MuseVector3* position, const MuseQuaternion* rotation, const MuseVector3* scale);
void muse_matrix_multiply(MuseMatrix4x4* out, const MuseMatrix4x4* a, const MuseMatrix4x4* b);   // out puede ser a o b
bool muse_matrix_inverse(MuseMatrix4x4* out, const MuseMatrix4x4* m);                             // false y ceros si es singular
bool muse_matrix_affine_inverse(MuseMatrix4x4* out, const MuseMatrix4x4* m);
void muse_matrix_point(const MuseMatrix4x4* m, const MuseVector3* v, MuseVector3* out);
void muse_matrix_vector(const MuseMatrix4x4* m, const MuseVector3* v, MuseVector3* out);
void muse_quaternion_multiply(MuseQuaternion* out, const MuseQuaternion* a, const MuseQuaternion* b);
void muse_quaternion_rotate(const MuseQuaternion* q, const MuseVector3* v, MuseVector3* out);
void muse_quaternion_from_euler(MuseQuaternion* out, const MuseVector3* radians);
void muse_quaternion_to_euler(const MuseQuaternion* q, MuseVector3* radians);
void muse_quaternion_from_matrix(MuseQuaternion* out, const MuseMatrix4x4* m);
void muse_quaternion_slerp(MuseQuaternion* out, const MuseQuaternion* a, const MuseQuaternion* b, float t);
