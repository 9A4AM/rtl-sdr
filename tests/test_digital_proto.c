#include "rtl_tcp_digital_proto.h"
#include "check.h"
#include <string.h>

static void put_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static void make_request(struct rtl_tcp_digital_request *req)
{
	memset(req, 0, sizeof(*req));
	req->format = RTL_TCP_DIGITAL_FORMAT_USB_12K;
	req->channel_count = 2;
	req->channels[0].channel_id = 11;
	req->channels[0].freq_hz = 100010000;
	req->channels[0].output_rate_hz = 12000;
	req->channels[0].bandwidth_hz = 6000;
	req->channels[1].channel_id = 22;
	req->channels[1].freq_hz = 99980000;
	req->channels[1].output_rate_hz = 12000;
	req->channels[1].bandwidth_hz = 6000;
}

int main(void)
{
	struct rtl_tcp_digital_request req, out;
	struct rtl_tcp_digital_accepted acc, acc_out;
	struct rtl_tcp_digital_data_header dh;
	struct rtl_tcp_digital_status st;
	struct rtl_tcp_digital_frame_header fh;
	uint8_t buf[4096];
	float samples[4] = {1.5f, -0.25f, 0.0f, 2.0f};
	float decoded[4];
	int n, code;
	char err[128];

	make_request(&req);
	n = rtl_tcp_digital_encode_request(&req, buf, sizeof(buf));
	CHECK(n == (int)(12 + 8 + 2 * 16));
	CHECK(memcmp(buf, "RTLD", 4) == 0);
	CHECK(buf[4] == RTL_TCP_DIGITAL_VERSION);
	CHECK(buf[5] == RTL_TCP_DIGITAL_FRAME_REQUEST);
	CHECK(buf[6] == 0 && buf[7] == 0);
	CHECK(buf[8] == 0 && buf[9] == 0 && buf[10] == 0 && buf[11] == 40);
	CHECK(buf[12] == 0 && buf[13] == 0); /* format BE */
	CHECK(buf[14] == 0 && buf[15] == 2);  /* count BE */
	{
		uint32_t id = ((uint32_t)buf[20] << 24) | ((uint32_t)buf[21] << 16) |
			((uint32_t)buf[22] << 8) | buf[23];
		CHECK(id == 11);
	}
	CHECK(rtl_tcp_digital_header_complete(buf, 11) == 0);
	CHECK(rtl_tcp_digital_decode_header(buf, 11, &fh) < 0);
	CHECK(rtl_tcp_digital_header_complete(buf, 12) == 1);
	CHECK(rtl_tcp_digital_decode_header(buf, 12, &fh) == 0);
	CHECK(fh.body_len == 40);
	CHECK(rtl_tcp_digital_decode_request(buf, (size_t)n - 1, &out) < 0);
	CHECK(rtl_tcp_digital_decode_request(buf, (size_t)n + 1, &out) < 0);
	CHECK(rtl_tcp_digital_decode_request(buf, (size_t)n, &out) == 0);
	CHECK(out.format == 0 && out.channel_count == 2);
	CHECK(out.channels[0].channel_id == 11);
	CHECK(out.channels[0].freq_hz == 100010000);
	CHECK(out.channels[1].channel_id == 22);
	CHECK(out.channels[1].freq_hz == 99980000);

	/* Partial stream header reports "need more" until 12 bytes are present. */
	{
		uint8_t stream[32];
		size_t have = 0;
		memcpy(stream, buf, sizeof(stream));
		while (have < RTL_TCP_DIGITAL_HEADER_SIZE) {
			CHECK(rtl_tcp_digital_header_complete(stream, have) == 0);
			have++;
		}
		CHECK(rtl_tcp_digital_header_complete(stream, have) == 1);
	}

	/* Invalid magic/version/type/oversized length. */
	memcpy(buf, "BAD!", 4);
	CHECK(rtl_tcp_digital_decode_header(buf, 12, &fh) < 0);
	make_request(&req);
	n = rtl_tcp_digital_encode_request(&req, buf, sizeof(buf));
	buf[4] = 2;
	CHECK(rtl_tcp_digital_decode_header(buf, 12, &fh) < 0);
	CHECK(rtl_tcp_digital_decode_request(buf, (size_t)n, &out) < 0);
	n = rtl_tcp_digital_encode_request(&req, buf, sizeof(buf));
	buf[5] = 9;
	CHECK(rtl_tcp_digital_decode_header(buf, 12, &fh) < 0);
	n = rtl_tcp_digital_encode_request(&req, buf, sizeof(buf));
	put_be32(buf + 8, 2000000000u);
	CHECK(rtl_tcp_digital_decode_header(buf, 12, &fh) < 0);
	n = rtl_tcp_digital_encode_request(&req, buf, sizeof(buf));
	put_be32(buf + 8, RTL_TCP_DIGITAL_MAX_FRAME_SIZE);
	CHECK(rtl_tcp_digital_decode_header(buf, 12, &fh) < 0);

	/* Bad channel counts and duplicate IDs. */
	req.channel_count = 0;
	CHECK(rtl_tcp_digital_encode_request(&req, buf, sizeof(buf)) < 0);
	req.channel_count = RTL_TCP_DIGITAL_MAX_CHANNELS + 1;
	CHECK(rtl_tcp_digital_encode_request(&req, buf, sizeof(buf)) < 0);
	make_request(&req);
	req.channels[1].channel_id = req.channels[0].channel_id;
	n = rtl_tcp_digital_encode_request(&req, buf, sizeof(buf));
	CHECK(n > 0);
	CHECK(rtl_tcp_digital_decode_request(buf, (size_t)n, &out) == 0);
	CHECK(out.channels[1].channel_id == out.channels[0].channel_id);

	/* Semantic validation: valid placement, duplicate, DC guard, rate,
	 * bandwidth, format, out of band. */
	make_request(&req);
	CHECK(rtl_tcp_digital_validate_request(&req, 100000000, 2400000,
		&code, err, sizeof(err)) == 0 && code == 0);
	req.channels[1].channel_id = req.channels[0].channel_id;
	CHECK(rtl_tcp_digital_validate_request(&req, 100000000, 2400000,
		&code, err, sizeof(err)) < 0 &&
		code == RTL_TCP_DIGITAL_ERR_CHANNEL_ID);
	make_request(&req);
	req.channels[0].freq_hz = 100000000;
	CHECK(rtl_tcp_digital_validate_request(&req, 100000000, 2400000,
		&code, err, sizeof(err)) < 0 &&
		code == RTL_TCP_DIGITAL_ERR_DC_GUARD);
	make_request(&req);
	req.channels[0].freq_hz = 99999800;
	CHECK(rtl_tcp_digital_validate_request(&req, 100000000, 2400000,
		&code, err, sizeof(err)) < 0 &&
		code == RTL_TCP_DIGITAL_ERR_DC_GUARD);
	make_request(&req);
	CHECK(rtl_tcp_digital_validate_request(&req, 100000000, 2048000,
		&code, err, sizeof(err)) < 0 &&
		code == RTL_TCP_DIGITAL_ERR_CAPTURE_RATE);
	make_request(&req);
	req.channels[0].output_rate_hz = 48000;
	CHECK(rtl_tcp_digital_validate_request(&req, 100000000, 2400000,
		&code, err, sizeof(err)) < 0 &&
		code == RTL_TCP_DIGITAL_ERR_OUTPUT_RATE);
	make_request(&req);
	req.channels[0].bandwidth_hz = 1000;
	CHECK(rtl_tcp_digital_validate_request(&req, 100000000, 2400000,
		&code, err, sizeof(err)) < 0 &&
		code == RTL_TCP_DIGITAL_ERR_BANDWIDTH);
	make_request(&req);
	req.format = 1;
	CHECK(rtl_tcp_digital_validate_request(&req, 100000000, 2400000,
		&code, err, sizeof(err)) < 0 &&
		code == RTL_TCP_DIGITAL_ERR_FORMAT);
	make_request(&req);
	req.channels[0].freq_hz = 100000000u + 2400000u / 2 - 1000;
	CHECK(rtl_tcp_digital_validate_request(&req, 100000000, 2400000,
		&code, err, sizeof(err)) < 0 &&
		code == RTL_TCP_DIGITAL_ERR_OUT_OF_BAND);

	/* Accepted metadata roundtrip. */
	memset(&acc, 0, sizeof(acc));
	acc.format = RTL_TCP_DIGITAL_FORMAT_USB_12K;
	acc.channel_count = 2;
	acc.capture_freq_hz = 100000000;
	acc.capture_sample_rate = 2400000;
	acc.capture_epoch = 0x1122334455667788ULL;
	acc.output_rate_hz = 12000;
	acc.group_delay_capture_samples = 123456789ULL;
	acc.channels[0].channel_id = 11;
	acc.channels[0].freq_hz = 100010000;
	acc.channels[0].bandwidth_hz = 6000;
	acc.channels[1].channel_id = 22;
	acc.channels[1].freq_hz = 99980000;
	acc.channels[1].bandwidth_hz = 6000;
	n = rtl_tcp_digital_encode_accepted(&acc, buf, sizeof(buf));
	CHECK(n == (int)(12 + 36 + 2 * 16));
	CHECK(buf[24] == 0x11 && buf[31] == 0x88);
	CHECK(rtl_tcp_digital_decode_accepted(buf, (size_t)n, &acc_out) == 0);
	CHECK(acc_out.capture_epoch == acc.capture_epoch);
	CHECK(acc_out.group_delay_capture_samples ==
	      acc.group_delay_capture_samples);
	CHECK(acc_out.channel_count == 2);
	CHECK(acc_out.channels[1].freq_hz == 99980000);
	CHECK(rtl_tcp_digital_validate_accepted(&acc_out) == 0);
	CHECK(rtl_tcp_digital_decode_accepted(buf, (size_t)n - 1, &acc_out) < 0);

	/* Data frame endianness, float payload, oversized count/length. */
	n = rtl_tcp_digital_encode_data(buf, sizeof(buf), 11, 12000,
		0x0102030405060708ULL, -5000, samples, 4);
	CHECK(n == (int)(12 + 28 + 16));
	CHECK(buf[20] == 1 && buf[27] == 8);
	CHECK(buf[28] == 0xff && buf[32] == 0xff && buf[33] == 0xff &&
	      buf[34] == 0xec && buf[35] == 0x78);
	CHECK(buf[40] == 0x3f && buf[41] == 0xc0 && buf[42] == 0 &&
	      buf[43] == 0); /* 1.5f big endian */
	n = rtl_tcp_digital_encode_data(buf, sizeof(buf), 11, 12000, 0,
		0, samples, 4);
	CHECK(rtl_tcp_digital_decode_data(buf, (size_t)n, &dh, decoded, 4) == 0);
	CHECK(dh.channel_id == 11 && dh.sequence == 0 &&
	      dh.capture_sample_index == 0 && dh.sample_count == 4);
	for (int i = 0; i < 4; i++)
		CHECK(decoded[i] == samples[i]);
	CHECK(rtl_tcp_digital_decode_data(buf, (size_t)n - 1, &dh, decoded, 4) < 0);
	CHECK(rtl_tcp_digital_decode_data(buf, (size_t)n, &dh, decoded, 3) < 0);
	CHECK(rtl_tcp_digital_encode_data(buf, sizeof(buf), 1, 12000, 0, 0,
		samples, RTL_TCP_DIGITAL_MAX_SAMPLES + 1) < 0);
	put_be32(buf + 36, RTL_TCP_DIGITAL_MAX_SAMPLES + 1);
	CHECK(rtl_tcp_digital_decode_data(buf, (size_t)n, &dh, decoded, 4) < 0);

	/* Error/end status frames. */
	n = rtl_tcp_digital_encode_status(RTL_TCP_DIGITAL_FRAME_ERROR,
		RTL_TCP_DIGITAL_ERR_DC_GUARD, "channel window contains capture DC guard",
		buf, sizeof(buf));
	CHECK(n > 16);
	CHECK(rtl_tcp_digital_decode_status(RTL_TCP_DIGITAL_FRAME_ERROR,
		buf, (size_t)n, &st) == 0);
	CHECK(st.code == RTL_TCP_DIGITAL_ERR_DC_GUARD);
	CHECK(strcmp(st.message, "channel window contains capture DC guard") == 0);
	CHECK(rtl_tcp_digital_decode_status(RTL_TCP_DIGITAL_FRAME_END,
		buf, (size_t)n, &st) < 0);
	CHECK(rtl_tcp_digital_decode_status(RTL_TCP_DIGITAL_FRAME_ERROR,
		buf, (size_t)n - 1, &st) < 0);
	return 0;
}
