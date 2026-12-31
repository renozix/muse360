// Colisionadores y rayos. Los datos solo traen cajas y esferas 3D, sin cuerpos, sin disparadores y sin material: no hay
// nada que simular, así que MUSE_PHASE_FIXED_PHYSICS queda vacía. El único rayo que lanza el código del juego es una consulta
// suelta al pulsar; por eso se recorren las cajas publicadas y no hay árbol ni lista propia.
#include "muse_media.h"
#include "muse_player.h"
#include "muse_icalls.gen.h"
#include <math.h>

namespace
{
enum { CLASS_COLLIDER = 56, CLASS_SPHERE = 135 };
struct SphereCollider : MuseCollider { float radius; MuseVector3 center; };
enum { TRIGGERS_GLOBAL, TRIGGERS_IGNORE, TRIGGERS_COLLIDE };           // QueryTriggerInteraction
bool hit_triggers = true;                                              // Physics.queriesHitTriggers

inline float dot(const MuseVector3& a, const MuseVector3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

struct Query { MuseVector3 origin, direction; float distance; uint32_t mask; bool triggers; };
struct Hit { float distance; MuseVector3 normal; };

// La caja sigue la posición, el giro y el valor absoluto de lossyScale, sin inclinación aunque la jerarquía la tenga.
bool cast(const MuseBoxCollider* c, const Query& q, Hit* hit)
{
	MuseTransform* t = c->game_object->transform;
	const MuseMatrix4x4* m = muse_transform_world(t);
	MuseQuaternion turn;
	muse_transform_world_pose(t, NULL, &turn);
	MuseVector3 center;
	muse_matrix_point(m, &c->center, &center);
	const MuseVector3 to = { center.x - q.origin.x, center.y - q.origin.y, center.z - q.origin.z };
	float enter = -INFINITY, leave = INFINITY;
	for (int i = 0; i < 3; i++)
	{
		const MuseVector3 unit = { i == 0 ? 1.0f : 0.0f, i == 1 ? 1.0f : 0.0f, i == 2 ? 1.0f : 0.0f };
		MuseVector3 axis;
		muse_quaternion_rotate(&turn, &unit, &axis);
		const float* column = &m->m00 + i * 4;
		const float scale = axis.x * column[0] + axis.y * column[1] + axis.z * column[2];
		const float half = fabsf(scale * (&c->size.x)[i]) * 0.5f, middle = dot(axis, to), speed = dot(axis, q.direction);
		if (fabsf(speed) < 1e-8f) { if (fabsf(middle) > half) return false; continue; }
		const float side = speed > 0 ? half : -half, in = (middle - side) / speed, out = (middle + side) / speed;
		if (in > enter)
		{
			enter = in;
			const float sign = speed > 0 ? -1.0f : 1.0f;
			hit->normal.x = axis.x * sign; hit->normal.y = axis.y * sign; hit->normal.z = axis.z * sign;
		}
		if (out < leave) leave = out;
	}
	hit->distance = enter;
	return enter <= leave && enter >= 0 && enter <= q.distance;       // con el origen dentro no hay impacto
}

// El radio crece con el mayor de los tres ejes de la escala.
bool cast(const SphereCollider* c, const Query& q, Hit* hit)
{
	const MuseMatrix4x4* m = muse_transform_world(c->game_object->transform);
	MuseVector3 center;
	muse_matrix_point(m, &c->center, &center);
	float scale = 0;
	for (int i = 0; i < 3; i++) { const float* k = &m->m00 + i * 4; scale = fmaxf(scale, sqrtf(k[0] * k[0] + k[1] * k[1] + k[2] * k[2])); }
	const float radius = fabsf(c->radius) * scale;
	const MuseVector3 to = { center.x - q.origin.x, center.y - q.origin.y, center.z - q.origin.z };
	const float along = dot(to, q.direction), inside = radius * radius - (dot(to, to) - along * along);
	if (inside < 0 || radius <= 0) return false;
	hit->distance = along - sqrtf(inside);
	if (hit->distance < 0 || hit->distance > q.distance) return false;
	hit->normal.x = (q.direction.x * hit->distance - to.x) / radius;
	hit->normal.y = (q.direction.y * hit->distance - to.y) / radius;
	hit->normal.z = (q.direction.z * hit->distance - to.z) / radius;
	return true;
}

struct Scan { const Query* query; bool (*found)(Scan* scan, const MuseCollider* box, const Hit& hit); MuseRaycastHit* hits; uint32_t count, limit; };

bool look(MuseObject* object, void* user)
{
	Scan* s = (Scan*)user;
	const MuseCollider* c = (const MuseCollider*)object;
	const MuseGameObject* go = c->game_object;
	if (!c->enabled || go == NULL || !go->active_in_hierarchy || !(s->query->mask >> (go->layer & 31) & 1) || (c->trigger && !s->query->triggers)) return true;
	Hit hit;
	const bool touched = object->type->class_id == CLASS_SPHERE ? cast((const SphereCollider*)c, *s->query, &hit) : cast((const MuseBoxCollider*)c, *s->query, &hit);
	return !touched || s->found(s, c, hit);
}

void describe(const Query& q, const MuseCollider* c, const Hit& hit, MuseRaycastHit* out)
{
	memset((void*)out, 0, sizeof(*out));
	out->m_Point.x = q.origin.x + q.direction.x * hit.distance;
	out->m_Point.y = q.origin.y + q.direction.y * hit.distance;
	out->m_Point.z = q.origin.z + q.direction.z * hit.distance;
	out->m_Normal = hit.normal;
	out->m_FaceID = 0xFFFFFFFFu;                                       // triangleIndex solo vale en una malla
	out->m_Distance = hit.distance;
	out->m_Collider = c->id;
}

bool any(Scan* s, const MuseCollider*, const Hit&) { s->count = 1; return false; }
bool nearest(Scan* s, const MuseCollider* c, const Hit& hit)
{
	if (s->count == 0 || hit.distance < s->hits->m_Distance) describe(*s->query, c, hit, s->hits);
	s->count = 1;
	return true;
}
bool every(Scan* s, const MuseCollider* c, const Hit& hit)
{
	if (s->count < s->limit) describe(*s->query, c, hit, &s->hits[s->count]);
	s->count++;
	return s->hits == NULL || s->count < s->limit;
}

Query query_of(const MuseRay* ray, float distance, int32_t mask, int32_t triggers)
{
	const Query q = { ray->m_Origin, ray->m_Direction, distance, (uint32_t)mask, triggers == TRIGGERS_COLLIDE || (triggers == TRIGGERS_GLOBAL && hit_triggers) };
	return q;                                                          // la dirección ya llega unitaria: la normaliza el C#
}
uint32_t scan(const Query& q, bool (*found)(Scan*, const MuseCollider*, const Hit&), MuseRaycastHit* hits, uint32_t limit)
{
	Scan s = { &q, found, hits, 0, limit };
	muse_object_each(MUSE_CLASS_BoxCollider, look, &s);
	// Cada clase se recorre aparte: si la primera ya llenó lo que se pedía, no hace falta la segunda.
	const bool full = found == any ? s.count != 0 : found == every && hits != NULL && s.count >= limit;
	if (!full) muse_object_each(CLASS_SPHERE, look, &s);
	return s.count;
}

// ---- Tipos
void construct(MuseObject* o)
{
	MuseBoxCollider* c = (MuseBoxCollider*)o;
	c->enabled = true;
	c->size.x = c->size.y = c->size.z = 1;
}
bool read(MuseObject* o, MuseReader* r)
{
	MuseBoxCollider* c = (MuseBoxCollider*)o;
	muse_component_read(c, r);
	c->material = muse_read_reference(r);
	c->trigger = muse_read_bool(r);
	c->enabled = muse_read_bool(r);
	muse_read_align(r);
	muse_read_floats(r, &c->size.x, 3);
	muse_read_floats(r, &c->center.x, 3);
	return muse_read_done(r);
}
void clone(MuseObject* to, const MuseObject* from, const MuseRemap* remap)
{
	MuseBoxCollider* a = (MuseBoxCollider*)to;
	const MuseBoxCollider* b = (const MuseBoxCollider*)from;
	a->enabled = b->enabled; a->trigger = b->trigger; a->size = b->size; a->center = b->center;
	a->material = muse_remap(remap, b->material);
}
void visit(MuseObject* o, MuseVisitor* v) { muse_visit(v, ((MuseCollider*)o)->material); }
void construct_sphere(MuseObject* o) { SphereCollider* c = (SphereCollider*)o; c->enabled = true; c->radius = 0.5f; }
bool read_sphere(MuseObject* o, MuseReader* r)
{
	SphereCollider* c = (SphereCollider*)o;
	muse_component_read(c, r);
	c->material = muse_read_reference(r);
	c->trigger = muse_read_bool(r);
	c->enabled = muse_read_bool(r);
	muse_read_align(r);
	c->radius = muse_read_f32(r);
	muse_read_floats(r, &c->center.x, 3);
	return muse_read_done(r);
}
void clone_sphere(MuseObject* to, const MuseObject* from, const MuseRemap* remap)
{
	SphereCollider* a = (SphereCollider*)to;
	const SphereCollider* b = (const SphereCollider*)from;
	a->enabled = b->enabled; a->trigger = b->trigger; a->radius = b->radius; a->center = b->center;
	a->material = muse_remap(remap, b->material);
}

MuseTypeInfo collider = { CLASS_COLLIDER, "Collider", NULL, sizeof(MuseCollider), MUSE_TYPE_ABSTRACT | MUSE_TYPE_COMPONENT, "UnityEngine.PhysicsModule", "UnityEngine", 0, NULL, NULL, NULL, NULL, NULL, NULL, NULL };
MuseTypeInfo box = { MUSE_CLASS_BoxCollider, "BoxCollider", &collider, sizeof(MuseBoxCollider), MUSE_TYPE_COMPONENT, "UnityEngine.PhysicsModule", "UnityEngine", 0x4de1918a2fb05ab1ull, construct, read, NULL, clone, NULL, visit, NULL };
MuseTypeInfo sphere = { CLASS_SPHERE, "SphereCollider", &collider, sizeof(SphereCollider), MUSE_TYPE_COMPONENT, "UnityEngine.PhysicsModule", "UnityEngine", 0x15d66722982945caull, construct_sphere, read_sphere, NULL, clone_sphere, NULL, visit, NULL };

bool init()
{
	collider.base = muse_type_by_id(MUSE_CLASS_Component);
	muse_type_register(&collider);
	muse_type_register(&box);
	muse_type_register(&sphere);
	return true;
}
bool settings()
{
	MuseReader r;
	memset((void*)&r, 0, sizeof(r));
	if (muse_settings_read(MUSE_CLASS_PhysicsManager, &r) == NULL) return true;   // sin datos: el valor de Unity
	muse_read_bytes(&r, 12 + 12 + 12 + 8 + 1);                         // gravedad, material, tres umbrales, dos cuentas, caras traseras
	const bool value = muse_read_bool(&r);
	if (!r.failed) hit_triggers = value;
	return !r.failed;
}
}
const MuseModule muse_module_physics = { "physics", init, settings, NULL, NULL, NULL };

// ---- Llamadas internas. Hay una sola escena de física: su identificador no elige nada.
void muse_Physics_get_defaultPhysicsScene_Injected(MusePhysicsScene* ret) { ret->m_Handle = 0; }
bool muse_PhysicsScene_Internal_RaycastTest_Injected(MusePhysicsScene*, MuseRay* ray, float maxDistance, int32_t layerMask, int32_t triggers)
{
	return scan(query_of(ray, maxDistance, layerMask, triggers), any, NULL, 0) != 0;
}
bool muse_PhysicsScene_Internal_Raycast_Injected(MusePhysicsScene*, MuseRay* ray, float maxDistance, MuseRaycastHit* hit, int32_t layerMask, int32_t triggers)
{
	return scan(query_of(ray, maxDistance, layerMask, triggers), nearest, hit, 1) != 0;
}
int32_t muse_PhysicsScene_Internal_RaycastNonAlloc_Injected(MusePhysicsScene*, MuseRay* ray, Il2CppArray* hits, float maxDistance, int32_t mask, int32_t triggers)
{
	const uint32_t limit = hits ? (uint32_t)il2cpp_array_length(hits) : 0;
	return limit ? (int32_t)scan(query_of(ray, maxDistance, mask, triggers), every, muse_items<MuseRaycastHit>(hits), limit) : 0;
}
Il2CppArray* muse_Physics_Internal_RaycastAll_Injected(MusePhysicsScene*, MuseRay* ray, float maxDistance, int32_t mask, int32_t triggers)
{
	static Il2CppClass* element;
	if (element == NULL) element = il2cpp_class_from_name(il2cpp_class_get_image(muse_type_class(&collider)), "UnityEngine", "RaycastHit");
	const Query q = query_of(ray, maxDistance, mask, triggers);
	const uint32_t n = scan(q, every, NULL, 0);
	Il2CppArray* a = il2cpp_array_new(element, n);
	if (n) scan(q, every, muse_items<MuseRaycastHit>(a), n);
	return a;
}
// Solo una malla tiene coordenadas de textura y no hay colisionadores de malla.
void muse_RaycastHit_CalculateRaycastTexCoord_Injected(Il2CppObject*, MuseVector2*, MuseVector3*, uint32_t, int32_t, MuseVector2* ret) { ret->x = ret->y = 0; }

// Física 2D: los datos no traen ningún colisionador, así que ninguna consulta encuentra nada.
bool muse_Physics2D_get_queriesHitTriggers() { return true; }
void muse_ContactFilter2D_CheckConsistency_Injected(MuseContactFilter2D*) {}
void muse_PhysicsScene2D_Raycast_Internal_Injected(MusePhysicsScene2D*, MuseVector2*, MuseVector2*, float, MuseContactFilter2D*, MuseRaycastHit2D* ret) { memset((void*)ret, 0, sizeof(*ret)); }
Il2CppArray* muse_Physics2D_GetRayIntersectionAll_Internal_Injected(MusePhysicsScene2D*, MuseVector3*, MuseVector3*, float, int32_t)
{
	return il2cpp_array_new(il2cpp_class_from_name(il2cpp_assembly_get_image(il2cpp_domain_assembly_open(il2cpp_domain_get(), "UnityEngine.Physics2DModule")), "UnityEngine", "RaycastHit2D"), 0);
}

bool muse_Collider_get_enabled(Il2CppObject* self) { return muse_self<MuseCollider>(self)->enabled; }
void muse_Collider_set_enabled(Il2CppObject* self, bool value) { muse_self<MuseCollider>(self)->enabled = value; }
void muse_BoxCollider_get_size_Injected(Il2CppObject* self, MuseVector3* ret) { *ret = muse_self<MuseBoxCollider>(self)->size; }
void muse_BoxCollider_set_size_Injected(Il2CppObject* self, MuseVector3* value) { muse_self<MuseBoxCollider>(self)->size = *value; }
// Sin la clase Rigidbody no puede haber ninguno; RaycastHit.transform pregunta por él antes de dar el del colisionador.
Il2CppObject* muse_Collider_get_attachedRigidbody(Il2CppObject* self) { muse_self<MuseCollider>(self); return NULL; }
