#ifndef RTL_TCP_UNIX_H
#define RTL_TCP_UNIX_H

#include <stddef.h>

/* Create a listening AF_UNIX stream socket. Replaces an existing socket file,
 * rejects non-socket paths, requires the parent directory to exist, applies
 * mode 0660, and returns -1 with a clear error message on failure. */
int rtl_tcp_unix_listen(const char *path, int backlog,
	char *errbuf, size_t errbuf_len);

/* Returns 1 when a path was created/owned by the listener helper. */
int rtl_tcp_unix_path_valid(const char *path, char *errbuf, size_t errbuf_len);

#endif
