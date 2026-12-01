/*
 * mfscli-c - MooseFS monitoring CLI, web GUI and metrics exporter.
 * Copyright (C) 2026 bollati.info
 *
 * Derived from the MooseFS mfscli/mfsgui tools (via the mfscli-go port),
 * Copyright (C) 2026 Jakub Kruszona-Zawadzki, Saglabs SA.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, version 2 (only).
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 */

/* conn.c — port of conn.go (MFSConn/MasterConn).
 *
 * TCP connect with a 1s timeout and 3 tries (connect()), the 8-byte
 * big-endian framing, ANTOAN_NOP skipping, and command() reconnect-on-error.
 */
#include "mfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <netinet/tcp.h>   /* TCP_NODELAY */

#include "MFSCommunication.h"   /* ANTOAN_NOP */

static void set_rwtimeout(int fd, int secs) {
    struct timeval tv = { secs, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
}

/* connect() with a 1s connect timeout, IPv4 only (conn.go uses To4). */
static int dial(const char *host, int port) {
    char portstr[16];
    snprintf(portstr, sizeof portstr, "%d", port);
    struct addrinfo hints, *res, *rp;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, portstr, &hints, &res) != 0) return -1;

    int out = -1;
    for (rp = res; rp; rp = rp->ai_next) {
        int fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (fd < 0) continue;
        /* non-blocking connect with a 1s deadline (net.DialTimeout 1s) */
        int fl = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, fl | O_NONBLOCK);
        int r = connect(fd, rp->ai_addr, rp->ai_addrlen);
        if (r != 0 && errno == EINPROGRESS) {
            fd_set wf; FD_ZERO(&wf); FD_SET(fd, &wf);
            struct timeval tv = { 1, 0 };
            if (select(fd + 1, NULL, &wf, NULL, &tv) > 0) {
                int err = 0; socklen_t el = sizeof err;
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el);
                r = err ? -1 : 0;
            } else {
                r = -1;
            }
        }
        if (r == 0) {
            fcntl(fd, F_SETFL, fl);
            set_rwtimeout(fd, 10);
            /* request/response sincrono: senza NODELAY Nagle+delayed-ACK
             * stallano ~40ms ogni round-trip (es. il walk READDIR di --findfile). */
            int one = 1;
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
            out = fd;
            break;
        }
        close(fd);
    }
    freeaddrinfo(res);
    return out;
}

static int reconnect(MasterConn *m) {
    if (m->fd >= 0) { close(m->fd); m->fd = -1; }
    for (int cnt = 0; cnt < 3; cnt++) {
        int fd = dial(m->host, m->port);
        if (fd >= 0) { m->fd = fd; return 0; }
    }
    return -1;
}

MasterConn *mfs_open(const char *host, int port) {
    MasterConn *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->fd = -1;
    m->host = strdup(host);
    m->port = port;
    m->pro = -1;
    if (reconnect(m) != 0) { mfs_close(m); return NULL; }
    return m;
}

void mfs_close(MasterConn *m) {
    if (!m) return;
    if (m->fd >= 0) close(m->fd);
    free(m->host);
    free(m);
}

static int recv_full(int fd, uint8_t *buf, uint32_t n) {
    uint32_t got = 0;
    while (got < n) {
        ssize_t r = recv(fd, buf + got, n - got, 0);
        if (r <= 0) return -1;
        got += (uint32_t)r;
    }
    return 0;
}

static int send_all(int fd, const uint8_t *buf, uint32_t n) {
    uint32_t sent = 0;
    while (sent < n) {
        ssize_t w = send(fd, buf + sent, n - sent, 0);
        if (w <= 0) return -1;
        sent += (uint32_t)w;
    }
    return 0;
}

/* one attempt: send msg, read frames until cmdin, skipping ANTOAN_NOP. */
static uint8_t *try_command(int fd, const uint8_t *msg, uint32_t msglen,
                            uint32_t cmdin, uint32_t *outlen, int *badans) {
    if (send_all(fd, msg, msglen) < 0) return NULL;
    for (;;) {
        uint8_t hdr[8];
        if (recv_full(fd, hdr, 8) < 0) return NULL;
        uint32_t cmd = ((uint32_t)hdr[0] << 24) | ((uint32_t)hdr[1] << 16) |
                       ((uint32_t)hdr[2] << 8) | hdr[3];
        uint32_t len = ((uint32_t)hdr[4] << 24) | ((uint32_t)hdr[5] << 16) |
                       ((uint32_t)hdr[6] << 8) | hdr[7];
        if (cmd == cmdin) {
            uint8_t *data = malloc(len ? len : 1);
            if (!data) return NULL;
            if (len && recv_full(fd, data, len) < 0) { free(data); return NULL; }
            *outlen = len;
            return data;
        }
        if (cmd != ANTOAN_NOP) { *badans = 1; return NULL; }
        if (len) {                       /* drain NOP payload */
            uint8_t tmp[64];
            while (len) {
                uint32_t c = len < sizeof tmp ? len : (uint32_t)sizeof tmp;
                if (recv_full(fd, tmp, c) < 0) return NULL;
                len -= c;
            }
        }
    }
}

uint8_t *mfs_command(MasterConn *m, uint32_t cmdout, uint32_t cmdin,
                     const uint8_t *payload, uint32_t plen,
                     uint32_t *outlen, int *badans) {
    int dummy = 0;
    if (!badans) badans = &dummy;
    *badans = 0;

    uint32_t msglen = 8 + plen;
    uint8_t *msg = malloc(msglen);
    if (!msg) return NULL;
    msg[0] = cmdout >> 24; msg[1] = cmdout >> 16; msg[2] = cmdout >> 8; msg[3] = cmdout;
    msg[4] = plen >> 24;   msg[5] = plen >> 16;   msg[6] = plen >> 8;   msg[7] = plen;
    if (plen) memcpy(msg + 8, payload, plen);

    int errcnt = 0;
    for (;;) {
        if (m->fd < 0 && reconnect(m) != 0) {
            if (errcnt < 3) { errcnt++; continue; }
            free(msg);
            return NULL;
        }
        *badans = 0;
        uint8_t *data = try_command(m->fd, msg, msglen, cmdin, outlen, badans);
        if (data) { free(msg); return data; }
        if (errcnt < 3) {
            if (m->fd >= 0) { close(m->fd); m->fd = -1; }
            errcnt++;
            continue;
        }
        free(msg);
        return NULL;
    }
}

void mc_set_version(MasterConn *m, Version raw) {
    Version disp;
    m->pro = version_convert(raw, &disp);
    m->version = disp;
    m->rawversion = raw;
    m->featuremask = 0;
#define SET(f) (m->featuremask |= (uint64_t)1 << (f))
    if (ver_atleast(m->version, 3, 0, 72)) SET(FEATURE_EXPORT_UMASK);
    if ((ver_atleast(m->version, 3, 0, 112) && m->version.x == 3) ||
        ver_atleast(m->version, 4, 21, 0)) SET(FEATURE_EXPORT_DISABLES);
    if (ver_atleast(m->version, 4, 27, 0)) SET(FEATURE_SESSION_STATS_28);
    if (ver_atleast(m->version, 4, 29, 0)) SET(FEATURE_INSTANCE_NAME);
    if (ver_atleast(m->version, 4, 35, 0)) SET(FEATURE_CSLIST_MODE);
    if (ver_atleast(m->version, 4, 44, 0)) SET(FEATURE_SCLASS_IN_MATRIX);
    if (ver_atleast(m->version, 4, 51, 0)) SET(FEATURE_DEFAULT_GRACEPERIOD);
    if (ver_atleast(m->version, 4, 53, 0)) SET(FEATURE_LABELMODE_OVERRIDES);
    if (ver_atleast(m->version, 4, 57, 0)) SET(FEATURE_SCLASSGROUPS);
#undef SET
}

int mc_has_feature(const MasterConn *m, unsigned f) {
    return (m->featuremask & ((uint64_t)1 << f)) != 0;
}
