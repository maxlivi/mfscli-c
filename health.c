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

/* health.c — port of health.go (assessHealth, sectionHE, --check verdict). */
#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

const char *health_level_str(int l) {
    switch (l) { case hCRIT: return "CRITICAL"; case hWARN: return "WARNING"; default: return "OK"; }
}
const char *health_level_color(int l) {
    switch (l) { case hCRIT: return "1"; case hWARN: return "3"; default: return "4"; }
}

typedef struct { HealthIssue *v; int n, cap; } ilist;
static void il_add(ilist *l, int *worst, int level, const char *fmt, ...) {
    if (l->n == l->cap) { l->cap = l->cap ? l->cap * 2 : 16; l->v = realloc(l->v, l->cap * sizeof(HealthIssue)); }
    l->v[l->n].level = level;
    va_list ap; va_start(ap, fmt);
    vsnprintf(l->v[l->n].msg, sizeof l->v[l->n].msg, fmt, ap);
    va_end(ap);
    l->n++;
    if (level > *worst) *worst = level;
}

int assess_health(DataProvider *dp, Cluster *cl, HealthIssue **issues, int *nout) {
    int worst = hOK;
    ilist L = {0};

    if (!cl->leaderfound) {
        if (cluster_anyfound(cl)) il_add(&L, &worst, hCRIT, "no leading master server (cluster has no writable leader)");
        else il_add(&L, &worst, hCRIT, "no master servers reachable");
        *issues = L.v; *nout = L.n; return worst;
    }

    uint64_t sum[8];
    if (dp_get_matrix_summary(dp, sum) == 0) {
        if (sum[MX_COL_MISSING] > 0)    il_add(&L, &worst, hCRIT, "%llu missing chunk(s)", (unsigned long long)sum[MX_COL_MISSING]);
        if (sum[MX_COL_ENDANGERED] > 0) il_add(&L, &worst, hWARN, "%llu endangered chunk(s) (only one copy left)", (unsigned long long)sum[MX_COL_ENDANGERED]);
        if (sum[MX_COL_UNDERGOAL] > 0)  il_add(&L, &worst, hWARN, "%llu undergoal chunk(s)", (unsigned long long)sum[MX_COL_UNDERGOAL]);
    }

    ChunkServer **conn = NULL, **disc = NULL; int nc = 0, nd = 0;
    if (dp_get_chunkservers_by_state(dp, &conn, &nc, &disc, &nd) == 0) {
        if (nd > 0) il_add(&L, &worst, hCRIT, "%d chunkserver(s) disconnected", nd);
        MasterConn *master = cluster_master(cl);
        for (int i = 0; i < nc; i++) {
            ChunkServer *cs = conn[i];
            if (cs->total > 0) {
                double r = (double)cs->used / (double)cs->total;
                if (r >= 0.95)      il_add(&L, &worst, hCRIT, "chunkserver %s:%d is %.1f%% full", cs->strip, cs->port, r * 100);
                else if (r >= 0.90) il_add(&L, &worst, hWARN, "chunkserver %s:%d is %.1f%% full", cs->strip, cs->port, r * 100);
            }
            if (master && ver_cmp(cs->version, master->version) < 0)
                il_add(&L, &worst, hWARN, "chunkserver %s:%d runs older version %s (master %d.%d.%d) - upgrade",
                       cs->strip, cs->port, cs->strver, master->version.x, master->version.y, master->version.z);
        }
        free(conn); free(disc);
    }

    HDD **hdds = NULL, **scan = NULL; int nh = 0, ns = 0;
    if (dp_get_hdds(dp, "ALL", &hdds, &nh, &scan, &ns) == 0) {
        for (int i = 0; i < nh + ns; i++) {
            HDD *h = i < nh ? hdds[i] : scan[i - nh];
            if (h->flags & (CS_HDD_DAMAGED | CS_HDD_INVALID))
                il_add(&L, &worst, hCRIT, "disk %s is damaged/invalid", h->ippath);
            else if (hdd_is_valid(h) && hdd_has_errors(h))
                il_add(&L, &worst, hWARN, "disk %s reported errors", h->ippath);
        }
        for (int i = 0; i < nh; i++) free(hdds[i]);
        for (int i = 0; i < ns; i++) free(scan[i]);
        free(hdds); free(scan);
    }

    int n = 0;
    MasterServer **ms = cluster_get_masterservers(cl, 0, 0, &n);
    for (int i = 0; i < n; i++)
        if (ms[i]->workingstate == STATE_FOLLOWER && ms[i]->sync == 0)
            il_add(&L, &worst, hWARN, "follower master %s is desynced", ms[i]->strip);
    free(ms);

    /* stable sort: criticals first (insertion sort preserves order for equal) */
    for (int i = 1; i < L.n; i++) {
        HealthIssue key = L.v[i];
        int j = i - 1;
        while (j >= 0 && L.v[j].level < key.level) { L.v[j + 1] = L.v[j]; j--; }
        L.v[j + 1] = key;
    }

    *issues = L.v; *nout = L.n;
    return worst;
}

/* runCheck (health.go): one status line + Nagios-style exit code. */
int run_check(const char *host, int port, int donotresolve) {
    Cluster *cl = cluster_new(host, port, donotresolve);
    if (!cluster_anyfound(cl)) {
        printf("CRITICAL: %s\n", cl->errormsg);
        cluster_free(cl);
        return hCRIT;
    }
    DataProvider *dp = dp_new(cl, donotresolve);
    HealthIssue *issues = NULL; int n = 0;
    int level = assess_health(dp, cl, &issues, &n);
    int rc;
    if (level == hOK) {
        ClusterInfo *ci = dp_get_clusterinfo(dp);
        if (ci) printf("OK: cluster healthy (%u chunks, %u fs objects)\n", ci->chunks, ci->nodes);
        else printf("OK: cluster healthy\n");
        rc = hOK;
    } else {
        char msg[4096]; size_t pos = 0; msg[0] = 0;
        for (int i = 0; i < n; i++) {
            int w = snprintf(msg + pos, sizeof msg - pos, "%s%s", i ? "; " : "", issues[i].msg);
            if (w < 0) break;
            pos += (size_t)w;
            if (pos >= sizeof msg) break;
        }
        printf("%s: %s\n", health_level_str(level), msg);
        rc = level;
    }
    free(issues);
    dp_free(dp);
    cluster_free(cl);
    return rc;
}

void section_HE(DataProvider *dp, Cluster *cl) {
    HealthIssue *issues = NULL; int n = 0;
    int level = assess_health(dp, cl, &issues, &n);
    Table *t = table_new(g_ttymode ? "Cluster health" : "cluster health", 2, "");
    if (g_ttymode)
        table_header(t, 2, (cell[]){ c1("severity"), c1("status") });
    if (n == 0) {
        table_append(t, 2, (cell[]){ ca("OK", health_level_color(hOK)), c1("cluster healthy") });
    } else {
        for (int i = 0; i < n; i++)
            table_append(t, 2, (cell[]){ ca(health_level_str(issues[i].level), health_level_color(issues[i].level)),
                                         c1(issues[i].msg) });
        table_append(t, 1, (cell[]){ cspan("---", "", 2) });
        table_append(t, 2, (cell[]){ ca("OVERALL", health_level_color(level)),
                                     ca(health_level_str(level), health_level_color(level)) });
    }
    table_print(t);
    free(issues);
}
