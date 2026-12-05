/*
 * PodMic Stream Chain - OBS audio filter
 * One filter: high-pass -> 3-band EQ -> noise gate -> compressor -> limiter
 */

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
typedef CRITICAL_SECTION pm_mutex;
#define pm_mutex_init(m) InitializeCriticalSection(m)
#define pm_mutex_destroy(m) DeleteCriticalSection(m)
#define pm_mutex_lock(m) EnterCriticalSection(m)
#define pm_mutex_unlock(m) LeaveCriticalSection(m)
#else
#include <pthread.h>
typedef pthread_mutex_t pm_mutex;
#define pm_mutex_init(m) pthread_mutex_init(m, NULL)
#define pm_mutex_destroy(m) pthread_mutex_destroy(m)
#define pm_mutex_lock(m) pthread_mutex_lock(m)
#define pm_mutex_unlock(m) pthread_mutex_unlock(m)
#endif

#include <obs-module.h>
#include "dsp.h"

OBS_DECLARE_MODULE()

const char *obs_module_description(void)
{
	return "PodMic Stream Chain: high-pass, EQ, noise gate, compressor and limiter in one audio filter.";
}

struct pm_filter {
	obs_source_t *context;
	pm_mutex lock;
	pm_dsp dsp;
};

static const char *pm_get_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return "PodMic Stream Chain";
}

static double pm_sample_rate(void)
{
	audio_t *a = obs_get_audio();
	uint32_t sr = a ? audio_output_get_sample_rate(a) : 0;
	return sr ? (double)sr : 48000.0;
}

static void pm_update(void *data, obs_data_t *s)
{
	struct pm_filter *f = data;
	pm_params p;

	p.hpf_on = obs_data_get_bool(s, "hpf_on");
	p.hpf_freq = obs_data_get_double(s, "hpf_freq");

	p.eq_on = obs_data_get_bool(s, "eq_on");
	p.eq_box_db = obs_data_get_double(s, "eq_box");
	p.eq_presence_db = obs_data_get_double(s, "eq_presence");
	p.eq_air_db = obs_data_get_double(s, "eq_air");

	p.gate_on = obs_data_get_bool(s, "gate_on");
	p.gate_open_db = obs_data_get_double(s, "gate_open");
	p.gate_close_db = obs_data_get_double(s, "gate_close");
	p.gate_attack_ms = (double)obs_data_get_int(s, "gate_attack");
	p.gate_hold_ms = (double)obs_data_get_int(s, "gate_hold");
	p.gate_release_ms = (double)obs_data_get_int(s, "gate_release");

	p.comp_on = obs_data_get_bool(s, "comp_on");
	p.comp_thresh_db = obs_data_get_double(s, "comp_threshold");
	p.comp_ratio = obs_data_get_double(s, "comp_ratio");
	p.comp_attack_ms = (double)obs_data_get_int(s, "comp_attack");
	p.comp_release_ms = (double)obs_data_get_int(s, "comp_release");
	p.comp_makeup_db = obs_data_get_double(s, "comp_makeup");

	p.lim_on = obs_data_get_bool(s, "lim_on");
	p.lim_thresh_db = obs_data_get_double(s, "lim_threshold");
	p.lim_release_ms = (double)obs_data_get_int(s, "lim_release");

	pm_mutex_lock(&f->lock);
	pm_dsp_configure(&f->dsp, pm_sample_rate(), &p);
	pm_mutex_unlock(&f->lock);
}

static void *pm_create(obs_data_t *settings, obs_source_t *source)
{
	struct pm_filter *f = bzalloc(sizeof(*f));
	f->context = source;
	pm_mutex_init(&f->lock);
	pm_dsp_init(&f->dsp, pm_sample_rate());
	pm_update(f, settings);
	return f;
}

static void pm_destroy(void *data)
{
	struct pm_filter *f = data;
	pm_mutex_destroy(&f->lock);
	bfree(f);
}

static void pm_defaults(obs_data_t *s)
{
	pm_params p;
	pm_params_defaults(&p);

	obs_data_set_default_bool(s, "hpf_on", p.hpf_on);
	obs_data_set_default_double(s, "hpf_freq", p.hpf_freq);

	obs_data_set_default_bool(s, "eq_on", p.eq_on);
	obs_data_set_default_double(s, "eq_box", p.eq_box_db);
	obs_data_set_default_double(s, "eq_presence", p.eq_presence_db);
	obs_data_set_default_double(s, "eq_air", p.eq_air_db);

	obs_data_set_default_bool(s, "gate_on", p.gate_on);
	obs_data_set_default_double(s, "gate_open", p.gate_open_db);
	obs_data_set_default_double(s, "gate_close", p.gate_close_db);
	obs_data_set_default_int(s, "gate_attack", (long long)p.gate_attack_ms);
	obs_data_set_default_int(s, "gate_hold", (long long)p.gate_hold_ms);
	obs_data_set_default_int(s, "gate_release", (long long)p.gate_release_ms);

	obs_data_set_default_bool(s, "comp_on", p.comp_on);
	obs_data_set_default_double(s, "comp_threshold", p.comp_thresh_db);
	obs_data_set_default_double(s, "comp_ratio", p.comp_ratio);
	obs_data_set_default_int(s, "comp_attack", (long long)p.comp_attack_ms);
	obs_data_set_default_int(s, "comp_release", (long long)p.comp_release_ms);
	obs_data_set_default_double(s, "comp_makeup", p.comp_makeup_db);

	obs_data_set_default_bool(s, "lim_on", p.lim_on);
	obs_data_set_default_double(s, "lim_threshold", p.lim_thresh_db);
	obs_data_set_default_int(s, "lim_release", (long long)p.lim_release_ms);
}

static void add_float(obs_properties_t *g, const char *key, const char *label, double lo, double hi, double step,
		      const char *suffix)
{
	obs_property_t *p = obs_properties_add_float_slider(g, key, label, lo, hi, step);
	obs_property_float_set_suffix(p, suffix);
}

static void add_int(obs_properties_t *g, const char *key, const char *label, int lo, int hi, int step,
		    const char *suffix)
{
	obs_property_t *p = obs_properties_add_int_slider(g, key, label, lo, hi, step);
	obs_property_int_set_suffix(p, suffix);
}

static obs_properties_t *pm_properties(void *data)
{
	UNUSED_PARAMETER(data);
	obs_properties_t *props = obs_properties_create();
	obs_properties_t *g;

	g = obs_properties_create();
	add_float(g, "hpf_freq", "Cutoff", 40.0, 300.0, 1.0, " Hz");
	obs_properties_add_group(props, "hpf_on", "High-pass filter (removes rumble)", OBS_GROUP_CHECKABLE, g);

	g = obs_properties_create();
	add_float(g, "eq_box", "Boxiness cut (300 Hz)", -12.0, 6.0, 0.5, " dB");
	add_float(g, "eq_presence", "Presence boost (4 kHz)", -6.0, 8.0, 0.5, " dB");
	add_float(g, "eq_air", "Air shelf (10 kHz)", -6.0, 8.0, 0.5, " dB");
	obs_properties_add_group(props, "eq_on", "EQ", OBS_GROUP_CHECKABLE, g);

	g = obs_properties_create();
	add_float(g, "gate_open", "Open threshold", -96.0, 0.0, 1.0, " dB");
	add_float(g, "gate_close", "Close threshold", -96.0, 0.0, 1.0, " dB");
	add_int(g, "gate_attack", "Attack", 1, 500, 1, " ms");
	add_int(g, "gate_hold", "Hold", 0, 1000, 5, " ms");
	add_int(g, "gate_release", "Release", 1, 1000, 5, " ms");
	obs_properties_add_group(props, "gate_on", "Noise gate", OBS_GROUP_CHECKABLE, g);

	g = obs_properties_create();
	add_float(g, "comp_threshold", "Threshold", -60.0, 0.0, 0.5, " dB");
	add_float(g, "comp_ratio", "Ratio", 1.0, 20.0, 0.5, ":1");
	add_int(g, "comp_attack", "Attack", 1, 100, 1, " ms");
	add_int(g, "comp_release", "Release", 5, 500, 5, " ms");
	add_float(g, "comp_makeup", "Output gain", -10.0, 20.0, 0.5, " dB");
	obs_properties_add_group(props, "comp_on", "Compressor", OBS_GROUP_CHECKABLE, g);

	g = obs_properties_create();
	add_float(g, "lim_threshold", "Threshold", -30.0, 0.0, 0.5, " dB");
	add_int(g, "lim_release", "Release", 5, 500, 5, " ms");
	obs_properties_add_group(props, "lim_on", "Limiter (always keep on)", OBS_GROUP_CHECKABLE, g);

	return props;
}

static struct obs_audio_data *pm_filter_audio(void *data, struct obs_audio_data *audio)
{
	struct pm_filter *f = data;
	float *planes[PM_MAX_CH];
	int nch = 0;

	while (nch < PM_MAX_CH && audio->data[nch]) {
		planes[nch] = (float *)audio->data[nch];
		nch++;
	}
	if (nch == 0 || audio->frames == 0)
		return audio;

	pm_mutex_lock(&f->lock);
	pm_dsp_process(&f->dsp, planes, nch, audio->frames);
	pm_mutex_unlock(&f->lock);

	return audio;
}

static struct obs_source_info pm_filter_info = {
	.id = "podmic_chain_filter",
	.type = OBS_SOURCE_TYPE_FILTER,
	.output_flags = OBS_SOURCE_AUDIO,
	.get_name = pm_get_name,
	.create = pm_create,
	.destroy = pm_destroy,
	.update = pm_update,
	.get_defaults = pm_defaults,
	.get_properties = pm_properties,
	.filter_audio = pm_filter_audio,
};

bool obs_module_load(void)
{
	obs_register_source(&pm_filter_info);
	blog(LOG_INFO, "[podmic-chain] loaded");
	return true;
}
