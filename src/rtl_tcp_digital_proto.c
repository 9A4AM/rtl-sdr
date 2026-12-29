#include <stdio.h>
#include <string.h>

#include "rtl_tcp_digital_proto.h"
#include "rtl_dsp.h"

static uint16_t get_be16(const uint8_t *p)
{
	return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t get_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint64_t get_be64(const uint8_t *p)
{
	return ((uint64_t)get_be32(p) << 32) | get_be32(p + 4);
}

static void put_be16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}

static void put_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static void put_be64(uint8_t *p, uint64_t v)
{
	put_be32(p, (uint32_t)(v >> 32));
	put_be32(p + 4, (uint32_t)v);
}

void rtl_tcp_digital_write_be_f32(uint8_t *out, float value)
{
	uint32_t bits;
	memcpy(&bits, &value, sizeof(bits));
	put_be32(out, bits);
}

float rtl_tcp_digital_read_be_f32(const uint8_t *in)
{
	uint32_t bits = get_be32(in);
	float value;
	memcpy(&value, &bits, sizeof(value));
	return value;
}

int rtl_tcp_digital_header_complete(const uint8_t *buf, size_t len)
{
	if (!buf)
		return -1;
	if (len < RTL_TCP_DIGITAL_HEADER_SIZE)
		return 0;
	return 1;
}

int rtl_tcp_digital_decode_header(const uint8_t *buf, size_t len,
	struct rtl_tcp_digital_frame_header *hdr)
{
	uint32_t body_len;

	if (!buf || !hdr || len < RTL_TCP_DIGITAL_HEADER_SIZE)
		return -1;
	if (memcmp(buf, RTL_TCP_DIGITAL_MAGIC, 4) != 0)
		return -1;
	if (buf[4] != RTL_TCP_DIGITAL_VERSION)
		return -1;
	if (buf[5] < RTL_TCP_DIGITAL_FRAME_REQUEST ||
	    buf[5] > RTL_TCP_DIGITAL_FRAME_END)
		return -1;
	body_len = get_be32(buf + 8);
	if (body_len > RTL_TCP_DIGITAL_MAX_FRAME_SIZE -
			RTL_TCP_DIGITAL_HEADER_SIZE)
		return -1;
	hdr->version = buf[4];
	hdr->type = buf[5];
	hdr->flags = get_be16(buf + 6);
	hdr->body_len = body_len;
	return 0;
}

int rtl_tcp_digital_encode_header(uint8_t *out, uint8_t type,
	uint16_t flags, uint32_t body_len)
{
	if (!out || body_len > RTL_TCP_DIGITAL_MAX_FRAME_SIZE -
			RTL_TCP_DIGITAL_HEADER_SIZE)
		return -1;
	memcpy(out, RTL_TCP_DIGITAL_MAGIC, 4);
	out[4] = RTL_TCP_DIGITAL_VERSION;
	out[5] = type;
	put_be16(out + 6, flags);
	put_be32(out + 8, body_len);
	return 0;
}

int rtl_tcp_digital_encode_request(const struct rtl_tcp_digital_request *req,
	uint8_t *out, size_t cap)
{
	size_t body_len, total;
	size_t i;

	if (!req || !out || req->channel_count < 1 ||
	    req->channel_count > RTL_TCP_DIGITAL_MAX_CHANNELS)
		return -1;
	body_len = 8u + (size_t)req->channel_count * 16u;
	total = RTL_TCP_DIGITAL_HEADER_SIZE + body_len;
	if (total > RTL_TCP_DIGITAL_MAX_REQUEST_FRAME || total > cap)
		return -1;
	if (rtl_tcp_digital_encode_header(out, RTL_TCP_DIGITAL_FRAME_REQUEST,
			0, (uint32_t)body_len) < 0)
		return -1;
	put_be16(out + 12, req->format);
	put_be16(out + 14, req->channel_count);
	put_be32(out + 16, req->reserved);
	for (i = 0; i < req->channel_count; i++) {
		uint8_t *p = out + 20 + i * 16;
		put_be32(p, req->channels[i].channel_id);
		put_be32(p + 4, req->channels[i].freq_hz);
		put_be32(p + 8, req->channels[i].output_rate_hz);
		put_be32(p + 12, req->channels[i].bandwidth_hz);
	}
	return (int)total;
}

int rtl_tcp_digital_decode_request(const uint8_t *buf, size_t len,
	struct rtl_tcp_digital_request *req)
{
	struct rtl_tcp_digital_frame_header hdr;
	size_t expected;
	size_t i;

	if (!buf || !req || len > RTL_TCP_DIGITAL_MAX_REQUEST_FRAME ||
	    len < RTL_TCP_DIGITAL_HEADER_SIZE)
		return -1;
	if (rtl_tcp_digital_decode_header(buf, len, &hdr) < 0 ||
	    hdr.type != RTL_TCP_DIGITAL_FRAME_REQUEST || hdr.flags != 0 ||
	    hdr.body_len < 8 || hdr.body_len > RTL_TCP_DIGITAL_REQUEST_BODY_MAX)
		return -1;
	expected = RTL_TCP_DIGITAL_HEADER_SIZE + hdr.body_len;
	if (len != expected)
		return -1;
	memset(req, 0, sizeof(*req));
	req->format = get_be16(buf + 12);
	req->channel_count = get_be16(buf + 14);
	req->reserved = get_be32(buf + 16);
	if (req->channel_count < 1 ||
	    req->channel_count > RTL_TCP_DIGITAL_MAX_CHANNELS)
		return -1;
	if (hdr.body_len != 8u + (uint32_t)req->channel_count * 16u)
		return -1;
	for (i = 0; i < req->channel_count; i++) {
		const uint8_t *p = buf + 20 + i * 16;
		struct rtl_tcp_digital_channel_req *ch = &req->channels[i];
		ch->channel_id = get_be32(p);
		ch->freq_hz = get_be32(p + 4);
		ch->output_rate_hz = get_be32(p + 8);
		ch->bandwidth_hz = get_be32(p + 12);
	}
	return 0;
}

int rtl_tcp_digital_validate_request(const struct rtl_tcp_digital_request *req,
	uint32_t capture_freq_hz, uint32_t capture_sample_rate,
	int *error_code, char *err, size_t errlen)
{
	int code = RTL_TCP_DIGITAL_ERR_NONE;
	const char *msg = NULL;
	uint64_t ratio;
	int64_t band_lo, band_hi;
	size_t i, j;

	if (error_code)
		*error_code = RTL_TCP_DIGITAL_ERR_NONE;
	if (err && errlen)
		err[0] = '\0';
	if (!req) {
		code = RTL_TCP_DIGITAL_ERR_MALFORMED;
		msg = "missing request";
		goto fail;
	}
	if (req->reserved != 0) {
		code = RTL_TCP_DIGITAL_ERR_MALFORMED;
		msg = "reserved field must be zero";
		goto fail;
	}
	if (req->format != RTL_TCP_DIGITAL_FORMAT_USB_12K) {
		code = RTL_TCP_DIGITAL_ERR_FORMAT;
		msg = "unsupported capture format";
		goto fail;
	}
	if (req->channel_count < 1 ||
	    req->channel_count > RTL_TCP_DIGITAL_MAX_CHANNELS) {
		code = RTL_TCP_DIGITAL_ERR_CHANNEL_COUNT;
		msg = "channel count must be 1..16";
		goto fail;
	}
	if (capture_sample_rate < RTL_TCP_DIGITAL_DDC_RATE_HZ ||
	    capture_sample_rate % RTL_TCP_DIGITAL_DDC_RATE_HZ != 0) {
		code = RTL_TCP_DIGITAL_ERR_CAPTURE_RATE;
		msg = "capture rate must be an exact multiple of 24000 Hz";
		goto fail;
	}
	ratio = capture_sample_rate / RTL_TCP_DIGITAL_DDC_RATE_HZ;
	if (ratio < 1 || ratio > 4096) {
		code = RTL_TCP_DIGITAL_ERR_CAPTURE_RATE;
		msg = "capture rate ratio is out of range";
		goto fail;
	}
	band_lo = (int64_t)capture_freq_hz -
		(int64_t)capture_sample_rate / 2;
	band_hi = (int64_t)capture_freq_hz +
		(int64_t)capture_sample_rate / 2;
	for (i = 0; i < req->channel_count; i++) {
		const struct rtl_tcp_digital_channel_req *ch =
			&req->channels[i];
		uint32_t bw = ch->bandwidth_hz;
		int64_t lo, hi, offset;
		uint64_t effective_bw;

		for (j = 0; j < i; j++) {
			if (req->channels[j].channel_id == ch->channel_id) {
				code = RTL_TCP_DIGITAL_ERR_CHANNEL_ID;
				msg = "duplicate channel_id";
				goto fail;
			}
		}
		if (ch->output_rate_hz != RTL_TCP_DIGITAL_OUTPUT_RATE_HZ) {
			code = RTL_TCP_DIGITAL_ERR_OUTPUT_RATE;
			msg = "format 0 output rate must be 12000 Hz";
			goto fail;
		}
		if (bw == 0)
			bw = RTL_TCP_DIGITAL_MIN_BANDWIDTH_HZ;
		if (bw < RTL_TCP_DIGITAL_MIN_BANDWIDTH_HZ ||
		    bw > RTL_TCP_DIGITAL_MAX_BANDWIDTH_HZ) {
			code = RTL_TCP_DIGITAL_ERR_BANDWIDTH;
			msg = "format 0 bandwidth must be 6000..9600 Hz";
			goto fail;
		}
		lo = (int64_t)ch->freq_hz - RTL_TCP_DIGITAL_DC_GUARD_HZ;
		hi = (int64_t)ch->freq_hz + (int64_t)bw +
			RTL_TCP_DIGITAL_DC_GUARD_HZ;
		if ((int64_t)capture_freq_hz >= lo &&
		    (int64_t)capture_freq_hz <= hi) {
			code = RTL_TCP_DIGITAL_ERR_DC_GUARD;
			msg = "channel window contains capture DC guard";
			goto fail;
		}
		if (lo < band_lo || hi > band_hi) {
			code = RTL_TCP_DIGITAL_ERR_OUT_OF_BAND;
			msg = "channel window does not fit inside capture band";
			goto fail;
		}
		/* DDC is centered at dial+3 kHz and covers +/-4 kHz; this keeps
		 * the filter passband and transition inside the capture. */
		offset = (int64_t)ch->freq_hz + 3000 -
			(int64_t)capture_freq_hz;
		if (ch->freq_hz > UINT32_MAX - 3000 ||
		    rtlsdr_dsp_validate(capture_sample_rate,
				RTL_TCP_DIGITAL_DDC_RATE_HZ, 8000,
				offset, &effective_bw) < 0) {
			code = RTL_TCP_DIGITAL_ERR_OUT_OF_BAND;
			msg = "channel filter does not fit inside capture band";
			goto fail;
		}
	}
	return 0;
fail:
	if (error_code)
		*error_code = code;
	if (err && errlen && msg)
		snprintf(err, errlen, "%s", msg);
	return -1;
}

int rtl_tcp_digital_encode_accepted(const struct rtl_tcp_digital_accepted *a,
	uint8_t *out, size_t cap)
{
	size_t body_len, total;
	size_t i;

	if (!a || !out || a->channel_count < 1 ||
	    a->channel_count > RTL_TCP_DIGITAL_MAX_CHANNELS ||
	    a->format != RTL_TCP_DIGITAL_FORMAT_USB_12K ||
	    a->output_rate_hz != RTL_TCP_DIGITAL_OUTPUT_RATE_HZ)
		return -1;
	body_len = 36u + (size_t)a->channel_count * 16u;
	total = RTL_TCP_DIGITAL_HEADER_SIZE + body_len;
	if (total > cap)
		return -1;
	if (rtl_tcp_digital_encode_header(out, RTL_TCP_DIGITAL_FRAME_ACCEPTED,
			0, (uint32_t)body_len) < 0)
		return -1;
	put_be16(out + 12, a->format);
	put_be16(out + 14, a->channel_count);
	put_be32(out + 16, a->capture_freq_hz);
	put_be32(out + 20, a->capture_sample_rate);
	put_be64(out + 24, a->capture_epoch);
	put_be32(out + 32, a->output_rate_hz);
	put_be64(out + 36, a->group_delay_capture_samples);
	put_be32(out + 44, a->flags);
	for (i = 0; i < a->channel_count; i++) {
		uint8_t *p = out + 48 + i * 16;
		put_be32(p, a->channels[i].channel_id);
		put_be32(p + 4, a->channels[i].freq_hz);
		put_be32(p + 8, a->channels[i].bandwidth_hz);
		put_be32(p + 12, a->channels[i].reserved);
	}
	return (int)total;
}

int rtl_tcp_digital_decode_accepted(const uint8_t *buf, size_t len,
	struct rtl_tcp_digital_accepted *a)
{
	struct rtl_tcp_digital_frame_header hdr;
	size_t expected, i;

	if (!buf || !a || len < RTL_TCP_DIGITAL_HEADER_SIZE)
		return -1;
	if (rtl_tcp_digital_decode_header(buf, len, &hdr) < 0 ||
	    hdr.type != RTL_TCP_DIGITAL_FRAME_ACCEPTED || hdr.flags != 0 ||
	    hdr.body_len < 36)
		return -1;
	expected = RTL_TCP_DIGITAL_HEADER_SIZE + hdr.body_len;
	if (len != expected)
		return -1;
	memset(a, 0, sizeof(*a));
	a->format = get_be16(buf + 12);
	a->channel_count = get_be16(buf + 14);
	a->capture_freq_hz = get_be32(buf + 16);
	a->capture_sample_rate = get_be32(buf + 20);
	a->capture_epoch = get_be64(buf + 24);
	a->output_rate_hz = get_be32(buf + 32);
	a->group_delay_capture_samples = get_be64(buf + 36);
	a->flags = get_be32(buf + 44);
	if (a->channel_count < 1 ||
	    a->channel_count > RTL_TCP_DIGITAL_MAX_CHANNELS ||
	    hdr.body_len != 36u + (uint32_t)a->channel_count * 16u)
		return -1;
	for (i = 0; i < a->channel_count; i++) {
		const uint8_t *p = buf + 48 + i * 16;
		a->channels[i].channel_id = get_be32(p);
		a->channels[i].freq_hz = get_be32(p + 4);
		a->channels[i].bandwidth_hz = get_be32(p + 8);
		a->channels[i].reserved = get_be32(p + 12);
	}
	return 0;
}

int rtl_tcp_digital_validate_accepted(const struct rtl_tcp_digital_accepted *a)
{
	size_t i, j;

	if (!a || a->format != RTL_TCP_DIGITAL_FORMAT_USB_12K ||
	    a->output_rate_hz != RTL_TCP_DIGITAL_OUTPUT_RATE_HZ ||
	    a->channel_count < 1 ||
	    a->channel_count > RTL_TCP_DIGITAL_MAX_CHANNELS ||
	    !a->capture_sample_rate ||
	    a->capture_sample_rate % RTL_TCP_DIGITAL_DDC_RATE_HZ != 0)
		return -1;
	for (i = 0; i < a->channel_count; i++) {
		if (a->channels[i].reserved != 0)
			return -1;
		for (j = 0; j < i; j++) {
			if (a->channels[j].channel_id ==
			    a->channels[i].channel_id)
				return -1;
		}
	}
	return 0;
}

int rtl_tcp_digital_encode_data(uint8_t *out, size_t cap,
	uint32_t channel_id, uint32_t output_rate_hz, uint64_t sequence,
	int64_t capture_sample_index, const float *samples, uint32_t sample_count)
{
	size_t body_len, total;
	uint32_t i;

	if (!out || !samples || sample_count < 1 ||
	    sample_count > RTL_TCP_DIGITAL_MAX_SAMPLES)
		return -1;
	body_len = 28u + (size_t)sample_count * 4u;
	total = RTL_TCP_DIGITAL_HEADER_SIZE + body_len;
	if (total > cap || total > RTL_TCP_DIGITAL_MAX_FRAME_SIZE)
		return -1;
	if (rtl_tcp_digital_encode_header(out, RTL_TCP_DIGITAL_FRAME_DATA,
			0, (uint32_t)body_len) < 0)
		return -1;
	put_be32(out + 12, channel_id);
	put_be32(out + 16, output_rate_hz);
	put_be64(out + 20, sequence);
	put_be64(out + 28, (uint64_t)capture_sample_index);
	put_be32(out + 36, sample_count);
	for (i = 0; i < sample_count; i++)
		rtl_tcp_digital_write_be_f32(out + 40 + i * 4, samples[i]);
	return (int)total;
}

int rtl_tcp_digital_decode_data(const uint8_t *buf, size_t len,
	struct rtl_tcp_digital_data_header *hdr, float *samples,
	size_t sample_capacity)
{
	struct rtl_tcp_digital_frame_header fh;
	size_t expected;
	uint32_t i;

	if (!buf || !hdr || len < RTL_TCP_DIGITAL_HEADER_SIZE)
		return -1;
	if (rtl_tcp_digital_decode_header(buf, len, &fh) < 0 ||
	    fh.type != RTL_TCP_DIGITAL_FRAME_DATA || fh.body_len < 28)
		return -1;
	expected = RTL_TCP_DIGITAL_HEADER_SIZE + fh.body_len;
	if (len != expected)
		return -1;
	hdr->channel_id = get_be32(buf + 12);
	hdr->output_rate_hz = get_be32(buf + 16);
	hdr->sequence = get_be64(buf + 20);
	hdr->capture_sample_index = (int64_t)get_be64(buf + 28);
	hdr->sample_count = get_be32(buf + 36);
	if (hdr->sample_count < 1 ||
	    hdr->sample_count > RTL_TCP_DIGITAL_MAX_SAMPLES ||
	    fh.body_len != 28u + hdr->sample_count * 4u)
		return -1;
	if (samples) {
		if (sample_capacity < hdr->sample_count)
			return -1;
		for (i = 0; i < hdr->sample_count; i++)
			samples[i] = rtl_tcp_digital_read_be_f32(buf + 40 + i * 4);
	}
	return 0;
}

int rtl_tcp_digital_encode_status(uint8_t type, uint16_t code,
	const char *message, uint8_t *out, size_t cap)
{
	size_t mlen = message ? strlen(message) : 0;
	size_t body_len, total;

	if (!out || (type != RTL_TCP_DIGITAL_FRAME_ERROR &&
		     type != RTL_TCP_DIGITAL_FRAME_END))
		return -1;
	if (mlen > RTL_TCP_DIGITAL_MAX_MESSAGE)
		mlen = RTL_TCP_DIGITAL_MAX_MESSAGE;
	body_len = 4u + mlen;
	total = RTL_TCP_DIGITAL_HEADER_SIZE + body_len;
	if (total > cap)
		return -1;
	if (rtl_tcp_digital_encode_header(out, type, 0,
			(uint32_t)body_len) < 0)
		return -1;
	put_be16(out + 12, code);
	put_be16(out + 14, (uint16_t)mlen);
	if (mlen)
		memcpy(out + 16, message, mlen);
	return (int)total;
}

int rtl_tcp_digital_decode_status(uint8_t type, const uint8_t *buf, size_t len,
	struct rtl_tcp_digital_status *status)
{
	struct rtl_tcp_digital_frame_header fh;
	size_t expected, mlen;

	if (!buf || !status || len < RTL_TCP_DIGITAL_HEADER_SIZE ||
	    (type != RTL_TCP_DIGITAL_FRAME_ERROR &&
	     type != RTL_TCP_DIGITAL_FRAME_END))
		return -1;
	if (rtl_tcp_digital_decode_header(buf, len, &fh) < 0 ||
	    fh.type != type || fh.flags != 0 || fh.body_len < 4)
		return -1;
	expected = RTL_TCP_DIGITAL_HEADER_SIZE + fh.body_len;
	if (len != expected)
		return -1;
	status->code = get_be16(buf + 12);
	mlen = get_be16(buf + 14);
	if (mlen > RTL_TCP_DIGITAL_MAX_MESSAGE ||
	    fh.body_len != 4u + mlen)
		return -1;
	memcpy(status->message, buf + 16, mlen);
	status->message[mlen] = '\0';
	return 0;
}
