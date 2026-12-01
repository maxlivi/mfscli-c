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

/* fileinfo.c — "mfsfileinfo -p" senza mount: mostra i chunk di un file MFS e
 * il path su disco di ogni copia, interrogando master + chunkserver.
 *
 * mfscli normalmente parla solo il protocollo admin/info (senza sessione). Qui
 * apriamo una *sessione FUSE "tools" mount-less* sul master leader (NEWSESSION),
 * risolviamo il path -> inode con LOOKUP, elenchiamo i chunk con FUSE_CHECK e per
 * ogni copia chiediamo al chunkserver il path su disco (ANTOCS_GET_CHUNK_INFO).
 *
 * La sessione e' legata alla connessione, quindi NON usiamo mfs_command (che
 * riconnette e perderebbe la sessione): I/O dedicato qui sotto.
 *
 * GPLv2-only (opera derivata di mfscli/mfstools, Saglabs / J.Kruszona-Zawadzki).
 */
#include "mfs.h"
#include "model.h"
#include "MFSCommunication.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>   /* strcasecmp */
#include <ctype.h>     /* tolower (glob) */
#include <stdarg.h>
#include <unistd.h>
#include <time.h>
#include <sys/socket.h>
#include <netdb.h>          /* getaddrinfo (parse token CS del risk scan) */
#include <netinet/in.h>
#include <arpa/inet.h>

/* ---- byte writers (big-endian, come il resto del protocollo) ---- */
static void p8 (uint8_t **w, uint8_t v)  { *(*w)++ = v; }
static void p16(uint8_t **w, uint16_t v) { p8(w,v>>8); p8(w,v); }
static void p32(uint8_t **w, uint32_t v) { p16(w,v>>16); p16(w,v); }
static void p64(uint8_t **w, uint64_t v) { p32(w,v>>32); p32(w,v); }

/* ---- I/O framed, session-safe (niente reconnect) ---- */
static int fi_sendall(int fd, const uint8_t *b, uint32_t n) {
    uint32_t s = 0; while (s < n) { ssize_t w = send(fd, b+s, n-s, 0); if (w <= 0) return -1; s += (uint32_t)w; } return 0;
}
static int fi_recvall(int fd, uint8_t *b, uint32_t n) {
    uint32_t g = 0; while (g < n) { ssize_t r = recv(fd, b+g, n-g, 0); if (r <= 0) return -1; g += (uint32_t)r; } return 0;
}
/* invia cmdout(+body), attende cmdin saltando ANTOAN_NOP. malloc'd payload, *olen set. */
static uint8_t *fi_cmd(int fd, uint32_t cmdout, uint32_t cmdin,
                       const uint8_t *body, uint32_t blen, uint32_t *olen) {
    uint8_t hdr[8]; uint8_t *w = hdr; p32(&w, cmdout); p32(&w, blen);
    if (fi_sendall(fd, hdr, 8) < 0) return NULL;
    if (blen && fi_sendall(fd, body, blen) < 0) return NULL;
    for (;;) {
        uint8_t h[8]; if (fi_recvall(fd, h, 8) < 0) return NULL;
        const uint8_t *r = h; cursor hc; cur_init(&hc, r, 8);
        uint32_t c = cur_u32(&hc), len = cur_u32(&hc);
        uint8_t *d = malloc(len ? len : 1);
        if (len && fi_recvall(fd, d, len) < 0) { free(d); return NULL; }
        if (c == cmdin) { *olen = len; return d; }
        if (c != ANTOAN_NOP) { free(d); return NULL; }
        free(d);
    }
}

/* ---- sessione FUSE tools mount-less ---- */
static int fi_register(int fd, Version ver, const char *subfolder, uint32_t *sessionid, uint64_t *metaid) {
    uint8_t b[512]; uint8_t *w = b;
    memcpy(w, FUSE_REGISTER_BLOB_ACL, 64); w += 64;
    p8(&w, REGISTER_NEWSESSION);
    /* annunciamo la versione del master (NON 4.0.0/4.0.1 che il parser special-casa). */
    p16(&w, (uint16_t)ver.x); p8(&w, (uint8_t)ver.y); p8(&w, (uint8_t)ver.z);
    const char *info = "mfscli"; uint32_t il = (uint32_t)strlen(info);
    p32(&w, il); memcpy(w, info, il); w += il;
    /* INSIDIA: il path DEVE essere NUL-terminated (pleng include lo \0) o il
     * master chiude la connessione senza rispondere. */
    uint32_t pl = (uint32_t)strlen(subfolder) + 1;
    p32(&w, pl); memcpy(w, subfolder, pl); w += pl;
    uint32_t rl; uint8_t *r = fi_cmd(fd, CLTOMA_FUSE_REGISTER, MATOCL_FUSE_REGISTER, b, (uint32_t)(w-b), &rl);
    if (!r) return -1;
    if (rl == 1) { free(r); return -1; }              /* status error (export/auth) */
    cursor c; cur_init(&c, r, rl);
    (void)cur_u32(&c);                                 /* master version */
    *sessionid = cur_u32(&c);
    *metaid = (rl==43||rl==45||rl==49||rl==57) ? cur_u64(&c) : 0;
    free(r);
    return 0;
}
static void fi_closesession(int fd, uint32_t sessionid, uint64_t metaid) {
    uint8_t b[80]; uint8_t *w = b;
    memcpy(w, FUSE_REGISTER_BLOB_ACL, 64); w += 64;
    p8(&w, REGISTER_CLOSESESSION); p32(&w, sessionid); if (metaid) p64(&w, metaid);
    uint32_t rl; uint8_t *r = fi_cmd(fd, CLTOMA_FUSE_REGISTER, MATOCL_FUSE_REGISTER, b, (uint32_t)(w-b), &rl);
    free(r);
}

/* LOOKUP: (parent inode, name) -> child inode. ret 0 ok / -1 errore. */
static int fi_lookup(int fd, uint32_t parent, const char *name, uint32_t *child) {
    static uint32_t msgid = 1;
    uint8_t b[300]; uint8_t *w = b;
    p32(&w, msgid++); p32(&w, parent);
    uint8_t nl = (uint8_t)strlen(name); p8(&w, nl); memcpy(w, name, nl); w += nl;
    p32(&w, 0); p32(&w, 1); p32(&w, 0);                /* uid=0, gcnt=1, gid=0 (export maproot) */
    uint32_t rl; uint8_t *r = fi_cmd(fd, CLTOMA_FUSE_LOOKUP, MATOCL_FUSE_LOOKUP, b, (uint32_t)(w-b), &rl);
    if (!r) return -1;
    if (rl <= 5) { free(r); return -1; }               /* msgid + status => non trovato */
    cursor c; cur_init(&c, r, rl); (void)cur_u32(&c); *child = cur_u32(&c);
    free(r); return 0;
}

typedef struct { uint32_t ip; uint16_t port; uint8_t type, ecid; char path[512]; int havepath; } FiCopy;

/* FUSE_CHECK su un indice chunk. ret: 1 chunk presente, 0 fine file, -1 errore. */
static int fi_check(int fd, int mode, uint32_t inode, uint32_t indx,
                    uint64_t *chunkid, uint32_t *version, uint32_t *mtime,
                    FiCopy *cps, int *ncp) {
    static uint32_t msgid = 1000;
    uint8_t b[16]; uint8_t *w = b;
    p32(&w, msgid++); p8(&w, (uint8_t)mode); p32(&w, inode); p32(&w, indx);
    uint32_t rl; uint8_t *r = fi_cmd(fd, CLTOMA_FUSE_CHECK, MATOCL_FUSE_CHECK, b, (uint32_t)(w-b), &rl);
    if (!r) return -1;
    if (rl == 5) { free(r); return 0; }                /* msgid + status => oltre EOF */
    cursor c; cur_init(&c, r, rl); (void)cur_u32(&c);
    *chunkid = cur_u64(&c); *version = cur_u32(&c);
    *mtime = (mode == 4) ? cur_u32(&c) : 0;            /* mtime solo in mode 4 (v4.47+) */
    int n = 0;
    while (c.off + 8 <= c.len && n < 64) {
        cps[n].ip = cur_u32(&c); cps[n].port = cur_u16(&c);
        cps[n].type = cur_u8(&c); cps[n].ecid = cur_u8(&c);
        cps[n].havepath = 0; cps[n].path[0] = 0; n++;
    }
    *ncp = n; free(r);
    return (*chunkid == 0) ? 0 : 1;
}

/* ANTOCS_GET_CHUNK_INFO al chunkserver -> path su disco del chunk. ret 0 ok. */
static int fi_cs_path(uint32_t ip, uint16_t port, uint64_t chunkid, uint8_t ecid,
                      uint32_t version, char *out, size_t osz) {
    char ipb[16];
    snprintf(ipb, sizeof ipb, "%u.%u.%u.%u", (ip>>24)&255, (ip>>16)&255, (ip>>8)&255, ip&255);
    MasterConn *cs = mfs_open(ipb, port);              /* riusa il dial robusto di conn.c */
    if (!cs) return -1;
    /* EC: ecid nel byte alto, chunkid mascherato a 56 bit (come upstream); copia => ecid 0. */
    uint64_t combined = ((uint64_t)ecid << 56) | (chunkid & 0x00FFFFFFFFFFFFFFULL);
    uint8_t b[16]; uint8_t *w = b; p64(&w, combined); p32(&w, version); p8(&w, REQUEST_FILE_PATH);
    uint32_t rl; uint8_t *r = fi_cmd(cs->fd, ANTOCS_GET_CHUNK_INFO, CSTOAN_CHUNK_INFO, b, (uint32_t)(w-b), &rl);
    mfs_close(cs);
    if (!r) return -1;
    /* successo: chunkid:64 version:32 pleng:32 path  (errore: ...status:8, rl==13; NIENTE status su successo) */
    if (rl < 16) { free(r); return -1; }
    cursor c; cur_init(&c, r, rl); (void)cur_u64(&c); (void)cur_u32(&c);
    uint32_t pl = cur_u32(&c); if (pl >= osz) pl = (uint32_t)osz - 1;
    if (c.off + pl > c.len) { free(r); return -1; }
    memcpy(out, r + c.off, pl); out[pl] = 0;
    free(r); return 0;
}

/* etichetta di una parte EC (come mfsfileinfo): EC8 -> DE0..DE7/CE0.., EC4 -> DF0..DF3/CF0.. */
static const char *ecid_to_str(uint8_t ecid, char *buf, size_t sz) {
    if (ecid & 0x20) { int i = ecid & 0x1F; snprintf(buf, sz, i < 8 ? "DE%d" : "CE%d", i < 8 ? i : i - 8); }
    else if (ecid & 0x10) { int i = ecid & 0x0F; snprintf(buf, sz, i < 4 ? "DF%d" : "CF%d", i < 4 ? i : i - 4); }
    else snprintf(buf, sz, "EC%d", ecid);
    return buf;
}

static const char *fi_status_str(uint8_t type) {
    switch (type) {
        case CHECK_VALID:            return "VALID";
        case CHECK_MARKEDFORREMOVAL: return "MARKED FOR REMOVAL";
        case CHECK_WRONGVERSION:     return "WRONG VERSION";
        case CHECK_INVALID:          return "INVALID";
        default:                     return "-";
    }
}

/* ---- modello dati raccolto (condiviso CLI + GUI) ---- */
typedef struct { uint64_t chunkid; uint32_t version, mtime; FiCopy copies[64]; int ncopies; } FiChunk;
typedef struct { uint32_t inode; int mode; FiChunk *chunks; int nchunks; } FiData;
static void fidata_free(FiData *d) { free(d->chunks); d->chunks = NULL; d->nchunks = 0; }

/* sessione FUSE pronta all'uso (cluster + connessione dedicata + registrata). */
typedef struct { Cluster *cl; MasterConn *m; uint32_t sid; uint64_t mid; int mode; } FiSess;
static int fi_session_open(const char *host, int port, int donotresolve, FiSess *s, char *err, size_t errsz) {
    s->cl = NULL; s->m = NULL;
    Cluster *cl = cluster_new(host, port, donotresolve);
    if (!cluster_anyfound(cl))     { snprintf(err, errsz, "%s", cl->errormsg); cluster_free(cl); return -1; }
    if (!cluster_leadingfound(cl)) { snprintf(err, errsz, "no leading master"); cluster_free(cl); return -1; }
    MasterConn *lead = cluster_master(cl);
    s->mode = ver_atleast(lead->version, 4, 47, 0) ? 4 : 1;    /* 4=+mtime, 1=base 4.x */
    MasterConn *m = mfs_open(lead->host, lead->port);          /* connessione dedicata al leader */
    if (!m) { snprintf(err, errsz, "cannot connect to leading master"); cluster_free(cl); return -1; }
    /* annuncia la versione RAW del leader: il master la salva tale e quale e
     * la lista sessioni la riconverte (version_convert, z/2). Mandare la display
     * la farebbe ridimezzare → mostrava "x.y.(z/2)" (es. 4.59.2 → 4.59.1). */
    if (fi_register(m->fd, lead->rawversion, "/", &s->sid, &s->mid) != 0) {
        snprintf(err, errsz, "FUSE session registration refused (check mfsexports.cfg)");
        mfs_close(m); cluster_free(cl); return -1;
    }
    s->cl = cl; s->m = m;
    return 0;
}
static void fi_session_close(FiSess *s) {
    if (s->m)  { fi_closesession(s->m->fd, s->sid, s->mid); mfs_close(s->m); }
    if (s->cl) cluster_free(s->cl);
    s->m = NULL; s->cl = NULL;
}

/* risolve un path MFS (/ iniziale opzionale) in inode. ret 0 ok. */
static int fi_resolve(int fd, const char *path, uint32_t *inode, char *err, size_t errsz) {
    uint32_t in = MFS_ROOT_ID;
    char tmp[1024]; snprintf(tmp, sizeof tmp, "%s", path);
    for (char *tok = strtok(tmp, "/"); tok; tok = strtok(NULL, "/")) {
        if (fi_lookup(fd, in, tok, &in) != 0) {
            snprintf(err, errsz, "no such file or directory (within MFS, at '%s')", tok);
            return -1;
        }
    }
    *inode = in;
    return 0;
}

/* esegue tutto il dialogo di protocollo e riempie *d. ret 0 ok, -1 errore (err set). */
static int fileinfo_collect(const char *host, int port, int donotresolve, const char *path,
                            FiData *d, char *err, size_t errsz) {
    d->chunks = NULL; d->nchunks = 0; d->inode = 0; d->mode = 4;
    FiSess s;
    if (fi_session_open(host, port, donotresolve, &s, err, errsz) != 0) return -1;
    int fd = s.m->fd; d->mode = s.mode;

    uint32_t inode;
    if (fi_resolve(fd, path, &inode, err, errsz) != 0) { fi_session_close(&s); return -1; }
    d->inode = inode;

    int cap = 0, rc = 0;
    for (uint32_t indx = 0; ; indx++) {
        FiChunk ch; ch.ncopies = 0;
        int st = fi_check(fd, s.mode, inode, indx, &ch.chunkid, &ch.version, &ch.mtime, ch.copies, &ch.ncopies);
        if (st < 0) { snprintf(err, errsz, "FUSE_CHECK failed at chunk %u", indx); rc = -1; break; }
        if (st == 0) break;
        /* ordina per ecid (copie ecid=0, poi DF0..DF3, CF0..) come mfsfileinfo */
        for (int a = 1; a < ch.ncopies; a++) {
            FiCopy t = ch.copies[a]; int b = a - 1;
            while (b >= 0 && ch.copies[b].ecid > t.ecid) { ch.copies[b+1] = ch.copies[b]; b--; }
            ch.copies[b+1] = t;
        }
        for (int i = 0; i < ch.ncopies; i++)
            ch.copies[i].havepath = (fi_cs_path(ch.copies[i].ip, ch.copies[i].port, ch.chunkid,
                                                ch.copies[i].ecid, ch.version,
                                                ch.copies[i].path, sizeof ch.copies[i].path) == 0);
        if (d->nchunks >= cap) { cap = cap ? cap * 2 : 8; d->chunks = realloc(d->chunks, (size_t)cap * sizeof(FiChunk)); }
        d->chunks[d->nchunks++] = ch;
    }

    fi_session_close(&s);
    return rc;
}

/* ---- CLI: stampa come mfsfileinfo -p ---- */
int run_fileinfo(const char *host, int port, int donotresolve, const char *path) {
    FiData d; char err[256] = "";
    if (fileinfo_collect(host, port, donotresolve, path, &d, err, sizeof err) != 0) {
        fprintf(stderr, "%s: %s\n", path, err); fidata_free(&d); return 1;
    }
    printf("%s:\n", path);
    for (int k = 0; k < d.nchunks; k++) {
        FiChunk *c = &d.chunks[k];
        if (d.mode == 4) {
            char ts[32]; time_t t = (time_t)c->mtime; struct tm tmv;
            localtime_r(&t, &tmv); strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", &tmv);
            printf("\tchunk %d: %016llX_%08X / (id:%llu ver:%u) ; mtime:%u (%s)\n",
                   k, (unsigned long long)c->chunkid, c->version, (unsigned long long)c->chunkid, c->version, c->mtime, ts);
        } else {
            printf("\tchunk %d: %016llX_%08X / (id:%llu ver:%u)\n",
                   k, (unsigned long long)c->chunkid, c->version, (unsigned long long)c->chunkid, c->version);
        }
        if (c->ncopies == 0) printf("\t\tno valid copies !!!\n");
        int vcopies = 0;
        for (int i = 0; i < c->ncopies; i++) {
            FiCopy *cp = &c->copies[i];
            char lbl[32], eb[16];
            if (cp->ecid == 0) snprintf(lbl, sizeof lbl, "copy %d", ++vcopies);
            else               snprintf(lbl, sizeof lbl, "EC part %s", ecid_to_str(cp->ecid, eb, sizeof eb));
            printf("\t\t%s: %u.%u.%u.%u:%u ; status:%s", lbl,
                   (cp->ip>>24)&255, (cp->ip>>16)&255, (cp->ip>>8)&255, cp->ip&255,
                   cp->port, fi_status_str(cp->type));
            if (cp->havepath) printf(" ; path: %s", cp->path);
            printf("\n");
        }
    }
    fidata_free(&d);
    return 0;
}

/* ---- GUI: stessa raccolta, serializzata in JSON ---- */
typedef struct { char *s; size_t len, cap; } Sbuf;
static void sb_need(Sbuf *b, size_t n) { if (b->len + n + 1 > b->cap) { b->cap = (b->len + n + 1) * 2; b->s = realloc(b->s, b->cap); } }
static void sb_raw(Sbuf *b, const char *s) { size_t n = strlen(s); sb_need(b, n); memcpy(b->s + b->len, s, n); b->len += n; b->s[b->len] = 0; }
static void sb_f(Sbuf *b, const char *fmt, ...) { char t[600]; va_list ap; va_start(ap, fmt); vsnprintf(t, sizeof t, fmt, ap); va_end(ap); sb_raw(b, t); }
static void sb_jstr(Sbuf *b, const char *s) {
    sb_raw(b, "\"");
    for (; *s; s++) { unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { char t[3] = {'\\', (char)c, 0}; sb_raw(b, t); }
        else if (c < 0x20) { char t[8]; snprintf(t, sizeof t, "\\u%04x", c); sb_raw(b, t); }
        else { char t[2] = {(char)c, 0}; sb_raw(b, t); }
    }
    sb_raw(b, "\"");
}

/* ritorna stringa JSON malloc'd (caller free). In caso d'errore include "error". */
char *fileinfo_json(const char *host, int port, int donotresolve, const char *path) {
    FiData d; char err[256] = "";
    int rc = fileinfo_collect(host, port, donotresolve, path, &d, err, sizeof err);
    Sbuf b = {0};
    sb_raw(&b, "{\"path\":"); sb_jstr(&b, path);
    if (rc != 0) {
        sb_raw(&b, ",\"error\":"); sb_jstr(&b, err); sb_raw(&b, "}");
        fidata_free(&d); return b.s;
    }
    sb_f(&b, ",\"inode\":%u,\"chunks\":[", d.inode);
    for (int k = 0; k < d.nchunks; k++) {
        FiChunk *c = &d.chunks[k];
        char cidhex[32]; snprintf(cidhex, sizeof cidhex, "%016llX_%08X", (unsigned long long)c->chunkid, c->version);
        if (k) sb_raw(&b, ",");
        sb_f(&b, "{\"index\":%d,\"id\":\"%s\",\"chunkid\":%llu,\"version\":%u,\"mtime\":%u,\"copies\":[",
             k, cidhex, (unsigned long long)c->chunkid, c->version, c->mtime);
        int vcopies = 0;
        for (int i = 0; i < c->ncopies; i++) {
            FiCopy *cp = &c->copies[i];
            char ipb[16]; snprintf(ipb, sizeof ipb, "%u.%u.%u.%u", (cp->ip>>24)&255, (cp->ip>>16)&255, (cp->ip>>8)&255, cp->ip&255);
            char lbl[32], eb[16];
            if (cp->ecid == 0) snprintf(lbl, sizeof lbl, "copy %d", ++vcopies);
            else               snprintf(lbl, sizeof lbl, "EC part %s", ecid_to_str(cp->ecid, eb, sizeof eb));
            if (i) sb_raw(&b, ",");
            sb_f(&b, "{\"label\":"); sb_jstr(&b, lbl);
            sb_f(&b, ",\"ip\":\"%s\",\"port\":%u,\"status\":", ipb, cp->port);
            sb_jstr(&b, fi_status_str(cp->type));
            sb_raw(&b, ",\"path\":"); sb_jstr(&b, cp->havepath ? cp->path : "");
            sb_raw(&b, "}");
        }
        sb_raw(&b, "]}");
    }
    sb_raw(&b, "]}");
    fidata_free(&d);
    return b.s;
}

/* ---- ricerca per nome: walk ricorsivo via READDIR ---- */
#define FI_FIND_MAXMATCH 500
#define FI_FIND_MAXSCAN  1000000   /* directory scandite max: backstop anti-runaway.
                                    * Con TCP_NODELAY il walk fa ~4000 dir/s => ~4min al cap. */

typedef struct { uint32_t ino; char name[256]; } FiSub;

/* enumeratore generico dell'albero: chiama onentry per OGNI entry (file e dir).
 * Il consumer puo' fermare tutto settando w->stop; truncated resta il flag
 * "output incompleto" riportato all'utente. */
typedef struct FiWalk FiWalk;
struct FiWalk {
    int fd;
    void (*onentry)(FiWalk *w, const char *prefix, const char *name, uint32_t ino, uint8_t type);
    void *ud;
    int scanned, truncated, stop;
};

/* match nome ↔ pattern, sempre CASE-INSENSITIVE. Se il pattern contiene
 * metacaratteri glob ('*' o '?') si usa il match wildcard sul basename, altrimenti
 * un confronto esatto (strcasecmp). NB: il wildcard NON costa piu' del nome esatto:
 * il walk dell'albero domina, il confronto per-entry e' irrilevante. */
static int fi_has_glob(const char *s) { return strchr(s, '*') || strchr(s, '?'); }

/* glob iterativo con backtracking: supporta '*' (qualsiasi sequenza) e '?' (un char).
 * Case-insensitive. '[' e gli altri caratteri sono letterali (filename, non shell). */
static int fi_glob(const char *pat, const char *str) {
    const char *star = NULL, *ss = NULL;
    while (*str) {
        if (*pat == '?' || tolower((unsigned char)*pat) == tolower((unsigned char)*str)) { pat++; str++; }
        else if (*pat == '*') { star = pat++; ss = str; }
        else if (star) { pat = star + 1; str = ++ss; }
        else return 0;
    }
    while (*pat == '*') pat++;
    return *pat == '\0';
}

static int fi_name_match(const char *needle, const char *name) {
    return fi_has_glob(needle) ? fi_glob(needle, name) : (strcasecmp(needle, name) == 0);
}

/* scandisce 'inode' (prefix = path fin qui, "" per la root) e ricorre nelle subdir. */
static void fi_walk(FiWalk *w, uint32_t inode, const char *prefix, int depth) {
    if (w->stop || depth > 100) return;
    if (w->scanned >= FI_FIND_MAXSCAN) { w->truncated = 1; w->stop = 1; return; }
    w->scanned++;

    static uint32_t msgid = 5000;
    FiSub *subs = NULL; int nsub = 0, csub = 0;
    uint64_t nedgeid = 0;
    for (;;) {                                     /* pagine READDIR di questa directory */
        uint8_t b[64]; uint8_t *wr = b;
        p32(&wr, msgid++); p32(&wr, inode);
        p32(&wr, 0); p32(&wr, 1); p32(&wr, 0);     /* uid=0, gcnt=1, gid=0 */
        p8(&wr, 0); p32(&wr, 0xFFFFFFFF); p64(&wr, nedgeid);   /* flags=0 (no attr), maxentries=all */
        uint32_t rl; uint8_t *r = fi_cmd(w->fd, CLTOMA_FUSE_READDIR, MATOCL_FUSE_READDIR, b, (uint32_t)(wr-b), &rl);
        if (!r) break;
        if (rl <= 5) { free(r); break; }           /* status => errore/permesso: salta */
        cursor c; cur_init(&c, r, rl);
        (void)cur_u32(&c);                          /* msgid */
        uint64_t next = cur_u64(&c);
        while (c.off < c.len && !w->stop) {
            uint8_t nl = cur_u8(&c);
            char nm[256]; int k = 0;
            for (int i = 0; i < nl; i++) { uint8_t ch = cur_u8(&c); if (k < 255) nm[k++] = (char)ch; }
            nm[k] = 0;
            uint32_t ino = cur_u32(&c);
            uint8_t type = cur_u8(&c);
            if (!strcmp(nm, ".") || !strcmp(nm, "..")) continue;
            w->onentry(w, prefix, nm, ino, type);
            if (type == TYPE_DIRECTORY) {
                if (nsub >= csub) { csub = csub ? csub * 2 : 16; subs = realloc(subs, (size_t)csub * sizeof(FiSub)); }
                subs[nsub].ino = ino; snprintf(subs[nsub].name, sizeof subs[nsub].name, "%s", nm); nsub++;
            }
        }
        free(r);
        /* fine paginazione: nedgeid==0 oppure la sentinella INT64_MAX (con maxentries
         * "infinito" il master rende tutta la dir in una pagina e segnala 0x7fff..ff). */
        if (next == 0 || next == (uint64_t)0x7FFFFFFFFFFFFFFFULL || w->stop) break;
        nedgeid = next;
    }

    for (int i = 0; i < nsub && !w->stop; i++) {   /* ricorsione (dopo aver liberato le pagine) */
        char cp[2048]; snprintf(cp, sizeof cp, "%s/%s", prefix, subs[i].name);
        fi_walk(w, subs[i].ino, cp, depth + 1);
    }
    free(subs);
}

/* --- consumer "find": match sul nome, callback per ogni risultato --- */
typedef struct {
    const char *needle;
    void (*onmatch)(const char *path, uint8_t type, void *ud); void *mud;
    int nmatch;
} FiFind;

static void fi_find_entry(FiWalk *w, const char *prefix, const char *name, uint32_t ino, uint8_t type) {
    FiFind *f = w->ud; (void)ino;
    if (!fi_name_match(f->needle, name)) return;   /* nome esatto (case-insensitive) o wildcard */
    if (f->nmatch >= FI_FIND_MAXMATCH) { w->truncated = 1; w->stop = 1; return; }
    char full[2048]; snprintf(full, sizeof full, "%s/%s", prefix, name);
    f->onmatch(full, type, f->mud);
    f->nmatch++;
}

/* esegue la ricerca aprendo la sessione; chiama onmatch per ogni risultato. ret 0 ok. */
static int findfile_run(const char *host, int port, int donotresolve, const char *name,
                        void (*onmatch)(const char *, uint8_t, void *), void *ud,
                        int *scanned, int *truncated, char *err, size_t errsz) {
    FiSess s;
    if (fi_session_open(host, port, donotresolve, &s, err, errsz) != 0) return -1;
    FiFind f = { name, onmatch, ud, 0 };
    FiWalk w = { s.m->fd, fi_find_entry, &f, 0, 0, 0 };
    fi_walk(&w, MFS_ROOT_ID, "", 0);
    fi_session_close(&s);
    if (scanned) *scanned = w.scanned;
    if (truncated) *truncated = w.truncated;
    return 0;
}

/* --- consumer JSON (GUI) --- */
typedef struct { Sbuf *b; int n; } FiJsonAcc;
static void fi_match_json(const char *path, uint8_t type, void *ud) {
    FiJsonAcc *a = ud;
    if (a->n) sb_raw(a->b, ",");
    sb_raw(a->b, "{\"path\":"); sb_jstr(a->b, path);
    sb_f(a->b, ",\"type\":\"%s\"}", type == TYPE_DIRECTORY ? "dir" : type == TYPE_FILE ? "file" : "other");
    a->n++;
}
char *findfile_json(const char *host, int port, int donotresolve, const char *name) {
    Sbuf b = {0}; char err[256] = "";
    sb_raw(&b, "{\"name\":"); sb_jstr(&b, name);
    FiJsonAcc acc = { &b, 0 };
    int scanned = 0, truncated = 0;
    sb_raw(&b, ",\"matches\":[");
    if (findfile_run(host, port, donotresolve, name, fi_match_json, &acc, &scanned, &truncated, err, sizeof err) != 0) {
        b.len = 0; b.s[0] = 0;                       /* scarta il parziale, riparte con l'errore */
        sb_raw(&b, "{\"name\":"); sb_jstr(&b, name);
        sb_raw(&b, ",\"error\":"); sb_jstr(&b, err); sb_raw(&b, "}");
        return b.s;
    }
    sb_raw(&b, "]");
    sb_f(&b, ",\"scanned\":%d,\"truncated\":%s}", scanned, truncated ? "true" : "false");
    return b.s;
}

/* --- consumer testo (CLI --findfile) --- */
static void fi_match_print(const char *path, uint8_t type, void *ud) {
    (void)ud; printf("%s%s\n", path, type == TYPE_DIRECTORY ? "/" : "");
}
int run_findfile(const char *host, int port, int donotresolve, const char *name) {
    char err[256] = ""; int scanned = 0, truncated = 0;
    if (findfile_run(host, port, donotresolve, name, fi_match_print, NULL, &scanned, &truncated, err, sizeof err) != 0) {
        fprintf(stderr, "%s\n", err); return 1;
    }
    fprintf(stderr, "(scanned %d directories%s)\n", scanned, truncated ? ", truncated — refine the name" : "");
    return 0;
}

/* ---- risk scan: ridondanza reale per-file su tutto l'albero (walk + FUSE_CHECK) ----
 *
 * Per ogni file calcola, chunk per chunk, il "redundancy level" RL = numero di
 * guasti singoli (copie/parti) ancora tollerabili senza perdere il chunk:
 *     RL = ncopie + somma_per_famiglia_EC max(0, parti - ndata + 1) - 1
 * (RL >= 0 leggibile, RL = -1 perso; stessa semantica della Chunk class table).
 * Copie/parti contate = VALID + MARKED FOR REMOVAL (fisicamente presenti, come
 * la matrice "all chunks"); WRONG VERSION / INVALID escluse.
 *
 * Due usi, stesso motore (topologia-agnostico):
 *   --riskfiles [N]       lista i file con worst RL <= N (default 0: chunk persi
 *                         o senza margine: copia singola / EC al minimo di parti;
 *                         N = -1: solo i file con chunk persi)
 *   --csfiles <lista CS>  what-if: file con copie/parti sui CS dati e RL residuo
 *                         se quei CS sparissero (combinabile con --riskfiles N)
 */

typedef struct { uint32_t ip; uint16_t port; int hasip, hasport; } CsTok;

static int fi_tok_isnum(const char *s) {
    if (!*s) return 0;
    for (; *s; s++) if (*s < '0' || *s > '9') return 0;
    return 1;
}
static int fi_resolve_ip(const char *hostpart, uint32_t *out, char *err, size_t errsz) {
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(hostpart, NULL, &hints, &res) != 0 || !res) {
        snprintf(err, errsz, "cannot resolve chunkserver host '%s'", hostpart);
        return -1;
    }
    *out = ntohl(((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr);
    freeaddrinfo(res);
    return 0;
}
/* spec = lista comma-separated di: porta | host | ip | host:porta | ip:porta
 * (stessa sintassi del box host dei Charts: porta nuda = quel CS su qualsiasi
 * host, solo host = tutti i CS su quella macchina). */
static int fi_parse_cstoks(const char *spec, CsTok *toks, int maxtok, int *ntok, char *err, size_t errsz) {
    char buf[512]; snprintf(buf, sizeof buf, "%s", spec);
    *ntok = 0;
    for (char *tok = strtok(buf, ","); tok; tok = strtok(NULL, ",")) {
        while (*tok == ' ') tok++;
        char *e = tok + strlen(tok); while (e > tok && e[-1] == ' ') *--e = 0;
        if (!*tok) continue;
        if (*ntok >= maxtok) { snprintf(err, errsz, "too many chunkserver tokens (max %d)", maxtok); return -1; }
        CsTok *t = &toks[*ntok];
        t->hasip = t->hasport = 0;
        char *colon = strchr(tok, ':');
        if (colon) {
            *colon = 0;
            if (!fi_tok_isnum(colon + 1)) { snprintf(err, errsz, "bad port in '%s:%s'", tok, colon + 1); return -1; }
            t->port = (uint16_t)atoi(colon + 1); t->hasport = 1;
            if (fi_resolve_ip(tok, &t->ip, err, errsz) != 0) return -1;
            t->hasip = 1;
        } else if (fi_tok_isnum(tok)) {
            long p = atol(tok);
            if (p < 1 || p > 65535) { snprintf(err, errsz, "bad port '%s'", tok); return -1; }
            t->port = (uint16_t)p; t->hasport = 1;
        } else {
            if (fi_resolve_ip(tok, &t->ip, err, errsz) != 0) return -1;
            t->hasip = 1;
        }
        (*ntok)++;
    }
    if (*ntok == 0) { snprintf(err, errsz, "empty chunkserver list"); return -1; }
    return 0;
}

/* RL di un chunk; con toks!=NULL simula la perdita delle copie/parti sui CS
 * dati (le esclude dal conteggio) e segnala in *hit se ne ha trovate. */
static int fi_chunk_rl(const FiCopy *cps, int ncp, const CsTok *toks, int ntok, int *hit) {
    int ncopies = 0;
    uint32_t ec8 = 0, ec4 = 0;                     /* bitmask parti EC distinte per famiglia */
    for (int i = 0; i < ncp; i++) {
        const FiCopy *cp = &cps[i];
        if (cp->type != CHECK_VALID && cp->type != CHECK_MARKEDFORREMOVAL) continue;
        if (toks) {
            int m = 0;
            for (int t = 0; t < ntok; t++)
                if ((!toks[t].hasip || toks[t].ip == cp->ip) &&
                    (!toks[t].hasport || toks[t].port == cp->port)) { m = 1; break; }
            if (m) { if (hit) *hit = 1; continue; }
        }
        if (cp->ecid == 0)          ncopies++;
        else if (cp->ecid & 0x20)   ec8 |= 1u << (cp->ecid & 0x1F);
        else if (cp->ecid & 0x10)   ec4 |= 1u << (cp->ecid & 0x0F);
    }
    int rl = ncopies - 1;
    int np8 = __builtin_popcount(ec8), np4 = __builtin_popcount(ec4);
    if (np8 >= 8) rl += np8 - 8 + 1;
    if (np4 >= 4) rl += np4 - 4 + 1;
    return rl < -1 ? -1 : rl;
}

/* bucket RL: 0=perso(-1), 1..4=RL 0..3, 5=RL>=4 */
#define FI_NBUCKET 6
static int fi_rl_bucket(int rl) { return rl < 0 ? 0 : rl > 3 ? 5 : rl + 1; }

typedef struct {
    FiSess *s;
    int maxrl, havemaxrl;
    CsTok toks[64]; int ntok;
    long files, chunks, listed, errors;
    int progress;                                  /* stderr tty -> riga di avanzamento */
    int summary;                                   /* --risksummary: raggruppa per RL */
    long dist[FI_NBUCKET];                         /* distribuzione worst RL (pre-filtro) */
    char **grp[FI_NBUCKET];                        /* righe raccolte per bucket (summary) */
    long grpn[FI_NBUCKET], grpcap[FI_NBUCKET];
} FiScan;

static void fi_grp_add(FiScan *sc, int b, const char *line) {
    if (sc->grpn[b] == sc->grpcap[b]) {
        sc->grpcap[b] = sc->grpcap[b] ? sc->grpcap[b] * 2 : 256;
        sc->grp[b] = realloc(sc->grp[b], (size_t)sc->grpcap[b] * sizeof *sc->grp[b]);
        if (!sc->grp[b]) { fprintf(stderr, "out of memory\n"); exit(1); }
    }
    size_t n = strlen(line) + 1;
    char *cp = malloc(n);
    if (!cp) { fprintf(stderr, "out of memory\n"); exit(1); }
    memcpy(cp, line, n);
    sc->grp[b][sc->grpn[b]++] = cp;
}

static void fi_scan_entry(FiWalk *w, const char *prefix, const char *name, uint32_t ino, uint8_t type) {
    FiScan *sc = w->ud;
    if (type != TYPE_FILE) return;
    sc->files++;
    if (sc->progress && sc->files % 500 == 0) {
        fprintf(stderr, "\r\033[K(scanning: %d dirs, %ld files, %ld chunks, %ld listed)",
                w->scanned, sc->files, sc->chunks, sc->listed);
        fflush(stderr);
    }
    int worst = 1 << 30, worstafter = 1 << 30;
    int nch = 0, nlost = 0, nend = 0, nhit = 0, nlostafter = 0;
    for (uint32_t indx = 0; ; indx++) {
        uint64_t chunkid; uint32_t version, mtime; FiCopy cps[64]; int ncp = 0;
        int st = fi_check(w->fd, sc->s->mode, ino, indx, &chunkid, &version, &mtime, cps, &ncp);
        if (st < 0) { sc->errors++; break; }
        if (st == 0) break;
        nch++; sc->chunks++;
        int rl = fi_chunk_rl(cps, ncp, NULL, 0, NULL);
        if (rl < worst) worst = rl;
        if (rl < 0) nlost++; else if (rl == 0) nend++;
        if (sc->ntok) {
            int hit = 0;
            int rla = fi_chunk_rl(cps, ncp, sc->toks, sc->ntok, &hit);
            if (hit) nhit++;
            if (rla < worstafter) worstafter = rla;
            if (rla < 0) nlostafter++;
        }
    }
    if (nch == 0) return;                          /* file vuoto: nessun chunk, nessun rischio */
    char path[2304]; snprintf(path, sizeof path, "%s/%s", prefix, name);
    char line[2432]; int b;
    if (sc->ntok) {
        if (nhit == 0) return;                     /* nessuna copia/parte sui CS dati */
        b = fi_rl_bucket(worstafter);
        sc->dist[b]++;
        if (sc->havemaxrl && worstafter > sc->maxrl) return;
        snprintf(line, sizeof line, "%s: RL %d -> %d (chunks %d, on given CS %d, would be lost %d)",
                 path, worst, worstafter, nch, nhit, nlostafter);
    } else {
        b = fi_rl_bucket(worst);
        sc->dist[b]++;
        if (sc->havemaxrl && worst > sc->maxrl) return;
        snprintf(line, sizeof line, "%s: worst RL %d (chunks %d, lost %d, endangered %d)",
                 path, worst, nch, nlost, nend);
    }
    sc->listed++;
    if (sc->summary) { fi_grp_add(sc, b, line); return; }
    if (sc->progress) fprintf(stderr, "\r\033[K");
    printf("%s\n", line);
    fflush(stdout);
}

/* maxrl < -1 = non specificato (default 0 senza --csfiles, nessun filtro con
 * --csfiles o --risksummary). summary: raggruppa l'output per worst RL. */
int run_riskscan(const char *host, int port, int donotresolve, int maxrl, const char *csfilter, int summary) {
    char err[256] = "";
    FiScan sc; memset(&sc, 0, sizeof sc);
    sc.havemaxrl = (maxrl >= -1);
    sc.maxrl = (maxrl >= -1) ? maxrl : 0;
    sc.summary = summary;
    if (csfilter && fi_parse_cstoks(csfilter, sc.toks, 64, &sc.ntok, err, sizeof err) != 0) {
        fprintf(stderr, "%s\n", err); return 1;
    }
    FiSess s;
    if (fi_session_open(host, port, donotresolve, &s, err, sizeof err) != 0) {
        fprintf(stderr, "%s\n", err); return 1;
    }
    sc.s = &s;
    sc.progress = isatty(2);
    time_t t0 = time(NULL);
    FiWalk w = { s.m->fd, fi_scan_entry, &sc, 0, 0, 0 };
    fi_walk(&w, MFS_ROOT_ID, "", 0);
    fi_session_close(&s);
    if (sc.progress) fprintf(stderr, "\r\033[K");
    if (summary) {
        static const char *lbl[FI_NBUCKET] = { "LOST (RL -1)", "RL 0 (no margin left)",
                                               "RL 1", "RL 2", "RL 3", "RL >= 4" };
        int first = 1;
        for (int b = 0; b < FI_NBUCKET; b++) {
            if (!sc.grpn[b]) continue;
            printf("%s== %s — %ld file(s) ==\n", first ? "" : "\n", lbl[b], sc.grpn[b]);
            for (long i = 0; i < sc.grpn[b]; i++) { printf("%s\n", sc.grp[b][i]); free(sc.grp[b][i]); }
            free(sc.grp[b]);
            first = 0;
        }
        fflush(stdout);
    }
    fprintf(stderr, "(scanned %d directories, %ld files, %ld chunks in %lds; %ld file(s) listed%s)\n",
            w.scanned, sc.files, sc.chunks, (long)(time(NULL) - t0), sc.listed,
            w.truncated ? ", TRUNCATED at directory cap" : "");
    fprintf(stderr, "(%sworst RL%s: lost %ld, RL0 %ld, RL1 %ld, RL2 %ld, RL3 %ld, RL>=4 %ld)\n",
            sc.ntok ? "post-failure " : "", sc.ntok ? " of files on given CS" : "",
            sc.dist[0], sc.dist[1], sc.dist[2], sc.dist[3], sc.dist[4], sc.dist[5]);
    if (sc.errors)
        fprintf(stderr, "(warning: %ld FUSE_CHECK error(s) — results may be incomplete)\n", sc.errors);
    return 0;
}
