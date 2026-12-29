#ifndef _WIN32
#define main rtl_tcp_program_main
#include "../src/rtl_tcp.c"
#undef main

#include "check.h"
#include <netinet/in.h>
#include <sys/stat.h>
#include <sys/un.h>

static uint32_t stub_center = 100000000;
static uint32_t stub_sample_rate = 2400000;
static atomic_uint stub_last_tune;
static atomic_int stub_tune_calls;
static int stub_bias_calls;
static int stub_gain;

int rtlsdr_open(rtlsdr_dev_t **dev_out, uint32_t index)
{
	(void)index;
	*dev_out = (rtlsdr_dev_t *)1;
	return 0;
}

int rtlsdr_close(rtlsdr_dev_t *devp)
{
	(void)devp;
	return 0;
}

int rtlsdr_set_center_freq(rtlsdr_dev_t *devp, uint32_t freq)
{
	(void)devp;
	atomic_store(&stub_last_tune, freq);
	atomic_fetch_add(&stub_tune_calls, 1);
	stub_center = freq;
	return 0;
}

uint32_t rtlsdr_get_center_freq(rtlsdr_dev_t *devp)
{
	(void)devp;
	return stub_center;
}

int rtlsdr_set_sample_rate(rtlsdr_dev_t *devp, uint32_t rate)
{
	(void)devp;
	stub_sample_rate = rate;
	return 0;
}

uint32_t rtlsdr_get_sample_rate(rtlsdr_dev_t *devp)
{
	(void)devp;
	return stub_sample_rate;
}

enum rtlsdr_tuner rtlsdr_get_tuner_type(rtlsdr_dev_t *devp)
{
	(void)devp;
	return (enum rtlsdr_tuner)5;
}

int rtlsdr_get_tuner_gains(rtlsdr_dev_t *devp, int *gains)
{
	int i;
	(void)devp;
	if (!gains)
		return 10;
	for (i = 0; i < 10; i++)
		gains[i] = i * 10;
	return 10;
}

int rtlsdr_set_tuner_gain(rtlsdr_dev_t *devp, int gain)
{
	(void)devp;
	stub_gain = gain;
	return 0;
}

int rtlsdr_get_tuner_gain(rtlsdr_dev_t *devp)
{
	(void)devp;
	return stub_gain;
}

int rtlsdr_set_tuner_gain_mode(rtlsdr_dev_t *devp, int manual)
{
	(void)devp;
	(void)manual;
	return 0;
}

int rtlsdr_set_agc_mode(rtlsdr_dev_t *devp, int on)
{
	(void)devp;
	(void)on;
	return 0;
}

int rtlsdr_set_bias_tee(rtlsdr_dev_t *devp, int on)
{
	(void)devp;
	stub_bias_calls++;
	(void)on;
	return 0;
}

int rtlsdr_set_freq_correction(rtlsdr_dev_t *devp, int ppm)
{
	(void)devp;
	(void)ppm;
	return 0;
}

int rtlsdr_get_freq_correction(rtlsdr_dev_t *devp)
{
	(void)devp;
	return 0;
}

int rtlsdr_set_direct_sampling(rtlsdr_dev_t *devp, int mode)
{
	(void)devp;
	(void)mode;
	return 0;
}

int rtlsdr_get_direct_sampling(rtlsdr_dev_t *devp)
{
	(void)devp;
	return 0;
}

int rtlsdr_set_tuner_if_gain(rtlsdr_dev_t *devp, int stage, int gain)
{
	(void)devp;
	(void)stage;
	(void)gain;
	return 0;
}

int rtlsdr_set_testmode(rtlsdr_dev_t *devp, int on)
{
	(void)devp;
	(void)on;
	return 0;
}

int rtlsdr_set_offset_tuning(rtlsdr_dev_t *devp, int on)
{
	(void)devp;
	(void)on;
	return 0;
}

int rtlsdr_set_xtal_freq(rtlsdr_dev_t *devp, uint32_t rtl, uint32_t tuner)
{
	(void)devp;
	(void)rtl;
	(void)tuner;
	return 0;
}

int rtlsdr_get_usb_strings(rtlsdr_dev_t *devp, char *manufacturer,
	char *product, char *serial)
{
	(void)devp;
	if (manufacturer)
		manufacturer[0] = '\0';
	if (product)
		product[0] = '\0';
	if (serial)
		snprintf(serial, 256, "stub");
	return 0;
}

int rtlsdr_reset_buffer(rtlsdr_dev_t *devp)
{
	(void)devp;
	return 0;
}

int rtlsdr_cancel_async(rtlsdr_dev_t *devp)
{
	(void)devp;
	return 0;
}

int rtlsdr_read_async(rtlsdr_dev_t *devp, rtlsdr_read_async_cb_t cb,
	void *ctx, uint32_t buf_num, uint32_t buf_len)
{
	(void)devp;
	(void)cb;
	(void)ctx;
	(void)buf_num;
	(void)buf_len;
	return 0;
}

int rtlsdr_apply_kernel_sdr_init(rtlsdr_dev_t *devp)
{
	(void)devp;
	return 0;
}

int verbose_device_search(char *s)
{
	return atoi(s);
}

double atofs(char *s)
{
	return atof(s);
}

int verbose_direct_sampling(rtlsdr_dev_t *devp, int on)
{
	(void)devp;
	(void)on;
	return 0;
}

int verbose_ppm_set(rtlsdr_dev_t *devp, int ppm)
{
	(void)devp;
	(void)ppm;
	return 0;
}

static int64_t test_now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int client_recv_exact(int fd, void *buf, size_t len)
{
	char *p = buf;
	size_t got = 0;
	int64_t deadline = test_now_ms() + 2000;

	while (got < len) {
		fd_set rfds;
		struct timeval tv;
		int64_t left = deadline - test_now_ms();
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
		n = recv(fd, p + got, len - got, 0);
		if (n <= 0)
			return -1;
		got += (size_t)n;
	}
	return 0;
}

static int unix_connect(const char *path)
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

static void test_unix_lifecycle(const char *dir)
{
	char path[256], longpath[300];
	char err[256];
	struct sockaddr_un sun;
	int fd, sfd;
	struct stat st;

	snprintf(path, sizeof(path), "%s/iq.sock", dir);
	memset(longpath, 'a', 140);
	longpath[0] = '/';
	memcpy(longpath + 1, path, strlen(path));
	longpath[1 + strlen(path)] = '/';
	memset(longpath + 2 + strlen(path), 'b', 120);
	longpath[2 + strlen(path) + 120] = '\0';
	CHECK(rtl_tcp_unix_listen(longpath, 4, err, sizeof(err)) < 0);
	CHECK(strstr(err, "too long") != NULL);

	/* Reject an existing non-socket path. */
	sfd = open(path, O_CREAT | O_WRONLY, 0600);
	CHECK(sfd >= 0);
	close(sfd);
	CHECK(rtl_tcp_unix_listen(path, 4, err, sizeof(err)) < 0);
	CHECK(strstr(err, "not a socket") != NULL);
	CHECK(access(path, F_OK) == 0);
	unlink(path);

	/* Replace a stale socket path and apply 0660. */
	sfd = socket(AF_UNIX, SOCK_STREAM, 0);
	CHECK(sfd >= 0);
	memset(&sun, 0, sizeof(sun));
	sun.sun_family = AF_UNIX;
	snprintf(sun.sun_path, sizeof(sun.sun_path), "%s", path);
	CHECK(bind(sfd, (struct sockaddr *)&sun, sizeof(sun)) == 0);
	close(sfd);
	fd = rtl_tcp_unix_listen(path, 4, err, sizeof(err));
	CHECK(fd >= 0);
	CHECK(stat(path, &st) == 0);
	CHECK((st.st_mode & 0777) == 0660);
	close(fd);
	unlink(path);

	/* Missing parent directory fails with a clear bind error. */
	snprintf(path, sizeof(path), "%s/missing/iq.sock", dir);
	CHECK(rtl_tcp_unix_listen(path, 4, err, sizeof(err)) < 0);
	CHECK(err[0] != '\0');
}

static void test_unix_iq_exchange(const char *dir)
{
	char path[256], err[256];
	unsigned char header[12];
	unsigned char payload[512], got[512];
	struct command cmd;
	int fd, idx, i;
	uint32_t freq = 7100000;

	snprintf(path, sizeof(path), "%s/iq-stream.sock", dir);
	memset(clients, 0, sizeof(clients));
	for (i = 0; i < DEFAULT_MAX_CLIENTS; i++) {
		clients[i].sock = -1;
		atomic_store(&clients[i].active, 0);
		clients[i].state = CLIENT_FREE;
	}
	max_clients = DEFAULT_MAX_CLIENTS;
	client_count = 0;
	pthread_mutex_init(&data_mutex, NULL);
	pthread_cond_init(&data_cond, NULL);
	CHECK(ring_init(&ring, 4, 512) == 0);
	CHECK(ring.slot_size == 512);
	CHECK(ring.slot_count == 4);
	{
		unsigned char odd[3] = {1, 2, 3};
		unsigned char *big = calloc(1, 1024);
		CHECK(big);
		rtlsdr_callback(odd, sizeof(odd), NULL);
		CHECK(atomic_load(&ring.write_pos) == 0);
		CHECK(ring.gap_count == 1);
		rtlsdr_callback(big, 1024, NULL);
		CHECK(atomic_load(&ring.write_pos) == 0);
		CHECK(ring.gap_count == 2);
		free(big);
	}
	dev = (rtlsdr_dev_t *)1;
	upconverter_hz = 0;
	do_exit = 0;
	atomic_store(&stub_tune_calls, 0);
	atomic_store(&stub_last_tune, 0);
	snprintf(unix_iq_socket_state, sizeof(unix_iq_socket_state), "%s", path);
	CHECK(start_unix_iq_listener(path, max_clients, err, sizeof(err)) == 0);

	/* Client connects; accept helper sends RTL0 header and starts workers. */
	fd = unix_connect(path);
	idx = accept_client_from(unix_iq_listensocket, 0, 1);
	CHECK(idx >= 0);
	CHECK(client_recv_exact(fd, header, sizeof(header)) == 0);
	CHECK(memcmp(header, "RTL0", 4) == 0);
	{
		uint32_t tuner = ((uint32_t)header[4] << 24) |
			((uint32_t)header[5] << 16) |
			((uint32_t)header[6] << 8) | header[7];
		uint32_t gains = ((uint32_t)header[8] << 24) |
			((uint32_t)header[9] << 16) |
			((uint32_t)header[10] << 8) | header[11];
		CHECK(tuner == 5);
		CHECK(gains == 10);
	}

	for (i = 0; i < (int)sizeof(payload); i++)
		payload[i] = (unsigned char)(i * 3 + 1);
	rtlsdr_callback(payload, sizeof(payload), NULL);
	CHECK(client_recv_exact(fd, got, sizeof(got)) == 0);
	CHECK(memcmp(got, payload, sizeof(got)) == 0);

	/* Standard tune command byte protocol over the Unix socket. */
	memset(&cmd, 0, sizeof(cmd));
	cmd.cmd = 0x01;
	cmd.param = htonl(freq);
	CHECK(send(fd, &cmd, sizeof(cmd), 0) == (ssize_t)sizeof(cmd));
	{
		int64_t deadline = test_now_ms() + 2000;
		while (atomic_load(&stub_tune_calls) == 0 && test_now_ms() < deadline)
			usleep(10000);
	}
	CHECK(atomic_load(&stub_tune_calls) > 0);
	CHECK(atomic_load(&stub_last_tune) == freq);

	/* Stop while the Unix IQ client is still connected. */
	pthread_mutex_lock(&data_mutex);
	pthread_cond_broadcast(&data_cond);
	pthread_mutex_unlock(&data_mutex);
	remove_client(idx);
	close(fd);
	stop_unix_iq_listener();
	CHECK(access(path, F_OK) != 0);

	ring_destroy(&ring);
	pthread_mutex_destroy(&data_mutex);
	pthread_cond_destroy(&data_cond);
	do_exit = 0;
}

static void test_ring_shared_slots(void)
{
	struct rtl_tcp_digital_capture_snapshot snap;
	struct rtl_tcp_digital_capture_cursor cursor;
	struct rtl_tcp_digital_capture_lease lease;
	struct rtl_tcp_digital_capture_lease leases[96];
	unsigned char payload_a[512], payload_b[512];
	int lease_count = 0;
	int i, j;

	for (i = 0; i < DEFAULT_MAX_CLIENTS; i++) {
		clients[i].sock = -1;
		atomic_store(&clients[i].active, 0);
		clients[i].state = CLIENT_FREE;
	}
	max_clients = DEFAULT_MAX_CLIENTS;
	client_count = 0;
	pthread_mutex_init(&data_mutex, NULL);
	pthread_cond_init(&data_cond, NULL);
	CHECK(ring_init(&ring, 4, 512) == 0);
	dev = (rtlsdr_dev_t *)1;
	stub_center = 100000000;
	stub_sample_rate = 2400000;
	for (i = 0; i < (int)sizeof(payload_a); i++) {
		payload_a[i] = (unsigned char)(i ^ 0xa5);
		payload_b[i] = (unsigned char)(i ^ 0x5a);
	}
	CHECK(digital_capture_snapshot(NULL, &snap) == 0);
	cursor = snap.cursor;

	rtlsdr_callback(payload_a, sizeof(payload_a), NULL);
	CHECK(digital_capture_acquire(NULL, &cursor, &lease) ==
	      RTL_TCP_DIGITAL_CAPTURE_DATA);
	CHECK(lease.info.len == sizeof(payload_a));
	CHECK(memcmp(lease.data, payload_a, sizeof(payload_a)) == 0);

	/* Wrap the logical ring while the old slot is pinned by a reader. */
	for (i = 0; i < 12; i++)
		rtlsdr_callback(payload_b, sizeof(payload_b), NULL);
	CHECK(memcmp(lease.data, payload_a, sizeof(payload_a)) == 0);
	digital_capture_release(NULL, &lease);
	/* The old cursor is now outside the retained window. */
	CHECK(digital_capture_acquire(NULL, &cursor, &lease) ==
	      RTL_TCP_DIGITAL_CAPTURE_GAP);

	/* Exhaust the bounded pool by pinning every retained slot. */
	ring_destroy(&ring);
	CHECK(ring_init(&ring, 4, 512) == 0);
	CHECK(digital_capture_snapshot(NULL, &snap) == 0);
	cursor = snap.cursor;
	{
		int gap_before = (int)ring.gap_count;
		for (j = 0; j < 10 && (int)ring.gap_count == gap_before; j++) {
			for (i = 0; i < 4; i++)
				rtlsdr_callback(payload_b,
					sizeof(payload_b), NULL);
			for (i = 0; i < 4 && lease_count < 96; i++) {
				int r = digital_capture_acquire(NULL, &cursor,
					&lease);
				if (r == RTL_TCP_DIGITAL_CAPTURE_DATA)
					leases[lease_count++] = lease;
				else if (r == RTL_TCP_DIGITAL_CAPTURE_GAP)
					break;
				else
					break;
			}
		}
		CHECK((int)ring.gap_count > gap_before);
		CHECK(lease_count > 0);
	}
	for (i = 0; i < lease_count; i++)
		digital_capture_release(NULL, &leases[i]);
	/* After readers release slots, capture works again. */
	CHECK(digital_capture_snapshot(NULL, &snap) == 0);
	cursor = snap.cursor;
	rtlsdr_callback(payload_a, sizeof(payload_a), NULL);
	CHECK(digital_capture_acquire(NULL, &cursor, &lease) ==
	      RTL_TCP_DIGITAL_CAPTURE_DATA);
	CHECK(memcmp(lease.data, payload_a, sizeof(payload_a)) == 0);
	digital_capture_release(NULL, &lease);

	ring_destroy(&ring);
	pthread_mutex_destroy(&data_mutex);
	pthread_cond_destroy(&data_cond);
}

int main(void)
{
	char dir[] = "/tmp/rtl_tcp_iq_test.XXXXXX";
	struct stat st;

	CHECK(mkdtemp(dir) != NULL);
	test_unix_lifecycle(dir);
	test_unix_iq_exchange(dir);
	test_ring_shared_slots();
	CHECK(stat(dir, &st) == 0);
	rmdir(dir);
	return 0;
}
#endif
