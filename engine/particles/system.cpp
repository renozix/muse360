// ParticleSystem y ParticleSystemRenderer: tipos, lectura, copia, activación y módulo.
#include "particles.h"
#include "muse_player.h"

namespace
{
MuseArray<MuseId> active;                            // sistemas con su GameObject activo

// ---- Lectura
MuseCurve* read_keys(MuseReader* r, bool keep)
{
	const uint32_t n = muse_read_count(r, 28);
	MuseCurve* c = keep && !r->failed ? (MuseCurve*)muse_alloc(sizeof(MuseCurve), MUSE_MEM_ANIMATION) : NULL;
	if (c)
	{
		c->keys.resize(n, MUSE_MEM_ANIMATION);
		for (uint32_t i = 0; i < n; i++)
		{
			MuseCurveKey& k = c->keys[i];
			muse_read_floats(r, &k.time, 4);
			k.weighted = muse_read_i32(r);
			muse_read_floats(r, &k.in_weight, 2);
		}
	}
	else if (n) muse_read_bytes(r, n * 28);
	muse_read_align(r);
	const int32_t pre = muse_read_i32(r), post = muse_read_i32(r), order = muse_read_i32(r);
	if (c) { c->pre_wrap = pre; c->post_wrap = post; c->rotation_order = order; }
	return c;
}
// NULL: se salta. Devuelve si vale siempre lo mismo que expected.
bool read_curve(MuseReader* r, Curve* c, float expected = 0)
{
	const int32_t mode = muse_read_u16(r);
	muse_read_align(r);
	const float scalar = muse_read_f32(r), least = muse_read_f32(r);
	MuseCurve* high = read_keys(r, c && (mode == CURVE_ONE || mode == CURVE_TWO));
	MuseCurve* low = read_keys(r, c && mode == CURVE_TWO);
	if (c)
	{
		const Curve v = { mode, scalar, least, high, low };
		curve_drop(c);
		*c = v;
		if (mode > CURVE_RANGE) r->failed = true;
	}
	return mode == CURVE_CONSTANT && scalar == expected;
}
MuseGradient* read_gradient(MuseReader* r, bool keep)
{
	MuseGradient g;
	muse_read_floats(r, &g.keys[0].r, 32);
	for (int i = 0; i < 8; i++) g.color_times[i] = muse_read_u16(r);
	for (int i = 0; i < 8; i++) g.alpha_times[i] = muse_read_u16(r);
	g.mode = muse_read_i32(r);
	g.color_count = muse_read_u8(r);
	g.alpha_count = muse_read_u8(r);
	muse_read_align(r);
	if (r->failed || g.color_count > 8 || g.alpha_count > 8) { r->failed = true; return NULL; }
	if (!keep) return NULL;
	MuseGradient* to = (MuseGradient*)muse_alloc(sizeof(MuseGradient), MUSE_MEM_ANIMATION);
	*to = g;
	return to;
}
void read_tint(MuseReader* r, Tint* t)
{
	Tint v;
	v.mode = muse_read_u16(r);
	muse_read_align(r);
	muse_read_floats(r, &v.low.r, 4);
	muse_read_floats(r, &v.high.r, 4);
	v.gradient = read_gradient(r, t && v.mode != TINT_COLOR && v.mode != TINT_RANGE);
	v.gradient_low = read_gradient(r, t && v.mode == TINT_TWO);
	if (t) { muse_free(t->gradient); muse_free(t->gradient_low); *t = v; if (v.mode > TINT_RANDOM) r->failed = true; }
}
bool read_flag(MuseReader* r) { const bool v = muse_read_bool(r); muse_read_align(r); return v; }
bool read_module(MuseReader* r, ParticleData* s, uint32_t bit)
{
	const bool on = read_flag(r);
	if (on) s->modules |= bit;
	return on;
}
void lacks(bool missing, const char* what) { if (missing) muse_warn_once("ParticleSystem: sin hacer", what); }
struct Fan { float value; int32_t mode; float spread; };                            // MultiModeParameter
enum FanMode { FAN_RANDOM, FAN_LOOP, FAN_PING_PONG, FAN_BURST };
Fan read_fan(MuseReader* r)
{
	Fan f;
	f.value = muse_read_f32(r); f.mode = muse_read_i32(r); f.spread = muse_read_f32(r);
	read_curve(r, NULL);
	return f;
}

void read_shape(MuseReader* r, ParticleData* s)
{
	const bool on = read_module(r, s, M_SHAPE);
	s->shape = muse_read_i32(r);
	s->angle = muse_read_f32(r);
	muse_read_f32(r);                                // largo del cono, solo para emitir desde su volumen
	float thickness[3];
	muse_read_floats(r, thickness, 3);
	s->radius_thickness = muse_read_f32(r);
	s->donut_radius = muse_read_f32(r);
	muse_read_floats(r, &s->shape_position.x, 3);
	muse_read_floats(r, &s->shape_rotation.x, 3);
	muse_read_floats(r, &s->shape_scale.x, 3);
	muse_read_bytes(r, 12 + 8);
	read_curve(r, NULL);
	for (int i = 0; i < 5; i++) muse_read_reference(r);      // malla, sprite y sus renderers
	muse_read_bytes(r, 2);
	s->align_to_direction = read_flag(r);
	muse_read_reference(r);
	muse_read_bytes(r, 12 + 3); muse_read_align(r);
	s->random_direction = muse_read_f32(r);
	s->sphere_direction = muse_read_f32(r);
	s->random_position = muse_read_f32(r);
	const Fan radius = read_fan(r), arc = read_fan(r);
	s->radius = radius.value;
	s->arc = arc.value;
	s->arc_step = arc.spread;
	s->arc_even = arc.mode == FAN_BURST;
	if (!on) return;
	static const uint8_t done[] = { SHAPE_SPHERE, SHAPE_HEMISPHERE, SHAPE_CONE, SHAPE_BOX, SHAPE_CIRCLE, SHAPE_EDGE, SHAPE_DONUT, SHAPE_RECTANGLE };
	lacks(memchr(done, s->shape, sizeof(done)) == NULL, "forma de emisión");
	lacks(radius.mode != FAN_RANDOM || radius.spread != 0 || arc.mode == FAN_LOOP || arc.mode == FAN_PING_PONG, "reparto de la forma que recorre el arco o el radio");
	lacks(s->shape == SHAPE_BOX && (thickness[0] != 0 || thickness[1] != 0 || thickness[2] != 0), "caja hueca");
}

bool read_system(MuseObject* o, MuseReader* r)
{
	ParticleData* s = (ParticleData*)o;
	Curve* c = s->curves;
	muse_component_read(s, r);
	s->modules = 0;                                  // los del componente recién añadido no cuentan
	s->duration = muse_read_f32(r);
	s->speed = muse_read_f32(r);
	s->stop_action = muse_read_i32(r);
	s->culling = muse_read_i32(r);
	lacks(muse_read_i32(r) != 0, "lista en anillo");
	muse_read_bytes(r, 8);
	s->looping = muse_read_bool(r);
	s->prewarm = muse_read_bool(r);
	s->play_on_awake = muse_read_bool(r);
	s->unscaled = muse_read_bool(r);
	s->auto_seed = muse_read_bool(r);
	read_flag(r);
	read_curve(r, &c[C_DELAY]);
	s->space = muse_read_i32(r);
	s->custom = muse_read_reference(r);
	s->scaling = muse_read_i32(r);
	s->seed = muse_read_u32(r);
	lacks(s->stop_action != 0, "acción al parar");
	if (!(s->duration > 0)) r->failed = true;

	read_flag(r);                                    // el módulo inicial está siempre encendido
	read_curve(r, &c[C_LIFETIME]);
	read_curve(r, &c[C_SPEED]);
	read_tint(r, &s->tints[T_START]);
	for (int i = 0; i < 3; i++) read_curve(r, &c[C_SIZE + i]);
	for (int i = 0; i < 3; i++) read_curve(r, &c[C_ROTATION + i]);
	s->flip_rotation = muse_read_f32(r);
	s->max_particles = muse_read_i32(r);
	s->size_3d = muse_read_bool(r);
	s->rotation_3d = read_flag(r);
	read_curve(r, &c[C_GRAVITY]);

	read_shape(r, s);

	read_module(r, s, M_EMISSION);                   // C# lo enciende en marcha: se guarda siempre
	read_curve(r, &c[C_RATE]);
	read_curve(r, &c[C_RATE_DISTANCE]);
	const int32_t bursts = muse_read_i32(r); muse_read_align(r);
	const uint32_t rows = muse_read_count(r, 20);
	for (uint32_t i = 0; i < rows && !r->failed; i++)
	{
		Burst* b = i < BURSTS && (int32_t)i < bursts ? &s->bursts[s->burst_count++] : NULL;
		const float time = muse_read_f32(r);
		read_curve(r, b ? &b->count : NULL);
		const int32_t cycles = muse_read_i32(r);
		const float interval = muse_read_f32(r), probability = muse_read_f32(r);
		if (b) { b->time = time; b->cycles = cycles; b->interval = interval; b->probability = probability; }
	}
	muse_read_align(r);
	lacks(bursts > BURSTS, "más de ocho ráfagas");

	bool on = read_module(r, s, M_SIZE);
	for (int i = 0; i < 3; i++) read_curve(r, on ? &c[C_SIZE_LIFE + i] : NULL);
	s->size_axes = read_flag(r);

	on = read_module(r, s, M_ROTATION);
	for (int i = 0; i < 3; i++) read_curve(r, on ? &c[C_SPIN + i] : NULL);
	s->spin_axes = read_flag(r);

	on = read_module(r, s, M_COLOR);
	read_tint(r, on ? &s->tints[T_LIFE] : NULL);

	on = read_module(r, s, M_SHEET);
	const int32_t sheet_mode = muse_read_i32(r), time_mode = muse_read_i32(r);
	muse_read_f32(r);
	read_curve(r, on ? &c[C_FRAME] : NULL);
	read_curve(r, on ? &c[C_FRAME_START] : NULL);
	muse_read_bytes(r, 8);
	s->tiles_x = muse_read_i32(r);
	s->tiles_y = muse_read_i32(r);
	s->sheet_single = muse_read_i32(r) == 1;
	s->sheet_row = muse_read_i32(r);
	s->sheet_cycles = muse_read_f32(r);
	muse_read_bytes(r, 4);
	const int32_t row_mode = muse_read_i32(r);
	s->sheet_random_row = row_mode == 1;
	for (uint32_t n = muse_read_count(r, 12); n--; ) muse_read_reference(r);
	muse_read_align(r);
	const float flip_u = muse_read_f32(r), flip_v = muse_read_f32(r);
	if (on)
	{
		lacks(sheet_mode != 0 || time_mode != 0, "hoja por sprites, por velocidad o por fotogramas");
		lacks(flip_u != 0 || flip_v != 0 || (s->sheet_single && row_mode > 1), "volteo de la hoja o fila por malla");
		if (s->tiles_x < 1 || s->tiles_y < 1) r->failed = true;
	}

	on = read_module(r, s, M_VELOCITY);
	for (int i = 0; i < 3; i++) read_curve(r, on ? &c[C_VELOCITY + i] : NULL);
	bool plain = true;
	for (int i = 0; i < 7; i++) plain = read_curve(r, NULL) && plain;
	plain = read_curve(r, NULL, 1) && plain;
	s->velocity_world = read_flag(r);
	lacks(on && !plain, "velocidad orbital, radial o multiplicada");

	on = read_flag(r);
	muse_read_i32(r);
	lacks(!read_curve(r, NULL) && on, "velocidad heredada del emisor");       // en los datos está encendida con valor cero

	on = read_module(r, s, M_FORCE);
	for (int i = 0; i < 3; i++) read_curve(r, on ? &c[C_FORCE + i] : NULL);
	s->force_world = muse_read_bool(r);
	s->force_random = read_flag(r);

	lacks(read_flag(r), "fuerzas externas");
	read_curve(r, NULL);
	muse_read_bytes(r, 8);
	for (uint32_t n = muse_read_count(r, 12); n--; ) muse_read_reference(r);
	muse_read_align(r);

	on = read_module(r, s, M_LIMIT);
	for (int i = 0; i < 3; i++) read_curve(r, NULL);
	read_curve(r, on ? &c[C_LIMIT] : NULL);
	const bool apart = muse_read_bool(r);
	muse_read_bool(r);
	s->drag_by_size = muse_read_bool(r);
	s->drag_by_speed = read_flag(r);
	s->limit_dampen = muse_read_f32(r);
	read_curve(r, on ? &c[C_DRAG] : NULL);
	lacks(on && apart, "límite por ejes");

	on = read_module(r, s, M_NOISE);
	for (int i = 0; i < 3; i++) read_curve(r, on ? &c[C_NOISE + i] : NULL);
	s->noise_axes = read_flag(r);
	s->noise_frequency = muse_read_f32(r);
	s->noise_damping = read_flag(r);
	const int32_t octaves = muse_read_i32(r);
	muse_read_bytes(r, 12);
	read_curve(r, on ? &c[C_NOISE_SCROLL] : NULL);
	for (int i = 0; i < 3; i++) read_curve(r, NULL);
	plain = !read_flag(r);
	// Cuánto mueve: aquí solo se mira si es nada, que es como se pide un ruido que cambia el giro o el tamaño y deja quieta la partícula.
	Curve amount = { 0, 0, 0, NULL, NULL };
	plain = read_curve(r, &amount, 1) && plain;
	s->noise_still = amount.mode == CURVE_CONSTANT && amount.scalar == 0;
	curve_drop(&amount);
	plain = read_curve(r, NULL) && plain;
	plain = read_curve(r, NULL) && plain;
	lacks(on && (octaves > 1 || !plain), "ruido con octavas, reparto o sobre giro y tamaño");

	on = read_module(r, s, M_SIZE_SPEED);
	for (int i = 0; i < 3; i++) read_curve(r, on ? &c[C_SIZE_SPEED + i] : NULL);
	muse_read_floats(r, &s->size_speed_range.x, 2);
	s->size_speed_axes = read_flag(r);

	on = read_module(r, s, M_ROTATION_SPEED);
	for (int i = 0; i < 2; i++) read_curve(r, on ? &c[C_SPIN_SPEED_XY + i] : NULL);
	read_curve(r, on ? &c[C_SPIN_SPEED] : NULL);
	s->spin_speed_axes = read_flag(r) && on;
	muse_read_floats(r, &s->spin_speed_range.x, 2);

	on = read_module(r, s, M_COLOR_SPEED);
	read_tint(r, on ? &s->tints[T_SPEED] : NULL);
	muse_read_floats(r, &s->color_speed_range.x, 2);

	on = read_module(r, s, M_COLLISION);
	const int32_t kind = muse_read_i32(r), flat = muse_read_i32(r);
	muse_read_f32(r);
	muse_read_bytes(r, 2); read_flag(r);
	for (int i = 0; i < 6; i++) muse_read_reference(r);
	for (int i = 0; i < 3; i++) read_curve(r, on ? &c[C_DAMPEN + i] : NULL);
	s->kill_slow = muse_read_f32(r);
	s->kill_fast = muse_read_f32(r);
	s->radius_scale = muse_read_f32(r);
	s->collides = muse_read_u32(r);
	muse_read_bytes(r, 12);
	const bool messages = muse_read_bool(r);
	muse_read_bool(r); read_flag(r);
	lacks(on && (kind != 1 || flat != 0), "choque con planos o en dos dimensiones");
	lacks(on && messages, "OnParticleCollision");

	lacks(read_flag(r), "disparadores");
	for (int i = 0; i < 6; i++) muse_read_reference(r);
	muse_read_bytes(r, 20);

	read_module(r, s, M_SUB);
	for (uint32_t n = muse_read_count(r, 24); n-- && !r->failed; )
	{
		SubEmitter e;
		e.system = muse_read_reference(r);
		e.type = muse_read_i32(r);
		lacks(muse_read_i32(r) != 0 && (s->modules & M_SUB), "subemisor que hereda propiedades");
		e.probability = muse_read_f32(r);
		if (e.system == 0 || !(s->modules & M_SUB)) continue;
		lacks(e.type != SUB_COLLISION && e.type != SUB_DEATH, "subemisor de nacimiento o manual");
		if (s->sub_count < SUBS) s->subs[s->sub_count++] = e; else lacks(true, "más de ocho subemisores");
	}
	muse_read_align(r);

	lacks(read_flag(r), "luces");
	muse_read_f32(r); muse_read_reference(r);
	muse_read_bytes(r, 4);
	read_curve(r, NULL); read_curve(r, NULL);
	muse_read_i32(r);

	lacks(read_flag(r), "estelas");
	muse_read_bytes(r, 8);
	read_curve(r, NULL);
	muse_read_bytes(r, 16);
	muse_read_bytes(r, 7); read_flag(r);
	read_tint(r, NULL);
	read_curve(r, NULL);
	read_tint(r, NULL);

	lacks(read_flag(r), "datos propios");
	for (int k = 0; k < 2; k++)
	{
		muse_read_bytes(r, 8);
		read_tint(r, NULL);
		for (int i = 0; i < 4; i++) read_curve(r, NULL);
	}
	return muse_read_done(r);
}

// Lo que trae un componente recién añadido en Unity.
void construct_system(MuseObject* o)
{
	ParticleData* s = (ParticleData*)o;
	s->duration = 5;
	s->speed = 1;
	s->culling = 0;
	s->scaling = SCALE_LOCAL;
	s->max_particles = 1000;
	s->looping = s->play_on_awake = s->auto_seed = true;
	s->modules = M_EMISSION | M_SHAPE;
	static const uint8_t ones[] = { C_SIZE, C_SIZE + 1, C_SIZE + 2, C_SIZE_LIFE, C_SIZE_LIFE + 1, C_SIZE_LIFE + 2, C_SIZE_SPEED, C_SIZE_SPEED + 1, C_SIZE_SPEED + 2, C_LIMIT, C_NOISE, C_NOISE + 1, C_NOISE + 2, C_BOUNCE };
	for (uint8_t i : ones) s->curves[i].scalar = 1;
	s->curves[C_LIFETIME].scalar = s->curves[C_SPEED].scalar = 5;
	s->curves[C_RATE].scalar = 10;
	for (Tint& t : s->tints) { t.high.r = t.high.g = t.high.b = t.high.a = 1; t.low = t.high; }
	s->shape = SHAPE_CONE;
	s->angle = 25;
	s->radius = s->radius_thickness = 1;
	s->arc = 360;
	s->shape_scale = vec(1, 1, 1);
	s->tiles_x = s->tiles_y = 1;
	s->sheet_cycles = 1;
	s->noise_frequency = 0.5f;
	s->kill_fast = 10000;
	s->radius_scale = 1;
	s->collides = 0xFFFFFFFFu;
}
void clear_values(ParticleData* s)
{
	for (Curve& c : s->curves) curve_drop(&c);
	for (Burst& b : s->bursts) curve_drop(&b.count);
	for (Tint& t : s->tints) { muse_free(t.gradient); muse_free(t.gradient_low); t.gradient = t.gradient_low = NULL; }
}
void clone_system(MuseObject* to, const MuseObject* from, const MuseRemap* remap)
{
	ParticleData* s = (ParticleData*)to;
	const ParticleData* f = (const ParticleData*)from;
	clear_values(s);
	memcpy((char*)&s->duration, (const char*)&f->duration, offsetof(ParticleData, running) - offsetof(ParticleData, duration));
	// La copia en bloque trae los punteros del original: se cambian por los de una copia.
	for (Curve& c : s->curves) { const Curve v = c; c.high = c.low = NULL; curve_assign(&c, v); }
	for (Burst& b : s->bursts) { const Curve v = b.count; b.count.high = b.count.low = NULL; curve_assign(&b.count, v); }
	for (Tint& t : s->tints) { const Tint v = t; t.gradient = t.gradient_low = NULL; tint_assign(&t, v); }
	if (remap)
	{
		s->custom = muse_remap(remap, s->custom);
		for (uint32_t i = 0; i < s->sub_count; i++) s->subs[i].system = muse_remap(remap, s->subs[i].system);
	}
}
// Un subemisor no emite por su cuenta: solo cuando se lo pide su dueño. Unity exige que sea hijo; uno de fuera no se toca.
void claim_subs(ParticleData* s)
{
	for (uint32_t i = 0; i < s->sub_count; i++)
	{
		ParticleData* e = muse_ref<ParticleData>(s->subs[i].system);
		MuseTransform* t = e && e->game_object ? e->game_object->transform : NULL;
		while (t && t != s->game_object->transform) t = t->parent;
		if (t) e->is_sub = true;
	}
}
void awake_system(MuseObject* o, int) { claim_subs((ParticleData*)o); }
void activate_system(MuseObject* o, bool on)
{
	ParticleData* s = (ParticleData*)o;
	if (on)
	{
		claim_subs(s);
		active.push(s->id, MUSE_MEM_OBJECT);
		if (s->play_on_awake) system_play(s);
		return;
	}
	system_stop(s, true);
	s->paused = false;
	for (uint32_t i = 0; i < active.count; i++) if (active[i] == s->id) { active.remove(i); break; }
}
void visit_system(MuseObject* o, MuseVisitor* v)
{
	const ParticleData* s = (const ParticleData*)o;
	muse_visit(v, s->custom);
	for (uint32_t i = 0; i < s->sub_count; i++) muse_visit(v, s->subs[i].system);
}
void destruct_system(MuseObject* o)
{
	ParticleData* s = (ParticleData*)o;
	for (uint32_t i = 0; i < active.count; i++) if (active[i] == s->id) { active.remove(i); break; }
	clear_values(s);
	muse_free(s->list);
	s->list = NULL;
	s->count = s->room = 0;
}

// ---- ParticleSystemRenderer
void construct_renderer(MuseObject* o)
{
	ParticleRendererData* d = (ParticleRendererData*)o;
	muse_renderer_construct(d);
	d->most_size = 0.5f;
	d->length_scale = 2;
}
bool read_renderer(MuseObject* o, MuseReader* r)
{
	ParticleRendererData* d = (ParticleRendererData*)o;
	muse_renderer_read(d, r);
	d->mode = muse_read_u16(r);
	d->sort = muse_read_u16(r);
	d->least_size = muse_read_f32(r);
	d->most_size = muse_read_f32(r);
	const float camera = muse_read_f32(r);
	d->velocity_scale = muse_read_f32(r);
	d->length_scale = muse_read_f32(r);
	d->fudge = muse_read_f32(r);
	muse_read_bytes(r, 8);
	d->alignment = muse_read_i32(r);
	muse_read_floats(r, &d->pivot.x, 3);
	float flip[3];
	muse_read_floats(r, flip, 3);
	d->flip_u = flip[0];
	d->flip_v = flip[1];
	bool streams = muse_read_bool(r);
	muse_read_bytes(r, 2); read_flag(r);
	// Posición, normal, tangente, color y uv son los de serie: pedirlos a mano no cambia nada. El resto no se manda.
	const uint32_t wanted = muse_read_count(r, 1);
	const uint8_t* channels = muse_read_bytes(r, wanted);
	bool own = false;
	for (uint32_t i = 0; i < wanted && !r->failed; i++) own = channels[i] > 4 || own;
	streams = streams && own;
	muse_read_align(r);
	d->mesh = muse_read_reference(r);
	bool more = false;
	for (int i = 0; i < 3; i++) more = muse_read_reference(r) != 0 || more;
	d->mask = muse_read_i32(r);
	lacks(d->mode != MODE_BILLBOARD && d->mode != MODE_STRETCH && d->mode != MODE_MESH && d->mode != MODE_NONE, "modo de dibujo horizontal o vertical");
	lacks(d->sort != 0 && d->sort != 3, "orden por distancia o por antigüedad");
	lacks(d->alignment > 2, "alineación hacia la cámara o la velocidad");
	lacks(d->mode == MODE_MESH && (flip[0] != 0 || flip[1] != 0 || flip[2] != 0), "volteo de una malla");
	lacks(camera != 0, "estirado por la velocidad de la cámara");
	lacks(streams, "canales de vértice propios");
	lacks(more, "varias mallas");
	return muse_read_done(r);
}
void clone_renderer(MuseObject* to, const MuseObject* from, const MuseRemap* remap)
{
	ParticleRendererData* d = (ParticleRendererData*)to;
	const ParticleRendererData* f = (const ParticleRendererData*)from;
	muse_renderer_clone(d, f, remap);
	memcpy((char*)&d->mode, (const char*)&f->mode, offsetof(ParticleRendererData, cached) - offsetof(ParticleRendererData, mode));
}
void visit_renderer(MuseObject* o, MuseVisitor* v) { muse_renderer_visit((MuseRenderer*)o, v); muse_visit(v, ((ParticleRendererData*)o)->mesh); }
void destruct_renderer(MuseObject* o)
{
	ParticleRendererData* d = (ParticleRendererData*)o;
	muse_renderer_destruct(d);
	muse_free(d->corners);
	muse_free(d->indices);
	d->corners = NULL;
	d->indices = NULL;
}

#define MODULE "UnityEngine.ParticleSystemModule", "UnityEngine"
MuseTypeInfo type_system = { MUSE_CLASS_ParticleSystem, "ParticleSystem", NULL, sizeof(ParticleData), MUSE_TYPE_COMPONENT | MUSE_TYPE_SINGLE, MODULE, 0x15710f7f53948e35ull, construct_system, read_system, awake_system, clone_system, activate_system, visit_system, destruct_system };
MuseTypeInfo type_renderer = { MUSE_CLASS_ParticleSystemRenderer, "ParticleSystemRenderer", NULL, sizeof(ParticleRendererData), MUSE_TYPE_COMPONENT | MUSE_TYPE_ENABLED | MUSE_TYPE_SINGLE, MODULE, 0x55b17ec9938f6fe7ull, construct_renderer, read_renderer, NULL, clone_renderer, NULL, visit_renderer, destruct_renderer };

bool init()
{
	type_system.base = muse_type_by_id(MUSE_CLASS_Component);
	type_renderer.base = muse_type_by_id(MUSE_CLASS_Renderer);
	if (type_system.base == NULL || type_renderer.base == NULL) { MUSE_LOG("particulas: faltan los tipos de objetos o de dibujo"); return false; }
	muse_type_register(&type_system);
	muse_type_register(&type_renderer);
	return true;
}

void phase(int p)
{
	if (p == MUSE_PHASE_PARTICLES)
	{
		for (uint32_t i = 0; i < active.count; i++)
			if (ParticleData* s = muse_ref<ParticleData>(active[i])) system_simulate(s, s->unscaled ? muse_clock.unscaled_delta : muse_clock.delta, muse_clock.maximum_particle_delta);
	}
	// La fase RENDER de un módulo llega después de haber dibujado: la geometría se escribe en la última en que ya nada se mueve.
	else if (p == MUSE_PHASE_CANVAS) systems_draw(active.data, active.count);
}
void report()
{
	uint32_t particles = 0, room = 0;
	for (uint32_t i = 0; i < active.count; i++) if (const ParticleData* s = muse_ref<ParticleData>(active[i])) { particles += s->count; room += s->room; }
	MUSE_LOG("particulas: sistemas=%u activos=%u particulas=%u reservadas=%u (%u KiB)", muse_object_count(MUSE_CLASS_ParticleSystem), active.count, particles, room, (unsigned)(room * sizeof(Particle) >> 10));
}
}

extern const MuseModule muse_module_particle;
const MuseModule muse_module_particle = { "particle", init, NULL, phase, report, NULL };
