// GetOutputData y GetSpectrumData, de la mezcla o de una fuente.
// Suposición: el espectro da la amplitud de cada banda dividida por la suma de la ventana, así que una senoide a plena escala
// centrada en su banda da 1. La documentación de Unity no fija la escala y no hay con qué contrastarla.
#include "audio.h"
#include <math.h>

namespace
{
float* turn;                                                // cosenos y senos del tamaño máximo
float *real, *imaginary, *samples;

double window_at(int32_t kind, double x)                    // FFTWindow, x de 0 a 1
{
	const double a = 6.283185307179586 * x;
	switch (kind)
	{
	case 1: return x < 0.5 ? 2 * x : 2 - 2 * x;
	case 2: return 0.54 - 0.46 * cos(a);
	case 3: return 0.5 * (1 - cos(a));
	case 4: return 0.42 - 0.5 * cos(a) + 0.08 * cos(2 * a);
	case 5: return 0.35875 - 0.48829 * cos(a) + 0.14128 * cos(2 * a) - 0.01168 * cos(3 * a);
	default: return 1;
	}
}
// n reales en samples; deja en to las n / 2 primeras amplitudes. Va por una transformada compleja de la mitad.
void spectrum(uint32_t n, float scale, float* to)
{
	const uint32_t m = n / 2, stride = TAP_FRAMES / n;
	uint32_t j = 0;
	for (uint32_t i = 0; i < m; i++)
	{
		real[j] = samples[2 * i]; imaginary[j] = samples[2 * i + 1];
		uint32_t bit = m >> 1;
		while (bit && (j & bit)) { j ^= bit; bit >>= 1; }
		j |= bit;
	}
	for (uint32_t half = 1; half < m; half *= 2)
		for (uint32_t k = 0, step = TAP_FRAMES / (2 * half); k < half; k++)
		{
			const float c = turn[2 * k * step], s = -turn[2 * k * step + 1];
			for (uint32_t a = k; a < m; a += 2 * half)
			{
				const uint32_t b = a + half;
				const float x = real[b] * c - imaginary[b] * s, y = real[b] * s + imaginary[b] * c;
				real[b] = real[a] - x; imaginary[b] = imaginary[a] - y; real[a] += x; imaginary[a] += y;
			}
		}
	for (uint32_t k = 0; k < m; k++)
	{
		const uint32_t q = (m - k) % m;
		const float er = 0.5f * (real[k] + real[q]), ei = 0.5f * (imaginary[k] - imaginary[q]), pr = 0.5f * (imaginary[k] + imaginary[q]), pi = 0.5f * (real[q] - real[k]);
		const float c = turn[2 * k * stride], s = -turn[2 * k * stride + 1], x = er + pr * c - pi * s, y = ei + pr * s + pi * c;
		to[k] = sqrtf(x * x + y * y) * (k ? scale : 0.5f * scale);
	}
}
void prepare()
{
	if (turn) return;
	turn = (float*)muse_alloc(TAP_FRAMES * 2 * sizeof(float), MUSE_MEM_AUDIO);
	real = (float*)muse_alloc(TAP_FRAMES * 2 * sizeof(float), MUSE_MEM_AUDIO);
	imaginary = real + TAP_FRAMES / 2; samples = real + TAP_FRAMES;
	for (uint32_t i = 0; i < TAP_FRAMES; i++) { const double a = 6.283185307179586 * i / TAP_FRAMES; turn[2 * i] = (float)cos(a); turn[2 * i + 1] = (float)sin(a); }
}

void output_data(int32_t tap, Il2CppArray* to, int32_t channel)
{
	if (to == NULL) return;
	const uint32_t n = il2cpp_array_length(to);
	if (n > TAP_FRAMES || channel < 0 || channel > 1) { muse_warn_once("GetOutputData: tamano o canal", NULL); return; }
	tap_read(tap, channel, muse_items<float>(to), n);
}
void spectrum_data(int32_t tap, Il2CppArray* to, int32_t channel, int32_t window)
{
	if (to == NULL) return;
	const uint32_t n = il2cpp_array_length(to);
	// Los límites de Unity: potencia de dos entre 64 y 8192.
	if (n < 64 || n > TAP_FRAMES / 2 || (n & (n - 1)) || channel < 0 || channel > 1) { muse_warn_once("GetSpectrumData: tamano o canal", NULL); return; }
	prepare();
	tap_read(tap, channel, samples, 2 * n);
	static int32_t known_window = -1;
	static uint32_t known_size;
	static float* weights; static float scale;
	if (known_window != window || known_size != n)
	{
		weights = (float*)muse_realloc(weights, 2 * n * sizeof(float), MUSE_MEM_AUDIO);
		double sum = 0;
		for (uint32_t i = 0; i < 2 * n; i++) { const double w = window_at(window, (double)i / (2 * n)); weights[i] = (float)w; sum += w; }
		scale = (float)(2 / sum); known_window = window; known_size = n;
	}
	for (uint32_t i = 0; i < 2 * n; i++) samples[i] *= weights[i];
	spectrum(2 * n, scale, muse_items<float>(to));
}
// Solo el clip principal de la fuente, sin sus PlayOneShot. -2, con la matriz a cero, si no está sonando.
int32_t source_tap(Il2CppObject* self, Il2CppArray* to)
{
	AudioSource* s = muse_self<AudioSource>(self);
	VoicesLock lock;
	Voice* v = s->paused ? NULL : voice_get((uint32_t)s->voice);
	if (v == NULL) { if (to) memset(muse_items<float>(to), 0, il2cpp_array_length(to) * sizeof(float)); return -2; }
	return v->tap = tap_of(s->id);
}
}

void muse_AudioListener_GetOutputDataHelper(Il2CppArray* to, int32_t channel) { output_data(-1, to, channel); }
void muse_AudioListener_GetSpectrumDataHelper(Il2CppArray* to, int32_t channel, int32_t window) { spectrum_data(-1, to, channel, window); }
void muse_AudioSource_GetOutputDataHelper(Il2CppObject* self, Il2CppArray* to, int32_t channel)
{
	const int32_t tap = source_tap(self, to);
	if (tap >= 0) output_data(tap, to, channel);
}
void muse_AudioSource_GetSpectrumDataHelper(Il2CppObject* self, Il2CppArray* to, int32_t channel, int32_t window)
{
	const int32_t tap = source_tap(self, to);
	if (tap >= 0) spectrum_data(tap, to, channel, window);
}
