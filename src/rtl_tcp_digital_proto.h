/*
 * RTL-TCP digital bundle protocol (RTLD/1).
 *
 * Headers are big-endian and length-prefixed. Format 0 payloads are raw
 * big-endian IEEE-754 binary32 real audio samples at 12 kHz.
 */
#ifndef RTL_TCP_DIGITAL_PROTO_H
#define RTL_TCP_DIGITAL_PROTO_H

#include <stddef.h>
#include <stdint.h>

#define RTL_TCP_DIGITAL_MAGIC "RTLD"
#define RTL_TCP_DIGITAL_VERSION 1u
#define RTL_TCP_DIGITAL_HEADER_SIZE 12u

#define RTL_TCP_DIGITAL_FORMAT_USB_12K 0u
#define RTL_TCP_DIGITAL_OUTPUT_RATE_HZ 12000u
#define RTL_TCP_DIGITAL_DDC_RATE_HZ 24000u
#define RTL_TCP_DIGITAL_MIN_BANDWIDTH_HZ 6000u
#define RTL_TCP_DIGITAL_MAX_BANDWIDTH_HZ 9600u
#define RTL_TCP_DIGITAL_DC_GUARD_HZ 200u

#define RTL_TCP_DIGITAL_MAX_CHANNELS 16u
#define RTL_TCP_DIGITAL_MAX_SAMPLES 4096u
#define RTL_TCP_DIGITAL_MAX_MESSAGE 240u
#define RTL_TCP_DIGITAL_REQUEST_BODY_MAX (8u + 16u * RTL_TCP_DIGITAL_MAX_CHANNELS)
#define RTL_TCP_DIGITAL_MAX_FRAME_SIZE (512u * 1024u)
#define RTL_TCP_DIGITAL_MAX_REQUEST_FRAME \
	(RTL_TCP_DIGITAL_HEADER_SIZE + RTL_TCP_DIGITAL_REQUEST_BODY_MAX)

enum rtl_tcp_digital_frame_type {
	RTL_TCP_DIGITAL_FRAME_REQUEST = 1,
	RTL_TCP_DIGITAL_FRAME_ACCEPTED = 2,
	RTL_TCP_DIGITAL_FRAME_DATA = 3,
	RTL_TCP_DIGITAL_FRAME_ERROR = 4,
	RTL_TCP_DIGITAL_FRAME_END = 5
};

enum rtl_tcp_digital_error_code {
	RTL_TCP_DIGITAL_ERR_NONE = 0,
	RTL_TCP_DIGITAL_ERR_MALFORMED = 1,
	RTL_TCP_DIGITAL_ERR_VERSION = 2,
	RTL_TCP_DIGITAL_ERR_FORMAT = 3,
	RTL_TCP_DIGITAL_ERR_CHANNEL_COUNT = 4,
	RTL_TCP_DIGITAL_ERR_CHANNEL_ID = 5,
	RTL_TCP_DIGITAL_ERR_OUTPUT_RATE = 6,
	RTL_TCP_DIGITAL_ERR_BANDWIDTH = 7,
	RTL_TCP_DIGITAL_ERR_CAPTURE_RATE = 8,
	RTL_TCP_DIGITAL_ERR_OUT_OF_BAND = 9,
	RTL_TCP_DIGITAL_ERR_DC_GUARD = 10,
	RTL_TCP_DIGITAL_ERR_RESOURCE = 11,
	RTL_TCP_DIGITAL_ERR_TOO_LARGE = 12
};

enum rtl_tcp_digital_end_code {
	RTL_TCP_DIGITAL_END_NONE = 0,
	RTL_TCP_DIGITAL_END_EPOCH = 1,
	RTL_TCP_DIGITAL_END_GAP = 2,
	RTL_TCP_DIGITAL_END_SLOW = 3,
	RTL_TCP_DIGITAL_END_SHUTDOWN = 4,
	RTL_TCP_DIGITAL_END_PROTOCOL = 5,
	RTL_TCP_DIGITAL_END_PROCESSING = 6
};

struct rtl_tcp_digital_channel_req {
	uint32_t channel_id;
	uint32_t freq_hz;
	uint32_t output_rate_hz;
	uint32_t bandwidth_hz;
};

struct rtl_tcp_digital_request {
	uint16_t format;
	uint16_t channel_count;
	uint32_t reserved;
	struct rtl_tcp_digital_channel_req channels[RTL_TCP_DIGITAL_MAX_CHANNELS];
};

struct rtl_tcp_digital_accepted_channel {
	uint32_t channel_id;
	uint32_t freq_hz;
	uint32_t bandwidth_hz;
	uint32_t reserved;
};

struct rtl_tcp_digital_accepted {
	uint16_t format;
	uint16_t channel_count;
	uint32_t capture_freq_hz;
	uint32_t capture_sample_rate;
	uint64_t capture_epoch;
	uint32_t output_rate_hz;
	uint64_t group_delay_capture_samples;
	uint32_t flags;
	struct rtl_tcp_digital_accepted_channel
		channels[RTL_TCP_DIGITAL_MAX_CHANNELS];
};

struct rtl_tcp_digital_frame_header {
	uint8_t version;
	uint8_t type;
	uint16_t flags;
	uint32_t body_len;
};

struct rtl_tcp_digital_data_header {
	uint32_t channel_id;
	uint32_t output_rate_hz;
	uint64_t sequence;
	int64_t capture_sample_index;
	uint32_t sample_count;
};

struct rtl_tcp_digital_status {
	uint16_t code;
	char message[RTL_TCP_DIGITAL_MAX_MESSAGE + 1];
};

/* Header/body helpers. decode_header returns 0 on a complete valid header,
 * -1 on a malformed/oversized header. Use rtl_tcp_digital_header_complete()
 * to distinguish "need more bytes" from an error in stream parsers. */
int rtl_tcp_digital_header_complete(const uint8_t *buf, size_t len);
int rtl_tcp_digital_decode_header(const uint8_t *buf, size_t len,
	struct rtl_tcp_digital_frame_header *hdr);
int rtl_tcp_digital_encode_header(uint8_t *out, uint8_t type,
	uint16_t flags, uint32_t body_len);

int rtl_tcp_digital_encode_request(const struct rtl_tcp_digital_request *req,
	uint8_t *out, size_t cap);
int rtl_tcp_digital_decode_request(const uint8_t *buf, size_t len,
	struct rtl_tcp_digital_request *req);
int rtl_tcp_digital_validate_request(const struct rtl_tcp_digital_request *req,
	uint32_t capture_freq_hz, uint32_t capture_sample_rate,
	int *error_code, char *err, size_t errlen);

int rtl_tcp_digital_encode_accepted(const struct rtl_tcp_digital_accepted *a,
	uint8_t *out, size_t cap);
int rtl_tcp_digital_decode_accepted(const uint8_t *buf, size_t len,
	struct rtl_tcp_digital_accepted *a);

int rtl_tcp_digital_encode_data(uint8_t *out, size_t cap,
	uint32_t channel_id, uint32_t output_rate_hz, uint64_t sequence,
	int64_t capture_sample_index, const float *samples, uint32_t sample_count);
int rtl_tcp_digital_decode_data(const uint8_t *buf, size_t len,
	struct rtl_tcp_digital_data_header *hdr, float *samples,
	size_t sample_capacity);

int rtl_tcp_digital_encode_status(uint8_t type, uint16_t code,
	const char *message, uint8_t *out, size_t cap);
int rtl_tcp_digital_decode_status(uint8_t type, const uint8_t *buf, size_t len,
	struct rtl_tcp_digital_status *status);

int rtl_tcp_digital_validate_accepted(const struct rtl_tcp_digital_accepted *a);

/* Big-endian float payload helpers used by the server and tests. */
void rtl_tcp_digital_write_be_f32(uint8_t *out, float value);
float rtl_tcp_digital_read_be_f32(const uint8_t *in);

#endif
