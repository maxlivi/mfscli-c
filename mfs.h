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

/* mfs.h — shared declarations for the C port of mfscli-go.
 *
 * Part of mfscli-c, a from-scratch C reimplementation of mfscli-go
 * (itself a Go port of MooseFS mfscli/mfsgui). GPLv2, see LICENSE upstream.
 *
 * This header collects the engine layer shared by every section:
 *   - cursor      (big-endian reader, port of cursor.go)
 *   - connection  (conn.go MFSConn/MasterConn)
 *   - version     (version.go)
 *   - render      (render.go Table)
 *   - small utils (utils.go)
 */
#ifndef MFS_H
#define MFS_H

#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include <stdint.h>
#include <stddef.h>

/* ============================ version (version.go) ===================== */

typedef struct { int x, y, z; } Version;

int  ver_cmp(Version a, Version b);
int  ver_atleast(Version v, int x, int y, int z);
int  ver_lessthan(Version v, int x, int y, int z);
/* version_convert: fills *out with display triple, returns pro flag (-1/0/1) */
int  version_convert(Version v, Version *out);
/* version_str_sort_pro: fills strver/sortver, returns pro flag */
int  version_str_sort_pro(Version v, char *strver, size_t ss,
                          char *sortver, size_t sz);

/* ============================ cursor (cursor.go) ======================= */

typedef struct { const uint8_t *p; uint32_t len, off; } cursor;

static inline void     cur_init(cursor *c, const uint8_t *p, uint32_t len) { c->p = p; c->len = len; c->off = 0; }
static inline void     cur_seek(cursor *c, uint32_t off) { c->off = off; }
static inline uint8_t  cur_u8 (cursor *c) { return c->off < c->len ? c->p[c->off++] : 0; }
static inline uint16_t cur_u16(cursor *c) { uint16_t v = (uint16_t)cur_u8(c) << 8; v |= cur_u8(c); return v; }
static inline uint32_t cur_u32(cursor *c) { uint32_t v = (uint32_t)cur_u16(c) << 16; v |= cur_u16(c); return v; }
static inline uint64_t cur_u64(cursor *c) { uint64_t v = (uint64_t)cur_u32(c) << 32; v |= cur_u32(c); return v; }

/* ============================ connection (conn.go) ==================== */

typedef struct {
    int      fd;
    char    *host;
    int      port;
    Version  version;     /* display version (after version_convert) */
    Version  rawversion;  /* RAW wire version (before version_convert) */
    int      pro;         /* -1 unknown, 0 no, 1 PRO */
    uint64_t featuremask;
} MasterConn;

/* feature bits (conn.go setVersion) */
enum {
    FEATURE_EXPORT_UMASK = 0,
    FEATURE_EXPORT_DISABLES,
    FEATURE_SESSION_STATS_28,
    FEATURE_INSTANCE_NAME,
    FEATURE_CSLIST_MODE,
    FEATURE_SCLASS_IN_MATRIX,
    FEATURE_DEFAULT_GRACEPERIOD,
    FEATURE_LABELMODE_OVERRIDES,
    FEATURE_SCLASSGROUPS,
};

/* connect (1s timeout, 3 tries). returns malloc'd conn or NULL. */
MasterConn *mfs_open(const char *host, int port);
void        mfs_close(MasterConn *m);
/* command(): send cmdout(+payload), await cmdin skipping ANTOAN_NOP, with
 * reconnect (up to 3). returns malloc'd payload (caller frees), sets *outlen.
 * returns NULL on error; *badans set if a non-NOP wrong cmd arrived. */
uint8_t *mfs_command(MasterConn *m, uint32_t cmdout, uint32_t cmdin,
                     const uint8_t *payload, uint32_t plen,
                     uint32_t *outlen, int *badans);
void     mc_set_version(MasterConn *m, Version raw);
int      mc_has_feature(const MasterConn *m, unsigned f);

/* ============================ master states (constants.go) ============ */

enum {
    STATE_DUMMY = 0, STATE_LEADER = 1, STATE_ELECT = 2,
    STATE_FOLLOWER = 3, STATE_USURPER = 4, STATE_DEPUTY = 5,
    STATE_MASTERCE = 0xFF
};
/* synthetic states used by the discovery layer (cluster.go) */
#define STATE_UNREACHABLE       (-1)
#define STATE_STR_UNREACHABLE   "(unreachable)"
#define STATE_STR_BUSY          "(busy)"
#define STATE_STR_WRONGANSWER   "(wrong answer)"

const char *state_name(int stateid);
int         state_color(int stateid, int sync);

/* ============================ render (render.go) ====================== */

/* output-mode globals (set from CLI flags) */
extern int   g_ttymode;       /* render box-drawing tables */
extern char  g_ptxtsep[16];   /* plain-text field separator (-s) */
extern int   g_tableframes;   /* frame charset 0..3 (-f) */
extern int   g_color_enabled;
extern char *g_color_codes[8];
extern char *g_tty_reset;
extern int   g_table_need_separator;

void setup_colors(int force256, int force8);
int  color_attr_index(const char *attr);

typedef struct { char *s; char *attr; int span; } cell;

/* cell constructors — strings are strdup'd into the cell at add time, so the
 * literals/temporaries passed here need not outlive the call. */
cell c1   (const char *s);
cell ca   (const char *s, const char *attr);
cell cspan(const char *s, const char *attr, int n);

typedef struct Table Table;

Table *table_new(const char *title, int ccnt, const char *defattr);
void   table_defattr(Table *t, int n, const char *const *attrs);
void   table_header(Table *t, int n, const cell *cells);
void   table_append(Table *t, int n, const cell *cells);
void   table_print(Table *t);     /* renders + frees the table */
void   table_free(Table *t);

/* ============================ utils (utils.go) ======================== */

int  slen(const char *s);                 /* UTF-8 rune count */
void humanize_number(int64_t n, const char *sep, const char *suff, char *out, size_t sz);
void decimal_number(int64_t n, const char *sep, char *out, size_t sz);
void asctime_str(int64_t t, char *out, size_t sz);     /* "Mon Jan _2 ..." or "-" */
void datetime_str(int64_t t, char *out, size_t sz);    /* "YYYY-MM-DD HH:MM:SS" or "???" */
double round_to(double v, int digits);
void timeduration_to_shortstr(int64_t d, const char *sep, char *out, size_t sz);
void ip_str (const uint8_t ip[4], char *out, size_t sz);
void ip_sort(const uint8_t ip[4], char *out, size_t sz);
void resolve_addr(const char *strip, int donotresolve, char *out, size_t sz);

int  out_is_tty(int fd);
const char *env_term(void);
int  term_has_256(void);
int  redundancy2colclass(int goal, int actual, const char **name);
void disablesmask_to_string(uint32_t mask, char *out, size_t sz);
void eattr_to_str(uint32_t seteattr, uint32_t clreattr, char *out, size_t sz);
void hours_to_str(int64_t hours, const char *sep, char *out, size_t sz);
void labelexpr_to_str(const uint8_t *expr, int exprlen, char *out, size_t sz);
void uniqmask_to_str(uint32_t uniqmask, char *out, size_t sz);

#endif /* MFS_H */
