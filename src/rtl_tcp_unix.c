#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "rtl_tcp_unix.h"

#ifdef _WIN32
int rtl_tcp_unix_listen(const char *path, int backlog,
	char *errbuf, size_t errbuf_len)
{
	(void)path;
	(void)backlog;
	if (errbuf && errbuf_len)
		snprintf(errbuf, errbuf_len,
			 "unix sockets are not supported on Windows");
	return -1;
}

int rtl_tcp_unix_path_valid(const char *path, char *errbuf, size_t errbuf_len)
{
	(void)path;
	if (errbuf && errbuf_len)
		snprintf(errbuf, errbuf_len,
			 "unix sockets are not supported on Windows");
	return 0;
}
#else
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

int rtl_tcp_unix_path_valid(const char *path, char *errbuf, size_t errbuf_len)
{
	struct sockaddr_un sun;
	struct stat st;

	if (!path || !*path) {
		if (errbuf && errbuf_len)
			snprintf(errbuf, errbuf_len, "empty socket path");
		return 0;
	}
	if (strlen(path) >= sizeof(sun.sun_path)) {
		if (errbuf && errbuf_len)
			snprintf(errbuf, errbuf_len,
				 "socket path too long (max %zu bytes)",
				 sizeof(sun.sun_path) - 1);
		return 0;
	}
	if (lstat(path, &st) == 0 && !S_ISSOCK(st.st_mode)) {
		if (errbuf && errbuf_len)
			snprintf(errbuf, errbuf_len,
				 "path exists and is not a socket");
		return 0;
	}
	return 1;
}

int rtl_tcp_unix_listen(const char *path, int backlog,
	char *errbuf, size_t errbuf_len)
{
	struct sockaddr_un sun;
	struct stat st;
	int fd;

	if (!rtl_tcp_unix_path_valid(path, errbuf, errbuf_len))
		return -1;
	if (lstat(path, &st) == 0) {
		if (!S_ISSOCK(st.st_mode)) {
			if (errbuf && errbuf_len)
				snprintf(errbuf, errbuf_len,
					 "path exists and is not a socket");
			return -1;
		}
		if (unlink(path) < 0) {
			if (errbuf && errbuf_len)
				snprintf(errbuf, errbuf_len,
					 "failed to remove stale socket: %s",
					 strerror(errno));
			return -1;
		}
	}
	fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0) {
		if (errbuf && errbuf_len)
			snprintf(errbuf, errbuf_len, "%s", strerror(errno));
		return -1;
	}
	memset(&sun, 0, sizeof(sun));
	sun.sun_family = AF_UNIX;
	snprintf(sun.sun_path, sizeof(sun.sun_path), "%s", path);
	if (bind(fd, (struct sockaddr *)&sun, sizeof(sun)) < 0 ||
	    listen(fd, backlog) < 0) {
		int saved = errno;
		close(fd);
		if (errbuf && errbuf_len)
			snprintf(errbuf, errbuf_len, "%s", strerror(saved));
		return -1;
	}
	chmod(path, 0660);
	{
		int flags = fcntl(fd, F_GETFD, 0);
		if (flags >= 0)
			fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
	}
	return fd;
}
#endif
