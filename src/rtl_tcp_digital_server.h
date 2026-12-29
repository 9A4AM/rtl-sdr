#ifndef RTL_TCP_DIGITAL_SERVER_H
#define RTL_TCP_DIGITAL_SERVER_H

#include <stddef.h>
#include <stdint.h>

#define RTL_TCP_DIGITAL_MAX_CLIENTS 8
#define RTL_TCP_DIGITAL_MAX_FRAME_SAMPLES 480u

struct rtl_tcp_digital_capture_cursor {
	uint64_t pos;
	uint64_t gap_count;
	uint64_t epoch;
};

struct rtl_tcp_digital_capture_snapshot {
	uint32_t center_freq_hz;
	uint32_t sample_rate_hz;
	uint64_t epoch;
	size_t slot_size;
	struct rtl_tcp_digital_capture_cursor cursor;
};

struct rtl_tcp_digital_capture_info {
	size_t len;
	uint64_t slot_start_sample;
	uint64_t slot_epoch;
};

struct rtl_tcp_digital_capture_lease {
	const uint8_t *data;
	struct rtl_tcp_digital_capture_info info;
	uintptr_t token;
};

enum rtl_tcp_digital_capture_result {
	RTL_TCP_DIGITAL_CAPTURE_ERROR = -1,
	RTL_TCP_DIGITAL_CAPTURE_EMPTY = 0,
	RTL_TCP_DIGITAL_CAPTURE_DATA = 1,
	RTL_TCP_DIGITAL_CAPTURE_GAP = 2,
	RTL_TCP_DIGITAL_CAPTURE_EPOCH = 3
};

struct rtl_tcp_digital_capture_ops {
	void *ctx;
	int (*snapshot)(void *ctx,
		struct rtl_tcp_digital_capture_snapshot *snapshot);
	int (*read)(void *ctx, struct rtl_tcp_digital_capture_cursor *cursor,
		uint8_t *dst, size_t capacity,
		struct rtl_tcp_digital_capture_info *info);
	/* Bounded wait for new capture data or stop; returns 0 even on wake. */
	void (*wait)(void *ctx, int timeout_ms);
	int (*current)(void *ctx, uint64_t epoch);
	void (*wake)(void *ctx);
	/* Optional zero-copy immutable-slot lease API; when both are set the
	 * server uses acquire/release instead of read/copy. */
	int (*acquire)(void *ctx, struct rtl_tcp_digital_capture_cursor *cursor,
		struct rtl_tcp_digital_capture_lease *lease);
	void (*release)(void *ctx, struct rtl_tcp_digital_capture_lease *lease);
};

struct rtl_tcp_digital_server_config {
	char address[128];
	int tcp_port;
	char unix_socket[108];
	int max_clients;
	int request_timeout_ms;
	int frame_timeout_ms;
};

struct rtl_tcp_digital_server;

struct rtl_tcp_digital_server *rtl_tcp_digital_server_start(
	const struct rtl_tcp_digital_server_config *config,
	const struct rtl_tcp_digital_capture_ops *capture,
	char *errbuf, size_t errbuf_len);

void rtl_tcp_digital_server_stop(struct rtl_tcp_digital_server *srv);

#endif
