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

/* sorts.c — port of sorts.go comparators (stable, like sort.SliceStable). */
#include "model.h"
#include <string.h>

static int cmp_i(long long a, long long b) { return (a > b) - (a < b); }
static int cmp_u(uint64_t a, uint64_t b)   { return (a > b) - (a < b); }

#define REVERSE(arr, n) do { for (int _i = 0, _j = (n) - 1; _i < _j; _i++, _j--) { \
    __typeof__((arr)[0]) _t = (arr)[_i]; (arr)[_i] = (arr)[_j]; (arr)[_j] = _t; } } while (0)

/* generic stable insertion sort driven by a comparator(a,b,order) */
#define STABLE_SORT(arr, n, CMP, order) do { \
    for (int i = 1; i < (n); i++) { \
        __typeof__((arr)[0]) key = (arr)[i]; int j = i - 1; \
        while (j >= 0 && CMP(&(arr)[j], &key, order) > 0) { (arr)[j + 1] = (arr)[j]; j--; } \
        (arr)[j + 1] = key; \
    } } while (0)

static int ml_cmp(const Metalogger *a, const Metalogger *b, int order) {
    switch (order) {
    case 2: return strcmp(a->sortip, b->sortip);
    case 3: return strcmp(a->sortver, b->sortver);
    default: return strcmp(a->host, b->host);
    }
}
void sort_metaloggers(Metalogger *ml, int n, int order, int rev) {
    STABLE_SORT(ml, n, ml_cmp, order);
    if (rev) REVERSE(ml, n);
}

static int cs_cmp(const ChunkServer *a, const ChunkServer *b, int order) {
    switch (order) {
    case 1: return strcmp(a->host, b->host);
    case 3: return cmp_i(a->port, b->port);
    case 4: return cmp_i(a->csid, b->csid);
    case 5: return strcmp(a->sortver, b->sortver);
    case 7: return cmp_u(a->queue, b->queue);
    case 10: return cmp_u(a->chunks, b->chunks);
    case 11: return cmp_u(a->used, b->used);
    case 12: return cmp_u(a->total, b->total);
    default: { int r = strcmp(a->sortip, b->sortip); if (r) return r; return cmp_i(a->port, b->port); }
    }
}
void sort_chunkservers(ChunkServer *cs, int n, int order, int rev) {
    STABLE_SORT(cs, n, cs_cmp, order);
    if (rev) REVERSE(cs, n);
}

static int ex_cmp(const ExportsEntry *a, const ExportsEntry *b, int order) {
    switch (order) {
    case 2: { int r = strcmp(a->sortipto, b->sortipto); if (r) return r; return strcmp(a->sortipfrom, b->sortipfrom); }
    case 3: return strcmp(a->path, b->path);
    case 4: return strcmp(a->sortver, b->sortver);
    default: { int r = strcmp(a->sortipfrom, b->sortipfrom); if (r) return r; return strcmp(a->sortipto, b->sortipto); }
    }
}
void sort_exports(ExportsEntry *ex, int n, int order, int rev) {
    STABLE_SORT(ex, n, ex_cmp, order);
    if (rev) REVERSE(ex, n);
}

/* HDDs: sort an array of pointers by sortippath, then optional reverse. */
void sort_hdds(HDD **all, int n, int rev) {
    for (int i = 1; i < n; i++) {
        HDD *key = all[i]; int j = i - 1;
        while (j >= 0 && strcmp(all[j]->sortippath, key->sortippath) > 0) { all[j + 1] = all[j]; j--; }
        all[j + 1] = key;
    }
    if (rev) REVERSE(all, n);
}

static int sess_cmp(const Session *a, const Session *b, int order) {
    switch (order) {
    case 1: return cmp_u(a->sessionid, b->sessionid);
    case 2: return strcmp(a->host, b->host);
    case 4: return strcmp(a->info, b->info);
    case 5: return cmp_u(a->openfiles, b->openfiles);
    case 7: return strcmp(a->sortver, b->sortver);
    case 8: return strcmp(a->path, b->path);
    default: return strcmp(a->sortip, b->sortip);
    }
}
void sort_sessions(Session *ss, int n, int order, int rev) {
    STABLE_SORT(ss, n, sess_cmp, order);
    if (rev) REVERSE(ss, n);
}

static uint64_t sumu32(const uint32_t *a, int n) { uint64_t s = 0; for (int i = 0; i < n; i++) s += a[i]; return s; }
/* sortSessionsMO: sorts an array of Session* (pointers). data selects L/C. */
static int g_mo_data = 0, g_show = 28;
static int mo_cmp(const Session *const *pa, const Session *const *pb, int order) {
    const Session *a = *pa, *b = *pb;
    const uint32_t *sa = g_mo_data ? a->statsC : a->statsL;
    const uint32_t *sb = g_mo_data ? b->statsC : b->statsL;
    if (order == 2) return strcmp(a->sortip, b->sortip);
    if (order == 3) return strcmp(a->info, b->info);
    if (order >= 100 && order < 150) { int i = order - 100; uint32_t va = i < g_show ? sa[i] : 0, vb = i < g_show ? sb[i] : 0; return cmp_u(vb, va); }
    if (order == 150) return cmp_u(sumu32(sb, g_show), sumu32(sa, g_show));
    return strcmp(a->host, b->host);
}
void sort_sessions_mo(Session **ss, int n, int order, int rev, int data) {
    g_mo_data = data; g_show = 28;
    for (int i = 1; i < n; i++) {
        Session *key = ss[i]; int j = i - 1;
        while (j >= 0 && mo_cmp((const Session *const *)&ss[j], (const Session *const *)&key, order) > 0) { ss[j+1] = ss[j]; j--; }
        ss[j+1] = key;
    }
    if (rev) REVERSE(ss, n);
}

static int op_cmp(const OPattern *a, const OPattern *b, int order) {
    switch (order) {
    case 4: return cmp_i(a->priority, b->priority);
    case 5: return strcmp(a->sclassname, b->sclassname);
    default: return strcmp(a->globname, b->globname);
    }
}
void sort_opatterns(OPattern *op, int n, int order, int rev) {
    STABLE_SORT(op, n, op_cmp, order);
    if (rev) REVERSE(op, n);
}

static int of_cmp(const OpenFile *a, const OpenFile *b, int order) {
    switch (order) {
    case 2: return strcmp(a->host, b->host);
    case 5: return cmp_u(a->inode, b->inode);
    default: return cmp_u(a->sessionid, b->sessionid);
    }
}
void sort_openfiles(OpenFile *of, int n, int order, int rev) {
    STABLE_SORT(of, n, of_cmp, order);
    if (rev) REVERSE(of, n);
}

static int al_cmp(const AcquiredLock *a, const AcquiredLock *b, int order) {
    switch (order) {
    case 2: return cmp_u(a->sessionid, b->sessionid);
    case 3: return strcmp(a->host, b->host);
    default: return cmp_u(a->inode, b->inode);
    }
}
void sort_acquiredlocks(AcquiredLock *al, int n, int order, int rev) {
    STABLE_SORT(al, n, al_cmp, order);
    if (rev) REVERSE(al, n);
}

static int qu_cmp(const Quota *a, const Quota *b, int order) {
    (void)order; return strcmp(a->path, b->path);
}
void sort_quotas(Quota *qu, int n, int order, int rev) {
    STABLE_SORT(qu, n, qu_cmp, order);
    if (rev) REVERSE(qu, n);
}

static int sc_cmp(const StorageClass *a, const StorageClass *b, int order) {
    switch (order) {
    case 1: return cmp_i(a->sclassid, b->sclassid);
    case 9: return cmp_u(a->files, b->files);
    case 10: return cmp_u(a->dirs, b->dirs);
    default: return strcmp(a->sclassname, b->sclassname);
    }
}
void sort_sclasses(StorageClass *sc, int n, int order, int rev) {
    STABLE_SORT(sc, n, sc_cmp, order);
    if (rev) REVERSE(sc, n);
}
