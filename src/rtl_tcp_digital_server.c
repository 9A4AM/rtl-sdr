#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "rtl_tcp_digital_server.h"
#include "rtl_tcp_digital_proto.h"
#include "rtl_tcp_digital_dsp.h"
#include "rtl_tcp_unix.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include "getopt/getopt.h"
typedef int socklen_t;
typedef int sock_ssize_t;
#define SOCKET_INVALID INVALID_SOCKET
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>
typedef int SOCKET;
typedef ssize_t sock_ssize_t;
#define SOCKET_INVALID (-1)
#define closesocket close
#endif

#include <pthread.h>
#include <stdatomic.h>

enum client_state {
	DC_FREE = 0,
	DC_RUNNING,
	DC_DONE
};

struct digital_channel_state {
	uint32_t channel_id;
	uint32_t freq_hz;
	uint32_t bandwidth_hz;
	struct rtl_tcp_digital_channel_dsp *dsp;
	float pending[RTL_TCP_DIGITAL_MAX_FRAME_SAMPLES];
	size_t pending_count;
	uint64_t frame_sequence;
	uint64_t output_samples_sent;
};

struct digital_client {
	SOCKET sock;
	pthread_t thread;
	int thread_started;
	atomic_int active;
	int state;
	struct rtl_tcp_digital_server *srv;
};

struct rtl_tcp_digital_server {
	struct rtl_tcp_digital_server_config cfg;
	struct rtl_tcp_digital_capture_ops capture;
	int listen_tcp;
#ifndef _WIN32
	int listen_unix;
	char unix_path[108];
#endif
	atomic_int stop;
	pthread_t accept_thread;
	int accept_started;
	struct digital_client clients[RTL_TCP_DIGITAL_MAX_CLIENTS];
	pthread_mutex_t clients_mutex;
};

struct client_context {
	struct rtl_tcp_digital_server *srv;
	struct digital_client *slot;
	uint32_t capture_freq_hz;
	uint32_t capture_rate_hz;
	uint64_t epoch;
	uint32_t channel_count;
	struct rtl_tcp_digital_request request;
	struct digital_channel_state channels[RTL_TCP_DIGITAL_MAX_CHANNELS];
	uint64_t group_delay;
	uint64_t session_base_sample;
	int have_session_base;
};

static int64_t now_ms(void)
{
#ifdef _WIN32
	return (int64_t)GetTickCount64();
#else
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
#endif
}

#ifndef _WIN32
static void sleep_ms_portable(int ms)
{
	struct timespec ts;
	ts.tv_sec = ms / 1000;
	ts.tv_nsec = (long)(ms % 1000) * 1000000L;
	nanosleep(&ts, NULL);
}
#define sleep_ms(ms) sleep_ms_portable(ms)
#endif

static int socket_wait(SOCKET sock, int writable, int64_t deadline)
{
	for (;;) {
		fd_set fds;
		struct timeval tv;
		int64_t left = deadline - now_ms();
		int r;

		if (left <= 0)
			return -1;
		FD_ZERO(&fds);
		FD_SET(sock, &fds);
		tv.tv_sec = (long)(left / 1000);
		tv.tv_usec = (long)((left % 1000) * 1000);
		if (tv.tv_sec > 1) {
			tv.tv_sec = 1;
			tv.tv_usec = 0;
		}
		r = select((int)sock + 1, writable ? NULL : &fds,
			   writable ? &fds : NULL, NULL, &tv);
		if (r > 0)
			return 0;
		if (r < 0) {
#ifdef _WIN32
			return -1;
#else
			if (errno == EINTR)
				continue;
			return -1;
#endif
		}
	}
}

static int recv_exact(struct rtl_tcp_digital_server *srv, SOCKET sock,
	uint8_t *buf, size_t len, int64_t deadline)
{
	size_t got = 0;

	while (got < len) {
		sock_ssize_t n;

		if (atomic_load(&srv->stop))
			return -1;
		if (socket_wait(sock, 0, deadline) < 0)
			return -1;
		n = recv(sock, (char *)buf + got, (int)(len - got), 0);
		if (n <= 0) {
#ifdef _WIN32
			if (n < 0 && WSAGetLastError() == WSAEWOULDBLOCK)
				continue;
#else
			if (n < 0 && (errno == EINTR || errno == EAGAIN ||
				      errno == EWOULDBLOCK))
				continue;
#endif
			return -1;
		}
		got += (size_t)n;
	}
	return 0;
}

/* Returns 0 sent, -1 closed/error, -2 deadline exceeded. */
static int send_all_deadline(struct rtl_tcp_digital_server *srv, SOCKET sock,
	const uint8_t *buf, size_t len, int64_t deadline)
{
	size_t sent = 0;
	int flags = 0;

#ifdef MSG_NOSIGNAL
	flags = MSG_NOSIGNAL;
#endif
	while (sent < len) {
		sock_ssize_t n;
		if (atomic_load(&srv->stop))
			return -1;
		if (socket_wait(sock, 1, deadline) < 0)
			return now_ms() >= deadline ? -2 : -1;
		n = send(sock, (const char *)buf + sent, (int)(len - sent), flags);
		if (n <= 0) {
#ifdef _WIN32
			if (n < 0 && WSAGetLastError() == WSAEWOULDBLOCK)
				continue;
#else
			if (n < 0 && (errno == EINTR || errno == EAGAIN ||
				      errno == EWOULDBLOCK))
				continue;
#endif
			return -1;
		}
		sent += (size_t)n;
	}
	return 0;
}

static int send_frame(struct rtl_tcp_digital_server *srv, SOCKET sock,
	const uint8_t *buf, size_t len, int timeout_ms)
{
	int64_t deadline = now_ms() + timeout_ms;
	return send_all_deadline(srv, sock, buf, len, deadline);
}

static void send_end_status(struct rtl_tcp_digital_server *srv, SOCKET sock,
	uint8_t type, uint16_t code, const char *message)
{
	uint8_t buf[RTL_TCP_DIGITAL_HEADER_SIZE + 4 +
		RTL_TCP_DIGITAL_MAX_MESSAGE];
	int n = rtl_tcp_digital_encode_status(type, code, message, buf,
		sizeof(buf));

	if (n > 0) {
		int timeout = srv->cfg.frame_timeout_ms;
		if (timeout > 250)
			timeout = 250;
		if (timeout < 50)
			timeout = 50;
		send_frame(srv, sock, buf, (size_t)n, timeout);
	}
}

static int receive_request(struct rtl_tcp_digital_server *srv, SOCKET sock,
	uint8_t *buf, size_t cap, size_t *frame_len)
{
	uint8_t header[RTL_TCP_DIGITAL_HEADER_SIZE];
	struct rtl_tcp_digital_frame_header hdr;
	int64_t deadline = now_ms() + srv->cfg.request_timeout_ms;

	if (recv_exact(srv, sock, header, sizeof(header), deadline) < 0)
		return -1;
	if (rtl_tcp_digital_decode_header(header, sizeof(header), &hdr) < 0) {
		char msg[48] = "invalid frame header";
		uint16_t code = RTL_TCP_DIGITAL_ERR_MALFORMED;
		if (memcmp(header, RTL_TCP_DIGITAL_MAGIC, 4) == 0) {
			uint32_t raw_body = ((uint32_t)header[8] << 24) |
				((uint32_t)header[9] << 16) |
				((uint32_t)header[10] << 8) | header[11];
			if (header[4] != RTL_TCP_DIGITAL_VERSION) {
				code = RTL_TCP_DIGITAL_ERR_VERSION;
				snprintf(msg, sizeof(msg),
					 "unsupported protocol version");
			} else if (raw_body > RTL_TCP_DIGITAL_MAX_FRAME_SIZE -
					RTL_TCP_DIGITAL_HEADER_SIZE) {
				code = RTL_TCP_DIGITAL_ERR_TOO_LARGE;
				snprintf(msg, sizeof(msg),
					 "frame length exceeds protocol maximum");
			} else if (header[5] != RTL_TCP_DIGITAL_FRAME_REQUEST) {
				snprintf(msg, sizeof(msg),
					 "expected subscription request");
			}
		}
		send_end_status(srv, sock, RTL_TCP_DIGITAL_FRAME_ERROR,
			code, msg);
		return -1;
	}
	if (hdr.type != RTL_TCP_DIGITAL_FRAME_REQUEST || hdr.flags != 0) {
		send_end_status(srv, sock, RTL_TCP_DIGITAL_FRAME_ERROR,
			RTL_TCP_DIGITAL_ERR_MALFORMED,
			"expected subscription request frame");
		return -1;
	}
	if (hdr.body_len > RTL_TCP_DIGITAL_REQUEST_BODY_MAX) {
		send_end_status(srv, sock, RTL_TCP_DIGITAL_FRAME_ERROR,
			RTL_TCP_DIGITAL_ERR_TOO_LARGE,
			"request frame too large");
		return -1;
	}
	if (RTL_TCP_DIGITAL_HEADER_SIZE + (size_t)hdr.body_len > cap) {
		send_end_status(srv, sock, RTL_TCP_DIGITAL_FRAME_ERROR,
			RTL_TCP_DIGITAL_ERR_TOO_LARGE,
			"request buffer too small");
		return -1;
	}
	memcpy(buf, header, sizeof(header));
	if (recv_exact(srv, sock, buf + RTL_TCP_DIGITAL_HEADER_SIZE,
			hdr.body_len, deadline) < 0)
		return -1;
	*frame_len = RTL_TCP_DIGITAL_HEADER_SIZE + (size_t)hdr.body_len;
	return 0;
}

static void free_client_context(struct client_context *ctx)
{
	uint32_t i;

	for (i = 0; i < ctx->channel_count; i++)
		rtl_tcp_digital_channel_dsp_destroy(ctx->channels[i].dsp);
	ctx->channel_count = 0;
}

/* Capture ops are called through srv->capture. */
static int capture_is_current(struct rtl_tcp_digital_server *srv,
	uint64_t epoch)
{
	if (!srv->capture.current)
		return 1;
	return srv->capture.current(srv->capture.ctx, epoch);
}

static int send_channel_pending_wrap(struct rtl_tcp_digital_server *srv,
	struct client_context *ctx, struct digital_client *slot,
	struct digital_channel_state *ch, uint8_t *frame_buf)
{
	int64_t capture_index;
	int frame_len;

	if (!ch->pending_count)
		return 0;
	if (!capture_is_current(srv, ctx->epoch))
		return -2;
	capture_index = (int64_t)ctx->session_base_sample +
		(int64_t)(ch->output_samples_sent *
			  ((uint64_t)ctx->capture_rate_hz /
			   RTL_TCP_DIGITAL_OUTPUT_RATE_HZ)) -
		(int64_t)ctx->group_delay;
	frame_len = rtl_tcp_digital_encode_data(frame_buf,
		RTL_TCP_DIGITAL_HEADER_SIZE + 28 +
		RTL_TCP_DIGITAL_MAX_FRAME_SAMPLES * 4,
		ch->channel_id, RTL_TCP_DIGITAL_OUTPUT_RATE_HZ,
		ch->frame_sequence, capture_index, ch->pending,
		(uint32_t)ch->pending_count);
	if (frame_len < 0)
		return -3;
	if (send_frame(srv, slot->sock, frame_buf, (size_t)frame_len,
			srv->cfg.frame_timeout_ms) < 0)
		return -1;
	ch->output_samples_sent += ch->pending_count;
	ch->frame_sequence++;
	ch->pending_count = 0;
	return 0;
}

static int append_channel_samples(struct rtl_tcp_digital_server *srv,
	struct client_context *ctx, struct digital_client *slot,
	struct digital_channel_state *ch, const float *samples, size_t count,
	uint8_t *frame_buf)
{
	size_t pos = 0;

	while (pos < count) {
		size_t room = RTL_TCP_DIGITAL_MAX_FRAME_SAMPLES - ch->pending_count;
		size_t take = count - pos < room ? count - pos : room;
		int r;

		memcpy(ch->pending + ch->pending_count, samples + pos,
		       take * sizeof(float));
		ch->pending_count += take;
		pos += take;
		if (ch->pending_count == RTL_TCP_DIGITAL_MAX_FRAME_SAMPLES) {
			r = send_channel_pending_wrap(srv, ctx, slot, ch,
						      frame_buf);
			if (r < 0)
				return r;
		}
	}
	return 0;
}

static void *digital_client_worker(void *arg)
{
	struct digital_client *slot = (struct digital_client *)arg;
	struct rtl_tcp_digital_server *srv = slot->srv;
	struct client_context ctx;
	struct rtl_tcp_digital_capture_snapshot snap;
	uint8_t reqbuf[RTL_TCP_DIGITAL_MAX_REQUEST_FRAME];
	uint8_t frame_buf[RTL_TCP_DIGITAL_HEADER_SIZE + 28 +
		RTL_TCP_DIGITAL_MAX_FRAME_SAMPLES * 4];
	uint8_t accepted_buf[RTL_TCP_DIGITAL_HEADER_SIZE + 36 +
		RTL_TCP_DIGITAL_MAX_CHANNELS * 16];
	size_t frame_len = 0;
	int error_code = 0;
	char errmsg[256];
	uint8_t *slot_buf = NULL;
	int16_t *ddc_scratch = NULL;
	float *gen_buf = NULL;
	int use_acquire = srv->capture.acquire && srv->capture.release;
	const size_t chunk_bytes = 16384;
	const size_t gen_capacity = 16384 / 4 + 4;
	struct rtl_tcp_digital_accepted accepted;
	uint32_t i;
	int result = RTL_TCP_DIGITAL_END_NONE;

	memset(&ctx, 0, sizeof(ctx));
	ctx.srv = srv;
	ctx.slot = slot;
	memset(&snap, 0, sizeof(snap));
	memset(&accepted, 0, sizeof(accepted));

	if (receive_request(srv, slot->sock, reqbuf, sizeof(reqbuf),
			    &frame_len) < 0)
		goto done;
	if (rtl_tcp_digital_decode_request(reqbuf, frame_len,
			&ctx.request) < 0) {
		send_end_status(srv, slot->sock, RTL_TCP_DIGITAL_FRAME_ERROR,
			RTL_TCP_DIGITAL_ERR_MALFORMED,
			"malformed subscription request");
		goto done;
	}
	if (!srv->capture.snapshot ||
	    srv->capture.snapshot(srv->capture.ctx, &snap) < 0 ||
	    !snap.slot_size || (snap.slot_size & 1) ||
	    snap.slot_size > RTL_TCP_DIGITAL_MAX_FRAME_SIZE) {
		send_end_status(srv, slot->sock, RTL_TCP_DIGITAL_FRAME_ERROR,
			RTL_TCP_DIGITAL_ERR_RESOURCE,
			"capture metadata unavailable");
		goto done;
	}
	if (rtl_tcp_digital_validate_request(&ctx.request, snap.center_freq_hz,
			snap.sample_rate_hz, &error_code, errmsg,
			sizeof(errmsg)) < 0) {
		send_end_status(srv, slot->sock, RTL_TCP_DIGITAL_FRAME_ERROR,
			(uint16_t)error_code, errmsg);
		goto done;
	}
	ctx.capture_freq_hz = snap.center_freq_hz;
	ctx.capture_rate_hz = snap.sample_rate_hz;
	ctx.epoch = snap.epoch;
	for (i = 0; i < ctx.request.channel_count; i++) {
		const struct rtl_tcp_digital_channel_req *rq =
			&ctx.request.channels[i];
		struct digital_channel_state *ch = &ctx.channels[i];
		uint32_t bw = rq->bandwidth_hz ? rq->bandwidth_hz :
			RTL_TCP_DIGITAL_MIN_BANDWIDTH_HZ;
		int64_t offset = (int64_t)rq->freq_hz + 3000 -
			(int64_t)ctx.capture_freq_hz;

		ch->channel_id = rq->channel_id;
		ch->freq_hz = rq->freq_hz;
		ch->bandwidth_hz = bw;
		ch->dsp = rtl_tcp_digital_channel_dsp_create(
			ctx.capture_rate_hz, offset);
		if (!ch->dsp) {
			send_end_status(srv, slot->sock,
				RTL_TCP_DIGITAL_FRAME_ERROR,
				RTL_TCP_DIGITAL_ERR_RESOURCE,
				"DSP initialization failed");
			goto done;
		}
		ctx.channel_count = i + 1;
	}
	if (!use_acquire)
		slot_buf = (uint8_t *)malloc(snap.slot_size);
	ddc_scratch = (int16_t *)malloc(chunk_bytes * sizeof(int16_t));
	gen_buf = (float *)malloc(gen_capacity * sizeof(float));
	if ((!use_acquire && !slot_buf) || !ddc_scratch || !gen_buf) {
		send_end_status(srv, slot->sock, RTL_TCP_DIGITAL_FRAME_ERROR,
			RTL_TCP_DIGITAL_ERR_RESOURCE, "out of memory");
		goto done;
	}
	ctx.group_delay = rtl_tcp_digital_channel_dsp_group_delay(
		ctx.channels[0].dsp);
	memset(&accepted, 0, sizeof(accepted));
	accepted.format = RTL_TCP_DIGITAL_FORMAT_USB_12K;
	accepted.channel_count = ctx.request.channel_count;
	accepted.capture_freq_hz = ctx.capture_freq_hz;
	accepted.capture_sample_rate = ctx.capture_rate_hz;
	accepted.capture_epoch = ctx.epoch;
	accepted.output_rate_hz = RTL_TCP_DIGITAL_OUTPUT_RATE_HZ;
	accepted.group_delay_capture_samples = ctx.group_delay;
	accepted.flags = 0;
	for (i = 0; i < ctx.channel_count; i++) {
		accepted.channels[i].channel_id = ctx.channels[i].channel_id;
		accepted.channels[i].freq_hz = ctx.channels[i].freq_hz;
		accepted.channels[i].bandwidth_hz = ctx.channels[i].bandwidth_hz;
		accepted.channels[i].reserved = 0;
	}
	{
		int alen = rtl_tcp_digital_encode_accepted(&accepted,
			accepted_buf, sizeof(accepted_buf));
		if (alen < 0 ||
		    send_frame(srv, slot->sock, accepted_buf, (size_t)alen,
				srv->cfg.frame_timeout_ms) < 0) {
			result = RTL_TCP_DIGITAL_END_SLOW;
			goto done;
		}
	}

	while (!atomic_load(&srv->stop) &&
	       atomic_load(&slot->active) &&
	       capture_is_current(srv, ctx.epoch)) {
		struct rtl_tcp_digital_capture_info info;
		struct rtl_tcp_digital_capture_lease lease;
		const uint8_t *input_data = slot_buf;
		int have_lease = 0;
		int cr;

		memset(&lease, 0, sizeof(lease));
		if (use_acquire) {
			cr = srv->capture.acquire(srv->capture.ctx,
				&snap.cursor, &lease);
			if (cr == RTL_TCP_DIGITAL_CAPTURE_DATA) {
				info = lease.info;
				input_data = lease.data;
				have_lease = 1;
			}
		} else {
			cr = srv->capture.read(srv->capture.ctx, &snap.cursor,
				slot_buf, snap.slot_size, &info);
		}

		if (cr == RTL_TCP_DIGITAL_CAPTURE_EMPTY) {
			fd_set rfds;
			struct timeval ztv = {0, 0};
			int readable;
			if (srv->capture.wait)
				srv->capture.wait(srv->capture.ctx, 100);
			FD_ZERO(&rfds);
			FD_SET(slot->sock, &rfds);
			readable = select((int)slot->sock + 1, &rfds, NULL,
					  NULL, &ztv);
			if (readable > 0) {
				char peek;
				sock_ssize_t n = recv(slot->sock, &peek, 1,
						 MSG_PEEK);
				if (n <= 0) {
					result = RTL_TCP_DIGITAL_END_NONE;
					break;
				}
			}
			continue;
		}
		if (cr == RTL_TCP_DIGITAL_CAPTURE_GAP) {
			result = RTL_TCP_DIGITAL_END_GAP;
			break;
		}
		if (cr == RTL_TCP_DIGITAL_CAPTURE_EPOCH) {
			result = RTL_TCP_DIGITAL_END_EPOCH;
			break;
		}
		if (cr != RTL_TCP_DIGITAL_CAPTURE_DATA) {
			result = RTL_TCP_DIGITAL_END_PROCESSING;
			break;
		}
		if ((info.len & 1) || info.len > snap.slot_size ||
		    !input_data) {
			if (have_lease)
				srv->capture.release(srv->capture.ctx, &lease);
			result = RTL_TCP_DIGITAL_END_GAP;
			break;
		}
		if (!ctx.have_session_base) {
			ctx.session_base_sample = info.slot_start_sample;
			ctx.have_session_base = 1;
		}
		{
			size_t off = 0;
			while (off < info.len && !atomic_load(&srv->stop)) {
				size_t part = info.len - off;
				if (part > chunk_bytes)
					part = chunk_bytes;
				if (part & 1)
					part--;
				if (!part)
					break;
				if (!capture_is_current(srv, ctx.epoch)) {
					result = RTL_TCP_DIGITAL_END_EPOCH;
					goto stream_done;
				}
				for (i = 0; i < ctx.channel_count; i++) {
					struct digital_channel_state *ch =
						&ctx.channels[i];
					size_t gen_len = 0;
					int r;
					if (rtl_tcp_digital_channel_dsp_process(
							ch->dsp,
							input_data + off, part,
							ddc_scratch,
							gen_buf, gen_capacity,
							&gen_len) < 0) {
						result = RTL_TCP_DIGITAL_END_PROCESSING;
						goto stream_done;
					}
					r = append_channel_samples(srv, &ctx,
						slot, ch, gen_buf, gen_len,
						frame_buf);
					if (r == -2) {
						result = RTL_TCP_DIGITAL_END_EPOCH;
						goto stream_done;
					}
					if (r < 0) {
						result = RTL_TCP_DIGITAL_END_SLOW;
						goto stream_done;
					}
				}
				off += part;
			}
			for (i = 0; i < ctx.channel_count; i++) {
				int r = send_channel_pending_wrap(srv, &ctx,
					slot, &ctx.channels[i], frame_buf);
				if (r == -2) {
					result = RTL_TCP_DIGITAL_END_EPOCH;
					goto stream_done;
				}
				if (r < 0) {
					result = RTL_TCP_DIGITAL_END_SLOW;
					goto stream_done;
				}
			}
		}
		if (have_lease) {
			srv->capture.release(srv->capture.ctx, &lease);
			have_lease = 0;
		}
		continue;
stream_done:
		if (have_lease)
			srv->capture.release(srv->capture.ctx, &lease);
		break;
	}
	if (result == RTL_TCP_DIGITAL_END_NONE &&
	    atomic_load(&srv->stop))
		result = RTL_TCP_DIGITAL_END_SHUTDOWN;
	if (result == RTL_TCP_DIGITAL_END_NONE &&
	    !capture_is_current(srv, ctx.epoch))
		result = RTL_TCP_DIGITAL_END_EPOCH;
	if (result != RTL_TCP_DIGITAL_END_NONE) {
		uint8_t type = RTL_TCP_DIGITAL_FRAME_END;
		const char *msg = "stream ended";
		if (result == RTL_TCP_DIGITAL_END_EPOCH) {
			msg = "capture epoch changed";
		} else if (result == RTL_TCP_DIGITAL_END_GAP) {
			msg = "capture stream gap";
		} else if (result == RTL_TCP_DIGITAL_END_SLOW) {
			msg = "client too slow or disconnected";
		} else if (result == RTL_TCP_DIGITAL_END_SHUTDOWN) {
			msg = "server shutting down";
		}
		if (atomic_load(&srv->stop))
			type = RTL_TCP_DIGITAL_FRAME_END;
		send_end_status(srv, slot->sock, type, (uint16_t)result, msg);
	}

done:
	free_client_context(&ctx);
	free(slot_buf);
	free(ddc_scratch);
	free(gen_buf);
	atomic_store(&slot->active, 0);
	pthread_mutex_lock(&srv->clients_mutex);
	slot->state = DC_DONE;
	pthread_mutex_unlock(&srv->clients_mutex);
	return NULL;
}

static SOCKET accept_listener(int fd)
{
	struct sockaddr_storage remote;
	socklen_t rlen = sizeof(remote);
	SOCKET sock = accept(fd, (struct sockaddr *)&remote, &rlen);

	if (sock != SOCKET_INVALID) {
		int one = 1;
		setsockopt(sock, IPPROTO_TCP, TCP_NODELAY,
			   (const char *)&one, sizeof(one));
	}
	return sock;
}

static void reap_done_clients(struct rtl_tcp_digital_server *srv)
{
	int i;

	for (i = 0; i < srv->cfg.max_clients; i++) {
		struct digital_client *cl = &srv->clients[i];
		int done;
		pthread_t tid = 0;

		pthread_mutex_lock(&srv->clients_mutex);
		done = cl->state == DC_DONE && cl->thread_started;
		if (done) {
			tid = cl->thread;
			cl->thread_started = 0;
			cl->state = DC_FREE;
		}
		pthread_mutex_unlock(&srv->clients_mutex);
		if (done) {
			pthread_join(tid, NULL);
			if (cl->sock != SOCKET_INVALID)
				closesocket(cl->sock);
			cl->sock = SOCKET_INVALID;
		}
	}
}

static int spawn_digital_client(struct rtl_tcp_digital_server *srv,
	SOCKET sock)
{
	int i;

	reap_done_clients(srv);
	for (i = 0; i < srv->cfg.max_clients; i++) {
		struct digital_client *cl = &srv->clients[i];
		int free_slot;

		pthread_mutex_lock(&srv->clients_mutex);
		free_slot = cl->state == DC_FREE;
		if (free_slot) {
			cl->state = DC_RUNNING;
			cl->sock = sock;
			atomic_store(&cl->active, 1);
		}
		pthread_mutex_unlock(&srv->clients_mutex);
		if (!free_slot)
			continue;
		if (pthread_create(&cl->thread, NULL, digital_client_worker,
				   cl) != 0) {
			pthread_mutex_lock(&srv->clients_mutex);
			cl->state = DC_FREE;
			cl->sock = SOCKET_INVALID;
			atomic_store(&cl->active, 0);
			pthread_mutex_unlock(&srv->clients_mutex);
			closesocket(sock);
			return -1;
		}
		pthread_mutex_lock(&srv->clients_mutex);
		cl->thread_started = 1;
		pthread_mutex_unlock(&srv->clients_mutex);
		return 0;
	}
	send_end_status(srv, sock, RTL_TCP_DIGITAL_FRAME_ERROR,
		RTL_TCP_DIGITAL_ERR_RESOURCE, "too many digital clients");
	closesocket(sock);
	return -1;
}

static void *accept_thread(void *arg)
{
	struct rtl_tcp_digital_server *srv = arg;

	while (!atomic_load(&srv->stop)) {
		fd_set fds;
		int maxfd = -1;
		struct timeval tv;
		int r;

		FD_ZERO(&fds);
		if (srv->listen_tcp != SOCKET_INVALID) {
			FD_SET(srv->listen_tcp, &fds);
			if (srv->listen_tcp > maxfd)
				maxfd = srv->listen_tcp;
		}
#ifndef _WIN32
		if (srv->listen_unix != SOCKET_INVALID) {
			FD_SET(srv->listen_unix, &fds);
			if (srv->listen_unix > maxfd)
				maxfd = srv->listen_unix;
		}
#endif
		if (maxfd < 0)
			break;
		tv.tv_sec = 0;
		tv.tv_usec = 100000;
		r = select(maxfd + 1, &fds, NULL, NULL, &tv);
		reap_done_clients(srv);
		if (atomic_load(&srv->stop))
			break;
		if (r <= 0)
			continue;
		if (srv->listen_tcp != SOCKET_INVALID &&
		    FD_ISSET(srv->listen_tcp, &fds)) {
			SOCKET sock = accept_listener((int)srv->listen_tcp);
			if (sock != SOCKET_INVALID)
				spawn_digital_client(srv, sock);
		}
#ifndef _WIN32
		if (srv->listen_unix != SOCKET_INVALID &&
		    FD_ISSET(srv->listen_unix, &fds)) {
			SOCKET sock = accept_listener((int)srv->listen_unix);
			if (sock != SOCKET_INVALID)
				spawn_digital_client(srv, sock);
		}
#endif
	}

	/* Stop clients before joining: shutdown wakes blocked recv/send. */
	{
		int i;
		for (i = 0; i < srv->cfg.max_clients; i++) {
			struct digital_client *cl = &srv->clients[i];
			SOCKET sock = SOCKET_INVALID;
			pthread_mutex_lock(&srv->clients_mutex);
			if (cl->state == DC_RUNNING && cl->sock != SOCKET_INVALID) {
				sock = cl->sock;
				atomic_store(&cl->active, 0);
			}
			pthread_mutex_unlock(&srv->clients_mutex);
			if (sock != SOCKET_INVALID) {
#ifndef _WIN32
				shutdown(sock, SHUT_RDWR);
#endif
			}
		}
		for (i = 0; i < srv->cfg.max_clients; i++) {
			struct digital_client *cl = &srv->clients[i];
			pthread_t tid;
			int join;
			pthread_mutex_lock(&srv->clients_mutex);
			join = cl->thread_started;
			if (join) {
				tid = cl->thread;
				cl->thread_started = 0;
			}
			pthread_mutex_unlock(&srv->clients_mutex);
			if (join)
				pthread_join(tid, NULL);
			if (cl->sock != SOCKET_INVALID) {
				closesocket(cl->sock);
				cl->sock = SOCKET_INVALID;
			}
			pthread_mutex_lock(&srv->clients_mutex);
			cl->state = DC_FREE;
			pthread_mutex_unlock(&srv->clients_mutex);
		}
	}
	if (srv->listen_tcp != SOCKET_INVALID) {
		closesocket(srv->listen_tcp);
		srv->listen_tcp = SOCKET_INVALID;
	}
#ifndef _WIN32
	if (srv->listen_unix != SOCKET_INVALID) {
		closesocket(srv->listen_unix);
		srv->listen_unix = SOCKET_INVALID;
	}
	if (srv->unix_path[0])
		unlink(srv->unix_path);
#endif
	return NULL;
}

static SOCKET setup_tcp_listener(const char *addr, int port, char *err,
	size_t errlen)
{
	struct addrinfo hints;
	struct addrinfo *ai = NULL, *rp;
	char portstr[16];
	SOCKET sock = SOCKET_INVALID;

	snprintf(portstr, sizeof(portstr), "%d", port);
	memset(&hints, 0, sizeof(hints));
	hints.ai_flags = AI_PASSIVE;
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_protocol = IPPROTO_TCP;
	if (getaddrinfo(addr, portstr, &hints, &ai) != 0) {
		if (err && errlen)
			snprintf(err, errlen, "invalid listen address");
		return SOCKET_INVALID;
	}
	for (rp = ai; rp; rp = rp->ai_next) {
		int yes = 1;
		sock = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
		if (sock == SOCKET_INVALID)
			continue;
		setsockopt(sock, SOL_SOCKET, SO_REUSEADDR,
			   (const char *)&yes, sizeof(yes));
		if (bind(sock, rp->ai_addr, rp->ai_addrlen) == 0 &&
		    listen(sock, RTL_TCP_DIGITAL_MAX_CLIENTS) == 0)
			break;
		closesocket(sock);
		sock = SOCKET_INVALID;
	}
	freeaddrinfo(ai);
	if (sock == SOCKET_INVALID && err && errlen)
		snprintf(err, errlen, "%s", strerror(errno));
#ifdef _WIN32
	{
		u_long mode = 1;
		if (sock != SOCKET_INVALID)
			ioctlsocket(sock, FIONBIO, &mode);
	}
#else
	if (sock != SOCKET_INVALID) {
		int flags = fcntl(sock, F_GETFL, 0);
		if (flags >= 0)
			fcntl(sock, F_SETFL, flags | O_NONBLOCK);
		flags = fcntl(sock, F_GETFD, 0);
		if (flags >= 0)
			fcntl(sock, F_SETFD, flags | FD_CLOEXEC);
	}
#endif
	return sock;
}

struct rtl_tcp_digital_server *rtl_tcp_digital_server_start(
	const struct rtl_tcp_digital_server_config *config,
	const struct rtl_tcp_digital_capture_ops *capture,
	char *errbuf, size_t errbuf_len)
{
	struct rtl_tcp_digital_server *srv;
	int i;

	if (errbuf && errbuf_len)
		errbuf[0] = '\0';
	if (!config || !capture || !capture->snapshot || !capture->read ||
	    config->tcp_port < 0 || config->tcp_port > 65535 ||
	    config->max_clients < 1 ||
	    config->max_clients > RTL_TCP_DIGITAL_MAX_CLIENTS ||
	    config->request_timeout_ms <= 0 || config->frame_timeout_ms <= 0) {
		if (errbuf && errbuf_len)
			snprintf(errbuf, errbuf_len, "invalid digital server configuration");
		return NULL;
	}
	srv = (struct rtl_tcp_digital_server *)calloc(1, sizeof(*srv));
	if (!srv) {
		if (errbuf && errbuf_len)
			snprintf(errbuf, errbuf_len, "out of memory");
		return NULL;
	}
	srv->cfg = *config;
	srv->capture = *capture;
	srv->listen_tcp = SOCKET_INVALID;
#ifndef _WIN32
	srv->listen_unix = SOCKET_INVALID;
#endif
	atomic_init(&srv->stop, 0);
	if (pthread_mutex_init(&srv->clients_mutex, NULL) != 0) {
		free(srv);
		if (errbuf && errbuf_len)
			snprintf(errbuf, errbuf_len, "failed to initialize mutex");
		return NULL;
	}
	for (i = 0; i < srv->cfg.max_clients; i++) {
		srv->clients[i].sock = SOCKET_INVALID;
		srv->clients[i].srv = srv;
		srv->clients[i].state = DC_FREE;
		srv->clients[i].thread_started = 0;
		atomic_init(&srv->clients[i].active, 0);
	}
	if (config->tcp_port > 0) {
		char err[256] = "";
		srv->listen_tcp = setup_tcp_listener(config->address,
			config->tcp_port, err, sizeof(err));
		if (srv->listen_tcp == SOCKET_INVALID) {
			if (errbuf && errbuf_len)
				snprintf(errbuf, errbuf_len,
					 "TCP listener failed: %s", err);
			goto fail;
		}
	}
#ifndef _WIN32
	if (config->unix_socket[0]) {
		char err[256] = "";
		int fd = rtl_tcp_unix_listen(config->unix_socket,
			RTL_TCP_DIGITAL_MAX_CLIENTS, err, sizeof(err));
		if (fd < 0) {
			if (errbuf && errbuf_len)
				snprintf(errbuf, errbuf_len,
					 "Unix listener failed: %s", err);
			goto fail;
		}
		{
			int flags = fcntl(fd, F_GETFL, 0);
			if (flags >= 0)
				fcntl(fd, F_SETFL, flags | O_NONBLOCK);
		}
		srv->listen_unix = fd;
		snprintf(srv->unix_path, sizeof(srv->unix_path), "%s",
			 config->unix_socket);
	}
#else
	if (config->unix_socket[0]) {
		if (errbuf && errbuf_len)
			snprintf(errbuf, errbuf_len,
				 "unix sockets are not supported on Windows");
		goto fail;
	}
#endif
	if (pthread_create(&srv->accept_thread, NULL, accept_thread, srv) != 0) {
		if (errbuf && errbuf_len)
			snprintf(errbuf, errbuf_len,
				 "failed to create digital accept thread");
		goto fail;
	}
	srv->accept_started = 1;
	return srv;

fail:
	if (srv->listen_tcp != SOCKET_INVALID)
		closesocket(srv->listen_tcp);
#ifndef _WIN32
	if (srv->listen_unix != SOCKET_INVALID)
		closesocket(srv->listen_unix);
	if (srv->unix_path[0])
		unlink(srv->unix_path);
#endif
	pthread_mutex_destroy(&srv->clients_mutex);
	free(srv);
	return NULL;
}

void rtl_tcp_digital_server_stop(struct rtl_tcp_digital_server *srv)
{
	if (!srv)
		return;
	atomic_store(&srv->stop, 1);
	if (srv->capture.wake)
		srv->capture.wake(srv->capture.ctx);
	if (srv->accept_started) {
		pthread_join(srv->accept_thread, NULL);
		srv->accept_started = 0;
	}
	pthread_mutex_destroy(&srv->clients_mutex);
	free(srv);
}
