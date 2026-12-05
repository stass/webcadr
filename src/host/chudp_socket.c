/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* The native CHUDP socket (chudp_socket.h): a loopback UDP socket, POSIX only. */

#include "chudp_socket.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* 127.0.0.1:port; the only address this file names. */
static struct sockaddr_in
loopback(uint16_t port)
{
	struct sockaddr_in a;

	memset(&a, 0, sizeof a);
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	a.sin_port = htons(port);
	return a;
}

bool
lm_chudp_socket_open(lm_chudp_socket_t *s, uint16_t port, char *error, size_t size)
{
	struct sockaddr_in a = loopback(port);
	socklen_t len = sizeof a;
	int flags;

	*s = (lm_chudp_socket_t){.fd = socket(AF_INET, SOCK_DGRAM, 0)};
	if (s->fd < 0) {
		snprintf(error, size, "cannot make a UDP socket: %s", strerror(errno));
		s->fd = -1;
		return false;
	}
	if ((flags = fcntl(s->fd, F_GETFL)) < 0 || fcntl(s->fd, F_SETFL, flags | O_NONBLOCK) < 0 ||
	    fcntl(s->fd, F_SETFD, FD_CLOEXEC) < 0) {
		snprintf(error, size, "cannot configure the UDP socket: %s", strerror(errno));
		lm_chudp_socket_close(s);
		return false;
	}
	if (bind(s->fd, (const struct sockaddr *)&a, sizeof a) != 0) {
		snprintf(error, size, "cannot bind 127.0.0.1:%u: %s", (unsigned)port, strerror(errno));
		lm_chudp_socket_close(s);
		return false;
	}
	if (getsockname(s->fd, (struct sockaddr *)&a, &len) != 0) {
		snprintf(error, size, "cannot read the bound port: %s", strerror(errno));
		lm_chudp_socket_close(s);
		return false;
	}
	if (len != sizeof a || a.sin_family != AF_INET) {
		snprintf(error, size, "the bound address is not IPv4");
		lm_chudp_socket_close(s);
		return false;
	}
	s->port = ntohs(a.sin_port);
	return true;
}

bool
lm_chudp_socket_connect(lm_chudp_socket_t *s, uint16_t remote_port, char *error, size_t size)
{
	struct sockaddr_in a = loopback(remote_port);

	if (remote_port == 0) {
		snprintf(error, size, "port 0 cannot be connected to");
		return false;
	}
	if (connect(s->fd, (const struct sockaddr *)&a, sizeof a) != 0) {
		snprintf(error, size, "cannot connect to 127.0.0.1:%u: %s", (unsigned)remote_port, strerror(errno));
		return false;
	}
	s->remote_port = remote_port;
	return true;
}

lm_chudp_receive_t
lm_chudp_socket_receive(lm_chudp_socket_t *s, uint8_t *bytes, size_t cap, size_t *got)
{
	struct sockaddr_in from;
	socklen_t len = sizeof from;
	ssize_t n;

	*got = 0;
	memset(&from, 0, sizeof from);
	do
		n = recvfrom(s->fd, bytes, cap, 0, (struct sockaddr *)&from, &len);
	while (n < 0 && errno == EINTR);
	if (n < 0) {
		/* A connected socket reports an earlier send's unreachable port here: nothing was read. */
		if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ECONNREFUSED)
			return LM_CHUDP_RECEIVE_NONE;
		return LM_CHUDP_RECEIVE_ERROR;
	}
	/*
	 * The system delivers only the connected port's datagrams once
	 * connected; one queued before the connection may come from anyone.
	 */
	if (len != sizeof from || from.sin_family != AF_INET || from.sin_addr.s_addr != htonl(INADDR_LOOPBACK) ||
	    s->remote_port == 0 || from.sin_port != htons(s->remote_port))
		return LM_CHUDP_RECEIVE_FOREIGN;
	*got = (size_t)n;
	return LM_CHUDP_RECEIVE_DATAGRAM;
}

bool
lm_chudp_socket_send(lm_chudp_socket_t *s, const uint8_t *bytes, size_t size)
{
	ssize_t n;

	if (s->remote_port == 0)
		return false;
	do
		n = send(s->fd, bytes, size, 0);
	while (n < 0 && errno == EINTR);
	return n >= 0 && (size_t)n == size;
}

bool
lm_chudp_socket_wait(lm_chudp_socket_t *s, int timeout_ms)
{
	struct pollfd p = {.fd = s->fd, .events = POLLIN};

	if (timeout_ms < 0)
		timeout_ms = 0;
	if (timeout_ms > 60000)
		timeout_ms = 60000;
	return poll(&p, 1, timeout_ms) > 0 && (p.revents & (POLLIN | POLLERR)) != 0;
}

void
lm_chudp_socket_close(lm_chudp_socket_t *s)
{
	if (s->fd >= 0)
		close(s->fd);
	s->fd = -1;
	s->remote_port = 0;
}
