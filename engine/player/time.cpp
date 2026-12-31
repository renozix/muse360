// Reloj del juego: UnityEngine.Time y el ritmo de los pasos fijos.
#include "player.h"
#include <math.h>
#include "xsdk/thread.h"

MuseClock muse_clock = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0.02f, 1 / 3.0f, 0.03f, 0, false };

namespace
{
int64_t origin, last, due;
double last_time;                                        // Time.time del fotograma anterior
bool fixed_started;
}

void time_reset()
{
	origin = last = muse_time_us();
	due = 0;
	fixed_started = false;
	MuseClock& c = muse_clock;
	c.frame = c.rendered_frame = 0;
	c.time = c.unscaled_time = c.fixed_time = c.fixed_unscaled_time = c.level_time = c.realtime = last_time = 0;
	c.delta = c.unscaled_delta = c.smooth_delta = 0;
	c.in_fixed_step = false;
}

void time_frame()
{
	MuseClock& c = muse_clock;
	const int64_t now = muse_time_us();
	c.realtime = (now - origin) * 1e-6;
	last_time = c.time;
	if (c.frame++ == 0)
	{
		// El primer fotograma está en el instante 0 y declara 1/50: lo que tardó el arranque no cuenta como tiempo de juego.
		c.unscaled_delta = 0.02f;
		c.delta = c.smooth_delta = 0.02f * c.scale;
	}
	else
	{
		double step = (now - last) * 1e-6;
		if (c.capture_rate > 0) step = 1.0 / c.capture_rate;
		c.unscaled_delta = (float)step;
		c.unscaled_time += step;
		const double cut = (step < c.maximum_delta ? step : c.maximum_delta) * c.scale;
		c.delta = (float)cut;
		c.time += cut;
		c.level_time += cut;
		c.smooth_delta += (c.delta - c.smooth_delta) * 0.2f;
	}
	last = now;
}

bool time_fixed_begin()
{
	MuseClock& c = muse_clock;
	// El primer paso cae en el instante 0; los demás, en múltiplos exactos del intervalo.
	const double next = fixed_started ? c.fixed_time + c.fixed_delta : 0;
	if (next > c.time || c.scale <= 0) return false;
	fixed_started = true;
	c.fixed_time = next;
	const double real = c.unscaled_time - (c.time - next) / c.scale;
	if (real > c.fixed_unscaled_time) c.fixed_unscaled_time = real;
	c.in_fixed_step = true;
	return true;
}

void time_fixed_end() { muse_clock.in_fixed_step = false; }

void time_wait()
{
	// Con sincronía vertical manda la salida de vídeo. El margen evita perder un barrido cuando coinciden las dos esperas.
	const int32_t rate = muse_settings.target_frame_rate;
	if (rate <= 0 || muse_settings.vsync > 0) { due = 0; return; }
	const int64_t period = 1000000 / rate, now = muse_time_us();
	if (due == 0 || now - due > period) { due = now + period; return; }
	if (due - now >= 2000) xsdk_thread_sleep((uint32_t)((due - now) / 1000 - 1));
	due += period;
}

// ---- Llamadas internas
static inline bool fixed() { return muse_clock.in_fixed_step; }
static inline float fixed_unscaled_delta() { return muse_clock.scale > 0 ? muse_clock.fixed_delta / muse_clock.scale : muse_clock.fixed_delta; }
float muse_Time_get_time() { return (float)(fixed() ? muse_clock.fixed_time : muse_clock.time); }
float muse_Time_get_deltaTime() { return fixed() ? muse_clock.fixed_delta : muse_clock.delta; }
float muse_Time_get_unscaledTime() { return (float)(fixed() ? muse_clock.fixed_unscaled_time : muse_clock.unscaled_time); }
float muse_Time_get_unscaledDeltaTime() { return fixed() ? fixed_unscaled_delta() : muse_clock.unscaled_delta; }
float muse_Time_get_fixedTime() { return (float)muse_clock.fixed_time; }
float muse_Time_get_fixedUnscaledTime() { return (float)muse_clock.fixed_unscaled_time; }
float muse_Time_get_fixedUnscaledDeltaTime() { return fixed_unscaled_delta(); }
float muse_Time_get_fixedDeltaTime() { return muse_clock.fixed_delta; }
float muse_Time_get_smoothDeltaTime() { return muse_clock.smooth_delta; }
float muse_Time_get_maximumDeltaTime() { return muse_clock.maximum_delta; }
float muse_Time_get_maximumParticleDeltaTime() { return muse_clock.maximum_particle_delta; }
float muse_Time_get_timeScale() { return muse_clock.scale; }
int32_t muse_Time_get_frameCount() { return (int32_t)muse_clock.frame; }
float muse_Time_get_realtimeSinceStartup() { return (float)((muse_time_us() - origin) * 1e-6); }

void muse_Time_set_timeScale(float value)
{
	ONLY_MAIN();
	if (!(value >= 0 && value <= 100)) { muse_warn_once("Time.timeScale", "fuera de 0 a 100: no se cambia"); return; }
	muse_clock.scale = value;
}
void muse_Time_set_fixedDeltaTime(float value)
{
	ONLY_MAIN();
	if (isnan(value)) return;
	muse_clock.fixed_delta = value < 0.0001f ? 0.0001f : value > 10 ? 10 : value;
}
