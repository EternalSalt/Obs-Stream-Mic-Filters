/* Unit tests for the PodMic DSP core. Build: cc -O2 test/dsp_test.c -lm */
#include <stdio.h>
#include <stdlib.h>
#include "../src/dsp.h"

#define FS 48000.0
static int failures = 0;

static void check(const char *name, int ok, const char *fmt, double a, double b)
{
	char buf[160];
	snprintf(buf, sizeof buf, fmt, a, b);
	printf("[%s] %-46s %s\n", ok ? "PASS" : "FAIL", name, buf);
	if (!ok)
		failures++;
}

static void all_off(pm_params *p)
{
	pm_params_defaults(p);
	p->hpf_on = p->eq_on = p->gate_on = p->comp_on = p->lim_on = false;
}

/* Run a sine of amplitude `amp` through the DSP, return output RMS gain (dB)
 * measured on the last half of the signal, once everything has settled. */
static double sine_gain_db(const pm_params *p, double freq, double amp, double seconds)
{
	size_t n = (size_t)(seconds * FS);
	float *buf = malloc(n * sizeof(float));
	float *in = malloc(n * sizeof(float));
	pm_dsp d;
	pm_dsp_init(&d, FS);
	pm_dsp_configure(&d, FS, p);
	d.gate_gain = 1.0; /* start open so gate-off-by-default tests are clean */
	d.gate_is_open = true;
	for (size_t i = 0; i < n; i++)
		in[i] = buf[i] = (float)(amp * sin(PM_TWO_PI * freq * (double)i / FS));
	float *planes[1] = {buf};
	pm_dsp_process(&d, planes, 1, n);
	double si = 0, so = 0;
	for (size_t i = n / 2; i < n; i++) {
		si += (double)in[i] * in[i];
		so += (double)buf[i] * buf[i];
	}
	free(buf);
	free(in);
	return 10.0 * log10(so / si);
}

static double peak_dbfs(const float *b, size_t n)
{
	float m = 0;
	for (size_t i = 0; i < n; i++)
		if (fabsf(b[i]) > m)
			m = fabsf(b[i]);
	return pm_to_db(m);
}

int main(void)
{
	pm_params p;
	double g;

	/* ---- high-pass ---- */
	all_off(&p);
	p.hpf_on = true;
	p.hpf_freq = 90.0;
	g = sine_gain_db(&p, 40.0, 0.1, 1.0);
	check("HPF attenuates 40 Hz rumble (>12 dB)", g < -12.0, "gain %.2f dB (limit %.0f)", g, -12.0);
	g = sine_gain_db(&p, 1000.0, 0.1, 1.0);
	check("HPF passes 1 kHz untouched", fabs(g) < 0.1, "gain %.3f dB (tol %.1f)", g, 0.1);
	g = sine_gain_db(&p, 90.0, 0.1, 1.0);
	check("HPF is -3 dB at the cutoff", fabs(g + 3.0) < 0.4, "gain %.2f dB (want %.1f)", g, -3.0);

	/* ---- EQ ---- */
	all_off(&p);
	p.eq_on = true;
	g = sine_gain_db(&p, 300.0, 0.1, 1.0);
	check("EQ cuts 300 Hz by ~2.5 dB", fabs(g + 2.5) < 0.3, "gain %.2f dB (want %.1f)", g, -2.5);
	g = sine_gain_db(&p, 4000.0, 0.1, 1.0);
	check("EQ boosts 4 kHz by ~2 dB", fabs(g - 2.0) < 0.4, "gain %.2f dB (want %.1f)", g, 2.0);
	g = sine_gain_db(&p, 16000.0, 0.1, 1.0);
	check("EQ shelf lifts 16 kHz by ~1 dB", fabs(g - 1.0) < 0.4, "gain %.2f dB (want %.1f)", g, 1.0);
	g = sine_gain_db(&p, 1000.0, 0.1, 1.0);
	check("EQ leaves 1 kHz roughly flat", fabs(g) < 1.0, "gain %.2f dB (tol %.1f)", g, 1.0);

	/* ---- compressor: -6 dBFS sine, thr -18, 4:1 -> ~9 dB reduction ---- */
	all_off(&p);
	p.comp_on = true;
	g = sine_gain_db(&p, 1000.0, 0.5012, 2.0);
	check("Compressor: 12 dB over thr gives ~9 dB GR", fabs(g + 9.0) < 0.8, "gain %.2f dB (want %.1f)", g, -9.0);
	g = sine_gain_db(&p, 1000.0, 0.02, 2.0);
	check("Compressor: quiet signal untouched", fabs(g) < 0.2, "gain %.3f dB (tol %.1f)", g, 0.2);

	/* ---- limiter ---- */
	all_off(&p);
	p.lim_on = true;
	{
		size_t n = (size_t)(FS * 0.5);
		float *b = malloc(n * sizeof(float));
		pm_dsp d;
		pm_dsp_init(&d, FS);
		pm_dsp_configure(&d, FS, &p);
		for (size_t i = 0; i < n; i++)
			b[i] = (float)((i % 7000 < 300 ? 1.0 : 0.2) * sin(PM_TWO_PI * 800.0 * (double)i / FS));
		float *planes[1] = {b};
		pm_dsp_process(&d, planes, 1, n);
		double pk = peak_dbfs(b, n);
		check("Limiter never exceeds -6 dBFS", pk <= -6.0 + 0.01, "peak %.3f dBFS (limit %.1f)", pk, -6.0);
		free(b);
	}

	/* ---- gate ---- */
	all_off(&p);
	p.gate_on = true;
	{
		size_t n = (size_t)(FS * 3.0);
		float *b = malloc(n * sizeof(float));
		pm_dsp d;
		pm_dsp_init(&d, FS);
		pm_dsp_configure(&d, FS, &p);
		srand(1);
		for (size_t i = 0; i < n; i++) {
			double t = (double)i / FS;
			double noise = ((double)rand() / RAND_MAX - 0.5) * 2.0 * 0.001; /* ~ -60 dBFS */
			double speech = (t >= 1.0 && t < 2.0) ? 0.1 * sin(PM_TWO_PI * 500.0 * t) : 0.0; /* -20 dBFS */
			b[i] = (float)(noise + speech);
		}
		float *planes[1] = {b};
		pm_dsp_process(&d, planes, 1, n);

		double e_noise = 0, e_speech = 0, e_tail = 0;
		for (size_t i = (size_t)(0.2 * FS); i < (size_t)(0.9 * FS); i++)
			e_noise += (double)b[i] * b[i];
		for (size_t i = (size_t)(1.2 * FS); i < (size_t)(1.9 * FS); i++)
			e_speech += (double)b[i] * b[i];
		for (size_t i = (size_t)(2.6 * FS); i < n; i++)
			e_tail += (double)b[i] * b[i];
		double m = 0.7 * FS;
		double noise_db = 10 * log10(e_noise / m + 1e-30);
		double speech_db = 10 * log10(e_speech / m + 1e-30);
		double tail_db = 10 * log10(e_tail / (0.4 * FS) + 1e-30);
		check("Gate mutes -60 dB noise before speech", noise_db < -100.0, "level %.1f dBFS (limit %.0f)", noise_db, -100.0);
		check("Gate passes -20 dB speech (RMS ~ -23 dBFS)", fabs(speech_db + 23.0) < 1.0, "level %.2f dBFS (want %.0f)", speech_db, -23.0);
		check("Gate closes again after speech ends", tail_db < -90.0, "level %.1f dBFS (limit %.0f)", tail_db, -90.0);
		free(b);
	}

	/* ---- full default chain, stereo + mono, hostile input ---- */
	pm_params_defaults(&p);
	for (int nch = 1; nch <= 2; nch++) {
		size_t n = (size_t)(FS * 2.0);
		float *ch[2];
		int bad = 0;
		pm_dsp d;
		pm_dsp_init(&d, FS);
		pm_dsp_configure(&d, FS, &p);
		srand(7);
		for (int c = 0; c < nch; c++) {
			ch[c] = malloc(n * sizeof(float));
			for (size_t i = 0; i < n; i++)
				ch[c][i] = (i < n / 2) ? 0.0f : (float)(((double)rand() / RAND_MAX - 0.5) * 2.0);
		}
		float *const planes[2] = {ch[0], nch > 1 ? ch[1] : ch[0]};
		/* process in odd-sized blocks like a real audio callback */
		size_t pos = 0;
		while (pos < n) {
			size_t blk = 480 + (pos % 37);
			if (pos + blk > n)
				blk = n - pos;
			float *bp[2] = {planes[0] + pos, planes[1] + pos};
			pm_dsp_process(&d, bp, nch, blk);
			pos += blk;
		}
		double pk = 0;
		for (int c = 0; c < nch; c++)
			for (size_t i = 0; i < n; i++) {
				if (!isfinite(ch[c][i]))
					bad++;
				if (fabs(ch[c][i]) > pk)
					pk = fabs(ch[c][i]);
			}
		char name[64];
		snprintf(name, sizeof name, "Full chain, %d ch: finite + under -6 dBFS", nch);
		check(name, bad == 0 && pk <= 0.5013, "peak %.4f lin (%.0f bad)", pk, (double)bad);
		for (int c = 0; c < nch; c++)
			free(ch[c]);
	}

	printf("\n%s\n", failures ? "SOME TESTS FAILED" : "ALL TESTS PASSED");
	return failures ? 1 : 0;
}
