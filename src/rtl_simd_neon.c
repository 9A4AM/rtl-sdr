#include "rtl_simd.h"

#if defined(__aarch64__) || defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>

#if defined(__aarch64__)
#define RTL_NEON_FMA2 vfma_f32
#define RTL_NEON_FMA4 vfmaq_f32
#else
#define RTL_NEON_FMA2 vmla_f32
#define RTL_NEON_FMA4 vmlaq_f32
#endif

void rtlsdr_simd_stage1_neon(struct rtlsdr_simd_stage1_state *state,
	const uint8_t *input, int count, const float *nco_table,
	float *delay_i, float *delay_q, int *wp_ptr, int buf_size, int mask)
{
	float32x2_t xprev = vld1_f32(&state->dc_x_i);
	float32x2_t yprev = vld1_f32(&state->dc_y_i);
	float32x2_t alpha = vdup_n_f32(state->dc_alpha);
	uint32_t phase = state->phase;
	int wp = *wp_ptr;
	int i;

	for (i = 0; i < count; i++) {
		float32x2_t riq;
		float32x2_t ynew, yc, swapped, sv, res;
		uint32_t idx;
		float c, s, mi, mq;

		riq = vset_lane_f32((float)input[i * 2 + 1] - 127.5f,
			vset_lane_f32((float)input[i * 2] - 127.5f,
				vdup_n_f32(0.0f), 0), 1);
		ynew = RTL_NEON_FMA2(vsub_f32(riq, xprev), alpha, yprev);
		xprev = riq;
		yprev = ynew;

		idx = phase >> 16;
		c = nco_table[idx];
		s = nco_table[(idx - RTLSDR_SIMD_NCO_SIZE / 4) &
			      RTLSDR_SIMD_NCO_MASK];
		phase += state->phase_inc;
		yc = vmul_f32(ynew, vdup_n_f32(c));
		swapped = vrev64_f32(ynew);
		sv = vset_lane_f32(-s, vdup_n_f32(s), 1);
		res = RTL_NEON_FMA2(yc, swapped, sv);
		mi = vget_lane_f32(res, 0);
		mq = vget_lane_f32(res, 1);
		delay_i[wp] = mi;
		delay_i[wp + buf_size] = mi;
		delay_q[wp] = mq;
		delay_q[wp + buf_size] = mq;
		wp = (wp + 1) & mask;
	}
	state->phase = phase;
	vst1_f32(&state->dc_x_i, xprev);
	vst1_f32(&state->dc_y_i, yprev);
	*wp_ptr = wp;
}

float rtlsdr_simd_fir_real_neon(const float *coeffs, const float *input, int taps)
{
	float32x4_t acc0 = vdupq_n_f32(0.0f);
	float32x4_t acc1 = vdupq_n_f32(0.0f);
	int i = 0;

	for (; i + 7 < taps; i += 8) {
		acc0 = RTL_NEON_FMA4(acc0, vld1q_f32(coeffs + i),
				 vld1q_f32(input + i));
		acc1 = RTL_NEON_FMA4(acc1, vld1q_f32(coeffs + i + 4),
				 vld1q_f32(input + i + 4));
	}
	for (; i + 3 < taps; i += 4)
		acc0 = RTL_NEON_FMA4(acc0, vld1q_f32(coeffs + i),
				 vld1q_f32(input + i));
	{
		float tmp[4];
		float sum;
		vst1q_f32(tmp, vaddq_f32(acc0, acc1));
		sum = (tmp[0] + tmp[1]) + (tmp[2] + tmp[3]);
		for (; i < taps; i++)
			sum += coeffs[i] * input[i];
		return sum;
	}
}

void rtlsdr_simd_fir_complex_neon(const float *coeffs, const float *input_i,
	const float *input_q, int taps, float *out_i, float *out_q)
{
	float32x4_t ai0 = vdupq_n_f32(0.0f), ai1 = vdupq_n_f32(0.0f);
	float32x4_t aq0 = vdupq_n_f32(0.0f), aq1 = vdupq_n_f32(0.0f);
	int i = 0;

	for (; i + 7 < taps; i += 8) {
		float32x4_t c0 = vld1q_f32(coeffs + i);
		float32x4_t c1 = vld1q_f32(coeffs + i + 4);
		ai0 = RTL_NEON_FMA4(ai0, c0, vld1q_f32(input_i + i));
		aq0 = RTL_NEON_FMA4(aq0, c0, vld1q_f32(input_q + i));
		ai1 = RTL_NEON_FMA4(ai1, c1, vld1q_f32(input_i + i + 4));
		aq1 = RTL_NEON_FMA4(aq1, c1, vld1q_f32(input_q + i + 4));
	}
	for (; i + 3 < taps; i += 4) {
		float32x4_t c0 = vld1q_f32(coeffs + i);
		ai0 = RTL_NEON_FMA4(ai0, c0, vld1q_f32(input_i + i));
		aq0 = RTL_NEON_FMA4(aq0, c0, vld1q_f32(input_q + i));
	}
	{
		float ti[4], tq[4];
		float si, sq;
		vst1q_f32(ti, vaddq_f32(ai0, ai1));
		vst1q_f32(tq, vaddq_f32(aq0, aq1));
		si = (ti[0] + ti[1]) + (ti[2] + ti[3]);
		sq = (tq[0] + tq[1]) + (tq[2] + tq[3]);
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
