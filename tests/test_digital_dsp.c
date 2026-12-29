#include "rtl_tcp_digital_dsp.h"
#include "rtl_tcp_digital_proto.h"
#include "rtl_simd.h"
#include "check.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define CAPTURE_RATE 240000u
#define SLOT_BYTES 60000u /* 30000 complex samples */

static uint8_t *make_tone(double freq_offset_hz, double amplitude)
{
	uint8_t *buf = malloc(SLOT_BYTES);
	const size_t samples = SLOT_BYTES / 2;
	size_t i;

	CHECK(buf);
	for (i = 0; i < samples; i++) {
		double ph = 2.0 * M_PI * freq_offset_hz * (double)i /
			(double)CAPTURE_RATE;
		double vi = 127.5 + amplitude * cos(ph);
		double vq = 127.5 + amplitude * sin(ph);
		if (vi < 0.0) vi = 0.0;
		if (vi > 255.0) vi = 255.0;
		if (vq < 0.0) vq = 0.0;
		if (vq > 255.0) vq = 255.0;
		buf[2 * i] = (uint8_t)lround(vi);
		buf[2 * i + 1] = (uint8_t)lround(vq);
	}
	return buf;
}

static uint8_t *make_two_tones(double f1, double a1, double f2, double a2)
{
	uint8_t *buf = malloc(SLOT_BYTES);
	const size_t samples = SLOT_BYTES / 2;
	size_t i;

	CHECK(buf);
	for (i = 0; i < samples; i++) {
		double p1 = 2.0 * M_PI * f1 * (double)i / CAPTURE_RATE;
		double p2 = 2.0 * M_PI * f2 * (double)i / CAPTURE_RATE;
		double vi = 127.5 + a1 * cos(p1) + a2 * cos(p2);
		double vq = 127.5 + a1 * sin(p1) + a2 * sin(p2);
		if (vi < 0.0) vi = 0.0;
		if (vi > 255.0) vi = 255.0;
		if (vq < 0.0) vq = 0.0;
		if (vq > 255.0) vq = 255.0;
		buf[2 * i] = (uint8_t)lround(vi);
		buf[2 * i + 1] = (uint8_t)lround(vq);
	}
	return buf;
}

static int run_dsp(struct rtl_tcp_digital_channel_dsp *dsp,
	const uint8_t *input, size_t input_len, size_t chunk,
	float **out, size_t *out_len)
{
	int16_t *scratch = malloc(input_len * sizeof(*scratch));
	size_t cap = input_len / 4 + 16;
	float *buf = malloc(cap * sizeof(*buf));
	size_t total = 0, pos = 0;

	CHECK(scratch && buf);
	CHECK(cap <= 16 + input_len / 4);
	while (pos < input_len) {
		size_t part = chunk ? chunk : input_len - pos;
		size_t produced;
		if (part > input_len - pos)
			part = input_len - pos;
		if (part & 1)
			part--;
		if (!part)
			break;
		CHECK(rtl_tcp_digital_channel_dsp_process(dsp, input + pos, part,
			scratch, buf + total, cap - total, &produced) == 0);
		CHECK(total + produced <= cap);
		total += produced;
		pos += part;
	}
	free(scratch);
	*out = buf;
	*out_len = total;
	return 0;
}

static double tone_amplitude(const float *x, size_t start, size_t length,
	double freq_hz)
{
	double re = 0.0, im = 0.0;
	size_t n;

	for (n = 0; n < length; n++) {
		double ph = 2.0 * M_PI * freq_hz * (double)n / 12000.0;
		double v = (double)x[start + n];
		re += v * cos(ph);
		im -= v * sin(ph);
	}
	return 2.0 * sqrt(re * re + im * im) / (double)length;
}

static void test_passband_and_rejection(void)
{
	struct rtl_tcp_digital_channel_dsp *dsp =
		rtl_tcp_digital_channel_dsp_create(CAPTURE_RATE, 8000);
	uint8_t *input;
	float *out;
	size_t out_len;

	CHECK(dsp);
	/* Dial is center+5000; DDC centre is dial+3000 = center+8000. */
	input = make_tone(6500.0, 64.0); /* dial+1500 -> audio 1500 Hz */
	CHECK(run_dsp(dsp, input, SLOT_BYTES, 0, &out, &out_len) == 0);
	CHECK(out_len == 1500);
	{
		double a1500 = tone_amplitude(out, 300, 960, 1500.0);
		double a100 = tone_amplitude(out, 300, 960, 100.0);
		/* A=64 of 128 full scale gives approximate peak 0.5. */
		CHECK(a1500 > 0.44 && a1500 < 0.56);
		CHECK(a100 < 0.01);
	}
	free(input);
	free(out);
	rtl_tcp_digital_channel_dsp_destroy(dsp);

	/* Below-dial image at dial-1500 (RF center+3500) must be rejected. */
	dsp = rtl_tcp_digital_channel_dsp_create(CAPTURE_RATE, 8000);
	CHECK(dsp);
	input = make_tone(3500.0, 64.0);
	CHECK(run_dsp(dsp, input, SLOT_BYTES, 0, &out, &out_len) == 0);
	CHECK(tone_amplitude(out, 300, 960, 1500.0) < 0.01);
	free(input);
	free(out);
	rtl_tcp_digital_channel_dsp_destroy(dsp);

	/* Audio passband edges: 200/500/5800 pass, below-dial and 6500
	 * reject; 100 Hz lies in the 0..200 Hz transition and is attenuated. */
	{
		const double freqs[] = {200.0, 500.0, 5800.0, -500.0, 6500.0};
		const int pass[] = {1, 1, 1, 0, 0};
		for (size_t j = 0; j < sizeof(freqs) / sizeof(freqs[0]); j++) {
			double audio = freqs[j];
			double amp;
			double measured = audio > 0.0 ? audio : -audio;
			dsp = rtl_tcp_digital_channel_dsp_create(CAPTURE_RATE, 8000);
			CHECK(dsp);
			input = make_tone(5000.0 + audio, 64.0);
			CHECK(run_dsp(dsp, input, SLOT_BYTES, 0, &out, &out_len) == 0);
			amp = tone_amplitude(out, 300, 960, measured);
			if (pass[j])
				CHECK(amp > 0.30 && amp < 0.65);
			else
				CHECK(amp < 0.01);
			free(input);
			free(out);
			rtl_tcp_digital_channel_dsp_destroy(dsp);
		}
		dsp = rtl_tcp_digital_channel_dsp_create(CAPTURE_RATE, 8000);
		CHECK(dsp);
		input = make_tone(5100.0, 64.0);
		CHECK(run_dsp(dsp, input, SLOT_BYTES, 0, &out, &out_len) == 0);
		{
			double amp = tone_amplitude(out, 300, 960, 100.0);
			CHECK(amp > 0.1 && amp < 0.38);
		}
		free(input);
		free(out);
		rtl_tcp_digital_channel_dsp_destroy(dsp);
	}
}

static void test_chunk_continuity(void)
{
	const size_t chunks[] = {2, 6, 10, 34, 2, 258, 4094, 18, 1024, 7776};
	struct rtl_tcp_digital_channel_dsp *a =
		rtl_tcp_digital_channel_dsp_create(CAPTURE_RATE, 8000);
	struct rtl_tcp_digital_channel_dsp *b =
		rtl_tcp_digital_channel_dsp_create(CAPTURE_RATE, 8000);
	uint8_t *input = make_tone(6500.0, 64.0);
	float *whole, *split;
	size_t whole_len, split_len, pos = 0, total = 0, part = 0;

	CHECK(a && b && input);
	CHECK(run_dsp(a, input, SLOT_BYTES, 0, &whole, &whole_len) == 0);
	CHECK(rtl_tcp_digital_channel_dsp_process(NULL, input, 2, NULL,
		NULL, 0, &split_len) < 0);
	{
		int16_t *scratch = malloc(SLOT_BYTES * sizeof(*scratch));
		float *buf = malloc((SLOT_BYTES / 4 + 16) * sizeof(*buf));
		CHECK(scratch && buf);
		while (pos < SLOT_BYTES) {
			size_t take = chunks[part++ % (sizeof(chunks) / sizeof(*chunks))];
			size_t produced;
			if (take > SLOT_BYTES - pos)
				take = SLOT_BYTES - pos;
			if (take & 1)
				take--;
			CHECK(rtl_tcp_digital_channel_dsp_process(b, input + pos,
				take, scratch, buf + total,
				(SLOT_BYTES / 4 + 16) - total, &produced) == 0);
			total += produced;
			pos += take;
		}
		split = buf;
		split_len = total;
		free(scratch);
	}
	CHECK(whole_len == split_len);
	CHECK(memcmp(whole, split, whole_len * sizeof(float)) == 0);
	free(input);
	free(whole);
	free(split);
	rtl_tcp_digital_channel_dsp_destroy(a);
	rtl_tcp_digital_channel_dsp_destroy(b);
}

static void test_multichannel_isolation(void)
{
	struct rtl_tcp_digital_channel_dsp *a =
		rtl_tcp_digital_channel_dsp_create(CAPTURE_RATE, -7000);
	struct rtl_tcp_digital_channel_dsp *b =
		rtl_tcp_digital_channel_dsp_create(CAPTURE_RATE, 13000);
	/* Capture centre 0 reference. A dial=-10000; B dial=+10000.
	 * Tone A at -8500 -> A audio 1500; Tone B at +10500 -> B audio 500. */
	uint8_t *input = make_two_tones(-8500.0, 30.0, 10500.0, 30.0);
	float *out_a, *out_b;
	size_t len_a, len_b;

	CHECK(a && b && input);
	CHECK(run_dsp(a, input, SLOT_BYTES, 2048, &out_a, &len_a) == 0);
	CHECK(run_dsp(b, input, SLOT_BYTES, 1024, &out_b, &len_b) == 0);
	CHECK(tone_amplitude(out_a, 300, 960, 1500.0) > 0.18 &&
	      tone_amplitude(out_a, 300, 960, 1500.0) < 0.28);
	CHECK(tone_amplitude(out_a, 300, 960, 500.0) < 0.01);
	CHECK(tone_amplitude(out_b, 300, 960, 500.0) > 0.18 &&
	      tone_amplitude(out_b, 300, 960, 500.0) < 0.28);
	CHECK(tone_amplitude(out_b, 300, 960, 1500.0) < 0.01);
	CHECK(rtl_tcp_digital_channel_dsp_group_delay(a) > 0);
	free(input);
	free(out_a);
	free(out_b);
	rtl_tcp_digital_channel_dsp_destroy(a);
	rtl_tcp_digital_channel_dsp_destroy(b);
}

static void test_validation(void)
{
	CHECK(!rtl_tcp_digital_channel_dsp_create(2048000, 0));
	CHECK(!rtl_tcp_digital_channel_dsp_create(12000, 0));
	CHECK(!rtl_tcp_digital_channel_dsp_create(CAPTURE_RATE, 100000000));
}

int main(void)
{
	test_validation();
	for (int level = RTL_SIMD_SCALAR;
	     level <= RTL_SIMD_MAX_LEVEL; level++) {
		if (!rtlsdr_simd_level_available(level))
			continue;
		CHECK(rtlsdr_simd_force_level(level) == 0);
		test_passband_and_rejection();
		test_chunk_continuity();
		test_multichannel_isolation();
	}
	CHECK(rtlsdr_simd_force_level(-1) == 0);
	return 0;
}
