// Emisión y avance. Cada paso mueve primero las que había y luego añade las nuevas, que nacen con la edad que les toca dentro
// del paso: la cuenta y el sitio de cada una no dependen de en cuántos fotogramas se reparta el tiempo.
#include "particles.h"
#include "muse_player.h"
#include <math.h>

namespace
{
const float RADIANS = 0.0174532925f;
// Usos del azar de una partícula que no son una curva.
// Siguen a la última curva que da su número como uso, C_LOSS; las posteriores llevan aquí el suyo.
enum { USE_COLOR = C_LOSS + 1, USE_LIFE_COLOR, USE_SPEED_COLOR, USE_FLIP, USE_ROW, USE_FORCE, USE_DRAG, USE_SPIN_SPEED_XY };
// La física tiene su propia constante en los datos de cada proyecto; aquí vale la que traen, que es la habitual de Unity.
const float GRAVITY = -9.81f;
// Fotogramas por segundo a los que se refiere la fracción de frenado del límite de velocidad. Unity no lo documenta.
const float DAMPEN_RATE = 30;

struct Step
{
	const Place* place;
	float delta, keep;                               // keep: lo que queda del exceso de velocidad tras un paso entero
	uint32_t number;
};

bool solid;                                          // hay algo contra lo que chocar

float next_random(ParticleData* s) { s->random += 0x9E3779B9u; return chance(s->random, 0); }

// ---- Ruido: tres campos de gradientes suaves, uno por eje.
float corner(int x, int y, int z, float a, float b, float c)
{
	const uint32_t h = scramble((uint32_t)x * 0x8DA6B343u ^ (uint32_t)y * 0xD8163841u ^ (uint32_t)z * 0xCB1AB31Fu);
	return (h & 1 ? a : -a) * ((h >> 3 & 3) != 0) + (h & 2 ? b : -b) * ((h >> 3 & 3) != 1) + (h & 4 ? c : -c) * ((h >> 3 & 3) != 2);
}
float mix(float a, float b, float t) { return a + (b - a) * t; }
float smooth(float t) { return t * t * t * (t * (t * 6 - 15) + 10); }
float noise(float x, float y, float z)
{
	const float fx = floorf(x), fy = floorf(y), fz = floorf(z);
	const int i = (int)fx, j = (int)fy, k = (int)fz;
	const float a = x - fx, b = y - fy, c = z - fz, u = smooth(a), v = smooth(b), w = smooth(c);
	const float n = mix(mix(mix(corner(i, j, k, a, b, c), corner(i + 1, j, k, a - 1, b, c), u), mix(corner(i, j + 1, k, a, b - 1, c), corner(i + 1, j + 1, k, a - 1, b - 1, c), u), v),
		mix(mix(corner(i, j, k + 1, a, b, c - 1), corner(i + 1, j, k + 1, a - 1, b, c - 1), u), mix(corner(i, j + 1, k + 1, a, b - 1, c - 1), corner(i + 1, j + 1, k + 1, a - 1, b - 1, c - 1), u), v), w);
	return n < -1 ? -1 : n > 1 ? 1 : n;
}

// share: sitio dentro de su ráfaga, de 0 a 1 sin llegar; negativo si no sale de una.
void emit(ParticleData* s, const Place& f, const MuseVector3& at, float clock, float age, uint32_t number, float share);

// Un subemisor de choque o de muerte suelta sus ráfagas en el punto donde pasó.
void trigger_subs(ParticleData* s, const Place& f, const MuseVector3& where, int type)
{
	for (uint32_t i = 0; i < s->sub_count; i++)
	{
		if (s->subs[i].type != type || next_random(s) >= s->subs[i].probability) continue;
		ParticleData* e = muse_ref<ParticleData>(s->subs[i].system);
		if (e == NULL || e == s || e->game_object == NULL || !e->game_object->active_in_hierarchy || !(e->modules & M_EMISSION)) continue;
		Place own;
		place_of(e, &own);
		const MuseVector3 world = to_world(f, where);
		MuseVector3 at = world;
		if (e->space != SPACE_WORLD)
		{
			// De mundo a simulación: el giro contrario y la escala deshecha eje por eje.
			const MuseVector3 off = turn(own.axes, world - vec(own.world[9], own.world[10], own.world[11]));
			const float* m = own.world;
			const float x = length(vec(m[0], m[1], m[2])), y = length(vec(m[3], m[4], m[5])), z = length(vec(m[6], m[7], m[8]));
			at = vec(x > 0 ? off.x / x : 0, y > 0 ? off.y / y : 0, z > 0 ? off.z / z : 0);
		}
		for (uint32_t b = 0; b < e->burst_count; b++)
		{
			if (next_random(e) >= e->bursts[b].probability) continue;
			const int n = (int)(curve_value(e->bursts[b].count, 0, next_random(e)) + 0.5f);
			for (int k = 0; k < n; k++) emit(e, own, at, 0, 0, 0, (float)k / n);
		}
	}
}

// Rayo del sitio viejo al nuevo contra los colisionadores. Devuelve false si el choque la mata.
bool collide(ParticleData* s, Particle& p, const Place& f, const MuseVector3& move)
{
	const MuseVector3 a = to_world(f, p.position), way = turn(f.world, move);
	const float far = length(way), t = particle_age(p);
	if (!(far > 1e-6f)) { p.position = p.position + move; return true; }
	const float radius = p.size.x * f.size.x * 0.5f * s->radius_scale;
	MusePhysicsScene scene = { 0 };
	MuseRay ray;
	ray.m_Origin = a;
	ray.m_Direction = way * (1 / far);
	MuseRaycastHit hit;
	if (!muse_PhysicsScene_Internal_Raycast_Injected(&scene, &ray, far + radius, &hit, (int32_t)s->collides, 1)) { p.position = p.position + move; return true; }
	// Todo vuelve a simulación como vector: la normal y el tramo hasta tocar.
	const MuseVector3 n = turn(f.axes, hit.m_Normal);
	const float part = hit.m_Distance - radius;
	p.position = p.position + move * (part > 0 ? part / far : 0);
	const float into = dot(p.velocity, n);
	MuseVector3 v = p.velocity;
	if (into < 0) v = v - n * (into * (1 + curve_value(s->curves[C_BOUNCE], t, chance(p.seed, C_BOUNCE))));
	p.velocity = v * (1 - curve_value(s->curves[C_DAMPEN], t, chance(p.seed, C_DAMPEN)));
	p.left -= p.life * curve_value(s->curves[C_LOSS], t, chance(p.seed, C_LOSS));
	const float speed = length(p.velocity);
	if (s->modules & M_SUB) trigger_subs(s, f, p.position, SUB_COLLISION);
	return p.left > 0 && speed >= s->kill_slow && speed <= s->kill_fast;
}

// Vector que un módulo da en ejes del sistema o del mundo, llevado a los de simulación.
MuseVector3 to_simulation(const Place& f, const MuseVector3& v, bool world) { return world ? turn(f.axes, v) : turn(f.local, v * f.travel); }

// Lo que queda de la velocidad tras el rozamiento. Es la solución exacta de cada caso, y no un paso de resta: el resultado no
// depende del reparto en fotogramas y uno largo no puede invertir el sentido. Unity dice que es lineal y que el tamaño y la
// velocidad lo aumentan, pero no con qué fórmula: aquí multiplican al coeficiente.
float drag_keep(const ParticleData* s, const Particle& p, float t, float speed, float delta)
{
	float drag = curve_value(s->curves[C_DRAG], t, chance(p.seed, USE_DRAG));
	if (!(drag > 0)) return 1;
	if (s->drag_by_size)
	{
		float size = fabsf(p.size.x);
		if (s->size_3d) for (int i = 1; i < 3; i++) if (fabsf((&p.size.x)[i]) > size) size = fabsf((&p.size.x)[i]);
		if (s->modules & M_SIZE) size *= fabsf(curve_axis(s, p, C_SIZE_LIFE, 0, t, s->size_axes));
		drag *= size;
	}
	return s->drag_by_speed ? 1 / (1 + drag * speed * delta) : expf(-drag * delta);
}

bool advance(ParticleData* s, Particle& p, const Step& k, float delta)
{
	const Place& f = *k.place;
	const uint32_t on = s->modules;
	const Curve* c = s->curves;
	p.left -= delta;
	if (!(p.left > 0)) { if (on & M_SUB) trigger_subs(s, f, p.position, SUB_DEATH); return false; }
	const float t = particle_age(p);

	if (c[C_GRAVITY].mode != CURVE_CONSTANT || c[C_GRAVITY].scalar != 0) p.velocity = p.velocity + turn(f.axes, vec(0, GRAVITY * curve_value(c[C_GRAVITY], s->time / s->duration, chance(p.seed, C_GRAVITY)) * delta, 0));
	if (on & M_FORCE)
	{
		const uint32_t seed = s->force_random ? p.seed ^ scramble(k.number) : p.seed;
		MuseVector3 v;
		for (int i = 0; i < 3; i++) (&v.x)[i] = curve_value(c[C_FORCE + i], t, chance(seed, C_FORCE + i));
		p.velocity = p.velocity + to_simulation(f, v, s->force_world) * delta;
	}
	MuseVector3 extra = vec(0, 0, 0);
	if (on & M_VELOCITY)
	{
		MuseVector3 v;
		for (int i = 0; i < 3; i++) (&v.x)[i] = curve_axis(s, p, C_VELOCITY, i, t, true);
		extra = to_simulation(f, v, s->velocity_world);
	}
	if ((on & M_NOISE) && !s->noise_still)
	{
		const MuseVector3 q = p.position * s->noise_frequency;
		MuseVector3 v;
		for (int i = 0; i < 3; i++) (&v.x)[i] = noise(q.x + i * 37.31f, q.y + i * 71.17f + s->scroll, q.z + i * 13.73f) * curve_axis(s, p, C_NOISE, i, t, s->noise_axes);
		// Con amortiguación, un campo más fino mueve menos y conserva la forma.
		extra = extra + v * (s->noise_damping && s->noise_frequency > 0 ? 1 / s->noise_frequency : 1);
	}
	MuseVector3 total = p.velocity + extra;
	if (on & M_LIMIT)
	{
		const float speed = length(total), limit = curve_value(c[C_LIMIT], t, chance(p.seed, C_LIMIT));
		if (speed > limit)
		{
			const float keep = delta == k.delta ? k.keep : powf(1 - s->limit_dampen, delta * DAMPEN_RATE);
			const float to = (limit > 0 ? limit : 0) + (speed - (limit > 0 ? limit : 0)) * keep;
			p.velocity = p.velocity - total * (1 - to / speed);
			total = p.velocity + extra;
		}
		if (c[C_DRAG].mode != CURVE_CONSTANT || c[C_DRAG].scalar != 0)
		{
			const float keep = drag_keep(s, p, t, length(total), delta);
			if (keep < 1) { p.velocity = p.velocity - total * (1 - keep); total = p.velocity + extra; }
		}
	}
	p.animated = extra;
	if (on & (M_ROTATION | M_ROTATION_SPEED))
	{
		const float sign = chance(p.seed, USE_FLIP) < s->flip_rotation ? -delta : delta;
		if (on & M_ROTATION)
		{
			if (s->spin_axes) for (int i = 0; i < 2; i++) (&p.rotation.x)[i] += curve_axis(s, p, C_SPIN, i, t, true) * sign;
			p.rotation.z += curve_axis(s, p, C_SPIN, 2, t, true) * sign;
		}
		if (on & M_ROTATION_SPEED)
		{
			const float low = s->spin_speed_range.x, high = s->spin_speed_range.y, at = high > low ? (length(total) - low) / (high - low) : 0;
			p.rotation.z += curve_value(c[C_SPIN_SPEED], at < 0 ? 0 : at > 1 ? 1 : at, chance(p.seed, C_SPIN_SPEED)) * sign;
			if (s->spin_speed_axes) for (int i = 0; i < 2; i++) (&p.rotation.x)[i] += curve_value(c[C_SPIN_SPEED_XY + i], at < 0 ? 0 : at > 1 ? 1 : at, chance(p.seed, USE_SPIN_SPEED_XY + i)) * sign;
		}
	}
	if ((on & M_COLLISION) && solid) return collide(s, p, f, total * delta);
	p.position = p.position + total * delta;
	return true;
}

// ---- Emisión
// Ángulo dentro del arco. El margen evita que el redondeo baje al sitio anterior una que cae justo en el suyo.
float shape_around(ParticleData* s, float share)
{
	float at = s->arc_even && share >= 0 ? share : next_random(s);
	if (s->arc_step > 0) at = floorf(at / s->arc_step + 1e-4f) * s->arc_step;
	return at * s->arc * RADIANS;
}
MuseVector3 any_direction(ParticleData* s)
{
	const float a = next_random(s) * 360 * RADIANS, z = next_random(s) * 2 - 1, r = sqrtf(1 - z * z);
	return vec(cosf(a) * r, sinf(a) * r, z);
}
MuseVector3 blend(const MuseVector3& way, const MuseVector3& to, float amount)
{
	const MuseVector3 v = way + (to - way) * amount;
	const float far = length(v);
	return far > 1e-6f ? v * (1 / far) : way;
}
void shape_point(ParticleData* s, float share, MuseVector3* at, MuseVector3* way)
{
	*at = vec(0, 0, 0);
	*way = vec(0, 0, 1);
	if (!(s->modules & M_SHAPE)) return;
	switch (s->shape)
	{
	case SHAPE_BOX: { const float x = next_random(s), y = next_random(s), z = next_random(s); *at = vec(x - 0.5f, y - 0.5f, z - 0.5f); break; }
	case SHAPE_EDGE: *at = vec((next_random(s) * 2 - 1) * s->radius, 0, 0); *way = vec(0, 1, 0); break;
	case SHAPE_CIRCLE: case SHAPE_CONE:
	{
		const float a = shape_around(s, share), inner = 1 - s->radius_thickness, low = inner * inner;
		const float r = sqrtf(low + (1 - low) * next_random(s)), x = cosf(a), y = sinf(a);
		*at = vec(x * r * s->radius, y * r * s->radius, 0);
		if (s->shape == SHAPE_CIRCLE) *way = vec(x, y, 0);
		else { const float tilt = s->angle * RADIANS * r; *way = vec(x * sinf(tilt), y * sinf(tilt), cosf(tilt)); }
		break;
	}
	case SHAPE_SPHERE: case SHAPE_HEMISPHERE:
	{
		// Hacia fuera desde el centro. La altura uniforme reparte por igual la superficie; la media esfera es la de z positiva.
		const float a = shape_around(s, share), u = next_random(s), z = s->shape == SHAPE_SPHERE ? u * 2 - 1 : u, flat = sqrtf(1 - z * z);
		const float inner = 1 - s->radius_thickness, low = inner * inner * inner;
		*way = vec(cosf(a) * flat, sinf(a) * flat, z);
		*at = *way * (cbrtf(low + (1 - low) * next_random(s)) * s->radius);
		break;
	}
	case SHAPE_DONUT:
	{
		// El arco recorre el centro del tubo, y la dirección sale de ese centro.
		const float a = shape_around(s, share), b = next_random(s) * 360 * RADIANS, inner = 1 - s->radius_thickness, low = inner * inner;
		const float r = sqrtf(low + (1 - low) * next_random(s)) * s->donut_radius, x = cosf(a), y = sinf(a);
		*way = vec(x * cosf(b), y * cosf(b), sinf(b));
		*at = vec(x * s->radius, y * s->radius, 0) + *way * r;
		break;
	}
	case SHAPE_RECTANGLE: { const float x = next_random(s), y = next_random(s); *at = vec(x - 0.5f, y - 0.5f, 0); break; }
	default: return;
	}
	// Lo esférico va después de lo aleatorio: con los dos al máximo todas salen desde el centro, como en una esfera.
	if (s->random_direction > 0) *way = blend(*way, any_direction(s), s->random_direction);
	if (s->sphere_direction > 0) { const float far = length(*at); if (far > 0) *way = blend(*way, *at * (1 / far), s->sphere_direction); }
	float m[9];
	turn_of_euler(s->shape_rotation * RADIANS, m);
	*at = turn(m, *at * s->shape_scale) + s->shape_position;
	*way = turn(m, *way);
	if (s->random_position > 0) *at = *at + any_direction(s) * (next_random(s) * s->random_position);
}

void emit(ParticleData* s, const Place& f, const MuseVector3& at, float clock, float age, uint32_t number, float share)
{
	if (s->count >= (uint32_t)(s->max_particles > 0 ? s->max_particles : 0)) return;
	if (s->count == s->room)
	{
		// La reserva sale de una cota de lo que el sistema puede tener a la vez: aquí solo se llega con emisión pedida por C#.
		const uint32_t twice = s->room ? s->room * 2 : 16;
		system_room(s, twice < (uint32_t)s->max_particles ? twice : s->max_particles);
	}
	Particle p;
	memset((void*)&p, 0, sizeof(p));
	s->random += 0x9E3779B9u;
	p.seed = scramble(s->random);
	const Curve* c = s->curves;
	p.left = p.life = curve_value(c[C_LIFETIME], clock, chance(p.seed, C_LIFETIME));
	if (!(p.life > 0)) return;
	MuseVector3 place, way;
	shape_point(s, share, &place, &way);
	p.position = at + turn(f.local, place * f.shape);
	p.velocity = turn(f.local, way * f.travel) * curve_value(c[C_SPEED], clock, chance(p.seed, C_SPEED));
	for (int i = 0; i < 3; i++) (&p.size.x)[i] = curve_axis(s, p, C_SIZE, i, clock, s->size_3d);
	const float sign = chance(p.seed, USE_FLIP) < s->flip_rotation ? -1 : 1;
	for (int i = s->rotation_3d ? 0 : 2; i < 3; i++) (&p.rotation.x)[i] = curve_axis(s, p, C_ROTATION, i, clock, true) * sign;
	if (s->align_to_direction && (way.x != 0 || way.y != 0)) p.rotation.z += -atan2f(way.y, way.x);
	MuseColor color;
	tint_value(s->tints[T_START], clock, chance(p.seed, USE_COLOR), &color);
	uint8_t bytes[4];
	for (int i = 0; i < 4; i++) { const float v = (&color.r)[i]; bytes[i] = (uint8_t)((v < 0 ? 0 : v > 1 ? 1 : v) * 255 + 0.5f); }
	p.color.r = bytes[0]; p.color.g = bytes[1]; p.color.b = bytes[2]; p.color.a = bytes[3];
	if (age > 0)
	{
		const Step k = { &f, -1, 0, number };
		if (!advance(s, p, k, age)) return;
	}
	s->list[s->count++] = p;
}

// Lo que se emite entre dos momentos de un mismo ciclo. rest: lo que queda del paso después de to; whole: el paso entero.
void emit_between(ParticleData* s, const Place& f, float from, float to, float rest, float whole)
{
	if (!(s->modules & M_EMISSION) || s->is_sub) return;
	const float seg = to - from, clock = to / s->duration;
	const MuseVector3 path = f.at - f.from;
	for (uint32_t i = 0; i < s->burst_count; i++)
	{
		const Burst& b = s->bursts[i];
		const int32_t cycles = !(b.interval > 0) ? 1 : b.cycles > 0 ? b.cycles : 0x7FFFFFFF;
		// Se empieza una antes por el redondeo: cada una sale una vez porque su momento se calcula siempre igual.
		int32_t n = from > b.time && b.interval > 0 ? (int32_t)((from - b.time) / b.interval) - 1 : 0;
		for (n = n > 0 ? n : 0; n < cycles; n++)
		{
			const float when = b.time + n * b.interval;
			if (when >= to || when >= s->duration) break;
			if (when < from) continue;
			if (next_random(s) < b.probability)
			{
				const float age = (to - when > 0 ? to - when : 0) + rest;
				const int many = (int)(curve_value(b.count, when / s->duration, next_random(s)) + 0.5f);
				for (int k = 0; k < many; k++) emit(s, f, f.at - path * (age / whole), when / s->duration, age, s->step, (float)k / many);
			}
		}
	}
	const float random = chance(s->seed, C_RATE), rate = curve_value(s->curves[C_RATE], clock, random);
	if (rate > 0)
		// El margen evita perder la última de un ciclo por el redondeo de la suma.
		for (s->owed += rate * seg; s->owed > 0.9999f; )
		{
			s->owed = s->owed > 1 ? s->owed - 1 : 0;
			const float back = s->owed / rate, age = (back < seg ? back : seg) + rest;
			emit(s, f, f.at - path * (age / whole), clock, age, s->step, -1);
		}
	const float per_unit = s->space == SPACE_WORLD ? curve_value(s->curves[C_RATE_DISTANCE], clock, random) : 0, far = length(path) * seg / whole;
	if (per_unit > 0 && far > 0)
		for (s->owed_distance += per_unit * far; s->owed_distance > 0.9999f; )
		{
			s->owed_distance = s->owed_distance > 1 ? s->owed_distance - 1 : 0;
			const float back = s->owed_distance / (per_unit * far) * seg, age = (back < seg ? back : seg) + rest;
			emit(s, f, f.at - path * (age / whole), clock, age, s->step, -1);
		}
}

void run_clock(ParticleData* s, const Place& f, float delta)
{
	if (s->delay > 0)
	{
		s->delay -= delta;
		if (s->delay >= 0) return;
		delta = -s->delay;
		s->delay = 0;
	}
	const float whole = delta;
	for (int turns = 0; delta > 0 && turns < 1000; turns++)
	{
		const float left = s->duration - s->time, seg = delta < left ? delta : left, to = delta < left ? s->time + seg : s->duration;
		delta -= seg;
		emit_between(s, f, s->time, to, delta > 0 ? delta : 0, whole);
		s->time = to;
		// Menos de un microsegundo hasta el final es redondeo: el ciclo acaba aquí.
		if (s->duration - s->time > 1e-6f * s->duration) continue;
		if (!s->looping) { s->time = s->duration; s->running = false; return; }
		s->time = 0;
	}
}

void step(ParticleData* s, const Place& f, float delta)
{
	s->step++;
	const Step k = { &f, delta, s->modules & M_LIMIT ? powf(1 - s->limit_dampen, delta * DAMPEN_RATE) : 1, s->step };
	if (s->modules & M_NOISE) s->scroll += curve_value(s->curves[C_NOISE_SCROLL], s->time / s->duration, 0.5f) * delta;
	// Se conserva el orden: las más viejas primero, que es también el orden de dibujo.
	uint32_t kept = 0;
	const uint32_t n = s->count;
	for (uint32_t i = 0; i < n; i++)
	{
		if (!advance(s, s->list[i], k, delta)) continue;
		if (kept != i) s->list[kept] = s->list[i];
		kept++;
	}
	s->count = kept;
	if (s->running) run_clock(s, f, delta);
}

// Avanza en trozos de most como mucho. El recorrido del emisor se reparte entre ellos.
void run(ParticleData* s, float delta, float most)
{
	if (!(delta > 0)) return;
	solid = (s->modules & M_COLLISION) && muse_object_count(MUSE_CLASS_BoxCollider) != 0;
	Place f;
	place_of(s, &f);
	const MuseVector3 to = f.at, from = s->placed ? s->previous : to;
	s->previous = to;
	s->placed = true;
	const uint32_t n = most > 0 && delta > most ? (uint32_t)ceilf(delta / most - 1e-3f) : 1;
	for (uint32_t i = 0; i < n; i++)
	{
		f.from = from + (to - from) * ((float)i / n);
		f.at = from + (to - from) * ((float)(i + 1) / n);
		step(s, f, delta / n);
	}
}
}

void turn_of(const MuseQuaternion& q, float* m)
{
	const float x = q.x * 2, y = q.y * 2, z = q.z * 2;
	m[0] = 1 - q.y * y - q.z * z; m[1] = q.x * y + q.w * z; m[2] = q.x * z - q.w * y;
	m[3] = q.x * y - q.w * z; m[4] = 1 - q.x * x - q.z * z; m[5] = q.y * z + q.w * x;
	m[6] = q.x * z + q.w * y; m[7] = q.y * z - q.w * x; m[8] = 1 - q.x * x - q.y * y;
}
void turn_of_euler(const MuseVector3& radians, float* m)
{
	MuseQuaternion q;
	muse_quaternion_from_euler(&q, &radians);
	turn_of(q, m);
}

void place_of(ParticleData* s, Place* f)
{
	static const float unit[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
	MuseTransform* t = s->game_object->transform;
	const float* w = (const float*)muse_transform_world(t);
	MuseVector3 at;
	MuseQuaternion q;
	muse_transform_world_pose(t, &at, &q);
	float r[9];
	turn_of(q, r);
	const MuseVector3 one = vec(1, 1, 1);
	const MuseVector3 whole = vec(w[0] * r[0] + w[1] * r[1] + w[2] * r[2], w[4] * r[3] + w[5] * r[4] + w[6] * r[5], w[8] * r[6] + w[9] * r[7] + w[10] * r[8]);
	const MuseVector3 scale = s->scaling == SCALE_HIERARCHY ? whole : s->scaling == SCALE_LOCAL ? t->scale : one;
	f->size = scale;
	f->travel = one;
	f->shape = s->scaling == SCALE_SHAPE ? whole : one;
	memcpy(f->world, unit, sizeof(unit));
	f->world[9] = f->world[10] = f->world[11] = 0;
	f->at = at;
	MuseTransform* other = s->space == SPACE_CUSTOM ? muse_ref<MuseTransform>(s->custom) : NULL;
	if (s->space == SPACE_LOCAL)
	{
		memcpy(f->local, unit, sizeof(unit));
		for (int i = 0; i < 3; i++) for (int k = 0; k < 3; k++) { f->world[i * 3 + k] = r[i * 3 + k] * (&scale.x)[i]; f->axes[i * 3 + k] = r[k * 3 + i]; }
		f->world[9] = at.x; f->world[10] = at.y; f->world[11] = at.z;
		f->at = vec(0, 0, 0);
	}
	else
	{
		f->travel = scale;
		if (s->scaling != SCALE_SHAPE) f->shape = scale;
		memcpy(f->axes, unit, sizeof(unit));
		memcpy(f->local, r, sizeof(r));
		if (other)
		{
			const MuseMatrix4x4* m = muse_transform_world(other);
			for (int i = 0; i < 4; i++) memcpy(&f->world[i * 3], (const float*)m + i * 4, 12);
			MuseQuaternion turned;
			muse_transform_world_pose(other, NULL, &turned);
			float o[9];
			turn_of(turned, o);
			for (int i = 0; i < 3; i++) for (int k = 0; k < 3; k++) f->axes[i * 3 + k] = o[k * 3 + i];
			for (int i = 0; i < 3; i++) { const MuseVector3 v = turn(f->axes, vec(r[i * 3], r[i * 3 + 1], r[i * 3 + 2])); memcpy(&f->local[i * 3], &v.x, 12); }
			muse_matrix_point(muse_transform_world_inverse(other), &at, &f->at);
		}
	}
	f->from = f->at;
}

void system_room(ParticleData* s, uint32_t room)
{
	if (room <= s->room) return;
	s->list = (Particle*)muse_realloc(s->list, room * sizeof(Particle), MUSE_MEM_ANIMATION);
	s->room = room;
}
// Cuántas puede haber a la vez: las que da el ritmo durante la vida más larga y las ráfagas que caben en ella.
void system_reserve(ParticleData* s)
{
	const float life = curve_most(s->curves[C_LIFETIME]), span = s->looping || life < s->duration ? life : s->duration;
	float n = 2;
	if ((s->modules & M_EMISSION) || s->is_sub)
	{
		n += curve_most(s->curves[C_RATE]) * span;
		const float turns = s->looping ? floorf(life / s->duration) + 2 : 1;
		for (uint32_t i = 0; i < s->burst_count; i++)
		{
			const Burst& b = s->bursts[i];
			const float times = b.cycles > 0 ? b.cycles : b.interval > 0 ? s->duration / b.interval + 1 : 1;
			n += curve_most(b.count) * times * turns;
		}
	}
	system_room(s, n < s->max_particles ? (uint32_t)ceilf(n) : s->max_particles > 0 ? s->max_particles : 0);
}

void system_play(ParticleData* s)
{
	if (s->game_object == NULL || !s->game_object->active_in_hierarchy) return;
	const bool resumed = s->paused && (s->running || s->count != 0);
	s->paused = false;
	if (resumed || s->running) return;
	s->running = true;
	s->time = s->owed = s->owed_distance = s->scroll = 0;
	s->placed = false;
	if (s->auto_seed) s->seed = scramble((uint32_t)muse_time_us() ^ (uint32_t)s->id * 0x9E3779B9u);
	s->random = s->seed;
	const bool warm = s->prewarm && s->looping;
	s->delay = warm ? 0 : curve_value(s->curves[C_DELAY], 0, next_random(s));
	system_reserve(s);
	if (warm && !s->is_sub) run(s, s->duration, 1 / 30.0f);
}
void system_stop(ParticleData* s, bool clear)
{
	s->running = false;
	s->time = s->delay = 0;
	if (clear) s->count = 0;
}
void system_simulate(ParticleData* s, float delta, float most)
{
	if (s->paused || !system_alive(s) || s->game_object == NULL) return;
	run(s, delta * s->speed, most);
}
void system_emit(ParticleData* s, uint32_t count)
{
	if (s->game_object == NULL) return;
	Place f;
	place_of(s, &f);
	// Se piden de golpe: una sola reserva para todas.
	const uint32_t want = s->count + count;
	system_room(s, want < (uint32_t)s->max_particles ? want : s->max_particles);
	for (uint32_t i = 0; i < count; i++) emit(s, f, f.at, s->time / s->duration, 0, s->step, (float)i / count);
}
