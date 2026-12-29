#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "rtl_dsp.h"
#include "rtl_simd.h"
#include "rtl_tcp_digital_dsp.h"
#include "rtl_tcp_digital_proto.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define USB_FS_HZ 24000.0
#define USB_PASS_HZ 2800.0
#define USB_STOP_HZ 3000.0
#define USB_ATTEN_DB 125.0

struct rtl_tcp_digital_channel_dsp {
	struct rtlsdr_dsp *ddc;
	uint32_t capture_rate;
	int usb_taps;
	int usb_buf_size;
	int usb_mask;
	int usb_wp;
	int decim_count;
	uint32_t nco_phase;
	float *coeffs;
	float *delay_i;
	float *delay_q;
	rtlsdr_simd_fir_real_fn fir_fn;
};

static double bessel_i0(double x)
{
	double sum = 1.0;
	double term = 1.0;
	double half = x / 2.0;
	int k;

	for (k = 1; k < 80; k++) {
		term *= (half / (double)k) * (half / (double)k);
		sum += term;
		if (term < sum * 1e-16)
			break;
	}
	return sum;
}

static int next_pow2_int(int n)
{
	int p = 1;
	while (p < n)
		p <<= 1;
	return p;
}

static int design_usb_filter(float **coeffs_out, int *taps_out)
{
	double df = (USB_STOP_HZ - USB_PASS_HZ) / USB_FS_HZ;
	double fc = (USB_PASS_HZ + USB_STOP_HZ) / (2.0 * USB_FS_HZ);
	double beta = 0.1102 * (USB_ATTEN_DB - 8.7);
	double n_est = (USB_ATTEN_DB - 8.0) /
		(2.285 * 2.0 * M_PI * df);
	int n = (int)ceil(n_est) + 1;
	int mid;
	int i;
	double *tmp;
	double sum = 0.0;
	float *coeffs;
	double i0beta;

	if ((n & 1) == 0)
		n++;
	if (n < 3)
		n = 3;
	mid = (n - 1) / 2;
	tmp = (double *)malloc((size_t)n * sizeof(*tmp));
	if (!tmp)
		return -1;
	i0beta = bessel_i0(beta);
	for (i = 0; i < n; i++) {
		int k = i - mid;
		double x = (double)k / (double)mid;
		double window;
		double ideal;
		double arg = beta * sqrt(fmax(0.0, 1.0 - x * x));

		if (k == 0)
			ideal = 2.0 * fc;
		else
			ideal = sin(2.0 * M_PI * fc * k) / (M_PI * k);
		window = bessel_i0(arg) / i0beta;
		tmp[i] = ideal * window;
		sum += tmp[i];
	}
	coeffs = (float *)malloc((size_t)n * sizeof(*coeffs));
	if (!coeffs) {
		free(tmp);
		return -1;
	}
	/* Store reversed so the contiguous oldest-to-newest delay segment can
	 * be multiplied directly by coeffs[0..taps-1]. */
	for (i = 0; i < n; i++)
		coeffs[n - 1 - i] = (float)(tmp[i] / sum);
	free(tmp);
	*coeffs_out = coeffs;
	*taps_out = n;
	return 0;
}

struct rtl_tcp_digital_channel_dsp *rtl_tcp_digital_channel_dsp_create(
	uint32_t capture_rate, int64_t ddc_offset_hz)
{
	struct rtl_tcp_digital_channel_dsp *dsp;
	int buf_size;

	if (capture_rate < RTL_TCP_DIGITAL_DDC_RATE_HZ ||
	    capture_rate % RTL_TCP_DIGITAL_DDC_RATE_HZ != 0 ||
	    capture_rate / RTL_TCP_DIGITAL_DDC_RATE_HZ > 4096)
		return NULL;
	if (rtlsdr_dsp_validate(capture_rate, RTL_TCP_DIGITAL_DDC_RATE_HZ,
			8000, ddc_offset_hz, NULL) < 0)
		return NULL;
	dsp = (struct rtl_tcp_digital_channel_dsp *)calloc(1, sizeof(*dsp));
	if (!dsp)
		return NULL;
	dsp->capture_rate = capture_rate;
	dsp->ddc = rtlsdr_dsp_create(capture_rate,
		RTL_TCP_DIGITAL_DDC_RATE_HZ, 8000, ddc_offset_hz);
	if (!dsp->ddc) {
		free(dsp);
		return NULL;
	}
	if (design_usb_filter(&dsp->coeffs, &dsp->usb_taps) < 0)
		goto fail;
	buf_size = next_pow2_int(dsp->usb_taps);
	dsp->usb_buf_size = buf_size;
	dsp->usb_mask = buf_size - 1;
	dsp->delay_i = (float *)calloc((size_t)buf_size * 2, sizeof(float));
	dsp->delay_q = (float *)calloc((size_t)buf_size * 2, sizeof(float));
	if (!dsp->delay_i || !dsp->delay_q)
		goto fail;
	dsp->fir_fn = rtlsdr_simd_fir_real_for(rtlsdr_simd_active_level());
	return dsp;

fail:
	rtl_tcp_digital_channel_dsp_destroy(dsp);
	return NULL;
}

void rtl_tcp_digital_channel_dsp_destroy(
	struct rtl_tcp_digital_channel_dsp *dsp)
{
	if (!dsp)
		return;
	rtlsdr_dsp_destroy(dsp->ddc);
	free(dsp->coeffs);
	free(dsp->delay_i);
	free(dsp->delay_q);
	free(dsp);
}

int rtl_tcp_digital_channel_dsp_process(
	struct rtl_tcp_digital_channel_dsp *dsp,
	const uint8_t *input, size_t input_len,
	int16_t *scratch,
	float *output, size_t output_capacity, size_t *output_len)
{
	size_t ddc_components = 0;
	size_t out_idx = 0;
	size_t samples, i;

	if (!output_len)
		return -1;
	*output_len = 0;
	if (!dsp || !input || !scratch || !output ||
	    (input_len & 1) || output_capacity == 0)
		return -1;
	if (rtlsdr_dsp_process(dsp->ddc, input, input_len, scratch,
			input_len, &ddc_components) < 0 || (ddc_components & 1))
		return -1;
	samples = ddc_components / 2;
	for (i = 0; i < samples; i++) {
		int wp = dsp->usb_wp;
		float in_i = (float)scratch[i * 2];
		float in_q = (float)scratch[i * 2 + 1];

		/* Mirrored delay lines keep the full FIR window contiguous. */
		dsp->delay_i[wp] = in_i;
		dsp->delay_i[wp + dsp->usb_buf_size] = in_i;
		dsp->delay_q[wp] = in_q;
		dsp->delay_q[wp + dsp->usb_buf_size] = in_q;
		dsp->usb_wp = (wp + 1) & dsp->usb_mask;
		if (++dsp->decim_count < 2)
			continue;
		dsp->decim_count = 0;
		if (out_idx >= output_capacity)
			return -1;
		{
			int start = (int)(((unsigned)dsp->usb_wp -
				(unsigned)dsp->usb_taps) &
				(unsigned)dsp->usb_mask);
			float real;
			uint32_t quadrant =
				(dsp->nco_phase >> 30) & 3u;

			/* Shift +3000 Hz at 12 kHz is exactly one quarter cycle;
			 * each output only needs I (even) or Q (odd). */
			if (quadrant == 0 || quadrant == 2) {
				float sum = dsp->fir_fn(dsp->coeffs,
					dsp->delay_i + start, dsp->usb_taps);
				real = quadrant == 0 ? sum : -sum;
			} else {
				float sum = dsp->fir_fn(dsp->coeffs,
					dsp->delay_q + start, dsp->usb_taps);
				real = quadrant == 1 ? -sum : sum;
			}
			dsp->nco_phase += 0x40000000u;
			output[out_idx++] = real * (1.0f / 32768.0f);
		}
	}
	*output_len = out_idx;
	return 0;
}

uint64_t rtl_tcp_digital_channel_dsp_group_delay(
	const struct rtl_tcp_digital_channel_dsp *dsp)
{
	uint64_t ddc_delay, usb_delay;

	if (!dsp)
		return 0;
	ddc_delay = rtlsdr_dsp_delay_samples(dsp->ddc);
	usb_delay = ((uint64_t)(dsp->usb_taps - 1) / 2) *
		((uint64_t)dsp->capture_rate / RTL_TCP_DIGITAL_DDC_RATE_HZ);
	return ddc_delay + usb_delay;
}
