/*
 * Internal runtime-dispatched SIMD kernels for rtl-sdr DSP hot paths.
 *
 * The implementation always provides a scalar fallback. x86 builds also
 * provide SSE2, AVX, and AVX2+FMA kernels when supported by the toolchain;
 * the runtime dispatcher checks CPUID and OS AVX state (XCR0) before selecting
 * a higher level.
 */
#ifndef RTL_SIMD_H
#define RTL_SIMD_H

#include <stddef.h>

enum rtlsdr_simd_level {
	RTL_SIMD_SCALAR = 0,
	RTL_SIMD_SSE2 = 1,
	RTL_SIMD_AVX = 2,
	RTL_SIMD_AVX2_FMA = 3
};

typedef float (*rtlsdr_simd_fir_real_fn)(const float *coeffs,
	const float *input, int taps);
typedef void (*rtlsdr_simd_fir_complex_fn)(const float *coeffs,
	const float *input_i, const float *input_q, int taps,
	float *out_i, float *out_q);

/* Selected once per process; RTL_SDR_SIMD=scalar|sse2|avx|avx2 may override
 * with an available level. */
int rtlsdr_simd_active_level(void);
int rtlsdr_simd_level_available(int level);
const char *rtlsdr_simd_level_name(int level);

/* Test/debug override. level < 0 restores automatic detection. Returns 0 on
 * success, -1 for an unknown or unavailable level. Do not change the forced
 * level concurrently with DSP creation. */
int rtlsdr_simd_force_level(int level);

rtlsdr_simd_fir_real_fn rtlsdr_simd_fir_real_for(int level);
rtlsdr_simd_fir_complex_fn rtlsdr_simd_fir_complex_for(int level);

#endif
