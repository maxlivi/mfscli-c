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

/* charts.c — port of charts.go (MC/CC chart data) + -C commands. */
#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "MFSCommunication.h"

typedef struct { const char *name; int no, mode; const char *desc; } ChartEntry;

static const ChartEntry mc_list[] = {
    {"ucpu",0,0,"User cpu usage"},{"scpu",1,0,"System cpu usage"},
    {"delete",2,1,"Number of chunk deletion attempts"},{"replicate",3,1,"Number of chunk replication attempts"},
    {"statfs",4,1,"Number of statfs operations"},{"getattr",5,1,"Number of getattr operations"},
    {"setattr",6,1,"Number of setattr operations"},{"lookup",7,1,"Number of lookup operations"},
    {"mkdir",8,1,"Number of mkdir operations"},{"rmdir",9,1,"Number of rmdir operations"},
    {"symlink",10,1,"Number of symlink operations"},{"readlink",11,1,"Number of readlink operations"},
    {"mknod",12,1,"Number of mknod operations"},{"unlink",13,1,"Number of unlink operations"},
    {"rename",14,1,"Number of rename operations"},{"link",15,1,"Number of link operations"},
    {"readdir",16,1,"Number of readdir operations"},{"open",17,1,"Number of open operations"},
    {"read_chunk",18,1,"Number of chunk_read operations"},{"write_chunk",19,1,"Number of chunk_write operations"},
    {"memoryrss",20,2,"Resident memory usage"},{"prcvd",21,1,"Packets received by master"},
    {"psent",22,1,"Packets sent by master"},{"brcvd",23,5,"Bytes received by master"},
    {"bsent",24,5,"Bytes sent by master"},{"memoryvirt",25,2,"Virtual memory usage"},
    {"usedspace",26,2,"RAW disk space usage"},{"totalspace",27,2,"RAW disk space connected"},
    {"create",28,1,"Number of chunk creation attempts"},{"change",29,1,"Number of chunk internal operation attempts"},
    {"delete_ok",30,1,"Number of successful chunk deletions"},{"delete_err",31,1,"Number of unsuccessful chunk deletions"},
    {"replicate_ok",32,1,"Number of successful chunk replications"},{"replicate_err",33,1,"Number of unsuccessful chunk replications"},
    {"create_ok",34,1,"Number of successful chunk creations"},{"create_err",35,1,"Number of unsuccessful chunk creations"},
    {"change_ok",36,1,"Number of successful chunk internal operations"},{"change_err",37,1,"Number of unsuccessful chunk internal operations"},
    {"split_ok",38,1,"Number of successful chunk split operations"},{"split_err",39,1,"Number of unsuccessful chunk split operations"},
    {"fileobjects",40,6,"Number of file object"},{"metaobjects",41,6,"Number of non-file objects (directories,symlinks,etc.)"},
    {"chunksec8",42,6,"Total number of chunks stored in EC8 format"},{"chunksec4",43,6,"Total number of chunks stored in EC4 format"},
    {"chunkscopy",44,6,"Total number of chunks stored in COPY format"},{"chregdanger",45,6,"Number of endangered chunks (mark for removal excluded)"},
    {"chregunder",46,6,"Number of undergoal chunks (mark for removal excluded)"},{"challdanger",47,6,"Number of endangered chunks (mark for removal included)"},
    {"challunder",48,6,"Number of undergoal chunks (mark for removal included)"},{"bytesread",49,5,"Traffic from cluster (data + overhead), bytes per second"},
    {"byteswrite",50,5,"Traffic to cluster (data + overhead), bytes per second"},{"read",51,1,"Number of read operations"},
    {"write",52,1,"Number of write operations"},{"fsync",53,1,"Number of fsync operations"},
    {"lock",54,1,"Number of lock operations"},{"snapshot",55,1,"Number of snapshot operations"},
    {"truncate",56,1,"Number of truncate operations"},{"getxattr",57,1,"Number of getxattr operations"},
    {"setxattr",58,1,"Number of setxattr operations"},{"getfacl",59,1,"Number of getfacl operations"},
    {"setfacl",60,1,"Number of setfacl operations"},{"createobj",61,1,"Number of create operations"},
    {"meta",62,1,"Number of extra metadata operations (sclass,trashretention,eattr etc.)"},
    {"servers",64,6,"Number of all registered chunk servers (both connected and disconnected)"},
    {"mdservers",65,6,"Number of disconnected chunk servers that are in maintenance mode"},
    {"dservers",66,6,"Number of disconnected chunk servers that are not in maintenance mode"},
    {"udiff",67,8,"Difference in space usage percent between the most and least used chunk server"},
    {"mountbytrcvd",68,5,"Traffic from cluster (data only), bytes per second"},
    {"mountbytsent",69,5,"Traffic to cluster (data only), bytes per second"},
    {"cpu",100,0,"Cpu usage (total sys+user)"},
};
static const ChartEntry cc_list[] = {
    {"ucpu",0,0,"User cpu usage"},{"scpu",1,0,"System cpu usage"},
    {"masterin",2,5,"Data received from master"},{"masterout",3,5,"Data sent to master"},
    {"csrepin",4,5,"Data received by replicator"},{"csrepout",5,5,"Data sent by replicator"},
    {"csservin",6,5,"Data received by csserv"},{"csservout",7,5,"Data sent by csserv"},
    {"hdrbytesr",8,5,"Bytes read (headers)"},{"hdrbytesw",9,5,"Bytes written (headers)"},
    {"hdrllopr",10,1,"Low level reads (headers)"},{"hdrllopw",11,1,"Low level writes (headers)"},
    {"databytesr",12,5,"Bytes read (data)"},{"databytesw",13,5,"Bytes written (data)"},
    {"datallopr",14,1,"Low level reads (data)"},{"datallopw",15,1,"Low level writes (data)"},
    {"hlopr",16,1,"High level reads"},{"hlopw",17,1,"High level writes"},
    {"rtime",18,4,"Read time"},{"wtime",19,4,"Write time"},
    {"repl",20,1,"Replicate chunk ops"},{"create",21,1,"Create chunk ops"},
    {"delete",22,1,"Delete chunk ops"},{"version",23,1,"Set version ops"},
    {"duplicate",24,1,"Duplicate ops"},{"truncate",25,1,"Truncate ops"},
    {"duptrunc",26,1,"Duptrunc (duplicate+truncate) ops"},{"test",27,1,"Test chunk ops"},
    {"load",28,3,"Server load (max operations waiting in queue)"},{"memoryrss",29,2,"Resident memory usage"},
    {"memoryvirt",30,2,"Virtual memory usage"},{"movels",31,1,"Low speed move ops"},
    {"movehs",32,1,"High speed move ops"},{"change",33,1,"Chunk internal operations (duplicate,truncate,etc.)"},
    {"split",34,1,"Split ops"},
    {"usedspace",35,2,"Used HDD space in bytes (mark for removal excluded)"},
    {"totalspace",36,2,"Total HDD space in bytes (mark for removal excluded)"},
    {"chunkcount",37,6,"Number of stored chunks (mark for removal excluded)"},
    {"tdusedspace",38,2,"Used HDD space in bytes on disks marked for removal"},
    {"tdtotalspace",39,2,"Total HDD space in bytes on disks marked for removal"},
    {"tdchunkcount",40,6,"Number of chunks stored on disks marked for removal"},
    {"copychunks",41,6,"Number of stored chunks (all disks)"},
    {"ec4chunks",42,6,"Number of stored chunk parts in EC4 format (all disks)"},
    {"ec8chunks",43,6,"Number of stored chunk parts in EC8 format (all disks)"},
    {"hddok",44,6,"Number of valid folders (hard drives)"},
    {"hddmfr",45,6,"Number of folders (hard drives) that are marked for removal"},
    {"hdddmg",46,6,"Number of folders (hard drives) that are marked as damaged"},
    {"udiff",47,8,"Difference in usage percent between the most and least used disk"},
    {"cpu",100,0,"Cpu usage (total sys+user)"},
};

/* resolve abbreviations to canonical names (charts.go *ChartsAbr). */
static const char *resolve_abbrev(int which, const char *x) {
    if (!strcmp(x,"memrss")||!strcmp(x,"rmem")||!strcmp(x,"mem")) return "memoryrss";
    if (!strcmp(x,"memvirt")||!strcmp(x,"vmem")) return "memoryvirt";
    if (which == 0) {
        if (!strcmp(x,"del")) return "delete";
        if (!strcmp(x,"rep")||!strcmp(x,"repl")) return "replicate";
    }
    return x;
}

static const ChartEntry *chart_find(int which, const char *x) {
    const ChartEntry *list = which == 0 ? mc_list : cc_list;
    int n = which == 0 ? (int)(sizeof mc_list / sizeof mc_list[0]) : (int)(sizeof cc_list / sizeof cc_list[0]);
    const char *name = resolve_abbrev(which, x);
    for (int i = 0; i < n; i++) if (!strcmp(list[i].name, name)) return &list[i];
    return NULL;
}

int parse_chart_spec(const char *val, int which, int default_port,
                     ChartReq **out, int *nout, char *err, size_t errsz) {
    const ChartEntry *list = which == 0 ? mc_list : cc_list;
    int ln = which == 0 ? (int)(sizeof mc_list / sizeof mc_list[0]) : (int)(sizeof cc_list / sizeof cc_list[0]);
    ChartReq *reqs = *out; int n = *nout, cap = n;
    char *dup = strdup(val);
    char *save = NULL;
    for (char *raw = strtok_r(dup, ",", &save); raw; raw = strtok_r(NULL, ",", &save)) {
        while (*raw == ' ' || *raw == '\t') raw++;
        char *end = raw + strlen(raw);
        while (end > raw && (end[-1] == ' ' || end[-1] == '\t')) *--end = 0;
        char host[300] = ""; int port = 0;
        char x[300];
        /* split on ':' */
        char tmp[300]; snprintf(tmp, sizeof tmp, "%s", raw);
        int colons = 0; for (char *p = tmp; *p; p++) if (*p == ':') colons++;
        if (colons == 1) { char *c = strchr(tmp, ':'); *c = 0; snprintf(host, sizeof host, "%s", tmp); port = default_port; snprintf(x, sizeof x, "%s", c + 1); }
        else if (colons == 2) { char *c1p = strchr(tmp, ':'); char *c2 = strchr(c1p + 1, ':'); *c1p = 0; *c2 = 0; snprintf(host, sizeof host, "%s", tmp); port = atoi(c1p + 1); snprintf(x, sizeof x, "%s", c2 + 1); }
        else if (colons == 0) { snprintf(x, sizeof x, "%s", tmp); }
        else { snprintf(err, errsz, "wrong chart definition: %s", raw); free(dup); return -1; }

        int rawmode = 0;
        char *xp = x;
        if (xp[0] == '+') { rawmode = 1; xp++; }
        if (!strcmp(xp, "all")) {
            for (int i = 0; i < ln; i++) if (list[i].no < 100) {
                if (n == cap) { cap = cap ? cap * 2 : 16; reqs = realloc(reqs, cap * sizeof(ChartReq)); }
                ChartReq *r = &reqs[n++]; memset(r, 0, sizeof *r);
                snprintf(r->host, sizeof r->host, "%s", host); r->port = port;
                r->no = list[i].no; r->mode = list[i].mode; r->desc = list[i].desc;
                snprintf(r->name, sizeof r->name, "%s", list[i].name); r->raw = rawmode;
            }
        } else {
            const ChartEntry *cd = chart_find(which, xp);
            if (!cd) { snprintf(err, errsz, "unknown chart name: %s", xp); free(dup); *out = reqs; *nout = n; return -1; }
            if (n == cap) { cap = cap ? cap * 2 : 16; reqs = realloc(reqs, cap * sizeof(ChartReq)); }
            ChartReq *r = &reqs[n++]; memset(r, 0, sizeof *r);
            snprintf(r->host, sizeof r->host, "%s", host); r->port = port;
            r->no = cd->no; r->mode = cd->mode; r->desc = cd->desc;
            snprintf(r->name, sizeof r->name, "%s", xp); r->raw = rawmode;
        }
    }
    free(dup);
    *out = reqs; *nout = n;
    return 0;
}

/* public helpers for the influx exporter / gui */
double chart_value_number(uint64_t data, int mode, int step) {
    switch (mode) {
    case 0: return (double)data / (10000.0 * step);
    case 1: return (double)data / step;
    case 2: case 6: return (double)data;
    case 3: return (double)data;
    case 4: return (double)data / step / 1000000000.0;
    case 5: return (double)data / step / (1024.0 * 1024.0);
    case 7: return (double)data;
    case 8: return (double)data / 1000.0;
    default: return (double)data;
    }
}
int chart_cc_def(const char *name, int *no, int *mode) {
    const ChartEntry *e = chart_find(1, name);
    if (!e) return 0;
    *no = e->no; *mode = e->mode; return 1;
}

/* fetch one uint64 series (charts.go fetchChartSeries). */
/* fetch a single latest sample for host:port chart no (influx). returns ok. */
int chart_fetch_one(const char *host, int port, int no, uint64_t *out);

static int fetch_series(MasterConn *master, const char *host, int port, int x, int chrange,
                        int count, uint32_t *ts_out, uint64_t **vals_out, int *nvals) {
    uint8_t buf[8];
    uint32_t req = (uint32_t)(x * 10 + chrange);
    buf[0]=req>>24; buf[1]=req>>16; buf[2]=req>>8; buf[3]=req;
    buf[4]=count>>24; buf[5]=count>>16; buf[6]=count>>8; buf[7]=count;
    uint8_t *data; uint32_t len = 0; int bad = 0;
    MasterConn *conn = NULL;
    if (host[0] == 0) { if (!master) return 0; data = mfs_command(master, CLTOAN_CHART_DATA, ANTOCL_CHART_DATA, buf, 8, &len, &bad); }
    else { conn = mfs_open(host, port); if (!conn) return 0; data = mfs_command(conn, CLTOAN_CHART_DATA, ANTOCL_CHART_DATA, buf, 8, &len, &bad); }
    if (conn) mfs_close(conn);
    if (!data || len < 8) { free(data); return 0; }
    uint32_t ts = ((uint32_t)data[0]<<24)|((uint32_t)data[1]<<16)|((uint32_t)data[2]<<8)|data[3];
    int e = (int)(((uint32_t)data[4]<<24)|((uint32_t)data[5]<<16)|((uint32_t)data[6]<<8)|data[7]);
    if (e * 8 + 8 != (int)len) { free(data); return 0; }
    uint64_t *vals = malloc((e ? e : 1) * sizeof(uint64_t));
    for (int i = 0; i < e; i++) {
        int o = 8 + i * 8;
        vals[i] = ((uint64_t)data[o]<<56)|((uint64_t)data[o+1]<<48)|((uint64_t)data[o+2]<<40)|((uint64_t)data[o+3]<<32)
                | ((uint64_t)data[o+4]<<24)|((uint64_t)data[o+5]<<16)|((uint64_t)data[o+6]<<8)|data[o+7];
    }
    free(data);
    *ts_out = ts; *vals_out = vals; *nvals = e;
    return 1;
}

static void fmt_chart_value(uint64_t data, int has, int mode, int raw, int step, char *out, size_t sz) {
    if (!has) { snprintf(out, sz, "-"); return; }
    switch (mode) {
    case 0: { double cpu = (double)data / (10000.0 * step); snprintf(out, sz, raw ? "%.8f%%" : "%.2f%%", cpu); break; }
    case 1: if (raw) snprintf(out, sz, "%llu", (unsigned long long)data); else snprintf(out, sz, "%.3f ops/s", (double)data / step); break;
    case 2: if (raw) snprintf(out, sz, "%llu", (unsigned long long)data); else humanize_number((int64_t)data, " ", "B", out, sz); break;
    case 3: snprintf(out, sz, "%llu ops", (unsigned long long)data); break;
    case 4: if (raw) snprintf(out, sz, "%llu", (unsigned long long)data); else snprintf(out, sz, "%.4g", (double)data / step / 1000000000.0); break;
    case 5: if (raw) snprintf(out, sz, "%llu", (unsigned long long)data); else snprintf(out, sz, "%.3fMB/s", (double)data / step / (1024.0*1024.0)); break;
    case 6: snprintf(out, sz, "%llu", (unsigned long long)data); break;
    case 7: snprintf(out, sz, "%llus", (unsigned long long)data); break;
    case 8: { double diff = (double)data / 1000.0; snprintf(out, sz, raw ? "%.8f%%" : "%.2f%%", diff); break; }
    default: snprintf(out, sz, "%llu", (unsigned long long)data); break;
    }
}

/* series key + result table (small, linear) */
typedef struct { char host[256]; int port, x; uint64_t *vals; int n; int ok; } Series;

static Series *series_find(Series *s, int ns, const char *host, int port, int x) {
    for (int i = 0; i < ns; i++) if (s[i].port == port && s[i].x == x && !strcmp(s[i].host, host)) return &s[i];
    return NULL;
}

static void render_charts(const char *title, ChartReq *chdata, int nch, MasterConn *master, int chrange, int count) {
    if (chrange < 0 || chrange > 3) chrange = 0;
    if (count < 0 || count > 4095) count = 4095;
    int step = (int[]){60,360,1800,86400}[chrange];

    /* collect unique series */
    Series *series = malloc(sizeof(Series) * (nch * 2 + 1));
    int ns = 0;
    #define ADDS(h,p,xx) do { if (!series_find(series, ns, h, p, xx)) { Series *k=&series[ns++]; snprintf(k->host,sizeof k->host,"%s",h); k->port=p; k->x=xx; k->vals=NULL; k->n=0; k->ok=0; } } while (0)
    for (int i = 0; i < nch; i++) {
        if (chdata[i].no == 100) { ADDS(chdata[i].host, chdata[i].port, 0); ADDS(chdata[i].host, chdata[i].port, 1); }
        else ADDS(chdata[i].host, chdata[i].port, chdata[i].no);
    }
    #undef ADDS
    /* stable sort by host,port,x */
    for (int i = 1; i < ns; i++) { Series key = series[i]; int j = i - 1;
        while (j >= 0 && (strcmp(series[j].host,key.host)>0 || (!strcmp(series[j].host,key.host) && (series[j].port>key.port || (series[j].port==key.port && series[j].x>key.x))))) { series[j+1]=series[j]; j--; }
        series[j+1]=key; }

    uint32_t timestamp = 0; int entries = 0;
    for (int gpass = 1; gpass <= 2; gpass++) {
        timestamp = 0; entries = 0; int repeat = 0;
        for (int i = 0; i < ns; i++) { free(series[i].vals); series[i].vals = NULL; series[i].ok = 0; }
        for (int i = 0; i < ns; i++) {
            uint32_t ts; uint64_t *vals; int nv;
            if (fetch_series(master, series[i].host, series[i].port, series[i].x, chrange, count, &ts, &vals, &nv)
                && (entries == 0 || entries == nv)) {
                entries = nv;
                if (timestamp == 0 || timestamp == ts || gpass == 2) { timestamp = ts; series[i].vals = vals; series[i].n = nv; series[i].ok = 1; }
                else { free(vals); repeat = 1; break; }
            } else { series[i].vals = NULL; series[i].ok = 0; }
        }
        if (!repeat) break;
    }

    Table *t;
    if (g_ttymode) {
        t = table_new(title, nch + 1, "r");
        cell *hdr = malloc((nch + 1) * sizeof(cell));
        hdr[0] = c1("host/port ->");
        char (*hb)[300] = malloc(sizeof(*hb) * nch);
        for (int i = 0; i < nch; i++) { if (chdata[i].host[0] == 0) hdr[i+1] = c1("leader"); else { snprintf(hb[i], sizeof hb[i], "%s:%d", chdata[i].host, chdata[i].port); hdr[i+1] = c1(hb[i]); } }
        table_header(t, nch + 1, hdr);
        free(hdr); free(hb);
        table_header(t, 1, (cell[]){ cspan("---", "", nch + 1) });
        cell *h2 = malloc((nch + 1) * sizeof(cell));
        char (*db)[300] = malloc(sizeof(*db) * nch);
        h2[0] = c1("Time");
        for (int i = 0; i < nch; i++) {
            if (chdata[i].raw) {
                if (chdata[i].no == 0 || chdata[i].no == 1 || chdata[i].no == 100) snprintf(db[i], sizeof db[i], "%s (+)", chdata[i].desc);
                else snprintf(db[i], sizeof db[i], "%s (raw)", chdata[i].desc);
                h2[i+1] = c1(db[i]);
            } else h2[i+1] = c1(chdata[i].desc);
        }
        table_header(t, nch + 1, h2);
        free(h2); free(db);
    } else {
        char lower[64]; snprintf(lower, sizeof lower, "%s", title);
        for (char *p = lower; *p; p++) if (*p >= 'A' && *p <= 'Z') *p += 32;
        t = table_new(lower, nch + 1, "");
    }

    const uint64_t nodata = ~(uint64_t)0;
    for (int e = 0; e < entries; e++) {
        int64_t tsv = (int64_t)timestamp - (int64_t)step * e;
        cell *row = malloc((nch + 1) * sizeof(cell));
        char timebuf[32]; time_t tt = (time_t)tsv; struct tm tm; gmtime_r(&tt, &tm);
        strftime(timebuf, sizeof timebuf, "%Y-%m-%d %H:%M", &tm);
        row[0] = c1(timebuf);
        char (*vb)[40] = malloc(sizeof(*vb) * nch);
        for (int i = 0; i < nch; i++) {
            uint64_t val = 0; int has = 0;
            if (chdata[i].no == 100) {
                Series *d1 = series_find(series, ns, chdata[i].host, chdata[i].port, 0);
                Series *d2 = series_find(series, ns, chdata[i].host, chdata[i].port, 1);
                if (d1 && d1->ok && d2 && d2->ok && e < d1->n && e < d2->n && d1->vals[e] < nodata && d2->vals[e] < nodata) { val = d1->vals[e] + d2->vals[e]; has = 1; }
            } else {
                Series *d = series_find(series, ns, chdata[i].host, chdata[i].port, chdata[i].no);
                if (d && d->ok && e < d->n && d->vals[e] < nodata) { val = d->vals[e]; has = 1; }
            }
            fmt_chart_value(val, has, chdata[i].mode, chdata[i].raw, step, vb[i], sizeof vb[i]);
            row[i+1] = c1(vb[i]);
        }
        table_append(t, nch + 1, row);
        free(row); free(vb);
    }
    table_print(t);
    for (int i = 0; i < ns; i++) free(series[i].vals);
    free(series);
}

void section_MC(DataProvider *dp, Cluster *cl, ChartReq *chdata, int n, int range, int count) {
    (void)dp;
    if (n == 0) return;
    render_charts("Master chart data", chdata, n, cluster_master(cl), range, count);
}

void section_CC(DataProvider *dp, ChartReq *chdata, int n, int range, int count) {
    if (n == 0) return;
    /* expand host-less entries to all chunkservers */
    ChartReq *expanded = NULL; int ne = 0, cap = 0;
    int ncs = 0;
    int undef = 0; for (int i = 0; i < n; i++) if (chdata[i].host[0] == 0) undef = 1;
    if (undef) {
        ChunkServer *css = dp_get_chunkservers(dp, &ncs);
        for (int c = 0; c < ncs; c++)
            for (int i = 0; i < n; i++) if (chdata[i].host[0] == 0) {
                if (ne == cap) { cap = cap ? cap * 2 : 16; expanded = realloc(expanded, cap * sizeof(ChartReq)); }
                ChartReq r = chdata[i]; snprintf(r.host, sizeof r.host, "%s", css[c].host); r.port = css[c].port; expanded[ne++] = r;
            }
    }
    for (int i = 0; i < n; i++) if (chdata[i].host[0] != 0) {
        if (ne == cap) { cap = cap ? cap * 2 : 16; expanded = realloc(expanded, cap * sizeof(ChartReq)); }
        expanded[ne++] = chdata[i];
    }
    if (ne == 0) { free(expanded); return; }
    render_charts("Chunkserver chart data", expanded, ne, NULL, range, count);
    free(expanded);
}

/* ---- -C commands (main.go runCliCommand) ---- */
static const char *status_str(uint8_t s) {
    switch (s) {
    case STATUS_OK_C: return "OK";
    case ERROR_NOTFOUND_C: return "not found";
    case ERROR_ACTIVE_C: return "still active (can't remove)";
    default: { static char b[24]; snprintf(b, sizeof b, "status %d", s); return b; }
    }
}

static void cs_command(Cluster *cl, const char *cmd, char **parts, int nparts, int code) {
    if (nparts < 3) { printf("bad command: %s\n", cmd); return; }
    int ip[4];
    if (sscanf(parts[1], "%d.%d.%d.%d", &ip[0], &ip[1], &ip[2], &ip[3]) != 4) { printf("bad ip: %s\n", parts[1]); return; }
    int port = atoi(parts[2]);
    uint8_t buf[7];
    buf[0] = (uint8_t)code;
    for (int k = 0; k < 4; k++) buf[1+k] = (uint8_t)ip[k];
    buf[5] = port >> 8; buf[6] = port;
    uint32_t len = 0; int bad = 0;
    uint8_t *data = mfs_command(cluster_master(cl), CLTOMA_CSSERV_COMMAND, MATOCL_CSSERV_COMMAND, buf, 7, &len, &bad);
    if (!data || len != 1) { printf("Command failed for chunkserver %s/%s\n", parts[1], parts[2]); free(data); return; }
    printf("Chunkserver %s/%s: %s\n", parts[1], parts[2], status_str(data[0]));
    free(data);
}

void run_cli_command(Cluster *cl, const char *cmd) {
    char *dup = strdup(cmd);
    char *parts[8]; int np = 0;
    char *save = NULL;
    for (char *p = strtok_r(dup, "/", &save); p && np < 8; p = strtok_r(NULL, "/", &save)) parts[np++] = p;
    if (np == 0) { free(dup); return; }
    const char *op = parts[0];
    if (!strcmp(op, "RC")) cs_command(cl, cmd, parts, np, MFS_CSSERV_COMMAND_REMOVE);
    else if (!strcmp(op, "BW")) cs_command(cl, cmd, parts, np, MFS_CSSERV_COMMAND_BACKTOWORK);
    else if (!strcmp(op, "M1")) cs_command(cl, cmd, parts, np, MFS_CSSERV_COMMAND_MAINTENANCEON);
    else if (!strcmp(op, "M0")) cs_command(cl, cmd, parts, np, MFS_CSSERV_COMMAND_MAINTENANCEOFF);
    else if (!strcmp(op, "RS")) {
        if (np < 2) { printf("bad command: %s\n", cmd); free(dup); return; }
        int sid = atoi(parts[1]);
        uint8_t buf[5]; buf[0] = MFS_SESSION_COMMAND_REMOVE;
        buf[1]=sid>>24; buf[2]=sid>>16; buf[3]=sid>>8; buf[4]=sid;
        uint32_t len = 0; int bad = 0;
        uint8_t *data = mfs_command(cluster_master(cl), CLTOMA_SESSION_COMMAND, MATOCL_SESSION_COMMAND, buf, 5, &len, &bad);
        if (!data || len != 1) { printf("Can't remove session %d\n", sid); free(data); free(dup); return; }
        printf("Session %d: %s\n", sid, status_str(data[0]));
        free(data);
    } else printf("unknown -C command: %s\n", op);
    free(dup);
}

int chart_fetch_one(const char *host, int port, int no, uint64_t *out) {
    uint32_t ts; uint64_t *vals; int nv;
    if (!fetch_series(NULL, host, port, no, 0, 1, &ts, &vals, &nv) || nv == 0) return 0;
    *out = vals[0];
    free(vals);
    return 1;
}

/* chart def lookup for the GUI: which 0=master 1=cs. returns 1 if found. */
int chart_def_lookup(int which, const char *name, int *no, int *mode, const char **desc) {
    const ChartEntry *e = chart_find(which, name);
    if (!e) return 0;
    *no = e->no; *mode = e->mode; if (desc) *desc = e->desc; return 1;
}
const char *chart_unit(int mode) {
    switch (mode) {
    case 0: case 8: return "%";
    case 1: return "ops/s";
    case 2: return "B";
    case 6: return "";
    case 3: return "ops";
    case 4: return "";   /* read/write time: scaled I/O-time figure, matches mfscgi (no unit) */
    case 5: return "MB/s";
    case 7: return "s";
    default: return "";
    }
}
int chart_fetch_series_pub(MasterConn *master, const char *host, int port, int no,
                           int chrange, int count, uint32_t *ts, uint64_t **vals, int *nv) {
    return fetch_series(master, host, port, no, chrange, count, ts, vals, nv);
}

/* print the "available ... charts columns" help blocks (main.go printHelp). */
void chart_print_help_columns(void) {
    printf("\n\tavailable master data charts columns (-SMC):\n");
    for (size_t i = 0; i < sizeof mc_list / sizeof mc_list[0]; i++) {
        const char *n = mc_list[i].name; char name[96];
        if (!strcmp(n, "delete")) snprintf(name, sizeof name, "%s,del", n);
        else if (!strcmp(n, "replicate")) snprintf(name, sizeof name, "%s,rep,repl", n);
        else if (!strcmp(n, "memoryrss")) snprintf(name, sizeof name, "%s,memrss,rmem,mem", n);
        else if (!strcmp(n, "memoryvirt")) snprintf(name, sizeof name, "%s,memvirt,vmem", n);
        else snprintf(name, sizeof name, "%s", n);
        printf("\t\t%s - %s\n", name, mc_list[i].desc);
    }
    printf("\t\tall - all of the above\n");
    printf("\n\tavailable chunkserver data charts columns (-SCC):\n");
    for (size_t i = 0; i < sizeof cc_list / sizeof cc_list[0]; i++) {
        const char *n = cc_list[i].name; char name[96];
        if (!strcmp(n, "memoryrss")) snprintf(name, sizeof name, "%s,memrss,rmem,mem", n);
        else if (!strcmp(n, "memoryvirt")) snprintf(name, sizeof name, "%s,memvirt,vmem", n);
        else snprintf(name, sizeof name, "%s", n);
        printf("\t\t%s - %s\n", name, cc_list[i].desc);
    }
    printf("\t\tall - all of the above\n");
}
