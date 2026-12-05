/*
 * PodMic Stream Chain - DSP core (no OBS dependencies, so it can be unit tested).
 *
 * Signal flow:  high-pass -> 3-band EQ -> noise gate -> compressor -> limiter
 * Planar float audio, up to PM_MAX_CH channels. Gate/compressor/limiter detect
 * on the peak across all channels (linked), so the stereo image is preserved.
 */
#ifndef PODMIC_DSP_H
#define PODMIC_DSP_H

#include <math.h>
#include <string.h>
#include <stdbool.h>
#include <stddef.h>

#define PM_MAX_CH 8
#define PM_TWO_PI 6.28318530717958647692

/* ------------------------------------------------------------------ */
/* Biquad (RBJ cookbook), transposed direct form II, double precision  */
/* ------------------------------------------------------------------ */

typedef struct {
	double b0, b1, b2, a1, a2;
	double z1[PM_MAX_CH], z2[PM_MAX_CH];
} pm_biquad;

static inline void pm_biquad_set(pm_biquad *f, double b0, double b1, double b2, double a0, double a1, double a2)
{
	f->b0 = b0 / a0;
	f->b1 = b1 / a0;
	f->b2 = b2 / a0;
	f->a1 = a1 / a0;
	f->a2 = a2 / a0;
}

static inline double pm_clamp(double v, double lo, double hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

static inline void pm_biquad_highpass(pm_biquad *f, double fs, double f0, double q)
{
	f0 = pm_clamp(f0, 10.0, fs * 0.45);
	double w0 = PM_TWO_PI * f0 / fs;
	double c = cos(w0), alpha = sin(w0) / (2.0 * q);
	pm_biquad_set(f, (1.0 + c) / 2.0, -(1.0 + c), (1.0 + c) / 2.0, 1.0 + alpha, -2.0 * c, 1.0 - alpha);
}

static inline void pm_biquad_peaking(pm_biquad *f, double fs, double f0, double q, double gain_db)
{
	f0 = pm_clamp(f0, 10.0, fs * 0.45);
	double A = pow(10.0, gain_db / 40.0);
	double w0 = PM_TWO_PI * f0 / fs;
	double c = cos(w0), alpha = sin(w0) / (2.0 * q);
	pm_biquad_set(f, 1.0 + alpha * A, -2.0 * c, 1.0 - alpha * A, 1.0 + alpha / A, -2.0 * c, 1.0 - alpha / A);
}

static inline void pm_biquad_highshelf(pm_biquad *f, double fs, double f0, double gain_db)
{
	f0 = pm_clamp(f0, 10.0, fs * 0.45);
	double A = pow(10.0, gain_db / 40.0);
	double w0 = PM_TWO_PI * f0 / fs;
	double c = cos(w0);
	double alpha = sin(w0) / 2.0 * sqrt(2.0); /* shelf slope S = 1 */
	double sA = 2.0 * sqrt(A) * alpha;
	pm_biquad_set(f, A * ((A + 1.0) + (A - 1.0) * c + sA), -2.0 * A * ((A - 1.0) + (A + 1.0) * c),
		      A * ((A + 1.0) + (A - 1.0) * c - sA), (A + 1.0) - (A - 1.0) * c + sA,
		      2.0 * ((A - 1.0) - (A + 1.0) * c), (A + 1.0) - (A - 1.0) * c - sA);
}

static inline double pm_biquad_run(pm_biquad *f, int ch, double x)
{
	double y = f->b0 * x + f->z1[ch];
	f->z1[ch] = f->b1 * x - f->a1 * y + f->z2[ch];
	f->z2[ch] = f->b2 * x - f->a2 * y;
	return y;
}

/* ------------------------------------------------------------------ */
/* Parameters + state                                                  */
/* ------------------------------------------------------------------ */

typedef struct {
	bool hpf_on;
	double hpf_freq; /* Hz */

	bool eq_on;
	double eq_box_db;      /* dB at 300 Hz (negative = cut) */
	double eq_presence_db; /* dB at 4 kHz */
	double eq_air_db;      /* dB high shelf at 10 kHz */

	bool gate_on;
	double gate_open_db, gate_close_db;
	double gate_attack_ms, gate_hold_ms, gate_release_ms;

	bool comp_on;
	double comp_thresh_db, comp_ratio;
	double comp_attack_ms, comp_release_ms, comp_makeup_db;

	bool lim_on;
	double lim_thresh_db, lim_release_ms;
} pm_params;

typedef struct {
	double fs;
	pm_params p;

	pm_biquad hpf, box, presence, air;

	/* gate */
	double gate_env, gate_env_decay, gate_gain, gate_open_step, gate_close_mult;
	bool gate_is_open;
	long gate_hold_left, gate_hold_samples;

	/* compressor */
	double comp_det, comp_det_decay, comp_gr_db, comp_att, comp_rel;

	/* limiter */
	double lim_gain, lim_rel, lim_thresh_lin;
} pm_dsp;

static inline void pm_params_defaults(pm_params *p)
{
	p->hpf_on = true;
	p->hpf_freq = 90.0;

	p->eq_on = true;
	p->eq_box_db = -2.5;
	p->eq_presence_db = 2.0;
	p->eq_air_db = 1.0;

	p->gate_on = true;
	p->gate_open_db = -32.0;
	p->gate_close_db = -40.0;
	p->gate_attack_ms = 25.0;
	p->gate_hold_ms = 200.0;
	p->gate_release_ms = 150.0;

	p->comp_on = true;
	p->comp_thresh_db = -18.0;
	p->comp_ratio = 4.0;
	p->comp_attack_ms = 6.0;
	p->comp_release_ms = 60.0;
	p->comp_makeup_db = 0.0;

	p->lim_on = true;
	p->lim_thresh_db = -6.0;
	p->lim_release_ms = 60.0;
}

static inline double pm_ms_coef(double ms, double fs)
{
	if (ms < 0.01)
		ms = 0.01;
	return exp(-1.0 / (ms * 0.001 * fs));
}

/* Recompute all coefficients; keeps running state so live edits don't click. */
static inline void pm_dsp_configure(pm_dsp *d, double fs, const pm_params *p)
{
	d->fs = fs;
	d->p = *p;
	if (d->p.gate_close_db > d->p.gate_open_db)
		d->p.gate_close_db = d->p.gate_open_db;
	if (d->p.comp_ratio < 1.0)
		d->p.comp_ratio = 1.0;

	pm_biquad_highpass(&d->hpf, fs, d->p.hpf_freq, 0.70710678);
	pm_biquad_peaking(&d->box, fs, 300.0, 1.0, d->p.eq_box_db);
	pm_biquad_peaking(&d->presence, fs, 4000.0, 1.0, d->p.eq_presence_db);
	pm_biquad_highshelf(&d->air, fs, 10000.0, d->p.eq_air_db);

	d->gate_env_decay = pm_ms_coef(10.0, fs);
	d->gate_hold_samples = (long)(d->p.gate_hold_ms * 0.001 * fs);
	{
		double atk = d->p.gate_attack_ms * 0.001 * fs;
		double rel = d->p.gate_release_ms * 0.001 * fs;
		d->gate_open_step = 1.0 / (atk < 1.0 ? 1.0 : atk);
		/* release = time to fall 60 dB */
		d->gate_close_mult = pow(0.001, 1.0 / (rel < 1.0 ? 1.0 : rel));
	}

	d->comp_det_decay = pm_ms_coef(5.0, fs);
	d->comp_att = pm_ms_coef(d->p.comp_attack_ms, fs);
	d->comp_rel = pm_ms_coef(d->p.comp_release_ms, fs);

	d->lim_rel = pm_ms_coef(d->p.lim_release_ms, fs);
	d->lim_thresh_lin = pow(10.0, d->p.lim_thresh_db / 20.0);
}

static inline void pm_dsp_init(pm_dsp *d, double fs)
{
	pm_params p;
	memset(d, 0, sizeof(*d));
	pm_params_defaults(&p);
	pm_dsp_configure(d, fs, &p);
	d->gate_gain = 0.0;
	d->gate_is_open = false;
	d->lim_gain = 1.0;
}

/* ------------------------------------------------------------------ */
/* Processing                                                          */
/* ------------------------------------------------------------------ */

static inline double pm_to_db(double lin)
{
	return lin > 1e-9 ? 20.0 * log10(lin) : -180.0;
}

static inline void pm_dsp_process(pm_dsp *d, float *const *data, int nch, size_t frames)
{
	const pm_params *p = &d->p;
	double x[PM_MAX_CH];

	if (nch > PM_MAX_CH)
		nch = PM_MAX_CH;

	for (size_t i = 0; i < frames; i++) {
		double peak;
		int c;

		for (c = 0; c < nch; c++)
			x[c] = (double)data[c][i];

		if (p->hpf_on)
			for (c = 0; c < nch; c++)
				x[c] = pm_biquad_run(&d->hpf, c, x[c]);

		if (p->eq_on)
			for (c = 0; c < nch; c++) {
				double v = pm_biquad_run(&d->box, c, x[c]);
				v = pm_biquad_run(&d->presence, c, v);
				x[c] = pm_biquad_run(&d->air, c, v);
			}

		/* ---- noise gate ---- */
		if (p->gate_on) {
			peak = 0.0;
			for (c = 0; c < nch; c++)
				if (fabs(x[c]) > peak)
					peak = fabs(x[c]);

			d->gate_env = peak > d->gate_env * d->gate_env_decay ? peak : d->gate_env * d->gate_env_decay;
			double level_db = pm_to_db(d->gate_env);

			if (!d->gate_is_open) {
				if (level_db > p->gate_open_db) {
					d->gate_is_open = true;
					d->gate_hold_left = d->gate_hold_samples;
				}
			} else {
				if (level_db >= p->gate_close_db)
					d->gate_hold_left = d->gate_hold_samples;
				else if (d->gate_hold_left > 0)
					d->gate_hold_left--;
				else
					d->gate_is_open = false;
			}

			if (d->gate_is_open) {
				d->gate_gain += d->gate_open_step;
				if (d->gate_gain > 1.0)
					d->gate_gain = 1.0;
			} else if (d->gate_gain > 0.0) {
				d->gate_gain *= d->gate_close_mult;
				if (d->gate_gain < 1e-4)
					d->gate_gain = 0.0;
			}

			for (c = 0; c < nch; c++)
				x[c] *= d->gate_gain;
		}

		/* ---- compressor ---- */
		if (p->comp_on) {
			peak = 0.0;
			for (c = 0; c < nch; c++)
				if (fabs(x[c]) > peak)
					peak = fabs(x[c]);

			d->comp_det = peak > d->comp_det * d->comp_det_decay ? peak : d->comp_det * d->comp_det_decay;

			const double knee = 6.0;
			double over = pm_to_db(d->comp_det) - p->comp_thresh_db;
			double slope = 1.0 - 1.0 / p->comp_ratio;
			double target;
			if (2.0 * over < -knee) {
				target = 0.0;
			} else if (2.0 * fabs(over) <= knee) {
				double t = over + knee / 2.0;
				target = slope * t * t / (2.0 * knee);
			} else {
				target = slope * over;
			}

			double coef = target > d->comp_gr_db ? d->comp_att : d->comp_rel;
			d->comp_gr_db = target + coef * (d->comp_gr_db - target);

			double g = pow(10.0, (p->comp_makeup_db - d->comp_gr_db) / 20.0);
			for (c = 0; c < nch; c++)
				x[c] *= g;
		}

		/* ---- limiter (instant attack, so output never exceeds threshold) ---- */
		if (p->lim_on) {
			peak = 0.0;
			for (c = 0; c < nch; c++)
				if (fabs(x[c]) > peak)
					peak = fabs(x[c]);

			double target = peak > d->lim_thresh_lin ? d->lim_thresh_lin / peak : 1.0;
			if (target < d->lim_gain)
				d->lim_gain = target;
			else
				d->lim_gain = target + d->lim_rel * (d->lim_gain - target);

			for (c = 0; c < nch; c++)
				x[c] *= d->lim_gain;
		}

		for (c = 0; c < nch; c++)
			data[c][i] = (float)x[c];
	}
}

#endif /* PODMIC_DSP_H */
