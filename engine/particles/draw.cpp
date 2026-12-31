// Geometría del fotograma: cuadros hacia la cámara, cuadros estirados y mallas, ya en el mundo.
#include "particles.h"
#include <math.h>
#include <algorithm>

namespace
{
struct View
{
	uint32_t mask;
	float axes[9];                                   // derecha, arriba y hacia delante
	MuseVector3 at;
	float width;                                     // ancho visible: total en ortográfica, por unidad de distancia en perspectiva
	bool perspective;
};
struct Views { View list[8]; uint32_t count; };

bool view_add(MuseObject* o, void* user)
{
	Views* v = (Views*)user;
	MuseCamera* c = (MuseCamera*)o;
	if (!c->enabled || c->game_object == NULL || !c->game_object->active_in_hierarchy) return true;
	MuseMatrix4x4 to_camera, projection;
	muse_camera_matrices(c, &to_camera, &projection);
	const float *m = &to_camera.m00, *p = &projection.m00;
	View& w = v->list[v->count++];
	w.mask = c->state.culling_mask;
	for (int i = 0; i < 3; i++) { w.axes[i] = m[i * 4]; w.axes[3 + i] = m[i * 4 + 1]; w.axes[6 + i] = -m[i * 4 + 2]; }
	muse_transform_world_pose(c->game_object->transform, &w.at, NULL);
	w.width = p[0] != 0 ? 2 / fabsf(p[0]) : 0;
	w.perspective = p[11] != 0;
	return v->count < 8;
}

// Lo que cuestan los vértices: la malla se copia a floats una sola vez.
bool mesh_copy(ParticleRendererData* d)
{
	if (d->cached == d->mesh && d->corners) return true;
	const MuseMesh* m = muse_ref<MuseMesh>(d->mesh);
	if (m == NULL || m->vertices == NULL || m->index_count == 0) { muse_warn_once("ParticleSystemRenderer: malla sin datos", NULL); return false; }
	muse_free(d->corners);
	muse_free(d->indices);
	d->corner_count = m->vertex_count;
	d->index_count = m->index_count;
	d->corners = (float*)muse_alloc(m->vertex_count * 5 * sizeof(float), MUSE_MEM_MESH);
	d->indices = (uint16_t*)muse_alloc(m->index_count * 2, MUSE_MEM_MESH);
	muse_mesh_channel(m, RCHANNEL_POSITION, d->corners, 3, 5);
	muse_mesh_channel(m, RCHANNEL_UV0, d->corners + 3, 2, 5);
	memcpy(d->indices, m->indices, m->index_count * 2);
	d->cached = d->mesh;
	return true;
}

struct Look { MuseVector3 at, size, way; float speed; RColor32 color; float u, v, u_size, v_size; };

// Cuadro de la hoja que toca: las filas se cuentan desde arriba.
void sheet(const ParticleData* s, const Particle& p, float t, Look* o)
{
	const int x = s->tiles_x, y = s->tiles_y, n = s->sheet_single ? x : x * y;
	const float at = curve_axis(s, p, C_FRAME_START, 0, 0, true) + curve_axis(s, p, C_FRAME, 0, t, true) * s->sheet_cycles;
	int frame = (int)floorf(at * n) % n;
	if (frame < 0) frame += n;
	const int row = !s->sheet_single ? frame / x : s->sheet_random_row ? (int)(chance(p.seed, 0x100) * y) : s->sheet_row % y;
	o->u_size = 1.0f / x;
	o->v_size = 1.0f / y;
	o->u = frame % x * o->u_size;
	o->v = 1 - (row + 1) * o->v_size;
}

void look_of(const ParticleData* s, const Place& f, const Particle& p, Look* o)
{
	const float t = particle_age(p);
	const MuseVector3 v = turn(f.world, p.velocity + p.animated);
	o->at = to_world(f, p.position);
	o->speed = length(v);
	o->way = o->speed > 1e-6f ? v * (1 / o->speed) : vec(0, 0, 0);
	const float speed = s->modules & (M_SIZE_SPEED | M_COLOR_SPEED) ? length(p.velocity + p.animated) : 0;
	o->size = p.size * f.size;
	if (!s->size_3d) o->size = vec(p.size.x * f.size.x, p.size.x * f.size.y, p.size.x * f.size.z);
	if (s->modules & M_SIZE) for (int i = 0; i < 3; i++) (&o->size.x)[i] *= curve_axis(s, p, C_SIZE_LIFE, i, t, s->size_axes);
	if (s->modules & M_SIZE_SPEED)
	{
		const float at = s->size_speed_range.y > s->size_speed_range.x ? (speed - s->size_speed_range.x) / (s->size_speed_range.y - s->size_speed_range.x) : 0;
		for (int i = 0; i < 3; i++) (&o->size.x)[i] *= curve_axis(s, p, C_SIZE_SPEED, i, at < 0 ? 0 : at > 1 ? 1 : at, s->size_speed_axes);
	}
	MuseColor c = { p.color.r / 255.0f, p.color.g / 255.0f, p.color.b / 255.0f, p.color.a / 255.0f }, k;
	if (s->modules & M_COLOR) { tint_value(s->tints[T_LIFE], t, chance(p.seed, 0x101), &k); c.r *= k.r; c.g *= k.g; c.b *= k.b; c.a *= k.a; }
	if (s->modules & M_COLOR_SPEED)
	{
		const float at = s->color_speed_range.y > s->color_speed_range.x ? (speed - s->color_speed_range.x) / (s->color_speed_range.y - s->color_speed_range.x) : 0;
		tint_value(s->tints[T_SPEED], at < 0 ? 0 : at > 1 ? 1 : at, chance(p.seed, 0x102), &k);
		c.r *= k.r; c.g *= k.g; c.b *= k.b; c.a *= k.a;
	}
	uint8_t bytes[4];
	for (int i = 0; i < 4; i++) { const float x = (&c.r)[i]; bytes[i] = (uint8_t)((x < 0 ? 0 : x > 1 ? 1 : x) * 255 + 0.5f); }
	o->color.r = bytes[0]; o->color.g = bytes[1]; o->color.b = bytes[2]; o->color.a = bytes[3];
	o->u = o->v = 0;
	o->u_size = o->v_size = 1;
	if (s->modules & M_SHEET) sheet(s, p, t, o);
}

// En un cuadro, el espejo de la figura es leer su trozo de textura desde el otro lado.
void flip(const ParticleRendererData* d, const Particle& p, Look* o)
{
	if (chance(p.seed, 0x103) < d->flip_u) { o->u += o->u_size; o->u_size = -o->u_size; }
	if (chance(p.seed, 0x104) < d->flip_v) { o->v += o->v_size; o->v_size = -o->v_size; }
}

struct Box { MuseVector3 low, high; };
inline void put(RDynamicVertex* to, const MuseVector3& at, const Look& o, float u, float v, Box* box)
{
	to->position[0] = at.x; to->position[1] = at.y; to->position[2] = at.z;
	to->color = o.color;
	to->uv.x = o.u + u * o.u_size; to->uv.y = o.v + v * o.v_size; to->uv.z = 0; to->uv.w = 1;
	for (int i = 0; i < 3; i++)
	{
		const float x = (&at.x)[i];
		if (x < (&box->low.x)[i]) (&box->low.x)[i] = x;
		if (x > (&box->high.x)[i]) (&box->high.x)[i] = x;
	}
}

void draw(ParticleData* s, ParticleRendererData* d, const View& w)
{
	const bool mesh = d->mode == MODE_MESH;
	if (mesh && !mesh_copy(d)) return;
	const uint32_t corners = mesh ? d->corner_count : 4, links = mesh ? d->index_count : 6, fit = 65535 / corners;
	// Se pide siempre la capacidad entera: el dibujo guarda su copia y así no vuelve a pedir memoria.
	const uint32_t room = s->room < fit ? s->room : fit, skip = s->count > room ? s->count - room : 0;
	const RRenderer handle = muse_renderer_handle(d);
	if (d->mask) render_dynamic_mask(handle, d->mask);
	uint16_t* index = NULL;
	RDynamicVertex* to = handle ? render_dynamic_begin(handle, room * corners, room * links, &index) : NULL;
	if (to == NULL) return;

	Place f;
	place_of(s, &f);
	const MuseVector3 ahead = vec(w.axes[6], w.axes[7], w.axes[8]);
	float base[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };   // RenderAlignment: 0 cámara, 1 mundo, 2 sistema
	if (d->alignment == 2)
	{
		MuseQuaternion q;
		muse_transform_world_pose(s->game_object->transform, NULL, &q);
		turn_of(q, base);
	}
	else if (d->alignment != 1) memcpy(base, w.axes, sizeof(base));

	// Lo opaco sale de cerca a lejos: la imagen es la misma y la GPU descarta lo tapado antes de calcularlo.
	struct Near { float away; uint32_t index; bool operator<(const Near& o) const { return away != o.away ? away < o.away : index < o.index; } };
	enum { SORTED = 1024 };
	static Near order[SORTED];
	const bool sorted = s->count - skip <= SORTED && s->count - skip > 1 && render_material_opaque(muse_material_handle(d->materials[0]));
	if (sorted)
	{
		for (uint32_t i = skip; i < s->count; i++) { const Near n = { dot(to_world(f, s->list[i].position) - w.at, ahead), i }; order[i - skip] = n; }
		std::sort(order, order + (s->count - skip));
	}

	const bool flips = !mesh && (d->flip_u > 0 || d->flip_v > 0), solid_turn = s->rotation_3d || s->spin_speed_axes;
	Box box = { vec(1e30f, 1e30f, 1e30f), vec(-1e30f, -1e30f, -1e30f) };
	uint32_t vertices = 0, indices = 0;
	for (uint32_t i = skip; i < s->count; i++)
	{
		const Particle& p = s->list[sorted ? order[i - skip].index : i];
		Look o;
		look_of(s, f, p, &o);
		if (flips) flip(d, p, &o);
		if (o.color.a == 0 && o.color.r == 0 && o.color.g == 0 && o.color.b == 0) continue;
		if (mesh)
		{
			float r[9];
			turn_of_euler(p.rotation, r);
			for (uint32_t k = 0; k < corners; k++)
			{
				const float* c = d->corners + k * 5;
				put(to + vertices + k, o.at + turn(base, turn(r, (vec(c[0], c[1], c[2]) + d->pivot) * o.size)), o, c[3], c[4], &box);
			}
			for (uint32_t k = 0; k < links; k++) index[indices++] = (uint16_t)(vertices + d->indices[k]);
			vertices += corners;
			continue;
		}
		if (w.width > 0)
		{
			// Los límites de tamaño son fracciones del ancho visible.
			const float wide = w.perspective ? w.width * dot(o.at - w.at, ahead) : w.width, big = fabsf(o.size.x) > fabsf(o.size.y) ? fabsf(o.size.x) : fabsf(o.size.y);
			const float most = d->most_size * wide, least = d->least_size * wide;
			if (big > most && most > 0) o.size = o.size * (most / big); else if (big < least && big > 0) o.size = o.size * (least / big);
		}
		MuseVector3 x, y, middle;                    // lados enteros y centro del cuadro
		if (d->mode == MODE_STRETCH)
		{
			// La cabeza va en la partícula y la cola por detrás. La textura se tumba: su eje u sigue el movimiento.
			const MuseVector3 side = cross(o.way, ahead);
			const float across = length(side);
			if (!(across > 1e-5f)) continue;         // quieta o de punta: no hay hacia dónde estirar
			x = o.way * -(o.size.y * d->length_scale + o.speed * d->velocity_scale);
			y = side * (o.size.x / across);
			middle = o.at + x * (0.5f + d->pivot.x) + y * d->pivot.y;
		}
		else
		{
			float r[9];
			if (solid_turn) turn_of_euler(p.rotation * -1, r);
			else
			{
				// Un giro positivo se ve en el sentido del reloj.
				const float c = cosf(p.rotation.z), n = sinf(p.rotation.z);
				const float flat[9] = { c, -n, 0, n, c, 0, 0, 0, 1 };
				memcpy(r, flat, sizeof(r));
			}
			x = turn(base, turn(r, vec(o.size.x, 0, 0)));
			y = turn(base, turn(r, vec(0, o.size.y, 0)));
			middle = o.at + x * d->pivot.x + y * d->pivot.y + turn(base, turn(r, vec(0, 0, o.size.x * d->pivot.z)));
		}
		put(to + vertices, middle - x * 0.5f - y * 0.5f, o, 0, 0, &box);
		put(to + vertices + 1, middle - x * 0.5f + y * 0.5f, o, 0, 1, &box);
		put(to + vertices + 2, middle + x * 0.5f + y * 0.5f, o, 1, 1, &box);
		put(to + vertices + 3, middle + x * 0.5f - y * 0.5f, o, 1, 0, &box);
		static const uint8_t quad[6] = { 0, 1, 2, 0, 2, 3 };
		for (int k = 0; k < 6; k++) index[indices++] = (uint16_t)(vertices + quad[k]);
		vertices += 4;
	}
	if (vertices == 0) return;
	// sortingFudge acerca o aleja el centro que usa el orden; la caja crece lo mismo para no recortarse antes de tiempo.
	const MuseVector3 shift = ahead * d->fudge, half = (box.high - box.low) * 0.5f;
	d->bounds.m_Center = (box.low + box.high) * 0.5f + shift;
	d->bounds.m_Extents = half + vec(fabsf(shift.x), fabsf(shift.y), fabsf(shift.z));
	render_renderer_bounds(handle, (const RBounds*)&d->bounds);
	render_dynamic_end(handle, vertices, indices);
}
}

void systems_draw(const MuseId* list, uint32_t count)
{
	Views views;
	views.count = 0;
	muse_object_each(MUSE_CLASS_Camera, view_add, &views);
	for (uint32_t i = 0; i < count; i++)
	{
		ParticleData* s = muse_ref<ParticleData>(list[i]);
		if (s == NULL || s->count == 0 || s->game_object == NULL) continue;
		ParticleRendererData* d = (ParticleRendererData*)muse_component_get_native(s->game_object, MUSE_CLASS_ParticleSystemRenderer);
		if (d == NULL || !d->enabled || d->mode == MODE_NONE) continue;
		if (d->materials.count == 0 || d->materials[0] == 0) { muse_warn_once("ParticleSystemRenderer sin material: no se dibuja", s->game_object->name); continue; }
		// Con varias cámaras, los cuadros miran a la primera que ve la capa.
		for (uint32_t k = 0; k < views.count; k++) if (views.list[k].mask >> s->game_object->layer & 1) { draw(s, d, views.list[k]); break; }
	}
}
