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

/* gui.c — port of gui.go: single-binary web dashboard.
 *
 * A minimal blocking HTTP/1.0 server (no dependencies) serving the embedded
 * dashboard + fonts and the JSON/influx endpoints. Reuses the JSON value model
 * (json.c) and the chart/influx code already ported.
 */
#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>      /* struct timeval (SO_RCVTIMEO) */
#include <netinet/in.h>
#include <strings.h>

extern const unsigned char asset_index_html[];   extern const unsigned int asset_index_html_len;
extern const unsigned char asset_font_regular[];  extern const unsigned int asset_font_regular_len;
extern const unsigned char asset_font_bold[];     extern const unsigned int asset_font_bold_len;

static const char *gui_sections[] = {"HE","IG","IM","IC","IL","MF","MU","CS","MB","HD","EX","MS","MO","OF","AL","SC","PA","QU",NULL};

static int g_masterport;
static const char *g_masterhost;
static int g_donotresolve;

/* ---- tiny request/response helpers ---- */
static void send_all_fd(int fd, const char *b, size_t n) {
    size_t s = 0; while (s < n) { ssize_t w = write(fd, b + s, n - s); if (w <= 0) break; s += (size_t)w; }
}
static void respond(int fd, const char *status, const char *ctype, const char *extra,
                    const void *body, size_t blen) {
    char hdr[512];
    int h = snprintf(hdr, sizeof hdr,
        "HTTP/1.0 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n%s\r\n",
        status, ctype, blen, extra ? extra : "");
    send_all_fd(fd, hdr, (size_t)h);
    if (body && blen) send_all_fd(fd, body, blen);
}
/* send a malloc'd JSON string (compact) with the standard json headers; frees it. */
static void respond_json(int fd, char *json) {
    size_t l = strlen(json);
    char *body = malloc(l + 2); memcpy(body, json, l); body[l] = '\n'; body[l+1] = 0;
    respond(fd, "200 OK", "application/json; charset=utf-8", "Cache-Control: no-store\r\n", body, l + 1);
    free(body); free(json);
}

/* extract a query parameter value into out; returns 1 if present. */
static int qparam(const char *query, const char *key, char *out, size_t sz) {
    if (!query) return 0;
    size_t kl = strlen(key);
    const char *p = query;
    while (*p) {
        if (strncmp(p, key, kl) == 0 && p[kl] == '=') {
            const char *v = p + kl + 1; size_t i = 0;
            while (*v && *v != '&' && i < sz - 1) out[i++] = *v++;
            out[i] = 0; return 1;
        }
        const char *amp = strchr(p, '&'); if (!amp) break; p = amp + 1;
    }
    return 0;
}

/* in-place percent-decoding (path param arrives URL-encoded from the box). */
static int hexval(int c) { return (c>='0'&&c<='9')?c-'0':(c>='a'&&c<='f')?c-'a'+10:(c>='A'&&c<='F')?c-'A'+10:-1; }
static void url_decode(char *s) {
    char *o = s;
    for (char *p = s; *p; p++) {
        if (*p == '%' && p[1] && p[2]) { int hi = hexval(p[1]), lo = hexval(p[2]);
            if (hi >= 0 && lo >= 0) { *o++ = (char)(hi*16 + lo); p += 2; continue; } }
        if (*p == '+') { *o++ = ' '; continue; }
        *o++ = *p;
    }
    *o = 0;
}

/* ---- endpoint handlers ---- */
/* /fileinfo.json?path=<MFS file path> — chunk + on-disk paths (mount-less mfsfileinfo). */
static void handle_fileinfo(int fd, const char *query) {
    char pbuf[1024];
    if (!qparam(query, "path", pbuf, sizeof pbuf) || !pbuf[0]) {
        respond_json(fd, strdup("{\"error\":\"missing path parameter\"}")); return;
    }
    url_decode(pbuf);
    respond_json(fd, fileinfo_json(g_masterhost, g_masterport, g_donotresolve, pbuf));
}

/* /findfile.json?name=<substr> — recursive name search across the MFS tree. */
static void handle_findfile(int fd, const char *query) {
    char nbuf[512];
    if (!qparam(query, "name", nbuf, sizeof nbuf) || !nbuf[0]) {
        respond_json(fd, strdup("{\"error\":\"missing name parameter\"}")); return;
    }
    url_decode(nbuf);
    respond_json(fd, findfile_json(g_masterhost, g_masterport, g_donotresolve, nbuf));
}

static void handle_data(int fd, const char *query) {
    char hbuf[256], pbuf[16];
    const char *host = g_masterhost; int port = g_masterport;
    if (qparam(query, "host", hbuf, sizeof hbuf) && hbuf[0]) host = hbuf;
    if (qparam(query, "port", pbuf, sizeof pbuf) && pbuf[0]) port = atoi(pbuf);
    Cluster *cl = cluster_new(host, port, g_donotresolve);
    DataProvider *dp = dp_new(cl, g_donotresolve);
    int eff[64] = {0};
    for (int i = 0; gui_sections[i]; i++) { int ix = mfs_sec_index(gui_sections[i]); if (ix >= 0) eff[ix] = 1; }
    JV *jc = json_build_all(dp, cl, eff, 0, 0, 0, -1, 0, 1);
    char *s = jv_render(jc, 0);
    respond_json(fd, s);
    jv_free(jc); dp_free(dp); cluster_free(cl);
}

static void handle_matrix(int fd, const char *query) {
    char sb[16]; int sid = -1;
    if (qparam(query, "sclassid", sb, sizeof sb) && sb[0]) sid = atoi(sb);
    Cluster *cl = cluster_new(g_masterhost, g_masterport, g_donotresolve);
    if (!cl->leaderfound || !cluster_master(cl)) {
        JV *e = jv_obj(); jv_set(e, "error", jv_str("no matrix data (need a leader master)"));
        respond_json(fd, jv_render(e, 0)); jv_free(e); cluster_free(cl); return;
    }
    DataProvider *dp = dp_new(cl, g_donotresolve);
    JV *m = json_chunks_build(dp, sid);
    if (!m) { JV *e = jv_obj(); jv_set(e, "error", jv_str("no matrix data (need a leader master)")); respond_json(fd, jv_render(e, 0)); jv_free(e); }
    else { respond_json(fd, jv_render(m, 0)); jv_free(m); }
    dp_free(dp); cluster_free(cl);
}

static void handle_influx(int fd) {
    Cluster *cl = cluster_new(g_masterhost, g_masterport, g_donotresolve);
    if (!cluster_anyfound(cl)) { respond(fd, "503 Service Unavailable", "text/plain; charset=utf-8", "Cache-Control: no-store\r\n", "# master unreachable\n", 20); cluster_free(cl); return; }
    DataProvider *dp = dp_new(cl, g_donotresolve);
    int nl = 0; char **lns = build_influx(cl, dp, &nl);
    size_t cap = 256, len = 0; char *body = malloc(cap);
    for (int i = 0; i < nl; i++) { size_t ll = strlen(lns[i]); if (len + ll + 2 > cap) { while (len + ll + 2 > cap) cap *= 2; body = realloc(body, cap); } memcpy(body + len, lns[i], ll); len += ll; body[len++] = '\n'; free(lns[i]); }
    free(lns);
    respond(fd, "200 OK", "text/plain; charset=utf-8", "Cache-Control: no-store\r\n", body, len);
    free(body); dp_free(dp); cluster_free(cl);
}

/* /chartdata.json?type=master|cs&chart=NAME&count=N&range=R[&host=&port=] */
static void handle_chartdata(int fd, const char *query) {
    char typ[16] = "", name[64] = "", cbuf[16], rbuf[16];
    qparam(query, "type", typ, sizeof typ);
    qparam(query, "chart", name, sizeof name);
    int count = 90; if (qparam(query, "count", cbuf, sizeof cbuf) && atoi(cbuf) > 0) count = atoi(cbuf);
    int chrange = 0; if (qparam(query, "range", rbuf, sizeof rbuf)) { int n = atoi(rbuf); if (n >= 0 && n <= 3) chrange = n; }
    int which = strcmp(typ, "cs") == 0 ? 1 : 0;

    int no, mode; const char *desc;
    if (!chart_def_lookup(which, name, &no, &mode, &desc)) {
        JV *e = jv_obj(); char m[96]; snprintf(m, sizeof m, "unknown chart: %s", name); jv_set(e, "error", jv_str(m)); respond_json(fd, jv_render(e, 0)); jv_free(e); return;
    }
    Cluster *cl = cluster_new(g_masterhost, g_masterport, g_donotresolve);
    if (!cluster_anyfound(cl)) { JV *e = jv_obj(); jv_set(e, "error", jv_str("master unreachable")); respond_json(fd, jv_render(e, 0)); jv_free(e); cluster_free(cl); return; }
    int step = (int[]){60,360,1800,86400}[chrange];
    const uint64_t nodata = ~(uint64_t)0;

    JV *seriesArr = jv_arr();
    /* fetchOne -> append a series with given label */
    #define FETCH_ONE(master, host, port, label) do { \
        uint32_t ts = 0; uint64_t *vals = NULL; int nv = 0; int ok = 0; \
        if (no == 100) { \
            uint32_t t1; uint64_t *v1=NULL,*v2=NULL; int n1=0,n2=0; \
            int o1 = chart_fetch_series_pub(master, host, port, 0, chrange, count, &t1, &v1, &n1); \
            uint32_t t2; int o2 = chart_fetch_series_pub(master, host, port, 1, chrange, count, &t2, &v2, &n2); \
            if (o1 && o2 && n1 == n2) { ts = t1; nv = n1; vals = malloc((nv?nv:1)*sizeof(uint64_t)); \
                for (int i=0;i<nv;i++) { vals[i] = (v1[i]!=nodata && v2[i]!=nodata) ? v1[i]+v2[i] : nodata; } ok = 1; } \
            free(v1); free(v2); \
        } else { ok = chart_fetch_series_pub(master, host, port, no, chrange, count, &ts, &vals, &nv); } \
        if (ok) { \
            JV *pts = jv_arr(); \
            for (int e = nv - 1; e >= 0; e--) { long long t = (long long)ts - (long long)step * e; \
                JV *pt = jv_obj(); jv_set(pt, "t", jv_int(t)); \
                if (vals[e] == nodata) jv_set(pt, "v", jv_null()); else jv_set(pt, "v", jv_double(chart_value_number(vals[e], mode, step))); \
                jv_push(pts, pt); } \
            JV *se = jv_obj(); jv_set(se, "label", jv_str(label)); jv_set(se, "points", pts); jv_push(seriesArr, se); \
        } \
        free(vals); \
    } while (0)

    if (which == 1) {
        /* optional filter: comma-separated list matched against the connected CS list (so the
         * right per-CS port is always used); empty = all connected CS. A token can be an
         * ip/hostname (all CS on that host — several often share one host, one per disk),
         * a bare port number, or host:port / ip:port to pick one exact CS. */
        char hostq[256] = ""; qparam(query, "host", hostq, sizeof hostq); url_decode(hostq);
        char *toks[16]; int ntok = 0;
        for (char *p = strtok(hostq, ","); p && ntok < 16; p = strtok(NULL, ",")) {
            while (*p == ' ') p++;
            char *end = p + strlen(p); while (end > p && end[-1] == ' ') *--end = 0;
            if (*p) toks[ntok++] = p;
        }
        DataProvider *dp = dp_new(cl, g_donotresolve);
        int ncs = 0; ChunkServer *css = dp_get_chunkservers(dp, &ncs);
        for (int i = 0; i < ncs; i++) { if (!cs_is_connected(&css[i])) continue;
            if (ntok) {
                int match = 0;
                for (int k = 0; k < ntok && !match; k++) {
                    char tok[128]; snprintf(tok, sizeof tok, "%s", toks[k]);
                    char *colon = strrchr(tok, ':');
                    if (colon) { /* host:port or ip:port -> exact CS */
                        *colon = 0;
                        if (atoi(colon + 1) == css[i].port &&
                            (!strcasecmp(css[i].strip, tok) || !strcasecmp(css[i].host, tok))) match = 1;
                    } else if (tok[strspn(tok, "0123456789")] == 0) { /* bare port number */
                        if (atoi(tok) == css[i].port) match = 1;
                    } else if (!strcasecmp(css[i].strip, tok) || !strcasecmp(css[i].host, tok)) {
                        match = 1; /* host/ip only -> every CS on that host */
                    }
                }
                if (!match) continue;
            }
            const char *lab = css[i].host[0] ? css[i].host : css[i].strip;
            char label[300]; snprintf(label, sizeof label, "%s:%d", lab, css[i].port);
            FETCH_ONE(NULL, css[i].strip, css[i].port, label);
        }
        dp_free(dp);
    } else {
        FETCH_ONE(cluster_master(cl), "", g_masterport, "master (leader)");
    }
    #undef FETCH_ONE

    if (jv_len(seriesArr) == 0) { jv_free(seriesArr); JV *e = jv_obj(); jv_set(e, "error", jv_str("no data")); respond_json(fd, jv_render(e, 0)); jv_free(e); cluster_free(cl); return; }
    JV *out = jv_obj();
    jv_set(out, "name", jv_str(name)); jv_set(out, "desc", jv_str(desc)); jv_set(out, "mode", jv_int(mode));
    jv_set(out, "unit", jv_str(chart_unit(mode))); jv_set(out, "series", seriesArr);
    respond_json(fd, jv_render(out, 0));
    jv_free(out); cluster_free(cl);
}

static void handle_conn(int fd) {
    /* un client muto/lento non deve inchiodare il figlio forkato per sempre */
    struct timeval tv = { 30, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    char req[8192]; size_t n = 0;
    while (n < sizeof req - 1) {
        ssize_t r = read(fd, req + n, sizeof req - 1 - n);
        if (r <= 0) break;
        n += (size_t)r;
        req[n] = 0;                      /* strstr vuole il terminatore */
        if (strstr(req, "\r\n\r\n")) break;
    }
    req[n] = 0;
    if (strncmp(req, "GET ", 4) != 0) { respond(fd, "405 Method Not Allowed", "text/plain", NULL, "", 0); return; }
    char *target = req + 4;
    char *sp = strchr(target, ' '); if (sp) *sp = 0;
    char *query = strchr(target, '?'); if (query) *query++ = 0;

    if (strcmp(target, "/") == 0) {
        respond(fd, "200 OK", "text/html; charset=utf-8", "Cache-Control: no-store\r\n", asset_index_html, asset_index_html_len);
    } else if (strcmp(target, "/jetbrainsmono-400.woff2") == 0) {
        respond(fd, "200 OK", "font/woff2", "Cache-Control: public, max-age=31536000, immutable\r\n", asset_font_regular, asset_font_regular_len);
    } else if (strcmp(target, "/jetbrainsmono-700.woff2") == 0) {
        respond(fd, "200 OK", "font/woff2", "Cache-Control: public, max-age=31536000, immutable\r\n", asset_font_bold, asset_font_bold_len);
    } else if (strcmp(target, "/data.json") == 0) {
        handle_data(fd, query);
    } else if (strcmp(target, "/matrix.json") == 0) {
        handle_matrix(fd, query);
    } else if (strcmp(target, "/chartdata.json") == 0) {
        handle_chartdata(fd, query);
    } else if (strcmp(target, "/fileinfo.json") == 0) {
        handle_fileinfo(fd, query);
    } else if (strcmp(target, "/findfile.json") == 0) {
        handle_findfile(fd, query);
    } else if (strcmp(target, "/influx") == 0) {
        handle_influx(fd);
    } else {
        respond(fd, "404 Not Found", "text/plain; charset=utf-8", NULL, "404 page not found\n", 18);
    }
}

/* bind addr ("[host]:port"); host empty -> all interfaces. */
static int listen_on(const char *addr) {
    char a[256]; snprintf(a, sizeof a, "%s", addr);
    char *colon = strrchr(a, ':');
    const char *host = NULL; const char *port = "9425";
    if (colon) { *colon = 0; port = colon + 1; if (a[0]) host = a; }
    else port = a;
    struct addrinfo hints, *res;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM; hints.ai_flags = AI_PASSIVE;
    if (getaddrinfo(host, port, &hints, &res) != 0) return -1;
    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) { freeaddrinfo(res); return -1; }
    int one = 1; setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (bind(fd, res->ai_addr, res->ai_addrlen) != 0 || listen(fd, 16) != 0) { close(fd); freeaddrinfo(res); return -1; }
    freeaddrinfo(res);
    return fd;
}

void run_gui(const char *addr, const char *masterhost, int masterport, int donotresolve) {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_IGN);          /* auto-reap children, no zombies */
    g_masterhost = masterhost; g_masterport = masterport; g_donotresolve = donotresolve;
    int lfd = listen_on(addr);
    if (lfd < 0) { fprintf(stderr, "cannot listen on %s\n", addr); return; }
    printf("mfscli-c GUI server on http://%s/  (master %s:%d)\n", addr, masterhost, masterport);
    fflush(stdout);
    for (;;) {
        int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0) continue;
        /* fork per connessione: una richiesta lenta (es. /data.json pesante) non
         * blocca piu' le altre (es. /fileinfo.json interattiva). */
        pid_t pid = fork();
        if (pid == 0) { close(lfd); handle_conn(cfd); close(cfd); _exit(0); }
        if (pid < 0) handle_conn(cfd);     /* fork fallita: servi inline */
        close(cfd);
    }
}
