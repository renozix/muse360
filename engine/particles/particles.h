// Privado de partículas. Los datos usan una parte de ParticleSystem: lo que no aparece en ellos se avisa al
// leer y no se hace. Un sistema reserva su lista de partículas al ponerse en marcha y no vuelve a pedir memoria.
#pragma once
#include "muse_media.h"
#include "muse_render.h"
#include "muse_icalls.gen.h"

// MinMaxCurve y MinMaxGradient. Las curvas solo se guardan si el modo las usa.
struct Curve { int32_t mode; float scalar, least; MuseCurve *high, *low; };
struct Tint { int32_t mode; MuseColor high, low; MuseGradient *gradient, *gradient_low; };
enum CurveMode { CURVE_CONSTANT, CURVE_ONE, CURVE_TWO, CURVE_RANGE };
enum TintMode { TINT_COLOR, TINT_GRADIENT, TINT_RANGE, TINT_TWO, TINT_RANDOM };

// Los de tres ejes van seguidos: x, y, z.
enum CurveIndex
{
	C_DELAY, C_LIFETIME, C_SPEED, C_SIZE, C_ROTATION = C_SIZE + 3, C_GRAVITY = C_ROTATION + 3, C_RATE, C_RATE_DISTANCE,
	C_SIZE_LIFE, C_SPIN = C_SIZE_LIFE + 3, C_FRAME = C_SPIN + 3, C_FRAME_START, C_VELOCITY, C_FORCE = C_VELOCITY + 3,
	C_LIMIT = C_FORCE + 3, C_NOISE, C_NOISE_SCROLL = C_NOISE + 3, C_SIZE_SPEED, C_SPIN_SPEED = C_SIZE_SPEED + 3, C_DAMPEN, C_BOUNCE, C_LOSS,
	C_DRAG, C_SPIN_SPEED_XY, CURVES = C_SPIN_SPEED_XY + 2
};
enum TintIndex { T_START, T_LIFE, T_SPEED, TINTS };
enum ModuleBit
{
	M_SHAPE = 1, M_EMISSION = 2, M_SIZE = 4, M_ROTATION = 8, M_COLOR = 16, M_SHEET = 32, M_VELOCITY = 64, M_FORCE = 128,
	M_LIMIT = 256, M_NOISE = 512, M_SIZE_SPEED = 1024, M_ROTATION_SPEED = 2048, M_COLOR_SPEED = 4096, M_COLLISION = 8192, M_SUB = 16384
};
enum Space { SPACE_LOCAL, SPACE_WORLD, SPACE_CUSTOM };
enum Scaling { SCALE_HIERARCHY, SCALE_LOCAL, SCALE_SHAPE };
enum ShapeType { SHAPE_SPHERE = 0, SHAPE_HEMISPHERE = 2, SHAPE_CONE = 4, SHAPE_BOX = 5, SHAPE_CIRCLE = 10, SHAPE_EDGE = 12, SHAPE_DONUT = 17, SHAPE_RECTANGLE = 18 };
enum SubEmitterType { SUB_BIRTH, SUB_COLLISION, SUB_DEATH };
enum { BURSTS = 8, SUBS = 8 };                       // en los datos hay como mucho 3 y 4

struct Burst { float time, interval, probability; int32_t cycles; Curve count; };
struct SubEmitter { MuseId system; int32_t type; float probability; };

struct Particle
{
	MuseVector3 position, velocity;                  // en el espacio de simulación
	MuseVector3 animated;                            // la parte de la velocidad que ponen los módulos y no se acumula
	MuseVector3 rotation, size;                      // radianes; tamaño inicial
	MuseColor32 color;                               // inicial
	uint32_t seed;
	float left, life;
};

struct ParticleData : MuseComponent
{
	// ---- Valores
	float duration, speed;
	int32_t stop_action, culling, space, scaling, max_particles;
	bool looping, prewarm, play_on_awake, unscaled, auto_seed, size_3d, rotation_3d;
	MuseId custom;
	uint32_t seed;
	float flip_rotation;                             // fracción que gira al revés
	uint32_t modules;
	Curve curves[CURVES];
	Tint tints[TINTS];
	int32_t shape;
	float angle, radius, radius_thickness, donut_radius, arc;
	float arc_step;                                  // fracción del arco entre dos sitios posibles; 0: cualquiera
	bool arc_even;                                   // las de una ráfaga se reparten por igual en el arco
	float random_direction, sphere_direction, random_position;
	MuseVector3 shape_position, shape_rotation, shape_scale;
	bool align_to_direction, size_axes, spin_axes, noise_axes, size_speed_axes, spin_speed_axes, velocity_world, force_world, force_random, noise_damping, noise_still, drag_by_size, drag_by_speed;
	uint32_t burst_count, sub_count;
	Burst bursts[BURSTS];
	SubEmitter subs[SUBS];
	int32_t tiles_x, tiles_y, sheet_row;
	bool sheet_single, sheet_random_row;
	float sheet_cycles, limit_dampen, noise_frequency;
	MuseVector2 size_speed_range, spin_speed_range, color_speed_range;
	float kill_slow, kill_fast, radius_scale;
	uint32_t collides;
	// ---- Estado
	bool running, paused, is_sub, placed;            // placed: previous vale
	float time, delay, owed, owed_distance, scroll;
	uint32_t random, step;
	MuseVector3 previous;                            // del emisor, en el espacio de simulación
	Particle* list;
	uint32_t count, room;
};

struct ParticleRendererData : MuseRenderer
{
	int32_t mode, sort, alignment;
	float least_size, most_size, velocity_scale, length_scale, fudge;
	MuseVector3 pivot;
	float flip_u, flip_v;                            // fracción de las partículas con la textura del revés en cada eje
	int32_t mask;                                    // RMaskInteraction
	MuseId mesh;
	// Copia en floats de la malla (posición, uv), hecha la primera vez que se dibuja.
	MuseId cached;
	float* corners; uint32_t corner_count;
	uint16_t* indices; uint32_t index_count;
};
enum RenderMode { MODE_BILLBOARD, MODE_STRETCH, MODE_MESH = 4, MODE_NONE };

// Colocación del sistema durante un paso. Las matrices de 3x3 van por columnas.
struct Place
{
	float world[12];                                 // de simulación a mundo, con la escala
	float local[9];                                  // gira de los ejes del sistema a los de simulación
	float axes[9];                                   // gira de los del mundo a los de simulación
	MuseVector3 at, from;                            // el emisor al final y al principio del paso, en simulación
	MuseVector3 shape, travel, size;                 // escalas de la forma, de las velocidades propias y del tamaño
};
void place_of(ParticleData* s, Place* place);

inline MuseVector3 vec(float x, float y, float z) { const MuseVector3 v = { x, y, z }; return v; }
inline MuseVector3 operator+(const MuseVector3& a, const MuseVector3& b) { return vec(a.x + b.x, a.y + b.y, a.z + b.z); }
inline MuseVector3 operator-(const MuseVector3& a, const MuseVector3& b) { return vec(a.x - b.x, a.y - b.y, a.z - b.z); }
inline MuseVector3 operator*(const MuseVector3& a, float k) { return vec(a.x * k, a.y * k, a.z * k); }
inline MuseVector3 operator*(const MuseVector3& a, const MuseVector3& b) { return vec(a.x * b.x, a.y * b.y, a.z * b.z); }
inline float dot(const MuseVector3& a, const MuseVector3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline MuseVector3 cross(const MuseVector3& a, const MuseVector3& b) { return vec(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
inline float length(const MuseVector3& v) { return __builtin_sqrtf(dot(v, v)); }
inline MuseVector3 turn(const float* m, const MuseVector3& v) { return vec(m[0] * v.x + m[3] * v.y + m[6] * v.z, m[1] * v.x + m[4] * v.y + m[7] * v.z, m[2] * v.x + m[5] * v.y + m[8] * v.z); }
inline MuseVector3 to_world(const Place& p, const MuseVector3& v) { return turn(p.world, v) + vec(p.world[9], p.world[10], p.world[11]); }
void turn_of(const MuseQuaternion& q, float* m);
void turn_of_euler(const MuseVector3& radians, float* m);

// Azar repetible: el mismo número para la misma partícula y el mismo uso, en cualquier fotograma. De 0 a 1 sin llegar.
uint32_t scramble(uint32_t x);
inline float chance(uint32_t seed, uint32_t use) { return (float)(scramble(seed + use * 0x9E3779B9u) >> 8) * (1.0f / 16777216.0f); }

float curve_value(const Curve& c, float t, float random);
float curve_most(const Curve& c);                    // cota del valor absoluto
void curve_drop(Curve* c);
void curve_assign(Curve* to, const Curve& from);
void tint_value(const Tint& t, float at, float random, MuseColor* color);
void tint_assign(Tint* to, const Tint& from);

inline float curve_axis(const ParticleData* s, const Particle& p, int first, int axis, float t, bool own) { return curve_value(s->curves[first + (own ? axis : 0)], t, chance(p.seed, first + (own ? axis : 0))); }
inline float particle_age(const Particle& p) { const float t = 1 - p.left / p.life; return t > 0 ? t < 1 ? t : 1 : 0; }

void system_play(ParticleData* s);
void system_stop(ParticleData* s, bool clear);
void system_simulate(ParticleData* s, float delta, float most);           // delta en tiempo del juego: aquí se aplica su velocidad
void system_emit(ParticleData* s, uint32_t count);
void system_reserve(ParticleData* s);
void system_room(ParticleData* s, uint32_t room);
inline bool system_alive(const ParticleData* s) { return s->running || s->count != 0; }
void systems_draw(const MuseId* list, uint32_t count);
