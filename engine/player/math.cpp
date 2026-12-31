// Cálculo con las convenciones de Unity: matrices por columnas, mano izquierda, Euler en orden ZXY.
#include "muse_value.h"
#include "muse_icalls.gen.h"
#include <math.h>

namespace
{
inline MuseVector3 v3(float x, float y, float z) { MuseVector3 v = { x, y, z }; return v; }
inline float dot(const MuseVector3& a, const MuseVector3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float dot(const MuseQuaternion& a, const MuseQuaternion& b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
inline MuseVector3 cross(const MuseVector3& a, const MuseVector3& b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
inline MuseVector3 scaled(const MuseVector3& a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
inline void set(MuseQuaternion* q, float x, float y, float z, float w) { q->x = x; q->y = y; q->z = z; q->w = w; }
inline float clamp01(float t) { return t > 0 ? (t < 1 ? t : 1) : 0; }      // NaN da 0

bool normalize(MuseVector3* v, float least)
{
	const float n = sqrtf(dot(*v, *v));
	if (!(n > least)) return false;
	*v = scaled(*v, 1 / n);
	return true;
}

void normalize(MuseQuaternion* q)
{
	const float n = sqrtf(dot(*q, *q));
	if (n > 0) set(q, q->x / n, q->y / n, q->z / n, q->w / n); else set(q, 0, 0, 0, 1);
}

// Tres ejes ortonormales a cuaternión, por el mayor de los cuatro términos.
void from_axes(MuseQuaternion* out, const MuseVector3& x, const MuseVector3& y, const MuseVector3& z)
{
	const float trace = x.x + y.y + z.z;
	if (trace > 0)
	{
		const float s = sqrtf(trace + 1) * 2;
		set(out, (y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s, s / 4);
	}
	else if (x.x > y.y && x.x > z.z)
	{
		const float s = sqrtf(1 + x.x - y.y - z.z) * 2;
		set(out, s / 4, (y.x + x.y) / s, (z.x + x.z) / s, (y.z - z.y) / s);
	}
	else if (y.y > z.z)
	{
		const float s = sqrtf(1 + y.y - x.x - z.z) * 2;
		set(out, (y.x + x.y) / s, s / 4, (z.y + y.z) / s, (z.x - x.z) / s);
	}
	else
	{
		const float s = sqrtf(1 + z.z - x.x - y.y) * 2;
		set(out, (z.x + x.z) / s, (z.y + y.z) / s, s / 4, (x.y - y.x) / s);
	}
	normalize(out);
}

void from_to(MuseQuaternion* out, MuseVector3 a, MuseVector3 b)
{
	if (!normalize(&a, 1e-15f) || !normalize(&b, 1e-15f)) { set(out, 0, 0, 0, 1); return; }
	const float d = dot(a, b);
	if (d < -0.999999f)
	{
		// Opuestos: media vuelta alrededor de cualquier perpendicular.
		MuseVector3 axis = cross(v3(1, 0, 0), a);
		if (!normalize(&axis, 1e-3f)) { axis = cross(v3(0, 1, 0), a); normalize(&axis, 0); }
		set(out, axis.x, axis.y, axis.z, 0);
		return;
	}
	const MuseVector3 c = cross(a, b);
	set(out, c.x, c.y, c.z, 1 + d);
	normalize(out);
}

MuseVector3 lossy_scale(const MuseMatrix4x4* m)
{
	const MuseVector3 x = v3(m->m00, m->m10, m->m20), y = v3(m->m01, m->m11, m->m21), z = v3(m->m02, m->m12, m->m22);
	const float sx = sqrtf(dot(x, x));
	return v3(dot(cross(x, y), z) < 0 ? -sx : sx, sqrtf(dot(y, y)), sqrtf(dot(z, z)));
}
}

void muse_matrix_trs(MuseMatrix4x4* out, const MuseVector3* p, const MuseQuaternion* r, const MuseVector3* s)
{
	const float x = r->x, y = r->y, z = r->z, w = r->w, sx = s->x, sy = s->y, sz = s->z;
	const float x2 = x + x, y2 = y + y, z2 = z + z, xx = x * x2, yy = y * y2, zz = z * z2, xy = x * y2, xz = x * z2, yz = y * z2, wx = w * x2, wy = w * y2, wz = w * z2;
	out->m00 = (1 - (yy + zz)) * sx; out->m10 = (xy + wz) * sx; out->m20 = (xz - wy) * sx; out->m30 = 0;
	out->m01 = (xy - wz) * sy; out->m11 = (1 - (xx + zz)) * sy; out->m21 = (yz + wx) * sy; out->m31 = 0;
	out->m02 = (xz + wy) * sz; out->m12 = (yz - wx) * sz; out->m22 = (1 - (xx + yy)) * sz; out->m32 = 0;
	out->m03 = p->x; out->m13 = p->y; out->m23 = p->z; out->m33 = 1;
}

void muse_matrix_multiply(MuseMatrix4x4* out, const MuseMatrix4x4* a, const MuseMatrix4x4* b)
{
	const float a00 = a->m00, a10 = a->m10, a20 = a->m20, a30 = a->m30, a01 = a->m01, a11 = a->m11, a21 = a->m21, a31 = a->m31;
	const float a02 = a->m02, a12 = a->m12, a22 = a->m22, a32 = a->m32, a03 = a->m03, a13 = a->m13, a23 = a->m23, a33 = a->m33;
	const float* in = &b->m00;
	float* to = &out->m00;
	for (int c = 0; c < 4; c++, in += 4, to += 4)
	{
		const float x = in[0], y = in[1], z = in[2], w = in[3];
		to[0] = a00 * x + a01 * y + a02 * z + a03 * w;
		to[1] = a10 * x + a11 * y + a12 * z + a13 * w;
		to[2] = a20 * x + a21 * y + a22 * z + a23 * w;
		to[3] = a30 * x + a31 * y + a32 * z + a33 * w;
	}
}

bool muse_matrix_inverse(MuseMatrix4x4* out, const MuseMatrix4x4* matrix)
{
	const float* m = &matrix->m00;
	// Desarrollo de Laplace por menores de 2x2, de las columnas 0-1 y 2-3. La fórmula es la de David Eberly, «The Laplace Expansion
	// Theorem: Computing the Determinants and Inverses of Matrices» (geometrictools.com).
	const float s0 = m[0] * m[5] - m[1] * m[4], s1 = m[0] * m[6] - m[2] * m[4], s2 = m[0] * m[7] - m[3] * m[4];
	const float s3 = m[1] * m[6] - m[2] * m[5], s4 = m[1] * m[7] - m[3] * m[5], s5 = m[2] * m[7] - m[3] * m[6];
	const float c0 = m[8] * m[13] - m[9] * m[12], c1 = m[8] * m[14] - m[10] * m[12], c2 = m[8] * m[15] - m[11] * m[12];
	const float c3 = m[9] * m[14] - m[10] * m[13], c4 = m[9] * m[15] - m[11] * m[13], c5 = m[10] * m[15] - m[11] * m[14];
	const float det = s0 * c5 - s1 * c4 + s2 * c3 + s3 * c2 - s4 * c1 + s5 * c0;
	if (det == 0 || !(fabsf(1 / det) <= 3.4e38f)) { memset(out, 0, sizeof(*out)); return false; }
	const float d = 1 / det;
	const float r[16] = {
		(m[5] * c5 - m[6] * c4 + m[7] * c3) * d, (-m[1] * c5 + m[2] * c4 - m[3] * c3) * d, (m[13] * s5 - m[14] * s4 + m[15] * s3) * d, (-m[9] * s5 + m[10] * s4 - m[11] * s3) * d,
		(-m[4] * c5 + m[6] * c2 - m[7] * c1) * d, (m[0] * c5 - m[2] * c2 + m[3] * c1) * d, (-m[12] * s5 + m[14] * s2 - m[15] * s1) * d, (m[8] * s5 - m[10] * s2 + m[11] * s1) * d,
		(m[4] * c4 - m[5] * c2 + m[7] * c0) * d, (-m[0] * c4 + m[1] * c2 - m[3] * c0) * d, (m[12] * s4 - m[13] * s2 + m[15] * s0) * d, (-m[8] * s4 + m[9] * s2 - m[11] * s0) * d,
		(-m[4] * c3 + m[5] * c1 - m[6] * c0) * d, (m[0] * c3 - m[1] * c1 + m[2] * c0) * d, (-m[12] * s3 + m[13] * s1 - m[14] * s0) * d, (m[8] * s3 - m[9] * s1 + m[10] * s0) * d };
	memcpy(&out->m00, r, sizeof(r));
	return true;
}

bool muse_matrix_affine_inverse(MuseMatrix4x4* out, const MuseMatrix4x4* m)
{
	const MuseVector3 x = v3(m->m00, m->m10, m->m20), y = v3(m->m01, m->m11, m->m21), z = v3(m->m02, m->m12, m->m22), p = v3(m->m03, m->m13, m->m23);
	MuseVector3 r0 = cross(y, z), r1 = cross(z, x), r2 = cross(x, y);
	const float det = dot(x, r0);
	if (det == 0 || !(fabsf(1 / det) <= 3.4e38f)) { memset(out, 0, sizeof(*out)); return false; }
	r0 = scaled(r0, 1 / det); r1 = scaled(r1, 1 / det); r2 = scaled(r2, 1 / det);
	out->m00 = r0.x; out->m01 = r0.y; out->m02 = r0.z; out->m03 = -dot(r0, p);
	out->m10 = r1.x; out->m11 = r1.y; out->m12 = r1.z; out->m13 = -dot(r1, p);
	out->m20 = r2.x; out->m21 = r2.y; out->m22 = r2.z; out->m23 = -dot(r2, p);
	out->m30 = out->m31 = out->m32 = 0; out->m33 = 1;
	return true;
}

void muse_matrix_point(const MuseMatrix4x4* m, const MuseVector3* v, MuseVector3* out)
{
	const float x = v->x, y = v->y, z = v->z;
	out->x = m->m00 * x + m->m01 * y + m->m02 * z + m->m03;
	out->y = m->m10 * x + m->m11 * y + m->m12 * z + m->m13;
	out->z = m->m20 * x + m->m21 * y + m->m22 * z + m->m23;
}

void muse_matrix_vector(const MuseMatrix4x4* m, const MuseVector3* v, MuseVector3* out)
{
	const float x = v->x, y = v->y, z = v->z;
	out->x = m->m00 * x + m->m01 * y + m->m02 * z;
	out->y = m->m10 * x + m->m11 * y + m->m12 * z;
	out->z = m->m20 * x + m->m21 * y + m->m22 * z;
}

void muse_quaternion_multiply(MuseQuaternion* out, const MuseQuaternion* a, const MuseQuaternion* b)
{
	const float ax = a->x, ay = a->y, az = a->z, aw = a->w, bx = b->x, by = b->y, bz = b->z, bw = b->w;
	set(out, aw * bx + ax * bw + ay * bz - az * by, aw * by + ay * bw + az * bx - ax * bz, aw * bz + az * bw + ax * by - ay * bx, aw * bw - ax * bx - ay * by - az * bz);
}

void muse_quaternion_rotate(const MuseQuaternion* q, const MuseVector3* v, MuseVector3* out)
{
	const MuseVector3 u = v3(q->x, q->y, q->z), p = *v, t = scaled(cross(u, p), 2), c = cross(u, t);
	*out = v3(p.x + q->w * t.x + c.x, p.y + q->w * t.y + c.y, p.z + q->w * t.z + c.z);
}

void muse_quaternion_from_euler(MuseQuaternion* out, const MuseVector3* e)
{
	const float sx = sinf(e->x / 2), cx = cosf(e->x / 2), sy = sinf(e->y / 2), cy = cosf(e->y / 2), sz = sinf(e->z / 2), cz = cosf(e->z / 2);
	set(out, cy * sx * cz + sy * cx * sz, sy * cx * cz - cy * sx * sz, cy * cx * sz - sy * sx * cz, cy * cx * cz + sy * sx * sz);
}

void muse_quaternion_to_euler(const MuseQuaternion* q, MuseVector3* e)
{
	const float x = q->x, y = q->y, z = q->z, w = q->w, xx = x * x, yy = y * y, zz = z * z, ww = w * w;
	const float up_x = 2 * (x * z + w * y), up_z = ww - xx - yy + zz, flat = sqrtf(up_x * up_x + up_z * up_z);
	e->x = atan2f(2 * (w * x - y * z), flat);
	if (flat > 1e-4f * (xx + yy + zz + ww)) { e->y = atan2f(up_x, up_z); e->z = atan2f(2 * (x * y + w * z), ww - xx + yy - zz); }
	// Mirando arriba o abajo, Y y Z giran sobre el mismo eje: todo va a Y, como en Unity.
	else { e->y = atan2f(e->x > 0 ? 2 * (x * y - w * z) : -2 * (x * y - w * z), ww + xx - yy - zz); e->z = 0; }
}

void muse_quaternion_from_matrix(MuseQuaternion* out, const MuseMatrix4x4* m)
{
	const MuseVector3 s = lossy_scale(m);
	MuseVector3 x = v3(m->m00, m->m10, m->m20), y = v3(m->m01, m->m11, m->m21), z = v3(m->m02, m->m12, m->m22);
	if (s.x == 0 || s.y == 0 || s.z == 0)
	{
		// Una escala nula borra un eje: se rehace con los que quedan.
		if (!normalize(&z, 0)) { if (normalize(&x, 0) && normalize(&y, 0)) z = cross(x, y); else { set(out, 0, 0, 0, 1); return; } }
		if (!normalize(&y, 0)) { if (!normalize(&x, 0)) { set(out, 0, 0, 0, 1); return; } y = cross(z, x); }
		x = cross(y, z);
	}
	else { x = scaled(x, 1 / s.x); y = scaled(y, 1 / s.y); z = scaled(z, 1 / s.z); }
	from_axes(out, x, y, z);
}

void muse_quaternion_slerp(MuseQuaternion* out, const MuseQuaternion* a, const MuseQuaternion* b, float t)
{
	float d = dot(*a, *b), sign = 1, ka = 1 - t, kb = t;
	if (d < 0) { d = -d; sign = -1; }
	if (d < 0.9995f)
	{
		const float angle = acosf(d), s = sinf(angle);
		ka = sinf(ka * angle) / s;
		kb = sinf(kb * angle) / s;
	}
	kb *= sign;
	set(out, a->x * ka + b->x * kb, a->y * ka + b->y * kb, a->z * ka + b->z * kb, a->w * ka + b->w * kb);
	normalize(out);
}

// ---- Llamadas internas
void muse_Quaternion_AngleAxis_Injected(float angle, MuseVector3* axis, MuseQuaternion* ret)
{
	MuseVector3 a = *axis;
	if (!normalize(&a, 1e-6f)) { set(ret, 0, 0, 0, 1); return; }
	const float half = angle * (float)(M_PI / 360), s = sinf(half);
	set(ret, a.x * s, a.y * s, a.z * s, cosf(half));
}
void muse_Quaternion_Internal_FromEulerRad_Injected(MuseVector3* euler, MuseQuaternion* ret) { muse_quaternion_from_euler(ret, euler); }
void muse_Quaternion_Internal_ToEulerRad_Injected(MuseQuaternion* rotation, MuseVector3* ret) { muse_quaternion_to_euler(rotation, ret); }
void muse_Quaternion_Inverse_Injected(MuseQuaternion* q, MuseQuaternion* ret) { set(ret, -q->x, -q->y, -q->z, q->w); }
void muse_Quaternion_Lerp_Injected(MuseQuaternion* a, MuseQuaternion* b, float t, MuseQuaternion* ret)
{
	t = clamp01(t);
	const float ka = 1 - t, kb = dot(*a, *b) < 0 ? -t : t;
	set(ret, a->x * ka + b->x * kb, a->y * ka + b->y * kb, a->z * ka + b->z * kb, a->w * ka + b->w * kb);
	normalize(ret);
}
// Ruido de gradiente en el plano, suave y casi siempre entre 0 y 1. La mezcla de las 256 casillas y las direcciones son propias, así que
// los valores no son los de Unity: sirve para temblores y vaivenes, no para repetir un dibujo suyo.
float muse_Mathf_PerlinNoise(float x, float y)
{
	static uint8_t order[256];
	static bool ready;
	if (!ready)
	{
		uint32_t seed = 0x4D555345;
		for (uint32_t i = 0; i < 256; i++) order[i] = (uint8_t)i;
		for (uint32_t i = 255; i > 0; i--)
		{
			seed = seed * 1664525u + 1013904223u;
			const uint32_t k = (seed >> 16) % (i + 1);
			const uint8_t swap = order[i]; order[i] = order[k]; order[k] = swap;
		}
		ready = true;
	}
	struct Corner
	{
		static float at(int32_t column, int32_t row, float x, float y)
		{
			static const float D = 0.70710678f, ways[8][2] = { { 1, 0 }, { D, D }, { 0, 1 }, { -D, D }, { -1, 0 }, { -D, -D }, { 0, -1 }, { D, -D } };
			const float* way = ways[order[(order[column & 255] + row) & 255] & 7];
			return way[0] * x + way[1] * y;
		}
		static float ease(float t) { return t * t * t * (10 + t * (6 * t - 15)); }
	};
	const float left = floorf(x), low = floorf(y), u = x - left, v = y - low, right = Corner::ease(u), up = Corner::ease(v);
	const int32_t i = (int32_t)left, k = (int32_t)low;
	const float below = Corner::at(i, k, u, v) * (1 - right) + Corner::at(i + 1, k, u - 1, v) * right;
	const float above = Corner::at(i, k + 1, u, v - 1) * (1 - right) + Corner::at(i + 1, k + 1, u - 1, v - 1) * right;
	return 0.5f + 0.70710678f * (below * (1 - up) + above * up);
}
void muse_Quaternion_LerpUnclamped_Injected(MuseQuaternion* a, MuseQuaternion* b, float t, MuseQuaternion* ret)
{
	const float ka = 1 - t, kb = dot(*a, *b) < 0 ? -t : t;
	set(ret, a->x * ka + b->x * kb, a->y * ka + b->y * kb, a->z * ka + b->z * kb, a->w * ka + b->w * kb);
	normalize(ret);
}
void muse_Quaternion_Slerp_Injected(MuseQuaternion* a, MuseQuaternion* b, float t, MuseQuaternion* ret) { muse_quaternion_slerp(ret, a, b, clamp01(t)); }
void muse_Quaternion_FromToRotation_Injected(MuseVector3* from, MuseVector3* to, MuseQuaternion* ret) { from_to(ret, *from, *to); }
void muse_Quaternion_LookRotation_Injected(MuseVector3* forward, MuseVector3* upwards, MuseQuaternion* ret)
{
	MuseVector3 z = *forward;
	if (!normalize(&z, 1e-5f)) { muse_warn_once("Quaternion.LookRotation", "direccion nula"); set(ret, 0, 0, 0, 1); return; }
	MuseVector3 x = cross(*upwards, z);
	if (!normalize(&x, 1e-5f)) { from_to(ret, v3(0, 0, 1), z); return; }
	from_axes(ret, x, cross(z, x), z);
}

void muse_Matrix4x4_TRS_Injected(MuseVector3* pos, MuseQuaternion* q, MuseVector3* s, MuseMatrix4x4* ret) { muse_matrix_trs(ret, pos, q, s); }
void muse_Matrix4x4_GetLossyScale_Injected(MuseMatrix4x4* m, MuseVector3* ret) { *ret = lossy_scale(m); }
void muse_Matrix4x4_GetRotation_Injected(MuseMatrix4x4* m, MuseQuaternion* ret) { muse_quaternion_from_matrix(ret, m); }
void muse_Matrix4x4_Inverse_Injected(MuseMatrix4x4* m, MuseMatrix4x4* ret) { muse_matrix_inverse(ret, m); }
void muse_Matrix4x4_Ortho_Injected(float left, float right, float bottom, float top, float zNear, float zFar, MuseMatrix4x4* ret)
{
	memset(ret, 0, sizeof(*ret));
	ret->m00 = 2 / (right - left); ret->m03 = -(right + left) / (right - left);
	ret->m11 = 2 / (top - bottom); ret->m13 = -(top + bottom) / (top - bottom);
	ret->m22 = -2 / (zFar - zNear); ret->m23 = -(zFar + zNear) / (zFar - zNear);
	ret->m33 = 1;
}
void muse_Matrix4x4_Perspective_Injected(float fov, float aspect, float zNear, float zFar, MuseMatrix4x4* ret)
{
	const float half = fov * (float)(M_PI / 360), c = cosf(half) / sinf(half);
	memset(ret, 0, sizeof(*ret));
	ret->m00 = c / aspect; ret->m11 = c;
	ret->m22 = -(zFar + zNear) / (zFar - zNear); ret->m23 = -(2 * zNear * zFar) / (zFar - zNear);
	ret->m32 = -1;
}

void muse_Vector3_Slerp_Injected(MuseVector3* a, MuseVector3* b, float t, MuseVector3* ret)
{
	t = clamp01(t);
	MuseVector3 u = *a, v = *b;
	const float na = sqrtf(dot(u, u)), nb = sqrtf(dot(v, v)), n = na + (nb - na) * t;
	float ka = 1 - t, kb = t;
	if (!normalize(&u, 1e-5f) || !normalize(&v, 1e-5f)) { *ret = v3(a->x * ka + b->x * kb, a->y * ka + b->y * kb, a->z * ka + b->z * kb); return; }
	const float d = dot(u, v);
	if (d < -0.99999f)
	{
		// Sentidos opuestos: hay infinitos arcos; se gira sobre una perpendicular.
		MuseVector3 axis = fabsf(u.x) < 0.7f ? cross(u, v3(1, 0, 0)) : cross(u, v3(0, 1, 0));
		normalize(&axis, 0);
		const MuseVector3 side = cross(axis, u);
		const float angle = (float)M_PI * t, c = cosf(angle), s = sinf(angle);
		*ret = scaled(v3(u.x * c + side.x * s, u.y * c + side.y * s, u.z * c + side.z * s), n);
		return;
	}
	if (d < 0.9999f)
	{
		const float angle = acosf(d), s = sinf(angle);
		ka = sinf(ka * angle) / s;
		kb = sinf(kb * angle) / s;
	}
	*ret = scaled(v3(u.x * ka + v.x * kb, u.y * ka + v.y * kb, u.z * ka + v.z * kb), n);
}

int32_t muse_Mathf_NextPowerOfTwo(int32_t value)
{
	uint32_t v = (uint32_t)value - 1;
	v |= v >> 1; v |= v >> 2; v |= v >> 4; v |= v >> 8; v |= v >> 16;
	return (int32_t)(v + 1);
}
float muse_Mathf_GammaToLinearSpace(float v)
{
	if (v <= 0.04045f) return v / 12.92f;
	return v < 1 ? powf((v + 0.055f) / 1.055f, 2.4f) : v == 1 ? 1 : powf(v, 2.2f);
}
float muse_Mathf_LinearToGammaSpace(float v)
{
	if (v <= 0) return 0;
	if (v <= 0.0031308f) return 12.92f * v;
	return v < 1 ? 1.055f * powf(v, 0.4166667f) - 0.055f : v == 1 ? 1 : powf(v, 0.45454545f);
}
