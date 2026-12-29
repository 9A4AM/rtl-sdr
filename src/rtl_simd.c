#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <stdatomic.h>

#include "rtl_simd.h"

#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || \
	defined(_M_IX86)
#define RTL_SIMD_X86 1
#ifdef _MSC_VER
#include <intrin.h>
#include <immintrin.h>
#else
#include <immintrin.h>
#endif
#else
#define RTL_SIMD_X86 0
#endif

#if defined(__aarch64__) || defined(__ARM_NEON) || defined(__ARM_NEON__) || \
	defined(RTL_SIMD_HAVE_NEON_OBJECT)
#define RTL_SIMD_COMPILE_NEON 1
#else
#define RTL_SIMD_COMPILE_NEON 0
#endif

#if defined(__linux__) && defined(__arm__) && RTL_SIMD_COMPILE_NEON
#include <sys/auxv.h>
#define RTL_SIMD_HAVE_GETAUXVAL 1
#else
#define RTL_SIMD_HAVE_GETAUXVAL 0
#endif

#if RTL_SIMD_COMPILE_NEON
void rtlsdr_simd_stage1_neon(struct rtlsdr_simd_stage1_state *state,
	const uint8_t *input, int count, const float *nco_table,
	float *delay_i, float *delay_q, int *wp_ptr, int buf_size, int mask);
float rtlsdr_simd_fir_real_neon(const float *coeffs,
	const float *input, int taps);
void rtlsdr_simd_fir_complex_neon(const float *coeffs,
	const float *input_i, const float *input_q, int taps,
	float *out_i, float *out_q);
#endif

#if RTL_SIMD_X86
#if defined(__GNUC__) || defined(__clang__)
#define RTL_SIMD_TARGET_SSE2 __attribute__((target("sse2")))
#define RTL_SIMD_TARGET_AVX __attribute__((target("avx")))
#define RTL_SIMD_TARGET_AVX2 __attribute__((target("avx2,fma")))
#define RTL_SIMD_COMPILE_SSE2 1
#define RTL_SIMD_COMPILE_AVX 1
#define RTL_SIMD_COMPILE_AVX2 1
#elif defined(_MSC_VER)
#define RTL_SIMD_TARGET_SSE2
#define RTL_SIMD_TARGET_AVX
#define RTL_SIMD_TARGET_AVX2
#if defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define RTL_SIMD_COMPILE_SSE2 1
#endif
#if defined(__AVX__)
#define RTL_SIMD_COMPILE_AVX 1
#endif
#if defined(__AVX2__) && defined(__FMA__)
#define RTL_SIMD_COMPILE_AVX2 1
#endif
#endif
#else
#define RTL_SIMD_COMPILE_SSE2 0
#define RTL_SIMD_COMPILE_AVX 0
#define RTL_SIMD_COMPILE_AVX2 0
#endif

#ifndef RTL_SIMD_COMPILE_SSE2
#define RTL_SIMD_COMPILE_SSE2 0
#endif
#ifndef RTL_SIMD_COMPILE_AVX
#define RTL_SIMD_COMPILE_AVX 0
#endif
#ifndef RTL_SIMD_COMPILE_AVX2
#define RTL_SIMD_COMPILE_AVX2 0
#endif

/* ------------------------------------------------------------------ */
/* Scalar fallback                                                     */
/* ------------------------------------------------------------------ */

static float fir_real_scalar(const float *coeffs, const float *input,
	int taps)
{
	float sum = 0.0f;
	int i;

	for (i = 0; i < taps; i++)
		sum += coeffs[i] * input[i];
	return sum;
}

static void fir_complex_scalar(const float *coeffs, const float *input_i,
	const float *input_q, int taps, float *out_i, float *out_q)
{
	float sum_i = 0.0f, sum_q = 0.0f;
	int i;

	for (i = 0; i < taps; i++) {
		float c = coeffs[i];
		sum_i += c * input_i[i];
		sum_q += c * input_q[i];
	}
	*out_i = sum_i;
	*out_q = sum_q;
}

static void stage1_scalar(struct rtlsdr_simd_stage1_state *state,
	const uint8_t *input, int count, const float *nco_table,
	float *delay_i, float *delay_q, int *wp_ptr, int buf_size, int mask)
{
	uint32_t phase = state->phase;
	float x_i = state->dc_x_i, x_q = state->dc_x_q;
	float y_i = state->dc_y_i, y_q = state->dc_y_q;
	float alpha = state->dc_alpha;
	int wp = *wp_ptr;
	int i;

	for (i = 0; i < count; i++) {
		float ri = (float)input[i * 2] - 127.5f;
		float rq = (float)input[i * 2 + 1] - 127.5f;
		uint32_t idx = phase >> 16;
		float c = nco_table[idx];
		float s = nco_table[(idx - RTLSDR_SIMD_NCO_SIZE / 4) &
				    RTLSDR_SIMD_NCO_MASK];
		float mi, mq;

		phase += state->phase_inc;
		y_i = ri - x_i + alpha * y_i;
		y_q = rq - x_q + alpha * y_q;
		x_i = ri;
		x_q = rq;
		mi = y_i * c + y_q * s;
		mq = y_q * c - y_i * s;
		delay_i[wp] = mi;
		delay_i[wp + buf_size] = mi;
		delay_q[wp] = mq;
		delay_q[wp + buf_size] = mq;
		wp = (wp + 1) & mask;
	}
	state->phase = phase;
	state->dc_x_i = x_i;
	state->dc_x_q = x_q;
	state->dc_y_i = y_i;
	state->dc_y_q = y_q;
	*wp_ptr = wp;
}

/* ------------------------------------------------------------------ */
/* x86 SSE2 / AVX / AVX2 kernels                                       */
/* ------------------------------------------------------------------ */

#if RTL_SIMD_COMPILE_SSE2
RTL_SIMD_TARGET_SSE2
static inline float hsum_sse(__m128 v)
{
	float tmp[4];
	_mm_storeu_ps(tmp, v);
	return (tmp[0] + tmp[1]) + (tmp[2] + tmp[3]);
}

RTL_SIMD_TARGET_SSE2
static void stage1_sse2(struct rtlsdr_simd_stage1_state *state,
	const uint8_t *input, int count, const float *nco_table,
	float *delay_i, float *delay_q, int *wp_ptr, int buf_size, int mask)
{
	__m128 xy = _mm_loadu_ps(&state->dc_x_i);
	__m128 xprev = xy;
	__m128 yprev = _mm_shuffle_ps(xy, xy, _MM_SHUFFLE(3, 2, 3, 2));
	__m128 alpha = _mm_set1_ps(state->dc_alpha);
	__m128 bias = _mm_set1_ps(127.5f);
	__m128i zero = _mm_setzero_si128();
	uint32_t phase = state->phase;
	int wp = *wp_ptr;
	int i;

	for (i = 0; i < count; i++) {
		uint16_t word = (uint16_t)input[i * 2] |
			((uint16_t)input[i * 2 + 1] << 8);
		__m128i v = _mm_cvtsi32_si128((int)word);
		__m128 riq;
		__m128 ynew, cv, sv, swapped, res, high;
		uint32_t idx;
		float c, s, mi, mq;

		v = _mm_unpacklo_epi8(v, zero);
		v = _mm_unpacklo_epi16(v, zero);
		riq = _mm_sub_ps(_mm_cvtepi32_ps(v), bias);
		ynew = _mm_add_ps(_mm_sub_ps(riq, xprev),
				  _mm_mul_ps(alpha, yprev));
		xprev = riq;
		yprev = ynew;

		idx = phase >> 16;
		c = nco_table[idx];
		s = nco_table[(idx - RTLSDR_SIMD_NCO_SIZE / 4) &
			      RTLSDR_SIMD_NCO_MASK];
		phase += state->phase_inc;
		cv = _mm_set1_ps(c);
		sv = _mm_set_ps(0.0f, 0.0f, -s, s);
		swapped = _mm_shuffle_ps(ynew, ynew, _MM_SHUFFLE(3, 2, 0, 1));
		res = _mm_add_ps(_mm_mul_ps(ynew, cv), _mm_mul_ps(swapped, sv));
		mi = _mm_cvtss_f32(res);
		high = _mm_shuffle_ps(res, res, 1);
		mq = _mm_cvtss_f32(high);
		delay_i[wp] = mi;
		delay_i[wp + buf_size] = mi;
		delay_q[wp] = mq;
		delay_q[wp + buf_size] = mq;
		wp = (wp + 1) & mask;
	}
	state->phase = phase;
	_mm_storeu_ps(&state->dc_x_i,
		_mm_shuffle_ps(xprev, yprev, _MM_SHUFFLE(1, 0, 1, 0)));
	*wp_ptr = wp;
}

RTL_SIMD_TARGET_SSE2
static float fir_real_sse2(const float *coeffs, const float *input, int taps)
{
	__m128 acc0 = _mm_setzero_ps();
	__m128 acc1 = _mm_setzero_ps();
	int i = 0;

	for (; i + 7 < taps; i += 8) {
		acc0 = _mm_add_ps(acc0, _mm_mul_ps(_mm_loadu_ps(coeffs + i),
						  _mm_loadu_ps(input + i)));
		acc1 = _mm_add_ps(acc1, _mm_mul_ps(_mm_loadu_ps(coeffs + i + 4),
						  _mm_loadu_ps(input + i + 4)));
	}
	for (; i + 3 < taps; i += 4) {
		acc0 = _mm_add_ps(acc0, _mm_mul_ps(_mm_loadu_ps(coeffs + i),
						  _mm_loadu_ps(input + i)));
	}
	{
		float sum = hsum_sse(_mm_add_ps(acc0, acc1));
		for (; i < taps; i++)
			sum += coeffs[i] * input[i];
		return sum;
	}
}

RTL_SIMD_TARGET_SSE2
static void fir_complex_sse2(const float *coeffs, const float *input_i,
	const float *input_q, int taps, float *out_i, float *out_q)
{
	__m128 ai0 = _mm_setzero_ps(), ai1 = _mm_setzero_ps();
	__m128 aq0 = _mm_setzero_ps(), aq1 = _mm_setzero_ps();
	int i = 0;

	for (; i + 7 < taps; i += 8) {
		__m128 c0 = _mm_loadu_ps(coeffs + i);
		__m128 c1 = _mm_loadu_ps(coeffs + i + 4);
		ai0 = _mm_add_ps(ai0, _mm_mul_ps(c0, _mm_loadu_ps(input_i + i)));
		aq0 = _mm_add_ps(aq0, _mm_mul_ps(c0, _mm_loadu_ps(input_q + i)));
		ai1 = _mm_add_ps(ai1, _mm_mul_ps(c1, _mm_loadu_ps(input_i + i + 4)));
		aq1 = _mm_add_ps(aq1, _mm_mul_ps(c1, _mm_loadu_ps(input_q + i + 4)));
	}
	for (; i + 3 < taps; i += 4) {
		__m128 c0 = _mm_loadu_ps(coeffs + i);
		ai0 = _mm_add_ps(ai0, _mm_mul_ps(c0, _mm_loadu_ps(input_i + i)));
		aq0 = _mm_add_ps(aq0, _mm_mul_ps(c0, _mm_loadu_ps(input_q + i)));
	}
	{
		float si = hsum_sse(_mm_add_ps(ai0, ai1));
		float sq = hsum_sse(_mm_add_ps(aq0, aq1));
		for (; i < taps; i++) {
			float c = coeffs[i];
			si += c * input_i[i];
			sq += c * input_q[i];
		}
		*out_i = si;
		*out_q = sq;
	}
}
#endif

#if RTL_SIMD_COMPILE_AVX
RTL_SIMD_TARGET_AVX
static inline float hsum_avx(__m256 v)
{
	__m128 lo = _mm256_castps256_ps128(v);
	__m128 hi = _mm256_extractf128_ps(v, 1);
	return hsum_sse(_mm_add_ps(lo, hi));
}

RTL_SIMD_TARGET_AVX
static float fir_real_avx(const float *coeffs, const float *input, int taps)
{
	__m256 acc0 = _mm256_setzero_ps();
	__m256 acc1 = _mm256_setzero_ps();
	int i = 0;

	for (; i + 15 < taps; i += 16) {
		acc0 = _mm256_add_ps(acc0,
			_mm256_mul_ps(_mm256_loadu_ps(coeffs + i),
				      _mm256_loadu_ps(input + i)));
		acc1 = _mm256_add_ps(acc1,
			_mm256_mul_ps(_mm256_loadu_ps(coeffs + i + 8),
				      _mm256_loadu_ps(input + i + 8)));
	}
	for (; i + 7 < taps; i += 8) {
		acc0 = _mm256_add_ps(acc0,
			_mm256_mul_ps(_mm256_loadu_ps(coeffs + i),
				      _mm256_loadu_ps(input + i)));
	}
	{
		float sum = hsum_avx(_mm256_add_ps(acc0, acc1));
		for (; i < taps; i++)
			sum += coeffs[i] * input[i];
		return sum;
	}
}

RTL_SIMD_TARGET_AVX
static void fir_complex_avx(const float *coeffs, const float *input_i,
	const float *input_q, int taps, float *out_i, float *out_q)
{
	__m256 ai0 = _mm256_setzero_ps(), ai1 = _mm256_setzero_ps();
	__m256 aq0 = _mm256_setzero_ps(), aq1 = _mm256_setzero_ps();
	int i = 0;

	for (; i + 15 < taps; i += 16) {
		__m256 c0 = _mm256_loadu_ps(coeffs + i);
		__m256 c1 = _mm256_loadu_ps(coeffs + i + 8);
		ai0 = _mm256_add_ps(ai0,
			_mm256_mul_ps(c0, _mm256_loadu_ps(input_i + i)));
		aq0 = _mm256_add_ps(aq0,
			_mm256_mul_ps(c0, _mm256_loadu_ps(input_q + i)));
		ai1 = _mm256_add_ps(ai1,
			_mm256_mul_ps(c1, _mm256_loadu_ps(input_i + i + 8)));
		aq1 = _mm256_add_ps(aq1,
			_mm256_mul_ps(c1, _mm256_loadu_ps(input_q + i + 8)));
	}
	for (; i + 7 < taps; i += 8) {
		__m256 c0 = _mm256_loadu_ps(coeffs + i);
		ai0 = _mm256_add_ps(ai0,
			_mm256_mul_ps(c0, _mm256_loadu_ps(input_i + i)));
		aq0 = _mm256_add_ps(aq0,
			_mm256_mul_ps(c0, _mm256_loadu_ps(input_q + i)));
	}
	{
		float si = hsum_avx(_mm256_add_ps(ai0, ai1));
		float sq = hsum_avx(_mm256_add_ps(aq0, aq1));
		for (; i < taps; i++) {
			float c = coeffs[i];
			si += c * input_i[i];
			sq += c * input_q[i];
		}
		*out_i = si;
		*out_q = sq;
	}
}
#endif

#if RTL_SIMD_COMPILE_AVX2
RTL_SIMD_TARGET_AVX2
static void stage1_avx2(struct rtlsdr_simd_stage1_state *state,
	const uint8_t *input, int count, const float *nco_table,
	float *delay_i, float *delay_q, int *wp_ptr, int buf_size, int mask)
{
	__m128 xy = _mm_loadu_ps(&state->dc_x_i);
	__m128 xprev = xy;
	__m128 yprev = _mm_shuffle_ps(xy, xy, _MM_SHUFFLE(3, 2, 3, 2));
	__m128 alpha = _mm_set1_ps(state->dc_alpha);
	__m128 bias = _mm_set1_ps(127.5f);
	__m128i zero = _mm_setzero_si128();
	uint32_t phase = state->phase;
	int wp = *wp_ptr;
	int i;

	for (i = 0; i < count; i++) {
		uint16_t word = (uint16_t)input[i * 2] |
			((uint16_t)input[i * 2 + 1] << 8);
		__m128i v = _mm_cvtsi32_si128((int)word);
		__m128 riq;
		__m128 ynew, cv, sv, swapped, res, high;
		uint32_t idx;
		float c, s, mi, mq;

		v = _mm_unpacklo_epi8(v, zero);
		v = _mm_unpacklo_epi16(v, zero);
		riq = _mm_sub_ps(_mm_cvtepi32_ps(v), bias);
		ynew = _mm_fmadd_ps(alpha, yprev, _mm_sub_ps(riq, xprev));
		xprev = riq;
		yprev = ynew;

		idx = phase >> 16;
		c = nco_table[idx];
		s = nco_table[(idx - RTLSDR_SIMD_NCO_SIZE / 4) &
			      RTLSDR_SIMD_NCO_MASK];
		phase += state->phase_inc;
		cv = _mm_set1_ps(c);
		sv = _mm_set_ps(0.0f, 0.0f, -s, s);
		swapped = _mm_shuffle_ps(ynew, ynew, _MM_SHUFFLE(3, 2, 0, 1));
		res = _mm_fmadd_ps(swapped, sv, _mm_mul_ps(ynew, cv));
		mi = _mm_cvtss_f32(res);
		high = _mm_shuffle_ps(res, res, 1);
		mq = _mm_cvtss_f32(high);
		delay_i[wp] = mi;
		delay_i[wp + buf_size] = mi;
		delay_q[wp] = mq;
		delay_q[wp + buf_size] = mq;
		wp = (wp + 1) & mask;
	}
	state->phase = phase;
	_mm_storeu_ps(&state->dc_x_i,
		_mm_shuffle_ps(xprev, yprev, _MM_SHUFFLE(1, 0, 1, 0)));
	*wp_ptr = wp;
}

RTL_SIMD_TARGET_AVX2
static float fir_real_avx2(const float *coeffs, const float *input, int taps)
{
	__m256 acc0 = _mm256_setzero_ps();
	__m256 acc1 = _mm256_setzero_ps();
	int i = 0;

	for (; i + 15 < taps; i += 16) {
		acc0 = _mm256_fmadd_ps(_mm256_loadu_ps(coeffs + i),
			_mm256_loadu_ps(input + i), acc0);
		acc1 = _mm256_fmadd_ps(_mm256_loadu_ps(coeffs + i + 8),
			_mm256_loadu_ps(input + i + 8), acc1);
	}
	for (; i + 7 < taps; i += 8) {
		acc0 = _mm256_fmadd_ps(_mm256_loadu_ps(coeffs + i),
			_mm256_loadu_ps(input + i), acc0);
	}
	{
		float sum = hsum_avx(_mm256_add_ps(acc0, acc1));
		for (; i < taps; i++)
			sum += coeffs[i] * input[i];
		return sum;
	}
}

RTL_SIMD_TARGET_AVX2
static void fir_complex_avx2(const float *coeffs, const float *input_i,
	const float *input_q, int taps, float *out_i, float *out_q)
{
	__m256 ai0 = _mm256_setzero_ps(), ai1 = _mm256_setzero_ps();
	__m256 aq0 = _mm256_setzero_ps(), aq1 = _mm256_setzero_ps();
	int i = 0;

	for (; i + 15 < taps; i += 16) {
		__m256 c0 = _mm256_loadu_ps(coeffs + i);
		__m256 c1 = _mm256_loadu_ps(coeffs + i + 8);
		ai0 = _mm256_fmadd_ps(c0, _mm256_loadu_ps(input_i + i), ai0);
		aq0 = _mm256_fmadd_ps(c0, _mm256_loadu_ps(input_q + i), aq0);
		ai1 = _mm256_fmadd_ps(c1, _mm256_loadu_ps(input_i + i + 8), ai1);
		aq1 = _mm256_fmadd_ps(c1, _mm256_loadu_ps(input_q + i + 8), aq1);
	}
	for (; i + 7 < taps; i += 8) {
		__m256 c0 = _mm256_loadu_ps(coeffs + i);
		ai0 = _mm256_fmadd_ps(c0, _mm256_loadu_ps(input_i + i), ai0);
		aq0 = _mm256_fmadd_ps(c0, _mm256_loadu_ps(input_q + i), aq0);
	}
	{
		float si = hsum_avx(_mm256_add_ps(ai0, ai1));
		float sq = hsum_avx(_mm256_add_ps(aq0, aq1));
		for (; i < taps; i++) {
			float c = coeffs[i];
			si += c * input_i[i];
			sq += c * input_q[i];
		}
		*out_i = si;
		*out_q = sq;
	}
}
#endif

/* ------------------------------------------------------------------ */
/* CPU capability detection                                            */
/* ------------------------------------------------------------------ */

#if RTL_SIMD_X86
#ifdef _MSC_VER
static void simd_cpuid(uint32_t leaf, uint32_t sub,
	uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d)
{
	int regs[4];
	__cpuidex(regs, (int)leaf, (int)sub);
	*a = (uint32_t)regs[0];
	*b = (uint32_t)regs[1];
	*c = (uint32_t)regs[2];
	*d = (uint32_t)regs[3];
}
#else
static void simd_cpuid(uint32_t leaf, uint32_t sub,
	uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d)
{
#if defined(__i386__) && defined(__PIC__)
	uint32_t ebx;
	__asm__ volatile(
		"xchgl %%ebx, %1\n\t"
		"cpuid\n\t"
		"xchgl %%ebx, %1"
		: "=a"(*a), "=r"(ebx), "=c"(*c), "=d"(*d)
		: "0"(leaf), "2"(sub)
		: "memory");
	*b = ebx;
#else
	__asm__ volatile("cpuid"
		: "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d)
		: "a"(leaf), "c"(sub)
		: "memory");
#endif
}
#endif

#ifdef _MSC_VER
static uint64_t simd_xgetbv0(void)
{
	return (uint64_t)_xgetbv(0);
}
#else
static uint64_t simd_xgetbv0(void)
{
	uint32_t lo, hi;
	__asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
	return ((uint64_t)hi << 32) | lo;
}
#endif

static int cpu_has_sse2(void)
{
	uint32_t a, b, c, d;
	simd_cpuid(1, 0, &a, &b, &c, &d);
	return (d & (1u << 26)) != 0;
}

static int cpu_has_avx_usable(void)
{
	uint32_t a, b, c, d;
	simd_cpuid(1, 0, &a, &b, &c, &d);
	if (!(c & (1u << 28)) || !(c & (1u << 27)))
		return 0;
	return (simd_xgetbv0() & 0x6u) == 0x6u;
}

static int cpu_has_fma(void)
{
	uint32_t a, b, c, d;
	simd_cpuid(1, 0, &a, &b, &c, &d);
	return (c & (1u << 12)) != 0;
}

static int cpu_has_avx2(void)
{
	uint32_t a, b, c, d;
	uint32_t max_leaf;
	simd_cpuid(0, 0, &max_leaf, &b, &c, &d);
	if (max_leaf < 7)
		return 0;
	simd_cpuid(7, 0, &a, &b, &c, &d);
	return (b & (1u << 5)) != 0;
}
#endif

int rtlsdr_simd_level_available(int level)
{
	switch (level) {
	case RTL_SIMD_SCALAR:
		return 1;
	case RTL_SIMD_SSE2:
#if RTL_SIMD_COMPILE_SSE2
		return cpu_has_sse2();
#else
		return 0;
#endif
	case RTL_SIMD_AVX:
#if RTL_SIMD_COMPILE_AVX
		return cpu_has_avx_usable();
#else
		return 0;
#endif
	case RTL_SIMD_AVX2_FMA:
#if RTL_SIMD_COMPILE_AVX2
		return cpu_has_avx_usable() && cpu_has_avx2() && cpu_has_fma();
#else
		return 0;
#endif
	case RTL_SIMD_NEON:
#if RTL_SIMD_COMPILE_NEON
#if defined(__aarch64__) || defined(__ARM_NEON) || defined(__ARM_NEON__)
		return 1;
#elif RTL_SIMD_HAVE_GETAUXVAL
		return (getauxval(AT_HWCAP) & (1ul << 12)) != 0;
#else
		return 0;
#endif
#else
		return 0;
#endif
	default:
		return 0;
	}
}

static int detect_best_level(void)
{
#if RTL_SIMD_COMPILE_NEON
	if (rtlsdr_simd_level_available(RTL_SIMD_NEON))
		return RTL_SIMD_NEON;
#endif
#if RTL_SIMD_COMPILE_AVX2
	if (rtlsdr_simd_level_available(RTL_SIMD_AVX2_FMA))
		return RTL_SIMD_AVX2_FMA;
#endif
#if RTL_SIMD_COMPILE_AVX
	if (rtlsdr_simd_level_available(RTL_SIMD_AVX))
		return RTL_SIMD_AVX;
#endif
#if RTL_SIMD_COMPILE_SSE2
	if (rtlsdr_simd_level_available(RTL_SIMD_SSE2))
		return RTL_SIMD_SSE2;
#endif
	return RTL_SIMD_SCALAR;
}

static int simd_name_equal(const char *a, const char *b)
{
	while (*a && *b) {
		if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
			return 0;
		a++;
		b++;
	}
	return *a == '\0' && *b == '\0';
}

static int parse_level_name(const char *s)
{
	if (!s)
		return -1;
	if (simd_name_equal(s, "scalar") || simd_name_equal(s, "none") ||
	    simd_name_equal(s, "off"))
		return RTL_SIMD_SCALAR;
	if (simd_name_equal(s, "sse2") || simd_name_equal(s, "sse"))
		return RTL_SIMD_SSE2;
	if (simd_name_equal(s, "avx"))
		return RTL_SIMD_AVX;
	if (simd_name_equal(s, "avx2") || simd_name_equal(s, "avx2+fma") ||
	    simd_name_equal(s, "avx2_fma"))
		return RTL_SIMD_AVX2_FMA;
	if (simd_name_equal(s, "neon") || simd_name_equal(s, "asimd"))
		return RTL_SIMD_NEON;
	return -1;
}

static pthread_once_t simd_once = PTHREAD_ONCE_INIT;
static atomic_int simd_selected_level;

static void simd_init_once(void)
{
	int best = detect_best_level();
	const char *env = getenv("RTL_SDR_SIMD");

	if (env && *env) {
		int requested = parse_level_name(env);
		if (requested >= 0 && rtlsdr_simd_level_available(requested))
			best = requested;
	}
	atomic_store(&simd_selected_level, best);
}

int rtlsdr_simd_active_level(void)
{
	pthread_once(&simd_once, simd_init_once);
	return atomic_load(&simd_selected_level);
}

int rtlsdr_simd_force_level(int level)
{
	pthread_once(&simd_once, simd_init_once);
	if (level < 0) {
		atomic_store(&simd_selected_level, detect_best_level());
		return 0;
	}
	if (level > RTL_SIMD_MAX_LEVEL ||
	    !rtlsdr_simd_level_available(level))
		return -1;
	atomic_store(&simd_selected_level, level);
	return 0;
}

const char *rtlsdr_simd_level_name(int level)
{
	switch (level) {
	case RTL_SIMD_SCALAR:
		return "scalar";
	case RTL_SIMD_SSE2:
		return "sse2";
	case RTL_SIMD_AVX:
		return "avx";
	case RTL_SIMD_AVX2_FMA:
		return "avx2+fma";
	case RTL_SIMD_NEON:
		return "neon";
	default:
		return "unknown";
	}
}

rtlsdr_simd_fir_real_fn rtlsdr_simd_fir_real_for(int level)
{
	switch (level) {
#if RTL_SIMD_COMPILE_SSE2
	case RTL_SIMD_SSE2:
		return fir_real_sse2;
#endif
#if RTL_SIMD_COMPILE_AVX
	case RTL_SIMD_AVX:
		return fir_real_avx;
#endif
#if RTL_SIMD_COMPILE_AVX2
	case RTL_SIMD_AVX2_FMA:
		return fir_real_avx2;
#endif
#if RTL_SIMD_COMPILE_NEON
	case RTL_SIMD_NEON:
		return rtlsdr_simd_fir_real_neon;
#endif
	default:
		return fir_real_scalar;
	}
}

rtlsdr_simd_fir_complex_fn rtlsdr_simd_fir_complex_for(int level)
{
	switch (level) {
#if RTL_SIMD_COMPILE_SSE2
	case RTL_SIMD_SSE2:
		return fir_complex_sse2;
#endif
#if RTL_SIMD_COMPILE_AVX
	case RTL_SIMD_AVX:
		return fir_complex_avx;
#endif
#if RTL_SIMD_COMPILE_AVX2
	case RTL_SIMD_AVX2_FMA:
		return fir_complex_avx2;
#endif
#if RTL_SIMD_COMPILE_NEON
	case RTL_SIMD_NEON:
		return rtlsdr_simd_fir_complex_neon;
#endif
	default:
		return fir_complex_scalar;
	}
}

rtlsdr_simd_stage1_fn rtlsdr_simd_stage1_for(int level)
{
	switch (level) {
#if RTL_SIMD_COMPILE_SSE2
	case RTL_SIMD_SSE2:
		return stage1_sse2;
#endif
#if RTL_SIMD_COMPILE_AVX
	case RTL_SIMD_AVX:
		return stage1_sse2;
#endif
#if RTL_SIMD_COMPILE_AVX2
	case RTL_SIMD_AVX2_FMA:
		return stage1_avx2;
#endif
#if RTL_SIMD_COMPILE_NEON
	case RTL_SIMD_NEON:
		return rtlsdr_simd_stage1_neon;
#endif
	default:
		return stage1_scalar;
	}
}
