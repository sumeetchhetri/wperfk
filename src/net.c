// Copyright (C) 2013 - Will Glozer.  All rights reserved.

#include "net.h"
#include "compat.h"
#include <time.h>

// connect() on a UDP socket only checks the route, so it can't tell which of a name's
// addresses has a server ("localhost" is ::1 and 127.0.0.1 in Alpine and other
// containers; with a server on 127.0.0.1 alone, every QUIC handshake to ::1 failed).
// Send one byte, which no QUIC server answers, and wait up to 50 ms for the ICMP port
// unreachable that a closed UDP port returns.
bool udp_port_closed(int fd) {
    unsigned char b = 0;
    wpk_nonblock(fd);
    if (wpk_send(fd, &b, 1) < 0) return wpk_refused();
    for (int ms = 0; ms < 50; ms++) {
        if (wpk_recv(fd, &b, 1) < 0 && wpk_refused()) return true;
#ifdef _WIN32
        Sleep(1);
#else
        struct timespec ts = { 0, 1000000L };
        nanosleep(&ts, NULL);
#endif
    }
    return false;
}

status sock_connect(connection *c, char *host) {
    return OK;
}

status sock_close(connection *c) {
    return OK;
}

status sock_read(connection *c, size_t *n) {
    ssize_t r = wpk_recv(c->fd, c->buf, sizeof(c->buf));
    if (r == -1 && wpk_would_block()) return RETRY;
    *n = (size_t) r;
    return r >= 0 ? OK : ERROR;
}

status sock_write(connection *c, char *buf, size_t len, size_t *n) {
    ssize_t r;
    if ((r = wpk_send(c->fd, buf, len)) == -1) {
        return wpk_would_block() ? RETRY : ERROR;
    }
    *n = (size_t) r;
    return OK;
}

size_t sock_readable(connection *c) {
    return wpk_readable(c->fd);
}
