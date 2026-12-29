#include "rtl_tcp_digital_server.h"
#include "rtl_tcp_digital_proto.h"
#include "check.h"
#include <errno.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

struct feed_slot {
	size_t len;
	uint64_t start_sample;
	uint64_t epoch;
	uint64_t gap_count;
};

struct feed {
	pthread_mutex_t mutex;
	pthread_cond_t cond;
	uint8_t *data;
	struct feed_slot *slots;
	size_t slot_count;
	size_t slot_size;
	uint64_t write_pos;
	uint64_t total_samples;
	uint64_t epoch;
	uint64_t gap_count;
	uint32_t freq;
	uint32_t rate;
};

static int64_t mono_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static struct feed *feed_create(size_t count, size_t slot_size,
	uint32_t freq, uint32_t rate)
{
	struct feed *f = calloc(1, sizeof(*f));

	CHECK(f);
	f->data = calloc(count, slot_size);
	f->slots = calloc(count, sizeof(*f->slots));
	CHECK(f->data && f->slots);
	CHECK(pthread_mutex_init(&f->mutex, NULL) == 0);
	CHECK(pthread_cond_init(&f->cond, NULL) == 0);
	f->slot_count = count;
	f->slot_size = slot_size;
	f->epoch = 1;
	f->freq = freq;
	f->rate = rate;
	return f;
}

static void feed_destroy(struct feed *f)
{
	pthread_cond_destroy(&f->cond);
	pthread_mutex_destroy(&f->mutex);
	free(f->data);
	free(f->slots);
	free(f);
}

static void feed_publish(struct feed *f, const uint8_t *src, size_t len)
{
	size_t idx;

	CHECK(len <= f->slot_size);
	pthread_mutex_lock(&f->mutex);
	idx = (size_t)(f->write_pos % f->slot_count);
	memcpy(f->data + idx * f->slot_size, src, len);
	f->slots[idx].len = len;
	f->slots[idx].start_sample = f->total_samples;
	f->slots[idx].epoch = f->epoch;
	f->slots[idx].gap_count = f->gap_count;
	f->total_samples += len / 2;
	f->write_pos++;
	pthread_cond_broadcast(&f->cond);
	pthread_mutex_unlock(&f->mutex);
}

static void feed_epoch(struct feed *f)
{
	pthread_mutex_lock(&f->mutex);
	f->epoch++;
	f->write_pos = f->write_pos; /* keep cursor sequence, new slots carry epoch */
	pthread_cond_broadcast(&f->cond);
	pthread_mutex_unlock(&f->mutex);
}

static void feed_gap(struct feed *f)
{
	pthread_mutex_lock(&f->mutex);
	f->gap_count++;
	pthread_cond_broadcast(&f->cond);
	pthread_mutex_unlock(&f->mutex);
}

static int feed_snapshot(void *ctx, struct rtl_tcp_digital_capture_snapshot *s)
{
	struct feed *f = ctx;

	memset(s, 0, sizeof(*s));
	pthread_mutex_lock(&f->mutex);
	s->center_freq_hz = f->freq;
	s->sample_rate_hz = f->rate;
	s->epoch = f->epoch;
	s->slot_size = f->slot_size;
	s->cursor.pos = f->write_pos;
	s->cursor.gap_count = f->gap_count;
	s->cursor.epoch = f->epoch;
	pthread_mutex_unlock(&f->mutex);
	return 0;
}

static int feed_read(void *ctx, struct rtl_tcp_digital_capture_cursor *cur,
	uint8_t *dst, size_t cap, struct rtl_tcp_digital_capture_info *info)
{
	struct feed *f = ctx;
	uint64_t rp;

	pthread_mutex_lock(&f->mutex);
	if (cur->gap_count != f->gap_count) {
		pthread_mutex_unlock(&f->mutex);
		return RTL_TCP_DIGITAL_CAPTURE_GAP;
	}
	rp = cur->pos;
	if (f->write_pos - rp > f->slot_count) {
		pthread_mutex_unlock(&f->mutex);
		return RTL_TCP_DIGITAL_CAPTURE_GAP;
	}
	while (rp < f->write_pos) {
		size_t idx = (size_t)(rp % f->slot_count);
		struct feed_slot *slot = &f->slots[idx];
		if (slot->len == 0)
			goto next;
		if (slot->epoch != cur->epoch) {
			pthread_mutex_unlock(&f->mutex);
			return RTL_TCP_DIGITAL_CAPTURE_EPOCH;
		}
		if (slot->len > cap) {
			pthread_mutex_unlock(&f->mutex);
			return RTL_TCP_DIGITAL_CAPTURE_GAP;
		}
		memcpy(dst, f->data + idx * f->slot_size, slot->len);
		info->len = slot->len;
		info->slot_start_sample = slot->start_sample;
		info->slot_epoch = slot->epoch;
		cur->pos = rp + 1;
		pthread_mutex_unlock(&f->mutex);
		return RTL_TCP_DIGITAL_CAPTURE_DATA;
next:
		rp++;
		cur->pos = rp;
	}
	pthread_mutex_unlock(&f->mutex);
	return RTL_TCP_DIGITAL_CAPTURE_EMPTY;
}

static void feed_wait(void *ctx, int timeout_ms)
{
	struct feed *f = ctx;
	struct timespec ts;

	clock_gettime(CLOCK_REALTIME, &ts);
	ts.tv_sec += timeout_ms / 1000;
	ts.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
	if (ts.tv_nsec >= 1000000000L) {
		ts.tv_sec++;
		ts.tv_nsec -= 1000000000L;
	}
	pthread_mutex_lock(&f->mutex);
	if (timeout_ms <= 100)
		pthread_cond_timedwait(&f->cond, &f->mutex, &ts);
	else
		pthread_cond_wait(&f->cond, &f->mutex);
	pthread_mutex_unlock(&f->mutex);
}

static int feed_current(void *ctx, uint64_t epoch)
{
	struct feed *f = ctx;
	int same;
	pthread_mutex_lock(&f->mutex);
	same = f->epoch == epoch;
	pthread_mutex_unlock(&f->mutex);
	return same;
}

static void feed_wake(void *ctx)
{
	struct feed *f = ctx;
	pthread_mutex_lock(&f->mutex);
	pthread_cond_broadcast(&f->cond);
	pthread_mutex_unlock(&f->mutex);
}

static const struct rtl_tcp_digital_capture_ops feed_ops = {
	NULL, feed_snapshot, feed_read, feed_wait, feed_current, feed_wake
};

static int read_exact_timeout(int fd, uint8_t *buf, size_t len, int timeout_ms)
{
	size_t got = 0;
	int64_t deadline = mono_ms() + timeout_ms;

	while (got < len) {
		fd_set rfds;
		struct timeval tv;
		int64_t left = deadline - mono_ms();
		int r;
		ssize_t n;
		if (left <= 0)
			return -1;
		FD_ZERO(&rfds);
		FD_SET(fd, &rfds);
		tv.tv_sec = (long)(left / 1000);
		tv.tv_usec = (long)((left % 1000) * 1000);
		r = select(fd + 1, &rfds, NULL, NULL, &tv);
		if (r <= 0)
			return -1;
		n = recv(fd, buf + got, len - got, 0);
		if (n <= 0)
			return -1;
		got += (size_t)n;
	}
	return 0;
}

static int read_frame(int fd, uint8_t *buf, size_t cap, size_t *len)
{
	uint8_t header[RTL_TCP_DIGITAL_HEADER_SIZE];
	struct rtl_tcp_digital_frame_header hdr;

	if (read_exact_timeout(fd, header, sizeof(header), 2000) < 0)
		return -1;
	if (rtl_tcp_digital_decode_header(header, sizeof(header), &hdr) < 0)
		return -1;
	if (RTL_TCP_DIGITAL_HEADER_SIZE + (size_t)hdr.body_len > cap)
		return -1;
	memcpy(buf, header, sizeof(header));
	if (hdr.body_len &&
	    read_exact_timeout(fd, buf + sizeof(header), hdr.body_len, 2000) < 0)
		return -1;
	*len = RTL_TCP_DIGITAL_HEADER_SIZE + hdr.body_len;
	return 0;
}

static int connect_unix(const char *path)
{
	struct sockaddr_un sun;
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);

	CHECK(fd >= 0);
	memset(&sun, 0, sizeof(sun));
	sun.sun_family = AF_UNIX;
	snprintf(sun.sun_path, sizeof(sun.sun_path), "%s", path);
	CHECK(connect(fd, (struct sockaddr *)&sun, sizeof(sun)) == 0);
	return fd;
}

static int send_request(int fd, const struct rtl_tcp_digital_request *req)
{
	uint8_t buf[512];
	int n = rtl_tcp_digital_encode_request(req, buf, sizeof(buf));
	CHECK(n > 0);
	return send(fd, buf, (size_t)n, 0) == n ? 0 : -1;
}

static void make_request(struct rtl_tcp_digital_request *req,
	uint32_t freq, uint32_t id)
{
	memset(req, 0, sizeof(*req));
	req->format = RTL_TCP_DIGITAL_FORMAT_USB_12K;
	req->channel_count = 1;
	req->channels[0].channel_id = id;
	req->channels[0].freq_hz = freq;
	req->channels[0].output_rate_hz = 12000;
	req->channels[0].bandwidth_hz = 6000;
}

static void read_accepted(int fd, uint8_t *buf, size_t cap,
	struct rtl_tcp_digital_accepted *acc)
{
	size_t len = 0;
	CHECK(read_frame(fd, buf, cap, &len) == 0);
	CHECK(rtl_tcp_digital_decode_accepted(buf, len, acc) == 0);
	CHECK(rtl_tcp_digital_validate_accepted(acc) == 0);
}

static void test_framing_and_epoch_gap(const char *dir)
{
	char path[256];
	struct feed *f = feed_create(64, 4096, 100000000, 240000);
	struct feed *f2 = feed_create(64, 4096, 100000000, 240000);
	struct rtl_tcp_digital_server_config cfg;
	struct rtl_tcp_digital_capture_ops ops = feed_ops;
	struct rtl_tcp_digital_server *srv;
	struct rtl_tcp_digital_request req;
	struct rtl_tcp_digital_accepted acc;
	struct rtl_tcp_digital_data_header dh;
	struct rtl_tcp_digital_status st;
	uint8_t buf[8192];
	uint8_t *in = calloc(1, 4096);
	uint8_t *reqbuf;
	size_t len = 0;
	int fd;
	int64_t first_index;

	CHECK(in);
	(void)f2;
	snprintf(path, sizeof(path), "%s/digital.sock", dir);
	memset(&cfg, 0, sizeof(cfg));
	snprintf(cfg.address, sizeof(cfg.address), "127.0.0.1");
	cfg.tcp_port = 0;
	snprintf(cfg.unix_socket, sizeof(cfg.unix_socket), "%s", path);
	cfg.max_clients = 4;
	cfg.request_timeout_ms = 1000;
	cfg.frame_timeout_ms = 500;
	ops.ctx = f;
	srv = rtl_tcp_digital_server_start(&cfg, &ops, NULL, 0);
	CHECK(srv);

	/* Connect and send the request in two fragments. */
	make_request(&req, 100010000, 7);
	reqbuf = malloc(512);
	CHECK(reqbuf);
	fd = connect_unix(path);
	{
		int req_len = rtl_tcp_digital_encode_request(&req, reqbuf, 512);
		CHECK(req_len > 5);
		CHECK(send(fd, reqbuf, 5, 0) == 5);
		usleep(20000);
		CHECK(send(fd, reqbuf + 5, (size_t)(req_len - 5), 0) == req_len - 5);
	}
	read_accepted(fd, buf, sizeof(buf), &acc);
	CHECK(acc.capture_freq_hz == 100000000);
	CHECK(acc.capture_sample_rate == 240000);
	CHECK(acc.capture_epoch == 1);
	CHECK(acc.channel_count == 1);
	CHECK(acc.channels[0].channel_id == 7);
	CHECK(acc.channels[0].freq_hz == 100010000);
	CHECK(acc.channels[0].bandwidth_hz == 6000);
	CHECK(acc.group_delay_capture_samples > 0);

	feed_publish(f, in, 4096);
	CHECK(read_frame(fd, buf, sizeof(buf), &len) == 0);
	CHECK(rtl_tcp_digital_decode_data(buf, len, &dh, NULL, 0) == 0);
	CHECK(dh.channel_id == 7 && dh.output_rate_hz == 12000);
	CHECK(dh.sequence == 0);
	CHECK(dh.sample_count == 102);
	first_index = dh.capture_sample_index;
	CHECK(first_index == -(int64_t)acc.group_delay_capture_samples);

	feed_publish(f, in, 4096);
	CHECK(read_frame(fd, buf, sizeof(buf), &len) == 0);
	CHECK(rtl_tcp_digital_decode_data(buf, len, &dh, NULL, 0) == 0);
	CHECK(dh.sequence == 1);
	CHECK(dh.capture_sample_index == first_index + 102 * 20);

	/* Retune epoch ends the active session explicitly. */
	feed_epoch(f);
	CHECK(read_frame(fd, buf, sizeof(buf), &len) == 0);
	CHECK(rtl_tcp_digital_decode_status(RTL_TCP_DIGITAL_FRAME_END,
		buf, len, &st) == 0);
	CHECK(st.code == RTL_TCP_DIGITAL_END_EPOCH);
	CHECK(read_exact_timeout(fd, buf, 1, 500) < 0);
	close(fd);

	/* New connections start in the new epoch. */
	fd = connect_unix(path);
	CHECK(send_request(fd, &req) == 0);
	read_accepted(fd, buf, sizeof(buf), &acc);
	CHECK(acc.capture_epoch == 2);
	feed_publish(f, in, 4096);
	CHECK(read_frame(fd, buf, sizeof(buf), &len) == 0);
	CHECK(rtl_tcp_digital_decode_data(buf, len, &dh, NULL, 0) == 0);
	CHECK(dh.sequence == 0);

	/* Explicit loss/gap notification. */
	feed_gap(f);
	CHECK(read_frame(fd, buf, sizeof(buf), &len) == 0);
	CHECK(rtl_tcp_digital_decode_status(RTL_TCP_DIGITAL_FRAME_END,
		buf, len, &st) == 0);
	CHECK(st.code == RTL_TCP_DIGITAL_END_GAP);
	close(fd);

	/* Validation rejection with structured error frames. */
	req.channels[0].freq_hz = 100000000;
	fd = connect_unix(path);
	CHECK(send_request(fd, &req) == 0);
	CHECK(read_frame(fd, buf, sizeof(buf), &len) == 0);
	CHECK(rtl_tcp_digital_decode_status(RTL_TCP_DIGITAL_FRAME_ERROR,
		buf, len, &st) == 0);
	CHECK(st.code == RTL_TCP_DIGITAL_ERR_DC_GUARD);
	CHECK(read_exact_timeout(fd, buf, 1, 500) < 0);
	close(fd);

	/* Duplicate channel IDs rejected. */
	make_request(&req, 100010000, 9);
	req.channel_count = 2;
	req.channels[1] = req.channels[0];
	fd = connect_unix(path);
	CHECK(send_request(fd, &req) == 0);
	CHECK(read_frame(fd, buf, sizeof(buf), &len) == 0);
	CHECK(rtl_tcp_digital_decode_status(RTL_TCP_DIGITAL_FRAME_ERROR,
		buf, len, &st) == 0);
	CHECK(st.code == RTL_TCP_DIGITAL_ERR_CHANNEL_ID);
	close(fd);

	/* Oversized request length rejected before body allocation/read. */
	fd = connect_unix(path);
	{
		uint8_t hdr[12];
		CHECK(rtl_tcp_digital_encode_header(hdr, RTL_TCP_DIGITAL_FRAME_REQUEST,
			0, 1000) == 0);
		CHECK(send(fd, hdr, sizeof(hdr), 0) == (int)sizeof(hdr));
	}
	CHECK(read_frame(fd, buf, sizeof(buf), &len) == 0);
	CHECK(rtl_tcp_digital_decode_status(RTL_TCP_DIGITAL_FRAME_ERROR,
		buf, len, &st) == 0);
	CHECK(st.code == RTL_TCP_DIGITAL_ERR_TOO_LARGE);
	close(fd);

	/* Oversized protocol frame header rejected at parse time. */
	fd = connect_unix(path);
	{
		uint8_t hdr[12];
		CHECK(rtl_tcp_digital_header_complete(hdr, 12) == 1);
		CHECK(rtl_tcp_digital_encode_header(hdr,
			RTL_TCP_DIGITAL_FRAME_REQUEST, 0, 0) == 0);
		hdr[4] = 99;
		CHECK(send(fd, hdr, sizeof(hdr), 0) == (int)sizeof(hdr));
	}
	CHECK(read_frame(fd, buf, sizeof(buf), &len) == 0);
	CHECK(rtl_tcp_digital_decode_status(RTL_TCP_DIGITAL_FRAME_ERROR,
		buf, len, &st) == 0);
	CHECK(st.code == RTL_TCP_DIGITAL_ERR_VERSION);
	close(fd);

	/* Protocol-level oversized body length rejected before allocation. */
	fd = connect_unix(path);
	{
		uint8_t hdr[12];
		CHECK(rtl_tcp_digital_encode_header(hdr,
			RTL_TCP_DIGITAL_FRAME_REQUEST, 0, 0) == 0);
		{
			uint32_t huge = RTL_TCP_DIGITAL_MAX_FRAME_SIZE + 100;
			hdr[8] = (uint8_t)(huge >> 24);
			hdr[9] = (uint8_t)(huge >> 16);
			hdr[10] = (uint8_t)(huge >> 8);
			hdr[11] = (uint8_t)huge;
		}
		CHECK(send(fd, hdr, sizeof(hdr), 0) == (int)sizeof(hdr));
	}
	CHECK(read_frame(fd, buf, sizeof(buf), &len) == 0);
	CHECK(rtl_tcp_digital_decode_status(RTL_TCP_DIGITAL_FRAME_ERROR,
		buf, len, &st) == 0);
	CHECK(st.code == RTL_TCP_DIGITAL_ERR_TOO_LARGE);
	close(fd);

	rtl_tcp_digital_server_stop(srv);
	CHECK(access(path, F_OK) != 0);
	free(reqbuf);
	free(in);
	feed_destroy(f);
	feed_destroy(f2);
}

struct reader_ctx {
	int fd;
	atomic_int stop;
	atomic_ulong data_frames;
	atomic_ulong end_frames;
};

static void *drain_reader(void *arg)
{
	struct reader_ctx *ctx = arg;
	uint8_t buf[8192];

	while (!atomic_load(&ctx->stop)) {
		fd_set rfds;
		struct timeval tv = {0, 200000};
		size_t len;
		FD_ZERO(&rfds);
		FD_SET(ctx->fd, &rfds);
		if (select(ctx->fd + 1, &rfds, NULL, NULL, &tv) <= 0)
			continue;
		if (read_frame(ctx->fd, buf, sizeof(buf), &len) < 0)
			break;
		{
			struct rtl_tcp_digital_frame_header hdr;
			if (rtl_tcp_digital_decode_header(buf, len, &hdr) == 0) {
				if (hdr.type == RTL_TCP_DIGITAL_FRAME_DATA)
					atomic_fetch_add(&ctx->data_frames, 1);
				else if (hdr.type == RTL_TCP_DIGITAL_FRAME_END ||
					 hdr.type == RTL_TCP_DIGITAL_FRAME_ERROR)
					atomic_fetch_add(&ctx->end_frames, 1);
			}
		}
	}
	return NULL;
}

static void test_slow_reader(const char *dir)
{
	char path[256];
	struct feed *f = feed_create(128, 65536, 100000000, 240000);
	struct rtl_tcp_digital_server_config cfg;
	struct rtl_tcp_digital_capture_ops ops = feed_ops;
	struct rtl_tcp_digital_server *srv;
	struct rtl_tcp_digital_request req;
	struct rtl_tcp_digital_accepted acc;
	uint8_t buf[8192];
	uint8_t *in;
	int slow_fd, fast_fd;
	int small_buf = 4096;
	struct reader_ctx reader;
	pthread_t thread;
	struct rtl_tcp_digital_status st;
	int ended = 0;
	size_t len = 0;
	int i;

	in = calloc(1, 65536);
	CHECK(in);
	snprintf(path, sizeof(path), "%s/digital-slow.sock", dir);
	memset(&cfg, 0, sizeof(cfg));
	cfg.tcp_port = 0;
	snprintf(cfg.unix_socket, sizeof(cfg.unix_socket), "%s", path);
	cfg.max_clients = 4;
	cfg.request_timeout_ms = 1000;
	cfg.frame_timeout_ms = 100;
	ops.ctx = f;
	srv = rtl_tcp_digital_server_start(&cfg, &ops, NULL, 0);
	CHECK(srv);

	make_request(&req, 100010000, 5);
	slow_fd = socket(AF_UNIX, SOCK_STREAM, 0);
	CHECK(slow_fd >= 0);
	setsockopt(slow_fd, SOL_SOCKET, SO_RCVBUF,
		   (const char *)&small_buf, sizeof(small_buf));
	{
		struct sockaddr_un sun;
		memset(&sun, 0, sizeof(sun));
		sun.sun_family = AF_UNIX;
		snprintf(sun.sun_path, sizeof(sun.sun_path), "%s", path);
		CHECK(connect(slow_fd, (struct sockaddr *)&sun, sizeof(sun)) == 0);
	}
	fast_fd = connect_unix(path);
	CHECK(send_request(slow_fd, &req) == 0);
	read_accepted(slow_fd, buf, sizeof(buf), &acc);
	CHECK(send_request(fast_fd, &req) == 0);
	read_accepted(fast_fd, buf, sizeof(buf), &acc);

	reader.fd = fast_fd;
	atomic_init(&reader.stop, 0);
	atomic_init(&reader.data_frames, 0);
	atomic_init(&reader.end_frames, 0);
	CHECK(pthread_create(&thread, NULL, drain_reader, &reader) == 0);

	/* Do not read slow_fd while flooding enough output to fill its buffer. */
	for (i = 0; i < 120; i++)
		feed_publish(f, in, 65536);
	usleep(700000);

	/* The slow connection must close or send an explicit END after the
	 * bounded frame timeout; drain whatever the kernel queued before EOF. */
	for (i = 0; i < 2000 && !ended; i++) {
		if (read_frame(slow_fd, buf, sizeof(buf), &len) == 0) {
			struct rtl_tcp_digital_frame_header hdr;
			if (rtl_tcp_digital_decode_header(buf, len, &hdr) == 0 &&
			    (hdr.type == RTL_TCP_DIGITAL_FRAME_END ||
			     hdr.type == RTL_TCP_DIGITAL_FRAME_ERROR))
				ended = 1;
		} else {
			ended = 1;
		}
	}
	CHECK(ended);
	/* The healthy reader must have received data without being stalled. */
	{
		int64_t deadline = mono_ms() + 5000;
		while (atomic_load(&reader.data_frames) < 5 && mono_ms() < deadline)
			usleep(10000);
		CHECK(atomic_load(&reader.data_frames) >= 5);
	}
	atomic_store(&reader.stop, 1);
	rtl_tcp_digital_server_stop(srv);
	pthread_join(thread, NULL);
	(void)st;
	close(slow_fd);
	close(fast_fd);
	free(in);
	feed_destroy(f);
}

static void test_tcp_listener(void)
{
	struct feed *f = feed_create(32, 4096, 100000000, 240000);
	struct rtl_tcp_digital_server_config cfg;
	struct rtl_tcp_digital_capture_ops ops = feed_ops;
	struct rtl_tcp_digital_server *srv;
	struct rtl_tcp_digital_request req;
	struct rtl_tcp_digital_accepted acc;
	struct rtl_tcp_digital_data_header dh;
	struct sockaddr_in addr;
	socklen_t alen = sizeof(addr);
	uint8_t buf[8192];
	uint8_t *in = calloc(1, 4096);
	int probe, port, fd;
	size_t len = 0;

	CHECK(in);
	probe = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(probe >= 0);
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = 0;
	CHECK(bind(probe, (struct sockaddr *)&addr, sizeof(addr)) == 0);
	CHECK(getsockname(probe, (struct sockaddr *)&addr, &alen) == 0);
	port = ntohs(addr.sin_port);
	close(probe);

	memset(&cfg, 0, sizeof(cfg));
	snprintf(cfg.address, sizeof(cfg.address), "127.0.0.1");
	cfg.tcp_port = port;
	cfg.max_clients = 2;
	cfg.request_timeout_ms = 1000;
	cfg.frame_timeout_ms = 500;
	ops.ctx = f;
	srv = rtl_tcp_digital_server_start(&cfg, &ops, NULL, 0);
	CHECK(srv);

	fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(fd >= 0);
	addr.sin_port = htons((uint16_t)port);
	CHECK(connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
	make_request(&req, 100010000, 3);
	CHECK(send_request(fd, &req) == 0);
	read_accepted(fd, buf, sizeof(buf), &acc);
	CHECK(acc.capture_epoch == 1);
	feed_publish(f, in, 4096);
	CHECK(read_frame(fd, buf, sizeof(buf), &len) == 0);
	CHECK(rtl_tcp_digital_decode_data(buf, len, &dh, NULL, 0) == 0);
	CHECK(dh.channel_id == 3);
	close(fd);
	rtl_tcp_digital_server_stop(srv);
	free(in);
	feed_destroy(f);
}

int main(void)
{
	char dir[] = "/tmp/rtl_tcp_digital_test.XXXXXX";

	CHECK(mkdtemp(dir) != NULL);
	test_framing_and_epoch_gap(dir);
	test_tcp_listener();
	test_slow_reader(dir);
	/* Ensure server cleanup removes socket paths. */
	{
		char path[256];
		snprintf(path, sizeof(path), "%s/digital.sock", dir);
		CHECK(access(path, F_OK) != 0);
		snprintf(path, sizeof(path), "%s/digital-slow.sock", dir);
		CHECK(access(path, F_OK) != 0);
	}
	rmdir(dir);
	return 0;
}
