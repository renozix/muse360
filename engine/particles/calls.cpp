// Llamadas internas de ParticleSystem. Los módulos de C# son estructuras que solo llevan el sistema dentro.
#include "particles.h"
#include "muse_player.h"

namespace
{
typedef MuseParticleSystem_MinMaxCurve ManagedCurve;
typedef MuseParticleSystem_MinMaxGradient ManagedTint;
typedef MuseParticleSystem_Particle ManagedParticle;

ParticleData* self_of(Il2CppObject* o) { return muse_self<ParticleData>(o); }
template<class T> ParticleData* self_of(T* module) { return muse_self<ParticleData>(module->m_ParticleSystem); }

// La vista de C# reparte los números según el modo: una constante o el multiplicador de la curva son el mismo campo nativo.
Curve curve_of(const ManagedCurve& m)                // apunta a lo gestionado: solo para copiarla
{
	const bool curves = m.m_Mode == CURVE_ONE || m.m_Mode == CURVE_TWO;
	const Curve c = { m.m_Mode, curves ? m.m_CurveMultiplier : m.m_ConstantMax, m.m_ConstantMin, curves && m.m_CurveMax ? muse_curve_native(m.m_CurveMax) : NULL, m.m_Mode == CURVE_TWO && m.m_CurveMin ? muse_curve_native(m.m_CurveMin) : NULL };
	return c;
}
void curve_set(Curve* to, const ManagedCurve& m) { curve_assign(to, curve_of(m)); }
Il2CppObject* managed_keys(const MuseCurve* c)
{
	static Il2CppClass* klass = il2cpp_class_from_name(il2cpp_assembly_get_image(il2cpp_domain_assembly_open(il2cpp_domain_get(), "UnityEngine.CoreModule")), "UnityEngine", "AnimationCurve");
	if (c == NULL || klass == NULL) return NULL;
	Il2CppObject* o = muse_value_read(klass, NULL);
	MuseCurve* to = muse_curve_native(o);
	to->keys.resize(c->keys.count, MUSE_MEM_MISC);
	if (c->keys.count) memcpy(to->keys.data, c->keys.data, c->keys.count * sizeof(MuseCurveKey));
	to->pre_wrap = c->pre_wrap;
	to->post_wrap = c->post_wrap;
	to->rotation_order = c->rotation_order;
	return o;
}
void curve_get(const Curve& c, ManagedCurve* m)
{
	m->m_Mode = c.mode;
	m->m_CurveMultiplier = m->m_ConstantMax = c.scalar;
	m->m_ConstantMin = c.least;
	il2cpp_gc_wbarrier_set_field(NULL, (void**)&m->m_CurveMin, managed_keys(c.low));
	il2cpp_gc_wbarrier_set_field(NULL, (void**)&m->m_CurveMax, managed_keys(c.high));
}
void tint_set(Tint* to, const ManagedTint& m)
{
	const bool one = m.m_Mode == TINT_GRADIENT || m.m_Mode == TINT_RANDOM || m.m_Mode == TINT_TWO;
	Tint t = { m.m_Mode, m.m_ColorMax, m.m_ColorMin, NULL, NULL };
	if (one && m.m_GradientMax) t.gradient = (MuseGradient*)muse_get<muse_fields::Gradient_m_Ptr>(m.m_GradientMax);
	if (m.m_Mode == TINT_TWO && m.m_GradientMin) t.gradient_low = (MuseGradient*)muse_get<muse_fields::Gradient_m_Ptr>(m.m_GradientMin);
	tint_assign(to, t);
}
Burst* burst_at(ParticleData* s, int32_t index)
{
	if (index < 0 || (uint32_t)index >= s->burst_count) muse_throw("System", "IndexOutOfRangeException", "index");
	return &s->bursts[index];
}

template<class F> void each(ParticleData* s, bool children, const F& f)
{
	f(s);
	if (!children || s->game_object == NULL) return;
	struct Walk
	{
		static void down(MuseTransform* t, const F& f)
		{
			for (uint32_t i = 0; i < t->children.count; i++)
			{
				MuseTransform* c = t->children[i];
				if (c->game_object) if (MuseComponent* p = muse_component_get_native(c->game_object, MUSE_CLASS_ParticleSystem)) f((ParticleData*)p);
				down(c, f);
			}
		}
	};
	Walk::down(s->game_object->transform, f);
}
}

// ---- ParticleSystem
void muse_ParticleSystem_Play(Il2CppObject* self, bool withChildren) { each(self_of(self), withChildren, [](ParticleData* s) { system_play(s); }); }
void muse_ParticleSystem_Pause(Il2CppObject* self, bool withChildren) { each(self_of(self), withChildren, [](ParticleData* s) { s->paused = system_alive(s); }); }
void muse_ParticleSystem_Stop(Il2CppObject* self, bool withChildren, int32_t stopBehavior) { each(self_of(self), withChildren, [=](ParticleData* s) { s->paused = false; system_stop(s, stopBehavior == 0); }); }
void muse_ParticleSystem_Clear(Il2CppObject* self, bool withChildren) { each(self_of(self), withChildren, [](ParticleData* s) { s->count = 0; }); }
bool muse_ParticleSystem_IsAlive(Il2CppObject* self, bool withChildren)
{
	bool alive = false;
	each(self_of(self), withChildren, [&](ParticleData* s) { alive = alive || system_alive(s); });
	return alive;
}
void muse_ParticleSystem_Simulate(Il2CppObject* self, float t, bool withChildren, bool restart, bool fixedTimeStep)
{
	each(self_of(self), withChildren, [=](ParticleData* s)
	{
		if (restart) system_stop(s, true);
		s->paused = false;
		if (!system_alive(s)) system_play(s);
		system_simulate(s, t, fixedTimeStep ? muse_clock.fixed_delta : muse_clock.maximum_particle_delta);
		s->paused = system_alive(s);
	});
}
void muse_ParticleSystem_Emit_Internal(Il2CppObject* self, int32_t count) { ParticleData* s = self_of(self); if (count > 0) system_emit(s, count); }
bool muse_ParticleSystem_get_isPaused(Il2CppObject* self) { return self_of(self)->paused; }
bool muse_ParticleSystem_get_isPlaying(Il2CppObject* self) { const ParticleData* s = self_of(self); return !s->paused && system_alive(s); }
bool muse_ParticleSystem_get_isStopped(Il2CppObject* self) { const ParticleData* s = self_of(self); return !s->paused && !system_alive(s); }
bool muse_ParticleSystem_get_isEmitting(Il2CppObject* self) { const ParticleData* s = self_of(self); return !s->paused && s->running; }
int32_t muse_ParticleSystem_get_particleCount(Il2CppObject* self) { return self_of(self)->count; }
uint32_t muse_ParticleSystem_get_randomSeed(Il2CppObject* self) { return self_of(self)->seed; }
void muse_ParticleSystem_set_randomSeed(Il2CppObject* self, uint32_t value) { self_of(self)->seed = value; }
bool muse_ParticleSystem_get_useAutoRandomSeed(Il2CppObject* self) { return self_of(self)->auto_seed; }
void muse_ParticleSystem_set_useAutoRandomSeed(Il2CppObject* self, bool value) { self_of(self)->auto_seed = value; }
float muse_ParticleSystem_get_time(Il2CppObject* self) { return self_of(self)->time; }
void muse_ParticleSystem_set_time(Il2CppObject* self, float value)
{
	ParticleData* s = self_of(self);
	if (!(value > 0)) value = 0;
	s->time = value < s->duration ? value : s->looping ? __builtin_fmodf(value, s->duration) : s->duration;
}

int32_t muse_ParticleSystem_GetParticles(Il2CppObject* self, Il2CppArray* particles, int32_t size, int32_t offset)
{
	const ParticleData* s = self_of(self);
	if (particles == NULL) muse_throw_null("particles");
	const int32_t length = (int32_t)il2cpp_array_length(particles);
	if (offset < 0 || offset > length) muse_throw_argument("offset");
	if (size < 0 || size > length - offset) size = length - offset;
	const int32_t n = (int32_t)s->count < size ? (int32_t)s->count : size;
	ManagedParticle* to = muse_items<ManagedParticle>(particles) + offset;
	for (int32_t i = 0; i < n; i++, to++)
	{
		const Particle& p = s->list[i];
		memset((void*)to, 0, sizeof(*to));
		to->m_Position = p.position;
		to->m_Velocity = to->m_InitialVelocity = p.velocity;
		to->m_AnimatedVelocity = p.animated;
		to->m_AxisOfRotation = vec(0, 0, 1);
		to->m_Rotation = p.rotation;
		to->m_StartSize = p.size;
		to->m_StartColor = p.color;
		to->m_RandomSeed = p.seed;
		to->m_Lifetime = p.left;
		to->m_StartLifetime = p.life;
		to->m_Flags = (s->size_3d ? 1 : 0) | (s->rotation_3d ? 2 : 0);
	}
	return n;
}
void muse_ParticleSystem_SetParticles(Il2CppObject* self, Il2CppArray* particles, int32_t size, int32_t offset)
{
	ParticleData* s = self_of(self);
	const int32_t length = particles ? (int32_t)il2cpp_array_length(particles) : 0;
	if (offset < 0 || offset > length) muse_throw_argument("offset");
	if (size < 0 || size > length - offset) size = length - offset;
	if (size > s->max_particles) size = s->max_particles > 0 ? s->max_particles : 0;
	system_room(s, size);
	const ManagedParticle* from = particles ? muse_items<ManagedParticle>(particles) + offset : NULL;
	s->count = 0;
	for (int32_t i = 0; i < size; i++, from++)
	{
		if (!(from->m_Lifetime > 0) || !(from->m_StartLifetime > 0)) continue;
		Particle& p = s->list[s->count++];
		p.position = from->m_Position;
		p.velocity = from->m_Velocity;
		p.animated = from->m_AnimatedVelocity;
		p.rotation = from->m_Rotation;
		p.size = from->m_StartSize;
		p.color = from->m_StartColor;
		p.seed = from->m_RandomSeed;
		p.left = from->m_Lifetime;
		p.life = from->m_StartLifetime;
	}
}

// ---- Módulos
float muse_ParticleSystem_MainModule_get_duration_Injected(MuseParticleSystem_MainModule* _unity_self) { return self_of(_unity_self)->duration; }
bool muse_ParticleSystem_MainModule_get_loop_Injected(MuseParticleSystem_MainModule* _unity_self) { return self_of(_unity_self)->looping; }
int32_t muse_ParticleSystem_MainModule_get_maxParticles_Injected(MuseParticleSystem_MainModule* _unity_self) { return self_of(_unity_self)->max_particles; }
void muse_ParticleSystem_MainModule_get_startDelay_Injected(MuseParticleSystem_MainModule* _unity_self, MuseParticleSystem_MinMaxCurve* ret) { curve_get(self_of(_unity_self)->curves[C_DELAY], ret); }
void muse_ParticleSystem_MainModule_get_startLifetime_Injected(MuseParticleSystem_MainModule* _unity_self, MuseParticleSystem_MinMaxCurve* ret) { curve_get(self_of(_unity_self)->curves[C_LIFETIME], ret); }
void muse_ParticleSystem_MainModule_set_startColor_Injected(MuseParticleSystem_MainModule* _unity_self, MuseParticleSystem_MinMaxGradient* value) { tint_set(&self_of(_unity_self)->tints[T_START], *value); }
void muse_ParticleSystem_MainModule_set_startSize_Injected(MuseParticleSystem_MainModule* _unity_self, MuseParticleSystem_MinMaxCurve* value) { curve_set(&self_of(_unity_self)->curves[C_SIZE], *value); }

void muse_ParticleSystem_EmissionModule_set_enabled_Injected(MuseParticleSystem_EmissionModule* _unity_self, bool value)
{
	ParticleData* s = self_of(_unity_self);
	s->modules = value ? s->modules | M_EMISSION : s->modules & ~(uint32_t)M_EMISSION;
	if (s->running) system_reserve(s);
}
void muse_ParticleSystem_EmissionModule_get_rateOverTime_Injected(MuseParticleSystem_EmissionModule* _unity_self, MuseParticleSystem_MinMaxCurve* ret) { curve_get(self_of(_unity_self)->curves[C_RATE], ret); }
void muse_ParticleSystem_EmissionModule_set_rateOverTime_Injected(MuseParticleSystem_EmissionModule* _unity_self, MuseParticleSystem_MinMaxCurve* value)
{
	ParticleData* s = self_of(_unity_self);
	curve_set(&s->curves[C_RATE], *value);
	if (s->running) system_reserve(s);
}
// C# guarda la probabilidad al revés para que una ráfaga a cero salga siempre.
void muse_ParticleSystem_EmissionModule_GetBurst_Injected(MuseParticleSystem_EmissionModule* _unity_self, int32_t index, MuseParticleSystem_Burst* ret)
{
	const Burst* b = burst_at(self_of(_unity_self), index);
	ret->m_Time = b->time;
	curve_get(b->count, &ret->m_Count);
	ret->m_RepeatCount = b->cycles;
	ret->m_RepeatInterval = b->interval;
	ret->m_InvProbability = 1 - b->probability;
}
void muse_ParticleSystem_EmissionModule_SetBurst_Injected(MuseParticleSystem_EmissionModule* _unity_self, int32_t index, MuseParticleSystem_Burst* burst)
{
	ParticleData* s = self_of(_unity_self);
	Burst* b = burst_at(s, index);
	b->time = burst->m_Time;
	curve_set(&b->count, burst->m_Count);
	b->cycles = burst->m_RepeatCount;
	b->interval = burst->m_RepeatInterval;
	b->probability = 1 - burst->m_InvProbability;
	if (s->running) system_reserve(s);
}
void muse_ParticleSystem_ColorOverLifetimeModule_set_color_Injected(MuseParticleSystem_ColorOverLifetimeModule* _unity_self, MuseParticleSystem_MinMaxGradient* value) { tint_set(&self_of(_unity_self)->tints[T_LIFE], *value); }
void muse_ParticleSystem_VelocityOverLifetimeModule_set_zMultiplier_Injected(MuseParticleSystem_VelocityOverLifetimeModule* _unity_self, float value) { self_of(_unity_self)->curves[C_VELOCITY + 2].scalar = value; }

int32_t muse_ParticleSystemRenderer_get_renderMode(Il2CppObject* self) { return muse_self<ParticleRendererData>(self)->mode; }
void muse_ParticleSystemRenderer_set_renderMode(Il2CppObject* self, int32_t value) { muse_self<ParticleRendererData>(self)->mode = value; }
Il2CppObject* muse_ParticleSystemRenderer_get_mesh(Il2CppObject* self) { return muse_managed_id(muse_self<ParticleRendererData>(self)->mesh); }
void muse_ParticleSystemRenderer_set_mesh(Il2CppObject* self, Il2CppObject* value) { muse_self<ParticleRendererData>(self)->mesh = muse_id(muse_argument<MuseObject>(value)); }
int32_t muse_ParticleSystemRenderer_GetMeshes(Il2CppObject* self, Il2CppArray* meshes)
{
	const ParticleRendererData* d = muse_self<ParticleRendererData>(self);
	if (meshes == NULL) muse_throw_null("meshes");
	if (muse_ref<MuseObject>(d->mesh) == NULL || il2cpp_array_length(meshes) == 0) return 0;
	il2cpp_gc_wbarrier_set_field((Il2CppObject*)meshes, (void**)&muse_items<Il2CppObject*>(meshes)[0], muse_managed_id(d->mesh));
	return 1;
}

// Los tres únicos números de un sistema que animan los clips de los datos, y el interruptor de la emisión. Hay otro con el nombre antiguo del
// ritmo (EmissionModule.rate.scalar) que Unity 2019 ya no enlaza: se devuelve como desconocido.
bool muse_particle_property(MuseId system, uint32_t attribute, float* value, bool write)
{
	ParticleData* s = muse_ref<ParticleData>(system);
	if (s == NULL || s->type->class_id != MUSE_CLASS_ParticleSystem) return false;
	if (attribute == 0x40CA81B5u)                    // EmissionModule.enabled
	{
		const bool on = (s->modules & M_EMISSION) != 0, want = *value > 0.001f || *value < -0.001f;
		if (!write) *value = on;
		else if (want != on) { s->modules ^= M_EMISSION; if (s->running) system_reserve(s); }
		return true;
	}
	float* at;
	switch (attribute)
	{
	case 0xABDF1C6Fu: at = &s->curves[C_RATE].scalar; break;                      // EmissionModule.rateOverTime.scalar
	case 0x5EBD2DF6u: at = &s->curves[C_RATE_DISTANCE].scalar; break;             // EmissionModule.rateOverDistance.scalar
	case 0x77A0EDE1u: at = &s->tints[T_START].high.a; break;                      // InitialModule.startColor.maxColor.a
	default: return false;
	}
	if (!write) { *value = *at; return true; }
	*at = *value;
	if (s->running) system_reserve(s);
	return true;
}
