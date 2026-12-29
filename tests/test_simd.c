#include "rtl_simd.h"
#include "check.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rng_state = 0x12345678u;

static float rng_float(float lo, float hi)
{
	uint32_t x = rng_state;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	rng_state = x;
	return lo + (hi - lo) * ((float)(x & 0xffffffu) / (float)0x1000000u);
}

static void test_kernels_at_level(int level)
{
	static const int tap_cases[] = {
		1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33,
		83, 89, 97, 979
	};
	rtlsdr_simd_fir_real_fn scalar_real =
		rtlsdr_simd_fir_real_for(RTL_SIMD_SCALAR);
	rtlsdr_simd_fir_complex_fn scalar_complex =
		rtlsdr_simd_fir_complex_for(RTL_SIMD_SCALAR);
	rtlsdr_simd_fir_real_fn real_fn = rtlsdr_simd_fir_real_for(level);
	rtlsdr_simd_fir_complex_fn complex_fn =
		rtlsdr_simd_fir_complex_for(level);
	float coeffs[1024], xi[2048], xq[2048];

	CHECK(scalar_real && scalar_complex && real_fn && complex_fn);
	CHECK(rtlsdr_simd_force_level(level) == 0);
	CHECK(rtlsdr_simd_active_level() == level);

	for (size_t c = 0; c < sizeof(tap_cases) / sizeof(tap_cases[0]); c++) {
		int taps = tap_cases[c];
		float sum_abs = 0.0f;
		float ref_real, got_real;
		float ref_i, ref_q, got_i, got_q;
		float tol;

		for (int i = 0; i < 1024; i++)
			coeffs[i] = rng_float(-0.01f, 0.01f);
		for (int i = 0; i < 2048; i++) {
			xi[i] = rng_float(-100.0f, 100.0f);
			xq[i] = rng_float(-100.0f, 100.0f);
		}
		for (int i = 0; i < taps; i++)
			sum_abs += fabsf(coeffs[i] * xi[i]);

		ref_real = scalar_real(coeffs, xi + 37, taps);
		got_real = real_fn(coeffs, xi + 37, taps);
		scalar_complex(coeffs, xi + 37, xq + 37, taps, &ref_i, &ref_q);
		complex_fn(coeffs, xi + 37, xq + 37, taps, &got_i, &got_q);
		tol = 1e-5f * sum_abs + 1e-4f;
		CHECK(fabsf(got_real - ref_real) <= tol);
		CHECK(fabsf(got_i - ref_i) <= tol);
		CHECK(fabsf(got_q - ref_q) <= tol);
	}
}

static void compare_stage1(int level)
{
	rtlsdr_simd_stage1_fn ref_fn =
		rtlsdr_simd_stage1_for(RTL_SIMD_SCALAR);
	rtlsdr_simd_stage1_fn fn = rtlsdr_simd_stage1_for(level);
	struct rtlsdr_simd_stage1_state ref_state, state;
	float ref_di[16], ref_dq[16], di[16], dq[16];
	uint8_t input[1024];
	int ref_wp = 0, wp = 0;
	int pos = 0;

	CHECK(ref_fn && fn);
	for (int i = 0; i < (int)sizeof(input); i++)
		input[i] = (uint8_t)(rng_float(0.0f, 256.0f));
	memset(&ref_state, 0, sizeof(ref_state));
	ref_state.phase = 0x12345678u;
	ref_state.phase_inc = 0x07654321u;
	ref_state.dc_alpha = 0.99997f;
	ref_state.dc_x_i = 3.25f;
	ref_state.dc_x_q = -7.5f;
	ref_state.dc_y_i = 1.5f;
	ref_state.dc_y_q = -2.25f;
	state = ref_state;
	memset(ref_di, 0, sizeof(ref_di));
	memset(ref_dq, 0, sizeof(ref_dq));
	memset(di, 0, sizeof(di));
	memset(dq, 0, sizeof(dq));
	{
		static const int blocks[] = {1, 2, 5, 17, 33, 64, 7, 3};
		/* Use a synthetic NCO table with real trig values. */
		float *nco = malloc(RTLSDR_SIMD_NCO_SIZE * sizeof(float));
		CHECK(nco);
		for (unsigned int i = 0; i < RTLSDR_SIMD_NCO_SIZE; i++)
			nco[i] = cosf(2.0f * (float)M_PI * (float)i /
				      (float)RTLSDR_SIMD_NCO_SIZE);
		for (size_t b = 0; b < sizeof(blocks) / sizeof(blocks[0]); b++) {
			int count = blocks[b];
			ref_fn(&ref_state, input + pos * 2, count, nco,
			       ref_di, ref_dq, &ref_wp, 8, 7);
			fn(&state, input + pos * 2, count, nco,
			   di, dq, &wp, 8, 7);
			pos += count;
			CHECK(ref_state.phase == state.phase);
			CHECK(ref_wp == wp);
			CHECK(fabsf(ref_state.dc_x_i - state.dc_x_i) < 1e-3f);
			CHECK(fabsf(ref_state.dc_x_q - state.dc_x_q) < 1e-3f);
			CHECK(fabsf(ref_state.dc_y_i - state.dc_y_i) < 1e-3f);
			CHECK(fabsf(ref_state.dc_y_q - state.dc_y_q) < 1e-3f);
			for (int i = 0; i < 16; i++) {
				CHECK(fabsf(ref_di[i] - di[i]) < 2e-3f);
				CHECK(fabsf(ref_dq[i] - dq[i]) < 2e-3f);
			}
		}
		free(nco);
	}
}

static void test_dispatch_api(void)
{
	int auto_level;

	CHECK(rtlsdr_simd_level_available(RTL_SIMD_SCALAR));
	CHECK(strcmp(rtlsdr_simd_level_name(RTL_SIMD_SCALAR), "scalar") == 0);
	CHECK(strcmp(rtlsdr_simd_level_name(RTL_SIMD_SSE2), "sse2") == 0);
	CHECK(strcmp(rtlsdr_simd_level_name(RTL_SIMD_AVX), "avx") == 0);
	CHECK(strcmp(rtlsdr_simd_level_name(RTL_SIMD_AVX2_FMA),
		     "avx2+fma") == 0);
	CHECK(strcmp(rtlsdr_simd_level_name(RTL_SIMD_NEON), "neon") == 0);
	CHECK(rtlsdr_simd_level_name(99) != NULL);
	CHECK(rtlsdr_simd_force_level(99) < 0);
	CHECK(rtlsdr_simd_fir_real_for(99) ==
	      rtlsdr_simd_fir_real_for(RTL_SIMD_SCALAR));
	CHECK(rtlsdr_simd_fir_complex_for(99) ==
	      rtlsdr_simd_fir_complex_for(RTL_SIMD_SCALAR));

	for (int level = RTL_SIMD_SCALAR;
	     level <= RTL_SIMD_MAX_LEVEL; level++) {
		if (rtlsdr_simd_level_available(level)) {
			test_kernels_at_level(level);
			compare_stage1(level);
		} else {
			CHECK(rtlsdr_simd_force_level(level) < 0);
		}
	}
	CHECK(rtlsdr_simd_force_level(-1) == 0);
	auto_level = rtlsdr_simd_active_level();
	CHECK(auto_level >= RTL_SIMD_SCALAR &&
	      auto_level <= RTL_SIMD_MAX_LEVEL);
	CHECK(rtlsdr_simd_level_available(auto_level));
}

int main(void)
{
	test_dispatch_api();
	return 0;
}
