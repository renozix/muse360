// Curvas, colores y azar.
#include "particles.h"

// Mezcla de 32 bits con las constantes de Chris Wellons («hash-prospector», dominio público).
uint32_t scramble(uint32_t x)
{
	x ^= x >> 16; x *= 0x7FEB352Du;
	x ^= x >> 15; x *= 0x846CA68Bu;
	return x ^ x >> 16;
}

float curve_value(const Curve& c, float t, float random)
{
	switch (c.mode)
	{
	case CURVE_CONSTANT: return c.scalar;
	case CURVE_ONE: return c.high ? muse_curve_evaluate(c.high, t) * c.scalar : 0;
	case CURVE_TWO:
	{
		const float a = c.low ? muse_curve_evaluate(c.low, t) : 0, b = c.high ? muse_curve_evaluate(c.high, t) : 0;
		return (a + (b - a) * random) * c.scalar;
	}
	}
	return c.least + (c.scalar - c.least) * random;
}
float curve_most(const Curve& c)
{
	float most = 1;
	if (c.mode == CURVE_ONE || c.mode == CURVE_TWO)
	{
		// Una curva puede pasar por encima de sus claves: se mira también por dentro.
		most = 0;
		for (int i = 0; i <= 32; i++) for (int k = 0; k < 2; k++)
			if (const MuseCurve* m = k ? c.low : c.high) { const float v = __builtin_fabsf(muse_curve_evaluate(m, i / 32.0f)); if (v > most) most = v; }
	}
	const float a = __builtin_fabsf(c.scalar), b = c.mode == CURVE_RANGE ? __builtin_fabsf(c.least) : 0;
	return (a > b ? a : b) * most;
}

static MuseCurve* copy(const MuseCurve* from)
{
	if (from == NULL) return NULL;
	MuseCurve* c = (MuseCurve*)muse_alloc(sizeof(MuseCurve), MUSE_MEM_ANIMATION);
	c->pre_wrap = from->pre_wrap; c->post_wrap = from->post_wrap; c->rotation_order = from->rotation_order;
	c->keys.resize(from->keys.count, MUSE_MEM_ANIMATION);
	if (from->keys.count) memcpy(c->keys.data, from->keys.data, from->keys.count * sizeof(MuseCurveKey));
	return c;
}
static void drop(MuseCurve** c) { if (*c) { (*c)->keys.clear(); muse_free(*c); *c = NULL; } }
void curve_drop(Curve* c) { drop(&c->high); drop(&c->low); }
void curve_assign(Curve* to, const Curve& from)
{
	const Curve c = { from.mode, from.scalar, from.least, copy(from.high), copy(from.low) };
	curve_drop(to);
	*to = c;
}

void tint_value(const Tint& t, float at, float random, MuseColor* color)
{
	MuseColor a = t.low, b = t.high;
	switch (t.mode)
	{
	case TINT_COLOR: *color = t.high; return;
	case TINT_GRADIENT: case TINT_RANDOM: if (t.gradient) muse_gradient_evaluate(t.gradient, t.mode == TINT_RANDOM ? random : at, color); else *color = t.high; return;
	case TINT_TWO: if (t.gradient_low) muse_gradient_evaluate(t.gradient_low, at, &a); if (t.gradient) muse_gradient_evaluate(t.gradient, at, &b); break;
	}
	color->r = a.r + (b.r - a.r) * random; color->g = a.g + (b.g - a.g) * random;
	color->b = a.b + (b.b - a.b) * random; color->a = a.a + (b.a - a.a) * random;
}
void tint_assign(Tint* to, const Tint& from)
{
	Tint t = from;
	MuseGradient** slots[] = { &t.gradient, &t.gradient_low };
	for (MuseGradient** g : slots) if (*g) { MuseGradient* n = (MuseGradient*)muse_alloc(sizeof(MuseGradient), MUSE_MEM_ANIMATION); *n = **g; *g = n; }
	muse_free(to->gradient);
	muse_free(to->gradient_low);
	*to = t;
}
