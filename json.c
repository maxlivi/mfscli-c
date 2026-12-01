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

/* json.c — port of json.go/json2.go (-j output).
 *
 * A small tagged-union JSON value model + a serializer that mirrors Go's
 * encoding/json.MarshalIndent(v, "", " "): object keys sorted alphabetically,
 * HTML escaping of <,>,& , shortest float formatting, null vs [] distinction.
 */
#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "MFSCommunication.h"

#define VERSION "4.59.2"   /* MooseFS release this tool tracks (header pill + -j); brand "mfscli-c" lives in the GUI header */

/* ---- JSON value ---- */
typedef enum { JNULL, JBOOL, JINT, JUINT, JDBL, JSTR, JARR, JOBJ } jtype;
typedef struct JV JV;
struct JV {
    jtype t;
    long long i; unsigned long long u; double d; int b;
    char *s;
    JV **items; char **keys; int n, cap;
};

static JV *jnew(jtype t) { JV *v = calloc(1, sizeof *v); v->t = t; return v; }
static JV *jnull(void) { return jnew(JNULL); }
static JV *jbool(int b) { JV *v = jnew(JBOOL); v->b = !!b; return v; }
static JV *jint(long long i) { JV *v = jnew(JINT); v->i = i; return v; }
static JV *juint(unsigned long long u) { JV *v = jnew(JUINT); v->u = u; return v; }
static JV *jdbl(double d) { JV *v = jnew(JDBL); v->d = d; return v; }
static JV *jstr(const char *s) { JV *v = jnew(JSTR); v->s = strdup(s ? s : ""); return v; }
static JV *jarr(void) { return jnew(JARR); }
static JV *jobj(void) { return jnew(JOBJ); }

static void jpush(JV *a, JV *x) {
    if (a->n == a->cap) { a->cap = a->cap ? a->cap * 2 : 8; a->items = realloc(a->items, a->cap * sizeof(JV *)); a->keys = realloc(a->keys, a->cap * sizeof(char *)); }
    a->keys[a->n] = NULL; a->items[a->n++] = x;
}
static void jset(JV *o, const char *key, JV *x) {
    if (o->n == o->cap) { o->cap = o->cap ? o->cap * 2 : 8; o->items = realloc(o->items, o->cap * sizeof(JV *)); o->keys = realloc(o->keys, o->cap * sizeof(char *)); }
    o->keys[o->n] = strdup(key); o->items[o->n++] = x;
}
static void jfree(JV *v) {
    if (!v) return;
    if (v->t == JSTR) free(v->s);
    for (int i = 0; i < v->n; i++) { free(v->keys[i]); jfree(v->items[i]); }
    free(v->keys); free(v->items); free(v);
}

/* convenience: humanized-size string value */
static JV *jhh(uint64_t x) { char b[40]; humanize_number((int64_t)x, " ", "B", b, sizeof b); return jstr(b); }
static JV *jhni(int64_t x) { char b[40]; humanize_number(x, " ", "B", b, sizeof b); return jstr(b); }

/* string array -> null if n==0 (Go nil slice), else array of strings */
static JV *jstrarr_or_null(char **v, int n) {
    if (n == 0) return jnull();
    JV *a = jarr(); for (int i = 0; i < n; i++) jpush(a, jstr(v[i])); return a;
}

/* ---- serializer (matches encoding/json.MarshalIndent) ---- */
typedef struct { char *b; size_t len, cap; } sb;
static void sbi(sb *s) { s->cap = 256; s->b = malloc(s->cap); s->b[0] = 0; s->len = 0; }
static void sbc(sb *s, const char *t) { size_t l = strlen(t); if (s->len + l + 1 > s->cap) { while (s->len + l + 1 > s->cap) s->cap *= 2; s->b = realloc(s->b, s->cap); } memcpy(s->b + s->len, t, l + 1); s->len += l; }
static void sbch(sb *s, char c) { char t[2] = { c, 0 }; sbc(s, t); }

/* Go float: 'f' for [1e-6,1e21), else 'e'; shortest round-trip digits. */
static void fmt_double(double f, char *out, size_t sz) {
    if (f == 0) { snprintf(out, sz, "0"); return; }
    double a = f < 0 ? -f : f;
    if (a < 1e-6 || a >= 1e21) {
        for (int p = 0; p <= 17; p++) { snprintf(out, sz, "%.*e", p, f); if (strtod(out, NULL) == f) break; }
        /* normalize exponent in place: e+05 -> e+5, e-05 -> e-5 (Go style) */
        char *e = strchr(out, 'e');
        if (e && (e[1] == '+' || e[1] == '-')) {
            char *digs = e + 2;
            char *z = digs;
            while (z[0] == '0' && z[1]) z++;
            if (z != digs) memmove(digs, z, strlen(z) + 1);
        }
    } else {
        for (int p = 0; p <= 17; p++) { snprintf(out, sz, "%.*f", p, f); if (strtod(out, NULL) == f) break; }
    }
}

static void esc_string(sb *s, const char *str) {
    sbch(s, '"');
    for (const unsigned char *p = (const unsigned char *)str; *p; p++) {
        unsigned char c = *p;
        switch (c) {
        case '"': sbc(s, "\\\""); break;
        case '\\': sbc(s, "\\\\"); break;
        case '\n': sbc(s, "\\n"); break;
        case '\r': sbc(s, "\\r"); break;
        case '\t': sbc(s, "\\t"); break;
        case '<': sbc(s, "\\u003c"); break;
        case '>': sbc(s, "\\u003e"); break;
        case '&': sbc(s, "\\u0026"); break;
        default:
            if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); sbc(s, b); }
            else sbch(s, (char)c);
        }
    }
    sbch(s, '"');
}

static void indent(sb *s, int d) { for (int i = 0; i < d; i++) sbch(s, ' '); }

/* sort object entry indices by key (alphabetical, byte order) */
static void render(sb *s, JV *v, int depth) {
    char num[64];
    switch (v->t) {
    case JNULL: sbc(s, "null"); break;
    case JBOOL: sbc(s, v->b ? "true" : "false"); break;
    case JINT: snprintf(num, sizeof num, "%lld", v->i); sbc(s, num); break;
    case JUINT: snprintf(num, sizeof num, "%llu", v->u); sbc(s, num); break;
    case JDBL: fmt_double(v->d, num, sizeof num); sbc(s, num); break;
    case JSTR: esc_string(s, v->s); break;
    case JARR:
        if (v->n == 0) { sbc(s, "[]"); break; }
        sbc(s, "[\n");
        for (int i = 0; i < v->n; i++) {
            indent(s, depth + 1);
            render(s, v->items[i], depth + 1);
            if (i < v->n - 1) sbch(s, ',');
            sbch(s, '\n');
        }
        indent(s, depth); sbch(s, ']');
        break;
    case JOBJ: {
        if (v->n == 0) { sbc(s, "{}"); break; }
        int *idx = malloc(v->n * sizeof(int));
        for (int i = 0; i < v->n; i++) idx[i] = i;
        for (int i = 1; i < v->n; i++) { int k = idx[i]; int j = i - 1;
            while (j >= 0 && strcmp(v->keys[idx[j]], v->keys[k]) > 0) { idx[j+1] = idx[j]; j--; } idx[j+1] = k; }
        sbc(s, "{\n");
        for (int i = 0; i < v->n; i++) {
            indent(s, depth + 1);
            esc_string(s, v->keys[idx[i]]);
            sbc(s, ": ");
            render(s, v->items[idx[i]], depth + 1);
            if (i < v->n - 1) sbch(s, ',');
            sbch(s, '\n');
        }
        indent(s, depth); sbch(s, '}');
        free(idx);
        break;
    }
    }
}

/* ---- helpers ---- */
static JV *pro_version(const char *strver) {  /* returns version-string value */
    size_t l = strlen(strver);
    if (l >= 4 && strcmp(strver + l - 4, " PRO") == 0) { char b[64]; snprintf(b, sizeof b, "%.*s", (int)(l - 4), strver); return jstr(b); }
    return jstr(strver);
}
static int pro_flag(const char *strver) { size_t l = strlen(strver); return l >= 4 && strcmp(strver + l - 4, " PRO") == 0; }
static JV *jasct(int64_t t) { char b[64]; asctime_str(t, b, sizeof b); return jstr(b); }
static double pctf(uint64_t used, uint64_t total) { return total == 0 ? 0.0 : (double)used * 100.0 / (double)total; }

/* ============================ sections ============================ */

static JV *json_general(ClusterInfo *ci) {
    JV *m = jobj();
    jset(m, "strver", jstr(ci->strver));
    jset(m, "version", pro_version(ci->strver));
    jset(m, "pro", jbool(pro_flag(ci->strver)));
    jset(m, "total_space", juint(ci->totalspace)); jset(m, "total_space_human", jhh(ci->totalspace));
    jset(m, "avail_space", juint(ci->availspace)); jset(m, "avail_space_human", jhh(ci->availspace));
    jset(m, "trash_space", juint(ci->trspace)); jset(m, "trash_space_human", jhh(ci->trspace));
    jset(m, "trash_files", juint(ci->trfiles));
    jset(m, "sustained_space", juint(ci->respace)); jset(m, "sustained_space_human", jhh(ci->respace));
    jset(m, "sustained_files", juint(ci->refiles));
    jset(m, "filesystem_objects", juint(ci->nodes)); jset(m, "directories", juint(ci->dirs));
    jset(m, "files", juint(ci->files)); jset(m, "chunks", juint(ci->chunks));
    if (ci->memusage > 0) { jset(m, "memory_usage", juint(ci->memusage)); jset(m, "memory_usage_human", jhh(ci->memusage)); }
    else { jset(m, "memory_usage", jnull()); jset(m, "memory_usage_human", jstr("")); }
    if (ci->syscpu > 0 || ci->usercpu > 0) {
        jset(m, "cpu_usage_percent", jdbl(ci->syscpu + ci->usercpu));
        jset(m, "cpu_system_percent", jdbl(ci->syscpu));
        jset(m, "cpu_user_percent", jdbl(ci->usercpu));
    } else { jset(m, "cpu_usage_percent", jnull()); jset(m, "cpu_system_percent", jnull()); jset(m, "cpu_user_percent", jnull()); }
    if (ci->hasFreespace) { jset(m, "free_space", juint(ci->freespace)); jset(m, "free_space_human", jhh(ci->freespace)); }
    else { jset(m, "free_space", jnull()); jset(m, "free_space_human", jstr("")); }
    if (ci->metainfomode == 1) {
        jset(m, "copy_chunks", juint(ci->copychunks)); jset(m, "ec8_chunks", juint(ci->ec8chunks)); jset(m, "ec4_chunks", juint(ci->ec4chunks));
        jset(m, "full_chunk_copies", juint(ci->chunkcopies)); jset(m, "ec8_chunk_parts", juint(ci->chunkec8parts));
        jset(m, "ec4_chunk_parts", juint(ci->chunkec4parts)); jset(m, "hypothetical_chunk_copies", juint(ci->chunkhypcopies));
        if (ci->hasSavedbyec) { jset(m, "ec_bytes_saved", jint(ci->savedbyec)); jset(m, "ec_bytes_saved_human", jhni(ci->savedbyec)); }
        else { jset(m, "ec_bytes_saved", jnull()); jset(m, "ec_bytes_saved_human", jstr("")); }
        if (ci->hasEcpercent) { jset(m, "redundancy_ratio", jdbl(ci->dataredundancyratio)); jset(m, "chunks_in_ec_percent", jdbl(ci->ecchunkspercent)); }
        else { jset(m, "redundancy_ratio", jnull()); jset(m, "chunks_in_ec_percent", jnull()); }
    } else {
        jset(m, "all_copies", juint(ci->allcopies)); jset(m, "regular_copies", juint(ci->regularcopies));
    }
    if (ci->lastsuccessfulstore > 0) {
        jset(m, "last_metadata_save_time", juint(ci->lastsuccessfulstore));
        jset(m, "last_metadata_save_time_str", jasct(ci->lastsuccessfulstore));
        jset(m, "last_metadata_save_duration", jdbl(ci->lastsaveseconds));
        char d[40]; timeduration_to_shortstr((int64_t)ci->lastsaveseconds, "", d, sizeof d);
        jset(m, "last_metadata_save_duration_human", jstr(d));
    } else {
        jset(m, "last_metadata_save_time", jnull()); jset(m, "last_metadata_save_time_str", jstr(""));
        jset(m, "last_metadata_save_duration", jnull()); jset(m, "last_metadata_save_duration_human", jstr(""));
    }
    if (ci->lastsuccessfulstore > 0 || ci->lastsavestatus > 0) {
        jset(m, "last_metadata_save_status", juint(ci->lastsavestatus));
        char sb2[40]; const char *ss = last_save_status_str_pub(ci->lastsavestatus, sb2, sizeof sb2);
        jset(m, "last_metadata_save_status_txt", jstr(ss));
    } else { jset(m, "last_metadata_save_status", jnull()); jset(m, "last_metadata_save_status_txt", jstr("")); }
    return m;
}

static JV *json_masters(Cluster *cl, int order, int rev) {
    cluster_update_delays(cl);
    JV *arr = jarr();
    int n = 0; MasterServer **list = cluster_get_masterservers(cl, order, rev, &n);
    for (int idx = 0; idx < n; idx++) {
        MasterServer *ms = list[idx];
        JV *m = jobj();
        jset(m, "ip", jstr(ms->strip)); jset(m, "strver", jstr(ms->strver));
        jset(m, "version", pro_version(ms->strver)); jset(m, "pro", jbool(pro_flag(ms->strver)));
        jset(m, "state", jstr(ms->statestr)); jset(m, "metadata_version", juint(ms->metaversion));
        if (ms->hasUsectime) { jset(m, "localtime", jdbl((double)ms->usectime / 1000000.0)); jset(m, "localtime_str", jasct((int64_t)(ms->usectime / 1000000))); }
        else { jset(m, "localtime", jnull()); jset(m, "localtime_str", jstr("")); }
        if (ms->hasMetaid) { char b[24]; snprintf(b, sizeof b, "%016llX", (unsigned long long)ms->metaid); jset(m, "metadata_id", jstr(b)); }
        else jset(m, "metadata_id", jnull());
        if (ms->hasMetadelay) jset(m, "metadata_delay", jdbl(ms->metadelay)); else jset(m, "metadata_delay", jnull());
        if (ms->memusage > 0) { jset(m, "memory_usage", juint(ms->memusage)); jset(m, "memory_usage_human", jhh(ms->memusage)); }
        else { jset(m, "memory_usage", jnull()); jset(m, "memory_usage_human", jstr("")); }
        if (ms->syscpu > 0 || ms->usercpu > 0) { jset(m, "cpu_usage_percent", jdbl(ms->syscpu + ms->usercpu)); jset(m, "cpu_system_percent", jdbl(ms->syscpu)); jset(m, "cpu_user_percent", jdbl(ms->usercpu)); }
        else { jset(m, "cpu_usage_percent", jnull()); jset(m, "cpu_system_percent", jnull()); jset(m, "cpu_user_percent", jnull()); }
        if (ms->lastsuccessfulstore > 0) {
            jset(m, "last_metadata_save_time", juint(ms->lastsuccessfulstore)); jset(m, "last_metadata_save_time_str", jasct(ms->lastsuccessfulstore));
            jset(m, "last_metadata_save_duration", jdbl(ms->lastsaveseconds));
            char d[40]; timeduration_to_shortstr((int64_t)ms->lastsaveseconds, "", d, sizeof d); jset(m, "last_metadata_save_duration_human", jstr(d));
        } else {
            jset(m, "last_metadata_save_time", jnull()); jset(m, "last_metadata_save_time_str", jstr(""));
            jset(m, "last_metadata_save_duration", jnull()); jset(m, "last_metadata_save_duration_human", jstr(""));
        }
        if (ms->lastsuccessfulstore > 0 || ms->lastsavestatus > 0) {
            jset(m, "last_metadata_save_status", juint(ms->lastsavestatus));
            char sb2[40]; jset(m, "last_metadata_save_status_txt", jstr(last_save_status_str_pub(ms->lastsavestatus, sb2, sizeof sb2)));
        } else { jset(m, "last_metadata_save_status", jnull()); jset(m, "last_metadata_save_status_txt", jstr("")); }
        if (ms->hasLastSaveMeta) { jset(m, "last_metadata_save_version", juint(ms->lastsavemetaversion)); char b[16]; snprintf(b, sizeof b, "%08X", ms->lastsavemetachecksum); jset(m, "last_metadata_save_checksum", jstr(b)); }
        else { jset(m, "last_metadata_save_version", jnull()); jset(m, "last_metadata_save_checksum", jnull()); }
        if (ms->hasExportsChecksum) { char b[24]; snprintf(b, sizeof b, "%016llX", (unsigned long long)ms->exportschecksum); jset(m, "exports_checksum", jstr(b)); }
        else jset(m, "exports_checksum", jnull());
        jpush(arr, m);
    }
    free(list);
    return arr;
}

static JV *json_memory(MemoryUsage *mu) {
    static const char *labels[11] = {"Chunk hash","Chunks","CS lists","Edge hash","Edges","Node hash","Nodes","Deleted nodes","Chunk tabs","Symlinks","Quota"};
    JV *m = jobj();
    for (int i = 0; i < 11; i++) {
        char key[32]; snprintf(key, sizeof key, "%s", labels[i]);
        for (char *p = key; *p; p++) if (*p == ' ') *p = '_';
        uint64_t alloc = mu->memusage[i*2], used = mu->memusage[i*2+1];
        JV *e = jobj(); jset(e, "allocated", juint(alloc)); jset(e, "used", juint(used)); jset(e, "allocated_human", jhh(alloc)); jset(e, "used_human", jhh(used));
        jset(m, key, e);
    }
    JV *tot = jobj(); jset(tot, "allocated", juint(mu->totalallocated)); jset(tot, "used", juint(mu->totalused)); jset(tot, "allocated_human", jhh(mu->totalallocated)); jset(tot, "used_human", jhh(mu->totalused));
    jset(m, "total", tot);
    return m;
}

static JV *json_missing(DataProvider *dp) {
    int n = 0; MissingChunk *mcs = dp_get_missingchunks(dp, &n);
    JV *arr = jarr();
    for (int i = 0; i < n; i++) {
        MissingChunk *mc = &mcs[i];
        JV *m = jobj();
        jset(m, "paths", jstrarr_or_null(mc->paths, mc->npaths));
        jset(m, "inode", juint(mc->inode)); jset(m, "index", juint(mc->indx));
        char cid[20]; snprintf(cid, sizeof cid, "%016llX", (unsigned long long)mc->chunkid);
        jset(m, "chunkid", jstr(cid)); jset(m, "type", juint(mc->mtype)); jset(m, "type_txt", jstr(mc_type_str_pub(mc->mtype)));
        jpush(arr, m);
    }
    return arr;
}

static JV *json_chunks(DataProvider *dp, int sclassid) {
    char err[128]; Matrix *mat = dp_get_matrix(dp, sclassid, err, sizeof err);
    if (!mat) return NULL;
    static const char *mkeys[8] = {"allchunks","regularchunks","allchunks_copies","regularchunks_copies","allchunks_ec8","regularchunks_ec8","allchunks_ec4","regularchunks_ec4"};
    static const char *skeys[7] = {"missing","endangered","undergoal","stable","overgoal","pending_deletion","ready_to_remove"};
    JV *out = jobj(); JV *summary = jobj();
    for (int mx = 0; mx < mat->planes; mx++) {
        JV *arr = jarr(); uint64_t classsum[7] = {0};
        for (int goal = 0; goal < 11; goal++)
            for (int actual = 0; actual < 11; actual++) {
                int col = redundancy2colclass(goal, actual, NULL);
                classsum[col] += mat->m[mx][goal][actual];
                if (mat->m[mx][goal][actual] > 0) {
                    JV *e = jobj(); char tg[8], cu[8]; snprintf(tg, sizeof tg, "%d", goal); snprintf(cu, sizeof cu, "%d", actual);
                    jset(e, "target", jstr(tg)); jset(e, "current", jstr(cu)); jset(e, "chunks", juint(mat->m[mx][goal][actual]));
                    jpush(arr, e);
                }
            }
        if (arr->n == 0) { jfree(arr); jset(out, mkeys[mx], jnull()); } else jset(out, mkeys[mx], arr);
        JV *cs = jobj(); for (int i = 0; i < 7; i++) jset(cs, skeys[i], juint(classsum[i]));
        jset(summary, mkeys[mx], cs);
    }
    jset(out, "summary", summary);
    jset(out, "progress_status", jint(mat->progress));
    jset(out, "storage_class_id", jint(sclassid));
    free(mat);
    return out;
}

static JV *json_selfcheck(DataProvider *dp) {
    HealthSelfCheck *h = dp_get_healthselfcheck(dp);
    if (!h || h->loopstart == 0) { hsc_free(h); return NULL; }
    JV *m = jobj();
    jset(m, "loop_start", juint(h->loopstart)); jset(m, "loop_start_str", jasct(h->loopstart));
    jset(m, "loop_end", juint(h->loopend)); jset(m, "loop_end_str", jasct(h->loopend));
    jset(m, "files", juint(h->files)); jset(m, "undergoal_files", juint(h->ugfiles)); jset(m, "missing_files", juint(h->mfiles));
    jset(m, "chunks", juint(h->chunks)); jset(m, "undergoal_chunks", juint(h->ugchunks)); jset(m, "missing_chunks", juint(h->mchunks));
    if (h->hasMtMs) { jset(m, "missing_trash_files", juint(h->mtfiles)); jset(m, "missing_sustained_files", juint(h->msfiles)); }
    else { jset(m, "missing_trash_files", jnull()); jset(m, "missing_sustained_files", jnull()); }
    if (h->msgbuffleng > 0) { char *t = strdup(h->datastr); /* trim */
        char *b = t; while (*b == ' '||*b=='\n'||*b=='\r'||*b=='\t') b++; size_t l = strlen(b); while (l && (b[l-1]==' '||b[l-1]=='\n'||b[l-1]=='\r'||b[l-1]=='\t')) b[--l]=0;
        jset(m, "messages", jstr(b)); free(t); }
    hsc_free(h);
    return m;
}

static JV *json_chunkops(DataProvider *dp) {
    ChunkTestInfo *cti = dp_get_chunktestinfo(dp);
    if (!cti || cti->loopstart == 0) { free(cti); return NULL; }
    JV *ops = jobj();
    const char *const *names = cti->variant == 72 ? chunk_test_fields72 : chunk_test_fields96;
    int fn = cti->variant == 72 ? 16 : 22;
    for (int i = 0; i < fn; i++) jset(ops, names[i], juint(cti->fields[i]));
    JV *m = jobj();
    jset(m, "variant", jint(cti->variant));
    jset(m, "loop_start", juint(cti->loopstart)); jset(m, "loop_start_str", jasct(cti->loopstart));
    jset(m, "loop_end", juint(cti->loopend)); jset(m, "loop_end_str", jasct(cti->loopend));
    jset(m, "operations", ops);
    free(cti);
    return m;
}

static JV *json_health(DataProvider *dp, Cluster *cl) {
    HealthIssue *issues = NULL; int n = 0;
    int level = assess_health(dp, cl, &issues, &n);
    JV *arr = jarr();
    for (int i = 0; i < n; i++) { JV *e = jobj(); jset(e, "level", jint(issues[i].level)); jset(e, "level_str", jstr(health_level_str(issues[i].level))); jset(e, "message", jstr(issues[i].msg)); jpush(arr, e); }
    free(issues);
    JV *m = jobj(); jset(m, "status", jint(level)); jset(m, "status_str", jstr(health_level_str(level))); jset(m, "issues", arr);
    return m;
}

static const char *queue_cgi(const ChunkServer *cs, char *b, size_t sz) {
    switch (cs->queueState) {
    case CS_LOAD_OVERLOADED: snprintf(b, sz, "<%u>", cs->queue); break;
    case CS_LOAD_REBALANCE: snprintf(b, sz, "(%u)", cs->queue); break;
    case CS_LOAD_FAST_REBALANCE: snprintf(b, sz, "{%u}", cs->queue); break;
    case CS_LOAD_GRACEFUL: snprintf(b, sz, "[%u]", cs->queue); break;
    default: snprintf(b, sz, "%u", cs->queue); break;
    }
    return b;
}

static JV *labels_array_or_null(uint32_t labels) {
    if (labels == 0xFFFFFFFF || labels == 0) return jnull();
    JV *a = jarr(); int any = 0;
    for (int bit = 0; bit < 26; bit++) if (labels & (1u << bit)) { char c[2] = { (char)('A'+bit), 0 }; jpush(a, jstr(c)); any = 1; }
    if (!any) { jfree(a); return jnull(); }
    return a;
}

static JV *json_chunkservers(DataProvider *dp, Cluster *cl, int order, int rev) {
    int n = 0; ChunkServer *css = dp_get_chunkservers(dp, &n);
    sort_chunkservers(css, n, order, rev);
    int leaderfound = cl->leaderfound;
    JV *arr = jarr();
    for (int i = 0; i < n; i++) {
        ChunkServer *cs = &css[i]; int connected = cs_is_connected(cs);
        JV *m = jobj();
        jset(m, "connected", jbool(connected)); jset(m, "flags", juint(cs->flags));
        jset(m, "hostname", jstr(cs->host)); jset(m, "ip", jstr(cs->strip)); jset(m, "port", jint(cs->port)); jset(m, "csid", jint(cs->csid));
        jset(m, "gracetime", juint(cs->gracetime)); jset(m, "load", juint(cs->queue)); jset(m, "queue", juint(cs->queue));
        char qc[24]; jset(m, "queue_cgi", jstr(queue_cgi(cs, qc, sizeof qc))); jset(m, "queue_state", jint(cs->queueState)); jset(m, "queue_state_msg", jstr(cs->queueStateStr));
        jset(m, "maintenance_mode_timeout", jstr(cs->mmto));
        if (connected) { jset(m, "strver", jstr(cs->strver)); jset(m, "version", pro_version(cs->strver)); jset(m, "pro", jbool(pro_flag(cs->strver))); jset(m, "errors", juint(cs->errcnt)); }
        else { jset(m, "strver", jnull()); jset(m, "version", jnull()); jset(m, "pro", jnull()); jset(m, "errors", jnull()); }
        if (!leaderfound) jset(m, "maintenance_mode", jstr("not available"));
        else if ((cs->flags & 6) == 0) jset(m, "maintenance_mode", jstr("off"));
        else if ((cs->flags & 6) == 2) jset(m, "maintenance_mode", jstr("on"));
        else jset(m, "maintenance_mode", jstr("on (temp)"));
        jset(m, "labels", labels_array_or_null(cs->labels));
        jset(m, "labels_str", jstr(cs->labelstr));
        jset(m, "hdd_regular_used", juint(cs->used)); jset(m, "hdd_regular_used_human", jhh(cs->used));
        jset(m, "hdd_regular_total", juint(cs->total)); jset(m, "hdd_regular_total_human", jhh(cs->total));
        jset(m, "hdd_regular_free", juint(cs->total - cs->used)); jset(m, "hdd_regular_free_human", jhh(cs->total - cs->used));
        jset(m, "hdd_regular_used_percent", jdbl(pctf(cs->used, cs->total))); jset(m, "hdd_regular_chunks", juint(cs->chunks));
        jset(m, "hdd_removal_used", juint(cs->tdused)); jset(m, "hdd_removal_used_human", jhh(cs->tdused));
        jset(m, "hdd_removal_total", juint(cs->tdtotal)); jset(m, "hdd_removal_total_human", jhh(cs->tdtotal));
        jset(m, "hdd_removal_free", juint(cs->tdtotal - cs->tdused)); jset(m, "hdd_removal_free_human", jhh(cs->tdtotal - cs->tdused));
        jset(m, "hdd_removal_used_percent", jdbl(pctf(cs->tdused, cs->tdtotal))); jset(m, "hdd_removal_chunks", juint(cs->tdchunks));
        if (cs->tdchunks == 0 || !leaderfound) jset(m, "hdd_removal_stat", jstr("-"));
        else if (cs->mfrstatus == MFRSTATUS_INPROGRESS) jset(m, "hdd_removal_stat", jstr("NOT READY (IN PROGRESS)"));
        else if (cs->mfrstatus == MFRSTATUS_READY) jset(m, "hdd_removal_stat", jstr("READY"));
        else jset(m, "hdd_removal_stat", jstr("NOT READY (VALIDATING)"));
        jpush(arr, m);
    }
    return arr;
}

static JV *json_metaloggers(DataProvider *dp, int order, int rev) {
    int n = 0; Metalogger *mls = dp_get_metaloggers(dp, &n);
    sort_metaloggers(mls, n, order, rev);
    JV *arr = jarr();
    for (int i = 0; i < n; i++) { JV *m = jobj(); jset(m, "hostname", jstr(mls[i].host)); jset(m, "ip", jstr(mls[i].strip)); jset(m, "strver", jstr(mls[i].strver)); jset(m, "version", pro_version(mls[i].strver)); jset(m, "pro", jbool(pro_flag(mls[i].strver))); jpush(arr, m); }
    return arr;
}

static JV *u64arr3(const uint64_t a[3]) { JV *r = jarr(); for (int i=0;i<3;i++) jpush(r, juint(a[i])); return r; }
static JV *u32arr3(const uint32_t a[3]) { JV *r = jarr(); for (int i=0;i<3;i++) jpush(r, juint(a[i])); return r; }
static JV *bwhuman3(const uint64_t a[3]) { JV *r = jarr(); for (int i=0;i<3;i++){ char b[44],h[40]; humanize_number((int64_t)a[i]," ","B",h,sizeof h); snprintf(b,sizeof b,"%s/s",h); jpush(r, jstr(b)); } return r; }

static JV *json_disks(DataProvider *dp) {
    HDD **hdds = NULL, **scan = NULL; int nh = 0, ns = 0;
    JV *arr = jarr();
    if (dp_get_hdds(dp, "ALL", &hdds, &nh, &scan, &ns) != 0) return arr;
    for (int i = 0; i < nh + ns; i++) {
        HDD *h = i < nh ? hdds[i] : scan[i - nh];
        JV *m = jobj();
        jset(m, "hostname", jstr(h->hoststr)); jset(m, "ip", jstr(h->hostip)); jset(m, "port", jint(h->port)); jset(m, "path", jstr(h->hddpath));
        jset(m, "ip_path", jstr(h->ippath)); jset(m, "hostname_path", jstr(h->hostpath)); jset(m, "chunks", juint(h->chunkscnt));
        jset(m, "flags", juint(h->flags)); jset(m, "mfrstatus", jint(h->mfrstatus));
        /* status list */
        char st[256]; hdd_status_str(h, st, sizeof st);
        JV *sl = jarr(); { char tmp[256]; snprintf(tmp,sizeof tmp,"%s",st); char *save=NULL; for (char *p=strtok_r(tmp,",",&save); p; p=strtok_r(NULL,",",&save)) { while(*p==' ')p++; jpush(sl, jstr(p)); } }
        if (sl->n == 0) { jfree(sl); sl = jnull(); }   /* statuslist() may be empty -> Go nil slice */
        jset(m, "status", sl);
        jset(m, "status_str", jstr(st));
        jset(m, "last_error_time", juint(h->errtime)); jset(m, "last_error_chunkid", juint(h->errchunkid));
        if (hdd_is_valid(h) && hdd_has_errors(h)) jset(m, "last_error_time_str", jasct(h->errtime));
        else if (!hdd_is_valid(h)) jset(m, "last_error_time_str", jstr("-"));
        else jset(m, "last_error_time_str", jstr("no errors"));
        JV *io = jobj();
        jset(io, "read_bw", u64arr3(h->rbw)); jset(io, "write_bw", u64arr3(h->wbw));
        jset(io, "read_bw_human", bwhuman3(h->rbw)); jset(io, "write_bw_human", bwhuman3(h->wbw));
        jset(io, "read_ops", u32arr3(h->rops)); jset(io, "write_ops", u32arr3(h->wops)); jset(io, "fsync_ops", u32arr3(h->fsyncops));
        jset(io, "read_time_max", u32arr3(h->usecreadmax)); jset(io, "write_time_max", u32arr3(h->usecwritemax)); jset(io, "fsync_time_max", u32arr3(h->usecfsyncmax));
        jset(io, "read_time_avg", u64arr3(h->usecreadavg)); jset(io, "write_time_avg", u64arr3(h->usecwriteavg)); jset(io, "fsync_time_avg", u64arr3(h->usecfsyncavg));
        jset(io, "read_bytes", u64arr3(h->rbytes)); jset(io, "write_bytes", u64arr3(h->wbytes));
        jset(m, "io", io);
        if (h->flags & CS_HDD_SCANNING) {
            jset(m, "scan_progress", juint(h->used));
            jset(m, "used", jnull()); jset(m, "used_human", jstr("")); jset(m, "total", jnull()); jset(m, "total_human", jstr("")); jset(m, "used_percent", jdbl(0.0));
        } else {
            jset(m, "scan_progress", jdbl(100.0));
            jset(m, "used", juint(h->used)); jset(m, "used_human", jhh(h->used)); jset(m, "total", juint(h->total)); jset(m, "total_human", jhh(h->total)); jset(m, "used_percent", jdbl(pctf(h->used, h->total)));
        }
        jpush(arr, m);
    }
    for (int i = 0; i < nh; i++) free(hdds[i]);
    for (int i = 0; i < ns; i++) free(scan[i]);
    free(hdds); free(scan);
    return arr;
}

static JV *disables_list_or_null(uint32_t mask) {
    static const char *cmds[25] = {"chown","chmod","symlink","mkfifo","mkdev","mksock","mkdir","unlink","rmdir","rename","move","link","create","readdir","read","write","truncate","setlength","appendchunks","snapshot","settrash","setsclass","seteattr","setxattr","setfacl"};
    JV *a = jarr(); int any = 0;
    for (int i = 0; i < 25; i++) if (mask & (1u << i)) { jpush(a, jstr(cmds[i])); any = 1; }
    if (!any) { jfree(a); return jnull(); }
    return a;
}

static JV *json_exports(DataProvider *dp, Cluster *cl, int order, int rev) {
    int n = 0; ExportsEntry *ex = dp_get_exports(dp, &n);
    sort_exports(ex, n, order, rev);
    int hasUmask = mc_has_feature(cluster_master(cl), FEATURE_EXPORT_UMASK);
    int hasDisables = mc_has_feature(cluster_master(cl), FEATURE_EXPORT_DISABLES);
    JV *arr = jarr();
    for (int i = 0; i < n; i++) {
        ExportsEntry *e = &ex[i];
        JV *m = jobj();
        jset(m, "ip_range_from", jstr(e->stripfrom)); jset(m, "ip_range_to", jstr(e->stripto));
        jset(m, "path", jstr(e->meta == 1 ? "META" : e->path));
        jset(m, "minver", jstr(e->strver)); jset(m, "meta", jbool(e->meta == 1));
        jset(m, "export_flags", juint(e->exportflags)); jset(m, "session_flags", juint(e->sesflags));
        jset(m, "access_rw", jbool(!(e->sesflags & 1))); jset(m, "restricted", jbool(!(e->sesflags & 2))); jset(m, "password", jbool(e->exportflags & 2));
        jset(m, "allowed_storage_classes", juint(e->sclassgroups)); jset(m, "allowed_storage_classes_str", jstr(e->sclassgroupsStr));
        if (e->meta == 1) { jset(m, "alldirs", jnull()); jset(m, "ignore_gid", jnull()); jset(m, "admin", jnull()); jset(m, "map_root_uid", jnull()); jset(m, "map_root_gid", jnull()); }
        else { jset(m, "alldirs", jbool(e->exportflags & 1)); jset(m, "ignore_gid", jbool(e->sesflags & 4)); jset(m, "admin", jbool(e->sesflags & 8)); jset(m, "map_root_uid", juint(e->rootuid)); jset(m, "map_root_gid", juint(e->rootgid)); }
        if (e->meta == 1 || !(e->sesflags & 16)) { jset(m, "map_user_uid", jnull()); jset(m, "map_user_gid", jnull()); }
        else { jset(m, "map_user_uid", juint(e->mapalluid)); jset(m, "map_user_gid", juint(e->mapallgid)); }
        if (e->mintrashretention >= 0 && e->maxtrashretention >= 0) { jset(m, "trash_retention_min", jint(e->mintrashretention)); jset(m, "trash_retention_max", jint(e->maxtrashretention)); }
        else { jset(m, "trash_retention_min", jnull()); jset(m, "trash_retention_max", jnull()); }
        if (hasUmask && e->umaskval >= 0) { char b[16]; snprintf(b, sizeof b, "%03o", e->umaskval); jset(m, "global_umask", jstr(b)); } else jset(m, "global_umask", jnull());
        if (hasDisables && e->meta != 1) { char b[16]; snprintf(b, sizeof b, "%08X", e->disables); jset(m, "disables_mask", jstr(b)); char ds[256]; disablesmask_to_string(e->disables, ds, sizeof ds); jset(m, "disables_str", jstr(ds)); jset(m, "disables", disables_list_or_null(e->disables)); }
        else { jset(m, "disables_mask", jnull()); jset(m, "disables_str", jstr("")); jset(m, "disables", jarr()); }
        jpush(arr, m);
    }
    return arr;
}

static const char *mo_keys16j[16] = {"statfs","getattr","setattr","lookup","mkdir","rmdir","symlink","readlink","mknod","unlink","rename","link","readdir","open","read","write"};
static const char *mo_keys28j[28] = {"statfs","getattr","setattr","lookup","mkdir","rmdir","symlink","readlink","mknod","unlink","rename","link","readdir","open","rchunk","wchunk","read","write","fsync","snapshot","truncate","getxattr","setxattr","getfacl","setfacl","create","lock","meta"};

static JV *json_mounts(DataProvider *dp, Cluster *cl, int order, int rev) {
    int n = 0; Session *ss = dp_get_sessions(dp, &n);
    sort_sessions(ss, n, order, rev);
    int hasUmask = mc_has_feature(cluster_master(cl), FEATURE_EXPORT_UMASK);
    int hasDisables = mc_has_feature(cluster_master(cl), FEATURE_EXPORT_DISABLES);
    JV *arr = jarr();
    for (int i = 0; i < n; i++) {
        Session *s = &ss[i]; int connected = s->nsocks > 0;
        JV *m = jobj();
        jset(m, "connected", jbool(connected)); jset(m, "temporary", jbool(s->sessionid & 0x80000000u));
        jset(m, "session_id", juint(s->sessionid)); char sid[24]; session_str(s, sid, sizeof sid); jset(m, "session_id_str", jstr(sid));
        jset(m, "hostname", jstr(s->host)); jset(m, "ip", jstr(s->strip)); jset(m, "mount_point", jstr(s->info));
        jset(m, "open_files", juint(s->openfiles)); jset(m, "number_of_sockets", juint(s->nsocks));
        jset(m, "strver", jstr(s->strver)); jset(m, "version", pro_version(s->strver)); jset(m, "pro", jbool(pro_flag(s->strver)));
        jset(m, "meta", jint(s->meta)); jset(m, "path", jstr(s->meta == 1 ? "META" : s->path));
        jset(m, "session_flags", juint(s->sesflags)); jset(m, "access_rw", jbool(!(s->sesflags & 1))); jset(m, "restricted", jbool(!(s->sesflags & 2)));
        char sg[80]; sclassgroups_str_sort_pub(s->sclassgroups, sg, sizeof sg);
        jset(m, "allowed_storage_classes", juint(s->sclassgroups)); jset(m, "allowed_storage_classes_str", jstr(sg));
        if (connected) jset(m, "seconds_to_expire", jnull()); else jset(m, "seconds_to_expire", juint(s->expire));
        if (s->meta == 1) { jset(m, "ignore_gid", jnull()); jset(m, "admin", jnull()); jset(m, "map_root_uid", jnull()); jset(m, "map_root_gid", jnull()); }
        else { jset(m, "ignore_gid", jbool(s->sesflags & 4)); jset(m, "admin", jbool(s->sesflags & 8)); jset(m, "map_root_uid", juint(s->rootuid)); jset(m, "map_root_gid", juint(s->rootgid)); }
        if (s->meta == 1 || !(s->sesflags & 16)) { jset(m, "map_user_uid", jnull()); jset(m, "map_user_gid", jnull()); }
        else { jset(m, "map_user_uid", juint(s->mapalluid)); jset(m, "map_user_gid", juint(s->mapallgid)); }
        if (s->mintrashretention >= 0 && s->maxtrashretention >= 0) { jset(m, "trash_retention_min", jint(s->mintrashretention)); jset(m, "trash_retention_max", jint(s->maxtrashretention)); }
        else { jset(m, "trash_retention_min", jnull()); jset(m, "trash_retention_max", jnull()); }
        if (hasUmask && s->umaskval >= 0) { char b[16]; snprintf(b, sizeof b, "%03o", s->umaskval); jset(m, "global_umask", jstr(b)); } else jset(m, "global_umask", jnull());
        if (hasDisables && s->meta != 1) { char b[16]; snprintf(b, sizeof b, "%08X", s->disables); jset(m, "disables_mask", jstr(b)); char ds[256]; disablesmask_to_string(s->disables, ds, sizeof ds); jset(m, "disables_str", jstr(ds)); jset(m, "disables", disables_list_or_null(s->disables)); }
        else { jset(m, "disables_mask", jnull()); jset(m, "disables_str", jstr("")); jset(m, "disables", jarr()); }
        jpush(arr, m);
    }
    return arr;
}

static JV *json_operations(DataProvider *dp, int order, int rev, int data) {
    int n = 0; Session *ss = dp_get_sessions(dp, &n);
    Session **ms = malloc((n ? n : 1) * sizeof(Session *)); int nm = 0;
    for (int i = 0; i < n; i++) if (strcmp(ss[i].path, ".") != 0) ms[nm++] = &ss[i];
    sort_sessions_mo(ms, nm, order, rev, data);
    int sn = dp->statsToShow; const char *const *keys = sn <= 16 ? mo_keys16j : mo_keys28j;
    JV *arr = jarr();
    for (int i = 0; i < nm; i++) {
        Session *s = ms[i];
        JV *m = jobj();
        jset(m, "hostname", jstr(s->host)); jset(m, "ip", jstr(s->strip)); jset(m, "mount_point", jstr(s->info));
        for (int pass = 0; pass < 2; pass++) {
            const uint32_t *stats = pass == 0 ? s->statsC : s->statsL;
            JV *sm = jobj(); uint64_t total = 0;
            for (int k = 0; k < sn; k++) { jset(sm, keys[k], juint(stats[k])); total += stats[k]; }
            jset(sm, "total", juint(total));
            jset(m, pass == 0 ? "stats_current_hour" : "stats_last_hour", sm);
        }
        jpush(arr, m);
    }
    free(ms);
    return arr;
}

static JV *json_openfiles(DataProvider *dp, uint32_t sid, int order, int rev) {
    int n = 0; OpenFile *of = dp_get_openfiles(dp, sid, &n);
    sort_openfiles(of, n, order, rev);
    JV *arr = jarr();
    for (int i = 0; i < n; i++) { OpenFile *f = &of[i]; JV *m = jobj();
        jset(m, "session_id", juint(f->sessionid)); jset(m, "hostname", jstr(f->host)); jset(m, "ip", jstr(f->ipnum));
        jset(m, "mount_point", jstr(f->info)); jset(m, "inode", juint(f->inode)); jset(m, "paths", jstrarr_or_null(f->paths, f->npaths)); jpush(arr, m); }
    return arr;
}

static JV *json_locks(DataProvider *dp, uint32_t inode, int order, int rev) {
    int n = 0; AcquiredLock *al = dp_get_acquiredlocks(dp, inode, &n);
    sort_acquiredlocks(al, n, order, rev);
    JV *arr = jarr();
    for (int i = 0; i < n; i++) {
        AcquiredLock *l = &al[i];
        const char *lt = "UNKNOWN";
        if (l->ctype == MFS_LOCK_TYPE_SHARED) lt = "READ(SHARED)"; else if (l->ctype == MFS_LOCK_TYPE_EXCLUSIVE) lt = "WRITE(EXCLUSIVE)";
        char pid[16], start[24], end[24];
        if (l->pid == 0 && l->start == 0 && l->end == 0) { snprintf(pid,sizeof pid,"-1"); snprintf(start,sizeof start,"0"); snprintf(end,sizeof end,"EOF"); }
        else { snprintf(pid,sizeof pid,"%u",l->pid); snprintf(start,sizeof start,"%llu",(unsigned long long)l->start); if (l->end > 0x7FFFFFFFFFFFFFFFULL) snprintf(end,sizeof end,"EOF"); else snprintf(end,sizeof end,"%llu",(unsigned long long)l->end); }
        JV *m = jobj();
        jset(m, "inode", juint(l->inode)); jset(m, "session_id", juint(l->sessionid)); jset(m, "hostname", jstr(l->host)); jset(m, "ip", jstr(l->ipnum));
        jset(m, "mount_point", jstr(l->info)); jset(m, "lock_type", juint(l->ctype)); jset(m, "lock_type_str", jstr(lt));
        jset(m, "owner", juint(l->owner)); jset(m, "pid", juint(l->pid)); jset(m, "start", juint(l->start)); jset(m, "end", juint(l->end));
        jset(m, "pid_str", jstr(pid)); jset(m, "start_str", jstr(start)); jset(m, "end_str", jstr(end));
        jpush(arr, m);
    }
    return arr;
}

static JV *json_patterns(DataProvider *dp, int order, int rev) {
    int n = 0; OPattern *op = dp_get_opatterns(dp, &n);
    sort_opatterns(op, n, order, rev);
    JV *arr = jarr();
    for (int i = 0; i < n; i++) {
        OPattern *p = &op[i];
        JV *m = jobj();
        jset(m, "pattern", jstr(p->globname)); jset(m, "euid", jstr(p->euidstr)); jset(m, "egid", jstr(p->egidstr)); jset(m, "priority", juint(p->priority));
        jset(m, "storage_class_name", p->hasSclass ? jstr(p->sclassname) : jnull());
        if (p->hasTrashretention) { jset(m, "trash_retention", juint(p->trashretention)); char tr[24]; hours_to_str((int64_t)p->trashretention, "", tr, sizeof tr); jset(m, "trash_retention_human", jstr(tr)); }
        else { jset(m, "trash_retention", jnull()); jset(m, "trash_retention_human", jstr("")); }
        jset(m, "set_eattr", juint(p->seteattr)); jset(m, "clear_eattr", juint(p->clreattr));
        jset(m, "eattr_str", (p->seteattr | p->clreattr) != 0 ? jstr(p->eattrstr) : jnull());
        jpush(arr, m);
    }
    return arr;
}

static JV *json_quotas(DataProvider *dp, Cluster *cl, int order, int rev) {
    int n = 0; Quota *qs = dp_get_quotas(dp, &n);
    sort_quotas(qs, n, order, rev);
    int hasGrace = mc_has_feature(cluster_master(cl), FEATURE_DEFAULT_GRACEPERIOD);
    JV *arr = jarr();
    for (int i = 0; i < n; i++) {
        Quota *q = &qs[i]; int graceDefault = 0;
        if (hasGrace && (q->exceeded & 2)) { q->exceeded &= 1; graceDefault = 1; }
        JV *m = jobj();
        jset(m, "path", jstr(q->path)); jset(m, "exceeded", jbool(q->exceeded != 0)); jset(m, "grace_period_default", jbool(graceDefault));
        jset(m, "grace_period", juint(q->graceperiod)); jset(m, "flags", juint(q->qflags));
        jset(m, "current_quota_inodes", juint(q->cinodes));
        jset(m, "current_quota_length", juint(q->clength)); jset(m, "current_quota_length_human", jhh(q->clength));
        jset(m, "current_quota_size", juint(q->csize)); jset(m, "current_quota_size_human", jhh(q->csize));
        jset(m, "current_quota_realsize", juint(q->crealsize)); jset(m, "current_quota_realsize_human", jhh(q->crealsize));
        if (q->graceperiod > 0) { char s[48]; timeduration_to_shortstr((int64_t)q->graceperiod, "", s, sizeof s); if (graceDefault) strncat(s, " (default)", sizeof s - strlen(s) - 1); jset(m, "grace_period_str", jstr(s)); }
        else jset(m, "grace_period_str", jstr("default"));
        if (q->timetoblock < 0xFFFFFFFF) { jset(m, "time_to_expire", juint(q->timetoblock)); if (q->timetoblock > 0) { char s[40]; timeduration_to_shortstr((int64_t)q->timetoblock, "", s, sizeof s); jset(m, "time_to_expire_str", jstr(s)); } else jset(m, "time_to_expire_str", jstr("expired")); }
        else { jset(m, "time_to_expire", jnull()); jset(m, "time_to_expire_str", jstr("")); }
        #define SETQ(prefix, fi, fl, fs, fr, inodes, length, size, realsize) do { \
            jset(m, prefix "_inodes", (q->qflags & (fi)) ? juint(inodes) : jnull()); \
            if (q->qflags & (fl)) { jset(m, prefix "_length", juint(length)); jset(m, prefix "_length_human", jhh(length)); } else { jset(m, prefix "_length", jnull()); jset(m, prefix "_length_human", jnull()); } \
            if (q->qflags & (fs)) { jset(m, prefix "_size", juint(size)); jset(m, prefix "_size_human", jhh(size)); } else { jset(m, prefix "_size", jnull()); jset(m, prefix "_size_human", jnull()); } \
            if (q->qflags & (fr)) { jset(m, prefix "_realsize", juint(realsize)); jset(m, prefix "_realsize_human", jhh(realsize)); } else { jset(m, prefix "_realsize", jnull()); jset(m, prefix "_realsize_human", jnull()); } \
        } while (0)
        SETQ("soft_quota", 1, 2, 4, 8, q->sinodes, q->slength, q->ssize, q->srealsize);
        SETQ("hard_quota", 16, 32, 64, 128, q->hinodes, q->hlength, q->hsize, q->hrealsize);
        #undef SETQ
        jpush(arr, m);
    }
    return arr;
}

static void tolower_str(const char *in, char *out, size_t sz) { size_t i = 0; for (; in[i] && i < sz - 1; i++) out[i] = (in[i] >= 'A' && in[i] <= 'Z') ? in[i] + 32 : in[i]; out[i] = 0; }

static JV *json_sclasses(DataProvider *dp, Cluster *cl, int order, int rev) {
    int n = 0; StorageClass *sc = dp_get_sclasses(dp, &n);
    sort_sclasses(sc, n, order, rev);
    MasterConn *m = cluster_master(cl);
    int showCopyEc = ver_atleast(m->version, 4, 5, 0);
    int showEGP = mc_has_feature(m, FEATURE_SCLASSGROUPS);
    JV *arr = jarr();
    for (int si = 0; si < n; si++) {
        StorageClass *s = &sc[si];
        JV *d = jobj();
        jset(d, "sclassid", jint(s->sclassid)); jset(d, "sclassname", jstr(s->sclassname));
        jset(d, "admin_only", jbool(s->adminOnly != 0)); jset(d, "labels_mode", jint(s->labelsMode)); jset(d, "labels_mode_str", jstr(sclass_labelsmode_str(s)));
        jset(d, "arch_mode", jint(s->archMode)); jset(d, "arch_mode_str", jstr(s->archModeStr));
        jset(d, "arch_delay", jint(s->archDelay)); char ad[24]; sclass_archdelay_str(s, ad, sizeof ad); jset(d, "arch_delay_str", jstr(ad));
        jset(d, "arch_min_size", juint(s->archMinSize)); jset(d, "arch_min_size_human", jhh(s->archMinSize));
        jset(d, "min_trashretention", jint(s->minTrashretention)); char mt[24]; sclass_mintrash_str(s, mt, sizeof mt); jset(d, "min_trashretention_str", jstr(mt));
        jset(d, "files", juint(s->files)); jset(d, "dirs", juint(s->dirs));
        if (showEGP) { jset(d, "sclassdesc", jstr(s->sclassdesc)); jset(d, "priority", jint(s->priority)); jset(d, "export_group", jint(s->exportGroup)); }
        else { jset(d, "sclassdesc", jnull()); jset(d, "priority", jnull()); jset(d, "export_group", jnull()); }
        JV *modes = jobj();
        for (int sti = 0; sti < s->nstates; sti++) {
            StorageClassState *st = &s->states[sti];
            if (st->defined == 0) continue;
            JV *sd = jobj();
            jset(sd, "can_be_fulfilled", jint(st->canbefulfilled)); jset(sd, "can_be_fulfilled_str", jstr(canbe_str_pub(st->canbefulfilled)));
            JV *ud, *ue, *ed, *ee, *od, *oe;
            if (showCopyEc) { ud=juint(st->counters[0]); ue=juint(st->counters[1]); ed=juint(st->counters[2]); ee=juint(st->counters[3]); od=juint(st->counters[4]); oe=juint(st->counters[5]); }
            else { ud=juint(st->counters[0]); ue=jnull(); ed=juint(st->counters[1]); ee=jnull(); od=juint(st->counters[2]); oe=jnull(); }
            jset(sd, "chunks_undergoal_copy", ud); jset(sd, "chunks_undergoal_ec", ue);
            jset(sd, "chunks_exactgoal_copy", ed); jset(sd, "chunks_exactgoal_ec", ee);
            jset(sd, "chunks_overgoal_copy", od); jset(sd, "chunks_overgoal_ec", oe);
            char rl[40];
            if (sclass_state_is_ec(st)) { jset(sd, "ec_data_parts", jint(st->ecDataParts)); jset(sd, "ec_chksum_parts", jint(st->ecChksumParts)); jset(sd, "full_copies", jint(0)); snprintf(rl, sizeof rl, "EC %d+%d", st->ecDataParts, st->ecChksumParts); }
            else { jset(sd, "ec_data_parts", jint(0)); jset(sd, "ec_chksum_parts", jint(0)); jset(sd, "full_copies", jint(st->nlabellist)); snprintf(rl, sizeof rl, "COPIES: %d (1+%d)", st->nlabellist, st->nlabellist - 1); }
            jset(sd, "redundancy_level_str", jstr(rl));
            JV *labs = jarr();
            for (int li = 0; li < st->nlabellist; li++) { JV *le = jobj(); jset(le, "definition", jstr(st->labellist[li].str)); jset(le, "matching_servers", juint(st->labellist[li].matchingservers)); jset(le, "available_servers", juint(s->availableservers)); jpush(labs, le); }
            if (labs->n == 0) { jfree(labs); labs = jnull(); }
            jset(sd, "labels_list", labs);
            char lf[2048]; labellist_fold_str(st->labellist, st->nlabellist, lf, sizeof lf); jset(sd, "labels_str", jstr(lf));
            jset(sd, "uniqmask", juint(st->uniqmask)); char um[64]; uniqmask_to_str(st->uniqmask, um, sizeof um); jset(sd, "uniqmask_str", jstr(um));
            jset(sd, "labels_mode", jint(st->labelsmodeover)); jset(sd, "labels_mode_str", jstr(lmo_str_pub(st->labelsmodeover, s)));
            char lcn[12]; tolower_str(st->name, lcn, sizeof lcn); jset(modes, lcn, sd);
        }
        jset(d, "storage_modes", modes);
        JV *statesArr = jarr();
        for (int sti = 0; sti < s->nstates; sti++) {
            StorageClassState *st = &s->states[sti];
            char rl[40];
            if (sclass_state_is_ec(st)) snprintf(rl, sizeof rl, "EC %d+%d", st->ecDataParts, st->ecChksumParts);
            else snprintf(rl, sizeof rl, "COPIES: %d (1+%d)", st->nlabellist, st->nlabellist - 1);
            JV *se = jobj();
            jset(se, "name", jstr(st->fullname)); jset(se, "defined", jbool(st->defined != 0));
            jset(se, "redundancy_level_str", jstr(rl));
            char lf[2048]; labellist_fold_str(st->labellist, st->nlabellist, lf, sizeof lf); jset(se, "labels_str", jstr(lf));
            char um[64]; uniqmask_to_str(st->uniqmask, um, sizeof um); jset(se, "uniqmask_str", jstr(um));
            jset(se, "labels_mode_str", jstr(lmo_str_pub(st->labelsmodeover, s)));
            jset(se, "can_be_fulfilled_str", jstr(canbe_str_pub(st->canbefulfilled)));
            if (st->defined != 0 && st->hasCounter[0]) {
                if (showCopyEc) { jset(se, "chunks_undergoal_copy", juint(st->counters[0])); jset(se, "chunks_undergoal_ec", juint(st->counters[1])); jset(se, "chunks_exactgoal_copy", juint(st->counters[2])); jset(se, "chunks_exactgoal_ec", juint(st->counters[3])); jset(se, "chunks_overgoal_copy", juint(st->counters[4])); jset(se, "chunks_overgoal_ec", juint(st->counters[5])); }
                else { jset(se, "chunks_undergoal_copy", juint(st->counters[0])); jset(se, "chunks_exactgoal_copy", juint(st->counters[1])); jset(se, "chunks_overgoal_copy", juint(st->counters[2])); }
            }
            jpush(statesArr, se);
        }
        jset(d, "states", statesArr);
        jpush(arr, d);
    }
    return arr;
}

/* ============================ top level ============================ */

static JV *build_jc(DataProvider *dp, Cluster *cl, int *eff_sections, int gen_order, int gen_rev,
                    int gen_mode, int gen_id, int mo_order, int add_err) {
    JV *jc = jobj();
    jset(jc, "version", jstr(VERSION));
    /* volatile time fields (mirror Go: local time + zone offset) */
    time_t now = time(NULL);
    struct tm tmv; localtime_r(&now, &tmv);
    long off = tmv.tm_gmtoff;
    jset(jc, "timestamp", jint((long long)now));
    jset(jc, "shifted_timestamp", jint((long long)now - off));
    char ts[64]; strftime(ts, sizeof ts, "%a %b %e %H:%M:%S %Y", &tmv); jset(jc, "timestamp_str", jstr(ts));
    JV *ds = jobj();
    jset(jc, "dataset", ds);
    jset(jc, "errors", jarr());

    int leader = cl->leaderfound, hasMaster = cluster_master(cl) != NULL;
    #define EFF(code) eff_sections[mfs_sec_index(code)]
    JV *info = jobj();
    if (EFF("IG") && hasMaster) { ClusterInfo *ci = dp_get_clusterinfo(dp); if (ci) jset(info, "general", json_general(ci)); }
    if (EFF("IM")) jset(info, "masters", json_masters(cl, gen_order, gen_rev));
    if (EFF("IC") && leader) { JV *m = json_chunks(dp, gen_id); if (m) jset(info, "chunks", m); }
    if (EFF("MF") && leader) jset(info, "missing", json_missing(dp));
    if (EFF("IL") && leader) { JV *a = json_selfcheck(dp); if (a) jset(info, "self_check", a); JV *b = json_chunkops(dp); if (b) jset(info, "chunk_operations", b); }
    if (EFF("MU") && leader) { MemoryUsage *mu = dp_get_memoryusage(dp); if (mu) { jset(info, "memory", json_memory(mu)); free(mu); } }
    if (info->n > 0) jset(ds, "info", info); else jfree(info);

    if (EFF("HE") && hasMaster) jset(ds, "health", json_health(dp, cl));
    if (EFF("CS") && hasMaster) jset(ds, "chunkservers", json_chunkservers(dp, cl, gen_order, gen_rev));
    if (EFF("MB") && leader) jset(ds, "metaloggers", json_metaloggers(dp, gen_order, gen_rev));
    if (EFF("HD") && hasMaster) jset(ds, "disks", json_disks(dp));
    if (EFF("EX") && hasMaster) jset(ds, "exports", json_exports(dp, cl, gen_order, gen_rev));
    if (EFF("MS") && leader) jset(ds, "mounts", json_mounts(dp, cl, gen_order, gen_rev));
    if (EFF("MO") && leader) jset(ds, "operations", json_operations(dp, mo_order, gen_rev, gen_mode));
    if (EFF("OF") && leader) jset(ds, "openfiles", json_openfiles(dp, gen_id < 0 ? 0 : (uint32_t)gen_id, gen_order, gen_rev));
    if (EFF("AL") && leader) jset(ds, "locks", json_locks(dp, gen_id < 0 ? 0 : (uint32_t)gen_id, gen_order, gen_rev));
    if (EFF("SC") && leader) jset(ds, "storage_classes", json_sclasses(dp, cl, gen_order, gen_rev));
    if (EFF("PA") && leader && hasMaster && ver_atleast(cluster_master(cl)->version, 4, 2, 0)) jset(ds, "patterns", json_patterns(dp, gen_order, gen_rev));
    if (EFF("QU") && hasMaster) jset(ds, "quotas", json_quotas(dp, cl, gen_order, gen_rev));
    #undef EFF

    if (add_err && !cluster_anyfound(cl)) {
        char msg[128]; snprintf(msg, sizeof msg, "Can't reach MooseFS master (%s:%d)", cl->masterhost, cl->masterport);
        /* replace the (empty) errors array */
        for (int i = 0; i < jc->n; i++) if (jc->keys[i] && strcmp(jc->keys[i], "errors") == 0) { jfree(jc->items[i]); JV *e = jarr(); jpush(e, jstr(msg)); jc->items[i] = e; }
    }
    return jc;
}

void print_json(DataProvider *dp, Cluster *cl, int *eff_sections, int gen_order, int gen_rev,
                int gen_mode, int gen_id, int mo_order) {
    JV *jc = build_jc(dp, cl, eff_sections, gen_order, gen_rev, gen_mode, gen_id, mo_order, 0);
    sb s; sbi(&s); render(&s, jc, 0);
    printf("%s\n", s.b);
    free(s.b);
    jfree(jc);
}

/* ---- public JV API + builders for the GUI (gui.c) ---- */
static void render_compact(sb *s, JV *v);

JV *jv_obj(void) { return jobj(); }
JV *jv_arr(void) { return jarr(); }
JV *jv_null(void) { return jnull(); }
JV *jv_bool(int b) { return jbool(b); }
JV *jv_int(long long i) { return jint(i); }
JV *jv_uint(unsigned long long u) { return juint(u); }
JV *jv_double(double d) { return jdbl(d); }
JV *jv_str(const char *s) { return jstr(s); }
void jv_set(JV *o, const char *k, JV *x) { jset(o, k, x); }
void jv_push(JV *a, JV *x) { jpush(a, x); }
void jv_free(JV *v) { jfree(v); }
int jv_len(JV *v) { return v->n; }
char *jv_render(JV *v, int do_indent) { sb s; sbi(&s); if (do_indent) render(&s, v, 0); else render_compact(&s, v); return s.b; }

JV *json_build_all(DataProvider *dp, Cluster *cl, int *eff, int order, int rev, int mode, int id, int mo_order, int add_err) {
    return build_jc(dp, cl, eff, order, rev, mode, id, mo_order, add_err);
}
JV *json_chunks_build(DataProvider *dp, int sclassid) { return json_chunks(dp, sclassid); }

/* compact serializer (Go json.Encoder default: sorted keys, no spaces). */
static void render_compact(sb *s, JV *v) {
    char num[64];
    switch (v->t) {
    case JNULL: sbc(s, "null"); break;
    case JBOOL: sbc(s, v->b ? "true" : "false"); break;
    case JINT: snprintf(num, sizeof num, "%lld", v->i); sbc(s, num); break;
    case JUINT: snprintf(num, sizeof num, "%llu", v->u); sbc(s, num); break;
    case JDBL: fmt_double(v->d, num, sizeof num); sbc(s, num); break;
    case JSTR: esc_string(s, v->s); break;
    case JARR:
        sbch(s, '[');
        for (int i = 0; i < v->n; i++) { if (i) sbch(s, ','); render_compact(s, v->items[i]); }
        sbch(s, ']');
        break;
    case JOBJ: {
        int *idx = malloc((v->n ? v->n : 1) * sizeof(int));
        for (int i = 0; i < v->n; i++) idx[i] = i;
        for (int i = 1; i < v->n; i++) { int k = idx[i]; int j = i - 1; while (j >= 0 && strcmp(v->keys[idx[j]], v->keys[k]) > 0) { idx[j+1] = idx[j]; j--; } idx[j+1] = k; }
        sbch(s, '{');
        for (int i = 0; i < v->n; i++) { if (i) sbch(s, ','); esc_string(s, v->keys[idx[i]]); sbch(s, ':'); render_compact(s, v->items[idx[i]]); }
        sbch(s, '}');
        free(idx);
        break;
    }
    }
}
