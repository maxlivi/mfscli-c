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

/* influx.c — port of influx.go (InfluxDB line-protocol exporter). */
#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>

/* round-half-up for non-negative values (avoids a libm dependency). */
static long long iround_pos(double x) { return (long long)(x + 0.5); }

typedef struct { char **v; int n, cap; } lines;
static void add(lines *L, const char *fmt, ...) {
    if (L->n == L->cap) { L->cap = L->cap ? L->cap * 2 : 32; L->v = realloc(L->v, L->cap * sizeof(char *)); }
    char buf[1024];
    va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    L->v[L->n++] = strdup(buf);
}

/* influxTag: escape space, comma, equals in a line-protocol tag value. */
static void influx_tag(const char *s, char *out, size_t sz) {
    size_t p = 0;
    for (; *s && p + 2 < sz; s++) {
        if (*s == ' ' || *s == ',' || *s == '=') out[p++] = '\\';
        out[p++] = *s;
    }
    out[p] = 0;
}

/* diskLabel: "10.0.3.1:5001:/mnt/disk1/" -> "disk1". */
static void disk_label(const char *path, char *out, size_t sz) {
    char p[256]; snprintf(p, sizeof p, "%s", path);
    size_t l = strlen(p);
    while (l > 0 && p[l-1] == '/') p[--l] = 0;
    char *slash = strrchr(p, '/');
    snprintf(out, sz, "%s", slash ? slash + 1 : p);
}

static int has_label(const char *labelstr, const char *l) {
    char dup[64]; snprintf(dup, sizeof dup, "%s", labelstr);
    char *save = NULL;
    for (char *f = strtok_r(dup, ", ", &save); f; f = strtok_r(NULL, ", ", &save))
        if (!strcmp(f, l)) return 1;
    return 0;
}

/* chartScaled (influx.go): latest cc chart sample * 1000, rounded. */
static int chart_scaled(const ChunkServer *cs, const char *name) {
    int no, mode;
    if (!chart_cc_def(name, &no, &mode)) return 0;
    uint64_t v;
    if (!chart_fetch_one(cs->strip, cs->port, no, &v) || v == ~(uint64_t)0) return 0;
    return (int)iround_pos(chart_value_number(v, mode, 60) * 1000.0);
}

char **build_influx(Cluster *cl, DataProvider *dp, int *nout) {
    (void)cl;
    lines L = {0};

    ClusterInfo *ci = dp_get_clusterinfo(dp);
    if (ci && ci->lastsuccessfulstore > 0) {
        char ts[64]; time_t tt = ci->lastsuccessfulstore; struct tm tm; localtime_r(&tt, &tm);
        strftime(ts, sizeof ts, "%d %b %H:%M:%S %Z", &tm);
        add(&L, "moosefs,metric=last_metadata_sync lstupdt=\"%s\"", ts);
    }

    uint64_t sum[8];
    if (dp_get_matrix_summary(dp, sum) == 0) {
        add(&L, "moosefs,metric=chunk_missing missing=%llui", (unsigned long long)sum[MX_COL_MISSING]);
        add(&L, "moosefs,metric=chunks_endangered endangered=%llui", (unsigned long long)sum[MX_COL_ENDANGERED]);
        add(&L, "moosefs,metric=chunks_under_goal undergoal=%llui", (unsigned long long)sum[MX_COL_UNDERGOAL]);
        add(&L, "moosefs,metric=chunks_stable stable=%llui", (unsigned long long)sum[MX_COL_STABLE]);
        add(&L, "moosefs,metric=chunk_deletion deletion=%llui", (unsigned long long)sum[MX_COL_DELETEPENDING]);
        add(&L, "moosefs,metric=chunks_removed removed=%llui", (unsigned long long)sum[MX_COL_DELETEREADY]);
    }

    HDD **hdds = NULL, **scan = NULL; int nh = 0, ns = 0;
    if (dp_get_hdds(dp, "ALL", &hdds, &nh, &scan, &ns) == 0) {
        for (int i = 0; i < nh + ns; i++) {
            HDD *h = i < nh ? hdds[i] : scan[i - nh];
            char disk[256]; disk_label(h->hddpath, disk, sizeof disk);
            if (disk[0] == 0) continue;
            char tag[512]; influx_tag(disk, tag, sizeof tag);
            char status[256]; hdd_status_str(h, status, sizeof status);
            add(&L, "moosefs,metric=disks,disk=%s status=\"%s\"", tag, status);
            if (hdd_is_valid(h) && h->total > 0) {
                int usage = (int)iround_pos((double)h->used * 100.0 / (double)h->total);
                add(&L, "moosefs,metric=disks,disk=%s usage=%di", tag, usage);
            }
        }
        for (int i = 0; i < nh; i++) free(hdds[i]);
        for (int i = 0; i < ns; i++) free(scan[i]);
        free(hdds); free(scan);
    }

    int ncs = 0;
    ChunkServer *css = dp_get_chunkservers(dp, &ncs);
    if (css && ncs > 0) {
        /* rank by port (stable) */
        ChunkServer **sorted = malloc(ncs * sizeof(ChunkServer *));
        for (int i = 0; i < ncs; i++) sorted[i] = &css[i];
        for (int i = 1; i < ncs; i++) { ChunkServer *k = sorted[i]; int j = i - 1;
            while (j >= 0 && sorted[j]->port > k->port) { sorted[j+1] = sorted[j]; j--; } sorted[j+1] = k; }
        for (int i = 0; i < ncs; i++) {
            ChunkServer *cs = sorted[i];
            int idx = i + 1, byter = 0, bytew = 0, repl = 0;
            if (cs_is_connected(cs)) {
                byter = chart_scaled(cs, "hdrbytesr");
                bytew = chart_scaled(cs, "hdrbytesw");
                repl  = chart_scaled(cs, "csrepin");
            }
            add(&L, "moosefs,metric=chunk_srv,chunk=%d byter=%di", idx, byter);
            add(&L, "moosefs,metric=chunk_srv,chunk=%d bytew=%di", idx, bytew);
            add(&L, "moosefs,metric=chunk_srv,chunk=%d replicas=%di", idx, repl);
        }
        free(sorted);
        uint32_t nvme = 0;
        for (int i = 0; i < ncs; i++) if (has_label(css[i].labelstr, "N")) nvme += css[i].chunks;
        add(&L, "moosefs,metric=chunks,chunks=nvme nvmechunks=%u", nvme);
    }

    int nsc = 0;
    StorageClass *scs = dp_get_sclasses(dp, &nsc);
    for (int i = 0; i < nsc; i++) {
        const char *nm = scs[i].sclassname;
        if (nm[0] == 0 || nm[0] == '-' || (nm[0] >= '0' && nm[0] <= '9')) continue;
        char tag[512]; influx_tag(nm, tag, sizeof tag);
        add(&L, "moosefs,metric=classes,class=%s cfiles=%ui", tag, scs[i].files);
    }

    *nout = L.n;
    return L.v;
}
