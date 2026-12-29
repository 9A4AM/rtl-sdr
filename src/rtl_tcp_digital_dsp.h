/*
 * Format 0 digital channel DSP: complex DDC to 24 kHz, one-sided 200..5800 Hz
 * USB real-audio extraction, and 2:1 decimation to 12 kHz float32.
 */
#ifndef RTL_TCP_DIGITAL_DSP_H
#define RTL_TCP_DIGITAL_DSP_H

#include <stddef.h>
#include <stdint.h>

struct rtl_tcp_digital_channel_dsp;

/* ddc_offset_hz is the desired DDC centre (dial + 3000 Hz) minus the logical
 * capture centre. capture_rate must be an exact multiple of 24000 Hz. */
struct rtl_tcp_digital_channel_dsp *rtl_tcp_digital_channel_dsp_create(
	uint32_t capture_rate, int64_t ddc_offset_hz);

void rtl_tcp_digital_channel_dsp_destroy(
	struct rtl_tcp_digital_channel_dsp *dsp);

/* input is interleaved unsigned I/Q bytes. scratch must hold at least
 * input_len int16_t components (the same contract as rtlsdr_dsp_process).
 * Output is signed float32 normalized to full scale (1.0 == 32768 internal
 * units), 12 kHz real audio, produced continuously across arbitrary chunks. */
int rtl_tcp_digital_channel_dsp_process(
	struct rtl_tcp_digital_channel_dsp *dsp,
	const uint8_t *input, size_t input_len,
	int16_t *scratch,
	float *output, size_t output_capacity, size_t *output_len);

/* Fixed total filter delay expressed in capture-input samples. */
uint64_t rtl_tcp_digital_channel_dsp_group_delay(
	const struct rtl_tcp_digital_channel_dsp *dsp);

#endif
