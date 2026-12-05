/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The native CHUDP socket (docs/chaosnet-peer.md sections 2, 9 and 10):
 * one non-blocking UDP socket bound to 127.0.0.1 and connected to one
 * port on 127.0.0.1. It moves datagrams only; framing is lm/chudp.h's.
 * Nothing here takes a host name or any address but the loopback one, so
 * the socket can neither listen on nor send to another interface.
 */

#ifndef LM_HOST_CHUDP_SOCKET_H
#define LM_HOST_CHUDP_SOCKET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct lm_chudp_socket {
	int fd;               /* -1 when closed */
	uint16_t port;        /* the bound port */
	uint16_t remote_port; /* the connected port, 0 before lm_chudp_socket_connect() */
} lm_chudp_socket_t;

/*
 * Opens a socket bound to 127.0.0.1:port, or to a port the system picks
 * when port is 0, and sets s->port. False, with a message in error and s
 * closed, when the system refuses.
 */
bool lm_chudp_socket_open(lm_chudp_socket_t *s, uint16_t port, char *error, size_t size);

/* Connects s to 127.0.0.1:remote_port (1 to 65535). False, with a message in error, when refused. */
bool lm_chudp_socket_connect(lm_chudp_socket_t *s, uint16_t remote_port, char *error, size_t size);

/* What lm_chudp_socket_receive() read. */
typedef enum lm_chudp_receive {
	LM_CHUDP_RECEIVE_DATAGRAM, /* one datagram from the connected port */
	LM_CHUDP_RECEIVE_NONE,     /* none waits, or the system reported the connected port unreachable */
	LM_CHUDP_RECEIVE_FOREIGN,  /* one datagram from another address, discarded */
	LM_CHUDP_RECEIVE_ERROR     /* the socket failed */
} lm_chudp_receive_t;

/*
 * Reads one waiting datagram into bytes (capacity cap) without waiting
 * and sets *got. A datagram longer than cap is cut to cap bytes, so a cap
 * one past the longest acceptable datagram lets the decoder see it is too
 * long.
 */
lm_chudp_receive_t lm_chudp_socket_receive(lm_chudp_socket_t *s, uint8_t *bytes, size_t cap, size_t *got);

/* Sends one datagram to the connected port. False when it was not sent (the caller may retry later). */
bool lm_chudp_socket_send(lm_chudp_socket_t *s, const uint8_t *bytes, size_t size);

/* Waits up to timeout_ms (0 to 60000) for a datagram; false on a timeout or an interrupting signal. */
bool lm_chudp_socket_wait(lm_chudp_socket_t *s, int timeout_ms);

void lm_chudp_socket_close(lm_chudp_socket_t *s);

#endif
