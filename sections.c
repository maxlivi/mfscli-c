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

/* sections.c — port of the -S section renderers (sections.go/sections2.go).
 *
 * Each section pulls decoded data from the DataProvider and emits a Table.
 * Ported incrementally; IG first (the -SIG cluster summary).
 */
#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>

#include "MFSCommunication.h"

/* hn/hni (sections.go): humanize with " " sep and "B" suffix. */
static const char *hn(uint64_t x, char *buf, size_t sz) {
    humanize_number((int64_t)x, " ", "B", buf, sz);
    return buf;
}
static const char *hni(int64_t x, char *buf, size_t sz) {
    humanize_number(x, " ", "B", buf, sz);
    return buf;
}

/* usageColor (sections.go): emergency color for used/total ratio. */
static const char *usage_color(uint64_t used, uint64_t total) {
    if (total == 0) return "";
    double r = (double)used / (double)total;
    if (r >= 0.95) return "1";
    if (r >= 0.90) return "3";
    return "";
}

static const char *last_save_status_str(uint8_t s, char *buf, size_t sz) {
    switch (s) {
    case 0: return "Saved in background";
    case 1: return "Downloaded from another master";
    case 2: return "Saved in foreground";
    case 3: return "CRC saved in background";
    default: snprintf(buf, sz, "Unknown status: %d", s); return buf;
    }
}
static const char *last_save_status_color(uint8_t s) {
    switch (s) {
    case 0: case 1: return "4";
    case 2: return "2";
    case 3: return "5";
    default: return "1";
    }
}

/* convenience: append a 2-col "label | value" row */
static void row2(Table *t, const char *label, const char *value) {
    table_append(t, 2, (cell[]){ c1(label), c1(value) });
}

/* emitPlain (sections.go): print raw plaintext lines with inter-table sep. */
static void emit_plain(char **lines, int n) {
    const char *pre = "";
    if (g_table_need_separator) pre = "\n";
    else g_table_need_separator = 1;
    printf("%s", pre);
    for (int i = 0; i < n; i++) {
        if (i > 0) printf("\n");
        printf("%s", lines[i]);
    }
    printf("\n");
    for (int i = 0; i < n; i++) free(lines[i]);
    free(lines);
}

/* tiny appender for the plaintext line list */
typedef struct { char **v; int n, cap; } strlist;
static void sl_add(strlist *s, const char *fmt, ...) {
    if (s->n == s->cap) { s->cap = s->cap ? s->cap * 2 : 16; s->v = realloc(s->v, s->cap * sizeof(char *)); }
    char buf[1024];
    va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    s->v[s->n++] = strdup(buf);
}

/* num(): humanized in tty, raw integer otherwise (sections.go closure). */
static void row_num(Table *t, const char *label, uint64_t v) {
    char b[40];
    if (g_ttymode) { row2(t, label, hn(v, b, sizeof b)); }
    else { snprintf(b, sizeof b, "%llu", (unsigned long long)v); row2(t, label, b); }
}

/* spaceNum(): like num() but colors the value by cluster fullness (tty). */
static void row_space(Table *t, ClusterInfo *ci, const char *label, uint64_t avail) {
    char val[40];
    if (g_ttymode) hn(avail, val, sizeof val);
    else snprintf(val, sizeof val, "%llu", (unsigned long long)avail);
    uint64_t used = ci->totalspace > avail ? ci->totalspace - avail : 0;
    const char *col = usage_color(used, ci->totalspace);
    if (col[0] && g_ttymode)
        table_append(t, 2, (cell[]){ c1(label), ca(val, col) });
    else
        row2(t, label, val);
}

/* ---------- IG: cluster summary ---------- */
void section_IG(DataProvider *dp) {
    ClusterInfo *ci = dp_get_clusterinfo(dp);
    if (!ci) { printf("error: getClusterInfo failed\n"); return; }

    Table *t = table_new(g_ttymode ? "Cluster summary" : "cluster summary", 2, "");
    const char *def[2] = { "l", "r" };
    table_defattr(t, 2, def);

    char b[64];
    row2(t, "master version", ci->strver);

    if (ci->memusage > 0) {
        if (g_ttymode) row2(t, "RAM used", hn(ci->memusage, b, sizeof b));
        else { snprintf(b, sizeof b, "%llu", (unsigned long long)ci->memusage); row2(t, "RAM used", b); }
    } else {
        row2(t, "RAM used", "not available");
    }

    if (ci->syscpu > 0 || ci->usercpu > 0) {
        if (g_ttymode) {
            snprintf(b, sizeof b, "%.2f%%", ci->syscpu + ci->usercpu); row2(t, "CPU used", b);
            snprintf(b, sizeof b, "%.2f%%", ci->syscpu);               row2(t, "CPU used (system)", b);
            snprintf(b, sizeof b, "%.2f%%", ci->usercpu);              row2(t, "CPU used (user)", b);
        } else {
            snprintf(b, sizeof b, "%.9f", ci->syscpu / 100.0);  row2(t, "CPU used (system)", b);
            snprintf(b, sizeof b, "%.9f", ci->usercpu / 100.0); row2(t, "CPU used (user)", b);
        }
    } else {
        row2(t, "CPU used", "not available");
    }

    row_num(t, "total space", ci->totalspace);
    row_space(t, ci, "avail space", ci->availspace);
    if (ci->hasFreespace) row_space(t, ci, "free space", ci->freespace);
    row_num(t, "trash space", ci->trspace);
    snprintf(b, sizeof b, "%u", ci->trfiles); row2(t, "trash files", b);
    row_num(t, "sustained space", ci->respace);
    snprintf(b, sizeof b, "%u", ci->refiles); row2(t, "sustained files", b);
    snprintf(b, sizeof b, "%u", ci->nodes);   row2(t, "all fs objects", b);
    snprintf(b, sizeof b, "%u", ci->dirs);    row2(t, "directories", b);
    snprintf(b, sizeof b, "%u", ci->files);   row2(t, "files", b);
    snprintf(b, sizeof b, "%u", ci->chunks);  row2(t, "chunks", b);

    if (ci->metainfomode == 1) {
        if (g_ttymode) {
            if (ci->hasEcpercent) {
                snprintf(b, sizeof b, "%.1f%%", ci->ecchunkspercent);
                row2(t, "percent of chunks in EC format", b);
                snprintf(b, sizeof b, "%.3f", ci->dataredundancyratio);
                row2(t, "real data redundancy ratio", b);
            }
            if (ci->hasSavedbyec)
                row2(t, "storage bytes saved by EC", hni(ci->savedbyec, b, sizeof b));
        } else {
            snprintf(b, sizeof b, "%u", ci->copychunks); row2(t, "chunks in copy format", b);
            snprintf(b, sizeof b, "%u", ci->ec8chunks);  row2(t, "chunks in EC8 format", b);
            snprintf(b, sizeof b, "%u", ci->ec4chunks);  row2(t, "chunks in EC4 format", b);
            snprintf(b, sizeof b, "%llu", (unsigned long long)ci->chunkcopies);    row2(t, "all full chunk copies", b);
            snprintf(b, sizeof b, "%llu", (unsigned long long)ci->chunkec8parts);  row2(t, "all chunk EC8 parts", b);
            snprintf(b, sizeof b, "%llu", (unsigned long long)ci->chunkec4parts);  row2(t, "all chunk EC4 parts", b);
            snprintf(b, sizeof b, "%llu", (unsigned long long)ci->chunkhypcopies); row2(t, "hypothetical full chunk copies", b);
            if (ci->hasSavedbyec) {
                snprintf(b, sizeof b, "%lld", (long long)ci->savedbyec);
                row2(t, "storage bytes saved by EC", b);
            }
        }
    } else {
        snprintf(b, sizeof b, "%u", ci->allcopies);     row2(t, "all chunk copies", b);
        snprintf(b, sizeof b, "%u", ci->regularcopies); row2(t, "regular chunk copies", b);
    }

    if (ci->lastsuccessfulstore > 0) {
        if (g_ttymode) {
            asctime_str((int64_t)ci->lastsuccessfulstore, b, sizeof b);
            row2(t, "last successful store", b);
            timeduration_to_shortstr((int64_t)ci->lastsaveseconds, "", b, sizeof b);
            row2(t, "last save duration", b);
        } else {
            snprintf(b, sizeof b, "%u", ci->lastsuccessfulstore); row2(t, "last successful store", b);
            snprintf(b, sizeof b, "%.3f", ci->lastsaveseconds);   row2(t, "last save duration", b);
        }
    } else {
        row2(t, "last successful store", "-");
        row2(t, "last save duration", "-");
    }

    if (ci->lastsuccessfulstore > 0 || ci->lastsavestatus > 0) {
        char sbuf[40];
        const char *s = last_save_status_str(ci->lastsavestatus, sbuf, sizeof sbuf);
        table_append(t, 2, (cell[]){ c1("last save status"),
                                     ca(s, last_save_status_color(ci->lastsavestatus)) });
    } else {
        row2(t, "last save status", "-");
    }

    table_print(t);
}

/* ---------- MU: memory usage ---------- */
static const char *mu_labels[11] = {
    "Chunk hash","Chunks","CS lists","Edge hash","Edges","Node hash","Nodes",
    "Deleted nodes","Chunk tabs","Symlinks","Quota"
};

void section_MU(DataProvider *dp) {
    MemoryUsage *mu = dp_get_memoryusage(dp);
    if (!mu) { printf("error: getMemoryUsage failed\n"); return; }
    Table *t;
    char b[64];
    if (!g_ttymode) {
        t = table_new("memory usage detailed info", 3, "");
    } else {
        t = table_new("Memory Usage Detailed Info", 5, "r");
        table_header(t, 5, (cell[]){ c1("object name"), c1("memory used"),
            c1("memory allocated"), c1("utilization percent"),
            c1("percent of total allocated memory") });
    }
    for (int i = 0; i < mu->npairs; i++) {
        uint64_t alloc = mu->memusage[i * 2];
        uint64_t used  = mu->memusage[i * 2 + 1];
        if (g_ttymode) {
            char hu[40], ha[40], util[32], pct[32];
            hn(used, hu, sizeof hu); hn(alloc, ha, sizeof ha);
            if (alloc > 0) snprintf(util, sizeof util, "%.2f %%", (double)used * 100.0 / (double)alloc);
            else snprintf(util, sizeof util, "-");
            if (mu->totalallocated > 0) snprintf(pct, sizeof pct, "%.2f %%", (double)alloc * 100.0 / (double)mu->totalallocated);
            else snprintf(pct, sizeof pct, "-");
            table_append(t, 5, (cell[]){ c1(mu_labels[i]), c1(hu), c1(ha), c1(util), c1(pct) });
        } else {
            char su[32], sa[32];
            snprintf(su, sizeof su, "%llu", (unsigned long long)used);
            snprintf(sa, sizeof sa, "%llu", (unsigned long long)alloc);
            table_append(t, 3, (cell[]){ c1(mu_labels[i]), c1(su), c1(sa) });
        }
    }
    if (g_ttymode) {
        table_append(t, 1, (cell[]){ cspan("---", "", 5) });
        char hu[40], ha[40], tp[32];
        hn(mu->totalused, hu, sizeof hu); hn(mu->totalallocated, ha, sizeof ha);
        if (mu->totalallocated > 0) snprintf(tp, sizeof tp, "%.2f %%", (double)mu->totalused * 100.0 / (double)mu->totalallocated);
        else snprintf(tp, sizeof tp, "-");
        table_append(t, 5, (cell[]){ c1("total"), c1(hu), c1(ha), c1(tp), c1("-") });
    }
    (void)b;
    table_print(t);
    free(mu);
}

/* ---------- MF: missing chunks ---------- */
static const char *mc_type_str(uint8_t mtype) {
    switch (mtype) {
    case MISSING_CHUNK_TYPE_NOCOPY: return "No copy";
    case MISSING_CHUNK_TYPE_INVALID_COPIES: return "Invalid copies";
    case MISSING_CHUNK_TYPE_WRONG_VERSIONS: return "Wrong versions";
    case MISSING_CHUNK_TYPE_PARTIAL_EC: return "Missing EC parts";
    default: return "Other";
    }
}

void section_MF(DataProvider *dp) {
    int n = 0;
    MissingChunk *mcs = dp_get_missingchunks(dp, &n);
    const char *title = g_ttymode
        ? "Missing Files/Chunks (gathered by the previous filesystem self-check loop)"
        : "missing files";
    Table *t = table_new(title, 5, "");
    if (g_ttymode)
        table_header(t, 5, (cell[]){ c1("path"), c1("inode"), c1("index"),
            c1("chunk id"), c1("type of missing chunk") });
    for (int i = 0; i < n; i++) {
        MissingChunk *mc = &mcs[i];
        char ino[16], idx[16], cid[20];
        snprintf(ino, sizeof ino, "%u", mc->inode);
        snprintf(idx, sizeof idx, "%u", mc->indx);
        snprintf(cid, sizeof cid, "%016llX", (unsigned long long)mc->chunkid);
        if (mc->npaths == 0) {
            table_append(t, 5, (cell[]){ c1("unknown"), c1(ino), c1(idx), c1(cid), c1(mc_type_str(mc->mtype)) });
        } else {
            for (int p = 0; p < mc->npaths; p++)
                table_append(t, 5, (cell[]){ c1(mc->paths[p]), c1(ino), c1(idx), c1(cid), c1(mc_type_str(mc->mtype)) });
        }
    }
    table_print(t);
}

/* split s on '\n' into trimmed segments; returns count, fills *out (malloc'd). */
static char *trim_dup(const char *s, size_t len) {
    while (len && (s[0] == ' ' || s[0] == '\t' || s[0] == '\r' || s[0] == '\n')) { s++; len--; }
    while (len && (s[len-1] == ' ' || s[len-1] == '\t' || s[len-1] == '\r' || s[len-1] == '\n')) len--;
    char *r = malloc(len + 1); memcpy(r, s, len); r[len] = 0; return r;
}

/* ---------- IL: self-check + chunk operations ---------- */
void section_IL(DataProvider *dp) {
    HealthSelfCheck *hsc = dp_get_healthselfcheck(dp);
    if (hsc) {
        if (g_ttymode) {
            Table *t = table_new("Filesystem self-check", 10, "r");
            table_header(t, 10, (cell[]){ c1("check loop start time"), c1("check loop end time"),
                c1("files"), c1("under-goal files"), c1("missing files"), c1("missing trash files"),
                c1("missing sustained files"), c1("chunks"), c1("under-goal chunks"), c1("missing chunks") });
            if (hsc->loopstart > 0) {
                char ls[64], le[64], f[16], ug[16], mf[16], mt[16], ms[16], ch[16], ugc[16], mch[16];
                asctime_str((int64_t)hsc->loopstart, ls, sizeof ls);
                asctime_str((int64_t)hsc->loopend, le, sizeof le);
                snprintf(f, sizeof f, "%u", hsc->files);
                snprintf(ug, sizeof ug, "%u", hsc->ugfiles);
                snprintf(mf, sizeof mf, "%u", hsc->mfiles);
                if (hsc->hasMtMs) { snprintf(mt, sizeof mt, "%u", hsc->mtfiles); snprintf(ms, sizeof ms, "%u", hsc->msfiles); }
                else { snprintf(mt, sizeof mt, "n/a"); snprintf(ms, sizeof ms, "n/a"); }
                snprintf(ch, sizeof ch, "%u", hsc->chunks);
                snprintf(ugc, sizeof ugc, "%u", hsc->ugchunks);
                snprintf(mch, sizeof mch, "%u", hsc->mchunks);
                table_append(t, 10, (cell[]){ c1(ls), c1(le), c1(f), c1(ug), c1(mf), c1(mt), c1(ms), c1(ch), c1(ugc), c1(mch) });
                if (hsc->msgbuffleng > 0) {
                    char *whole = trim_dup(hsc->datastr, strlen(hsc->datastr));
                    char *save = NULL;
                    for (char *ln = strtok_r(whole, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
                        char *tl = trim_dup(ln, strlen(ln));
                        table_append(t, 1, (cell[]){ cspan(tl, "l", 10) });
                        free(tl);
                    }
                    free(whole);
                }
            } else {
                table_append(t, 1, (cell[]){ cspan("no data", "c", 10) });
            }
            table_print(t);
        } else {
            strlist out = {0};
            if (hsc->loopstart > 0) {
                sl_add(&out, "check loop%sstart:%s%u", g_ptxtsep, g_ptxtsep, hsc->loopstart);
                sl_add(&out, "check loop%send:%s%u", g_ptxtsep, g_ptxtsep, hsc->loopend);
                sl_add(&out, "check loop%sfiles:%s%u", g_ptxtsep, g_ptxtsep, hsc->files);
                sl_add(&out, "check loop%sunder-goal files:%s%u", g_ptxtsep, g_ptxtsep, hsc->ugfiles);
                sl_add(&out, "check loop%smissing files:%s%u", g_ptxtsep, g_ptxtsep, hsc->mfiles);
                if (hsc->hasMtMs) {
                    sl_add(&out, "check loop%smissing trash files:%s%u", g_ptxtsep, g_ptxtsep, hsc->mtfiles);
                    sl_add(&out, "check loop%smissing sustained files:%s%u", g_ptxtsep, g_ptxtsep, hsc->msfiles);
                }
                sl_add(&out, "check loop%schunks:%s%u", g_ptxtsep, g_ptxtsep, hsc->chunks);
                sl_add(&out, "check loop%sunder-goal chunks:%s%u", g_ptxtsep, g_ptxtsep, hsc->ugchunks);
                sl_add(&out, "check loop%smissing chunks:%s%u", g_ptxtsep, g_ptxtsep, hsc->mchunks);
                if (hsc->msgbuffleng > 0) {
                    char *whole = trim_dup(hsc->datastr, strlen(hsc->datastr));
                    char *save = NULL;
                    for (char *ln = strtok_r(whole, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
                        char *tl = trim_dup(ln, strlen(ln));
                        sl_add(&out, "check loop%simportant messages:%s%s", g_ptxtsep, g_ptxtsep, tl);
                        free(tl);
                    }
                    free(whole);
                }
            } else {
                sl_add(&out, "check loop: no data");
            }
            emit_plain(out.v, out.n);
        }
    }
    hsc_free(hsc);

    ChunkTestInfo *cti = dp_get_chunktestinfo(dp);
    if (!cti) return;
    char ls[64], le[64];
    if (g_ttymode) {
        Table *t = table_new("Chunk operations info", 11, "r");
        if (cti->variant == 72) {
            table_header(t, 4, (cell[]){ cspan("loop time","",2), cspan("deletions","",4), cspan("replications","",3), cspan("locked","",2) });
            table_header(t, 1, (cell[]){ cspan("---","",11) });
            table_header(t, 11, (cell[]){ c1("start"), c1("end"), c1("invalid"), c1("unused"), c1("disk clean"), c1("over goal"), c1("under goal"), c1("wrong labels"), c1("rebalance"), c1("unused"), c1("used") });
            if (cti->loopstart > 0) {
                asctime_str((int64_t)cti->loopstart, ls, sizeof ls);
                asctime_str((int64_t)cti->loopend, le, sizeof le);
                #define FR(a,b) ({ static char _b[40]; snprintf(_b,sizeof _b,"%u/%u", cti_field(cti,a), cti_field(cti,a)+cti_field(cti,b)); _b; })
                char wl[48], rb[16], lu[16], lus[16];
                snprintf(wl, sizeof wl, "%u/%u/%u", cti_field(cti,"rep_wlab"), cti_field(cti,"labels_dont_match"),
                         cti_field(cti,"rep_wlab")+cti_field(cti,"nrep_wlab")+cti_field(cti,"labels_dont_match"));
                snprintf(rb, sizeof rb, "%u", cti_field(cti,"rebalance"));
                snprintf(lu, sizeof lu, "%u", cti_field(cti,"locked_unused"));
                snprintf(lus, sizeof lus, "%u", cti_field(cti,"locked_used"));
                char di[40], du[40], dd[40], dog[40], ru[40];
                snprintf(di, sizeof di, "%u/%u", cti_field(cti,"del_invalid"), cti_field(cti,"del_invalid")+cti_field(cti,"ndel_invalid"));
                snprintf(du, sizeof du, "%u/%u", cti_field(cti,"del_unused"), cti_field(cti,"del_unused")+cti_field(cti,"ndel_unused"));
                snprintf(dd, sizeof dd, "%u/%u", cti_field(cti,"del_dclean"), cti_field(cti,"del_dclean")+cti_field(cti,"ndel_dclean"));
                snprintf(dog, sizeof dog, "%u/%u", cti_field(cti,"del_ogoal"), cti_field(cti,"del_ogoal")+cti_field(cti,"ndel_ogoal"));
                snprintf(ru, sizeof ru, "%u/%u", cti_field(cti,"rep_ugoal"), cti_field(cti,"rep_ugoal")+cti_field(cti,"nrep_ugoal"));
                table_append(t, 11, (cell[]){ c1(ls), c1(le), c1(di), c1(du), c1(dd), c1(dog), c1(ru), c1(wl), c1(rb), c1(lu), c1(lus) });
                #undef FR
            } else {
                table_append(t, 1, (cell[]){ cspan("no data yet", "c", 11) });
            }
        } else {
            table_header(t, 2, (cell[]){ cspan("loop time","",2), cspan("chunk housekeeping operations (last loop)","",9) });
            table_header(t, 11, (cell[]){ c1("start"), c1("end"), c1("fixed"), c1("del invalid"), c1("del excess"), c1("rep needed"), c1("rep rebalance"), c1("recover ec"), c1("locked unused"), c1("locked used"), c1("calc ec chksum") });
            if (cti->loopstart > 0) {
                asctime_str((int64_t)cti->loopstart, ls, sizeof ls);
                asctime_str((int64_t)cti->loopend, le, sizeof le);
                char fx[16], di[16], de[16], rn[16], rr[16], re[16], lu[16], lus[16], ce[16];
                snprintf(fx, sizeof fx, "%u", cti_field(cti,"fixed"));
                snprintf(di, sizeof di, "%u", cti_field(cti,"delete_invalid"));
                snprintf(de, sizeof de, "%u", cti_field(cti,"delete_excess_copy")+cti_field(cti,"delete_excess_ecpart"));
                snprintf(rn, sizeof rn, "%u", cti_field(cti,"replicate_needed_copy")+cti_field(cti,"replicate_needed_ecpart"));
                snprintf(rr, sizeof rr, "%u", cti_field(cti,"replicate_rebalance"));
                snprintf(re, sizeof re, "%u", cti_field(cti,"recover_ecpart"));
                snprintf(lu, sizeof lu, "%u", cti_field(cti,"locked_unused"));
                snprintf(lus, sizeof lus, "%u", cti_field(cti,"locked_used"));
                snprintf(ce, sizeof ce, "%u", cti_field(cti,"calculate_ecchksum"));
                table_append(t, 11, (cell[]){ c1(ls), c1(le), c1(fx), c1(di), c1(de), c1(rn), c1(rr), c1(re), c1(lu), c1(lus), c1(ce) });
            } else {
                table_append(t, 1, (cell[]){ cspan("no data yet", "c", 11) });
            }
        }
        table_print(t);
        free(cti);
        return;
    }

    /* plaintext chunk loop */
    strlist out = {0};
    if (cti->loopstart == 0) {
        sl_add(&out, "chunk loop%sno data yet", g_ptxtsep);
        emit_plain(out.v, out.n);
        free(cti);
        return;
    }
    sl_add(&out, "chunk loop%sstart:%s%u", g_ptxtsep, g_ptxtsep, cti->loopstart);
    sl_add(&out, "chunk loop%send:%s%u", g_ptxtsep, g_ptxtsep, cti->loopend);
    if (cti->variant == 72) {
        #define FRG(group,name,a,b) sl_add(&out, "chunk loop%s%s%s%s:%s%u/%u", g_ptxtsep, group, g_ptxtsep, name, g_ptxtsep, cti_field(cti,a), cti_field(cti,a)+cti_field(cti,b))
        FRG("deletions","invalid","del_invalid","ndel_invalid");
        FRG("deletions","unused","del_unused","ndel_unused");
        FRG("deletions","disk clean","del_dclean","ndel_dclean");
        FRG("deletions","over goal","del_ogoal","ndel_ogoal");
        FRG("replications","under goal","rep_ugoal","nrep_ugoal");
        #undef FRG
        sl_add(&out, "chunk loop%sreplications%swrong labels:%s%u/%u/%u", g_ptxtsep, g_ptxtsep, g_ptxtsep,
               cti_field(cti,"rep_wlab"), cti_field(cti,"labels_dont_match"),
               cti_field(cti,"rep_wlab")+cti_field(cti,"nrep_wlab")+cti_field(cti,"labels_dont_match"));
        sl_add(&out, "chunk loop%sreplications%srebalance:%s%u", g_ptxtsep, g_ptxtsep, g_ptxtsep, cti_field(cti,"rebalance"));
        sl_add(&out, "chunk loop%slocked%sunused:%s%u", g_ptxtsep, g_ptxtsep, g_ptxtsep, cti_field(cti,"locked_unused"));
        sl_add(&out, "chunk loop%slocked%sused:%s%u", g_ptxtsep, g_ptxtsep, g_ptxtsep, cti_field(cti,"locked_used"));
    } else {
        for (int i = 0; i < 22; i++)
            sl_add(&out, "chunk loop%s%s:%s%u", g_ptxtsep, chunk_test_fields96[i], g_ptxtsep, cti->fields[i]);
    }
    emit_plain(out.v, out.n);
    free(cti);
}

/* ---------- IC: chunks redundancy matrix ---------- */
static void level_str(int mode, int idx, char *out, size_t sz) {
    if (idx == 0) { snprintf(out, sz, "missing"); return; }
    switch (mode & 3) {
    case 1: snprintf(out, sz, "1+%d", idx - 1); break;
    case 2: snprintf(out, sz, "8+%d", idx - 1); break;
    case 3: snprintf(out, sz, "4+%d", idx - 1); break;
    default: snprintf(out, sz, "%d", idx - 1); break;
    }
}
static void col_hdr(int mode, int k, char *out, size_t sz) {
    switch (mode & 3) {
    case 1: snprintf(out, sz, "1+%d copies", k); break;
    case 2: snprintf(out, sz, "8+%d parts", k); break;
    case 3: snprintf(out, sz, "4+%d parts", k); break;
    default: snprintf(out, sz, "RL = %d", k); break;
    }
}

void section_IC(DataProvider *dp, int sclassid, int matrixsel) {
    char err[128] = "";
    Matrix *mat = dp_get_matrix(dp, sclassid, err, sizeof err);
    if (!mat) { printf("error: %s\n", err); return; }
    int progress = mat->progress;
    int plane = matrixsel;
    if (plane < 0 || plane >= mat->planes) plane = 0;
    int mode = matrixsel >> 1;

    uint64_t classsum[7] = {0};
    for (int goal = 0; goal < 11; goal++)
        for (int actual = 0; actual < 11; actual++) {
            int col = redundancy2colclass(goal, actual, NULL);
            classsum[col] += mat->m[plane][goal][actual];
        }

    if (!g_ttymode) {
        const char *prefixes[8] = {
            "all chunks matrix:", "regular chunks matrix:",
            "all chunks matrix - copies only:", "regular chunks matrix - copies only:",
            "all chunks matrix - EC8 only:", "regular chunks matrix - EC8 only:",
            "all chunks matrix - EC4 only:", "regular chunks matrix - EC4 only:"
        };
        const char *mtp = "UNKNOWN chunks matrix:";
        if (matrixsel >= 0 && matrixsel < 8) mtp = prefixes[matrixsel];
        const char *descstr = (const char *[]){"redundancy level","copies","EC8 parts","EC4 parts"}[mode & 3];
        strlist out = {0};
        for (int goal = 0; goal < 11; goal++)
            for (int actual = 0; actual < 11; actual++)
                if (matrixsel < mat->planes && mat->m[plane][goal][actual] > 0) {
                    char lg[16], la[16];
                    level_str(mode, goal, lg, sizeof lg);
                    level_str(mode, actual, la, sizeof la);
                    sl_add(&out, "%s%s%s target/current/chunks:%s%s%s%s%s%u",
                           mtp, g_ptxtsep, descstr, g_ptxtsep, lg, g_ptxtsep, la, g_ptxtsep,
                           mat->m[plane][goal][actual]);
                }
        const char *labels[7] = {"missing","endangered","undergoal","stable","overgoal","pending deletion","to be removed"};
        for (int i = 0; i < 7; i++)
            sl_add(&out, "%s%schunkclass %s:%s%llu", mtp, g_ptxtsep, labels[i], g_ptxtsep, (unsigned long long)classsum[i]);
        emit_plain(out.v, out.n);
        free(mat);
        return;
    }

    const char *tabtypear = (matrixsel & 1) ? "Regular" : "All";
    const char *tabtypeec = (const char *[]){
        "Both copies and EC chunks",
        "Only chunks stored in full copies",
        "Only chunks stored using Raid-like Erasure Codes in 8+N format",
        "Only chunks stored using Raid-like Erasure Codes in 4+N format"
    }[mode & 3];
    char title[160];
    snprintf(title, sizeof title, "%s chunks state matrix - %s mode", tabtypear, tabtypeec);
    Table *t = table_new(title, 13, "r");
    if (progress > 0) {
        table_header(t, 1, (cell[]){ cspan("Warning: counters may not be valid - loop in progress", "1c", 13) });
        table_header(t, 1, (cell[]){ cspan("---", "", 13) });
    }
    const char *curdesc = (const char *[]){
        "current redundancy level (RL = N means EC: (8+N) or (4+N) parts, GOAL: (1+N) copies)",
        "current number of valid copies",
        "current number of EC8 parts",
        "current number of EC4 parts"
    }[mode & 3];
    table_header(t, 2, (cell[]){ c1("target"), cspan(curdesc, "", 12) });
    table_header(t, 2, (cell[]){ c1("redundancy"), cspan("---", "", 12) });

    char geh[16];
    switch (mode & 3) {
    case 1: snprintf(geh, sizeof geh, ">1+9 copies"); break;
    case 2: snprintf(geh, sizeof geh, ">8+9 parts"); break;
    case 3: snprintf(geh, sizeof geh, ">4+9 parts"); break;
    default: snprintf(geh, sizeof geh, "RL >= 9"); break;
    }
    /* header row: level, missing, 9 col headers (k=0..8), geHdr, all (13 cols) */
    {
        cell hdr[13];
        hdr[0] = c1("level");
        hdr[1] = c1("missing");
        char ch[9][16];
        for (int k = 0; k <= 8; k++) { col_hdr(mode, k, ch[k], sizeof ch[k]); hdr[2 + k] = c1(ch[k]); }
        hdr[11] = c1(geh);
        hdr[12] = c1("all");
        table_header(t, 13, hdr);
    }

    uint64_t sumcol[11] = {0};
    for (int goal = 0; goal < 11; goal++) {
        char label[16];
        if (goal > 0) col_hdr(mode, goal - 1, label, sizeof label);
        else snprintf(label, sizeof label, "deleted");
        cell row[13];
        row[0] = c1(label);
        uint64_t sum = 0;
        char vbuf[11][16]; int vb = 0;
        for (int actual = 0; actual < 11; actual++) {
            uint32_t v = mat->m[plane][goal][actual];
            sum += v;
            if (goal > 0) sumcol[actual] += v;
            if (v > 0) {
                int col = redundancy2colclass(goal, actual, NULL);
                char attr[2] = { "1234678"[col], 0 };
                snprintf(vbuf[vb], sizeof vbuf[vb], "%u", v);
                row[1 + actual] = ca(vbuf[vb], attr);
                vb++;
            } else {
                row[1 + actual] = c1("-");
            }
        }
        char sbuf[20]; snprintf(sbuf, sizeof sbuf, "%llu", (unsigned long long)sum);
        row[12] = c1(sbuf);
        table_append(t, 13, row);
    }
    /* "all 1+" totals row */
    {
        cell row[13];
        row[0] = c1("all 1+");
        uint64_t grand = 0;
        char vbuf[11][20];
        for (int actual = 0; actual < 11; actual++) {
            uint64_t v = sumcol[actual];
            snprintf(vbuf[actual], sizeof vbuf[actual], "%llu", (unsigned long long)v);
            if (actual == 0 && v > 0) row[1 + actual] = ca(vbuf[actual], "1");
            else row[1 + actual] = c1(vbuf[actual]);
            grand += v;
        }
        char gbuf[20]; snprintf(gbuf, sizeof gbuf, "%llu", (unsigned long long)grand);
        row[12] = c1(gbuf);
        table_append(t, 13, row);
    }
    table_append(t, 1, (cell[]){ cspan("---", "", 13) });
    char summ[256];
    snprintf(summ, sizeof summ,
             "missing: %llu / endangered: %llu / undergoal: %llu / stable: %llu / overgoal: %llu / pending deletion: %llu / to be removed: %llu",
             (unsigned long long)classsum[0], (unsigned long long)classsum[1], (unsigned long long)classsum[2],
             (unsigned long long)classsum[3], (unsigned long long)classsum[4], (unsigned long long)classsum[5],
             (unsigned long long)classsum[6]);
    table_append(t, 1, (cell[]){ cspan(summ, "c", 13) });
    table_print(t);
    free(mat);
}

/* ---------- IM: metadata servers (masters) ---------- */
void section_IM(Cluster *cl, int order, int rev) {
    cluster_update_delays(cl);
    Table *t;
    if (!g_ttymode) {
        t = table_new("metadata servers (masters)", 15, "");
    } else {
        t = table_new("Metadata Servers (masters)", 15, "r");
        table_header(t, 15, (cell[]){ c1("ip"), c1("version"), c1("state"), c1("local time"),
            c1("metadata version"), c1("metadata id"), c1("metadata delay"), c1("RAM used"),
            c1("CPU used"), c1("last meta save"), c1("last save duration"), c1("last save status"),
            c1("last save version"), c1("last save checksum"), c1("exports checksum") });
    }
    MasterConn *master = cluster_master(cl);
    int n = 0;
    MasterServer **list = cluster_get_masterservers(cl, order, rev, &n);
    for (int idx = 0; idx < n; idx++) {
        MasterServer *ms = list[idx];
        cell row[15];
        char statebuf[16], timebuf[64], mvbuf[40], midbuf[24], mdbuf[24],
             rambuf[40], cpubuf[96], lmbuf[64], ldbuf[40], lvbuf[40], lcbuf[16], ecbuf[24];

        /* ip */
        row[0] = c1(ms->strip);
        /* version (older than leader -> orange) */
        int unknown = (ms->version.x == 0 && ms->version.y == 0 && ms->version.z == 0);
        if (g_ttymode && master && !unknown && ver_cmp(ms->version, master->version) < 0)
            row[1] = ca(ms->strver, "3");
        else
            row[1] = c1(ms->strver);
        /* state */
        snprintf(statebuf, sizeof statebuf, "c%d", ms->statecolor);
        row[2] = ca(ms->statestr, statebuf);
        /* local time */
        if (!ms->hasUsectime) {
            row[3] = c1("not available");
        } else {
            const char *scol = "0";
            if (ms->secdelta > 2.0) scol = "1";
            else if (ms->secdelta > 1.0) scol = "3";
            else if (ms->secdelta > 0.0) scol = "4";
            if (g_ttymode) {
                asctime_str((int64_t)(ms->usectime / 1000000), timebuf, sizeof timebuf);
                row[3] = ca(timebuf, scol);
            } else {
                snprintf(timebuf, sizeof timebuf, "%.6f", (double)ms->usectime / 1000000.0);
                row[3] = c1(timebuf);
            }
        }
        /* metadata version */
        decimal_number((int64_t)ms->metaversion, " ", mvbuf, sizeof mvbuf);
        row[4] = c1(mvbuf);
        /* metadata id */
        if (ms->hasMetaid) {
            const char *mcol = (ms->metaid != cl->masterMetaid) ? "1" : "4";
            snprintf(midbuf, sizeof midbuf, "%016llX", (unsigned long long)ms->metaid);
            row[5] = ca(midbuf, mcol);
        } else {
            row[5] = c1("-");
        }
        /* metadata delay */
        if (!ms->hasMetadelay) {
            row[6] = c1("not available");
        } else if (g_ttymode) {
            const char *dcol = "1";
            if (ms->metadelay < 1.0) dcol = "4";
            else if (ms->metadelay < 6.0) dcol = "3";
            snprintf(mdbuf, sizeof mdbuf, "%.0f s", ms->metadelay);
            row[6] = ca(mdbuf, dcol);
        } else {
            snprintf(mdbuf, sizeof mdbuf, "%lld", (long long)ms->metadelay);
            row[6] = c1(mdbuf);
        }
        /* RAM used */
        if (ms->memusage > 0) {
            if (g_ttymode) { hn(ms->memusage, rambuf, sizeof rambuf); row[7] = c1(rambuf); }
            else { snprintf(rambuf, sizeof rambuf, "%llu", (unsigned long long)ms->memusage); row[7] = c1(rambuf); }
        } else {
            row[7] = c1("not available");
        }
        /* CPU used */
        if (ms->syscpu > 0 || ms->usercpu > 0) {
            if (g_ttymode)
                snprintf(cpubuf, sizeof cpubuf, "all:%.2f%% sys:%.2f%% user:%.2f%%",
                         ms->syscpu + ms->usercpu, ms->syscpu, ms->usercpu);
            else
                snprintf(cpubuf, sizeof cpubuf, "all:%.7f%% sys:%.7f%% user:%.7f%%",
                         ms->syscpu + ms->usercpu, ms->syscpu, ms->usercpu);
            row[8] = c1(cpubuf);
        } else {
            row[8] = c1("not available");
        }
        /* last meta save + duration */
        if (ms->lastsuccessfulstore > 0) {
            if (g_ttymode) {
                asctime_str((int64_t)ms->lastsuccessfulstore, lmbuf, sizeof lmbuf);
                timeduration_to_shortstr((int64_t)ms->lastsaveseconds, "", ldbuf, sizeof ldbuf);
            } else {
                snprintf(lmbuf, sizeof lmbuf, "%u", ms->lastsuccessfulstore);
                snprintf(ldbuf, sizeof ldbuf, "%.3f", ms->lastsaveseconds);
            }
            row[9] = c1(lmbuf); row[10] = c1(ldbuf);
        } else {
            row[9] = c1("-"); row[10] = c1("-");
        }
        /* last save status */
        if (ms->lastsuccessfulstore > 0 || ms->lastsavestatus > 0) {
            char sb[40];
            const char *s = last_save_status_str(ms->lastsavestatus, sb, sizeof sb);
            row[11] = ca(s, last_save_status_color(ms->lastsavestatus));
        } else {
            row[11] = c1("-");
        }
        /* last save version + checksum */
        if (ms->lastsuccessfulstore > 0 && (ms->lastsavestatus == 0 || ms->lastsavestatus >= 2) && ms->hasLastSaveMeta) {
            const char *vcol = (ms->lastsavemetaversion == cl->highestSavedMetaversion) ? "4" : "8";
            decimal_number((int64_t)ms->lastsavemetaversion, " ", lvbuf, sizeof lvbuf);
            row[12] = ca(lvbuf, vcol);
            const char *ccol = "8";
            if (ms->lastsavemetaversion == cl->highestSavedMetaversion)
                ccol = (ms->lastsavemetachecksum == cl->highestMetaversionChecksum) ? "4" : "1";
            snprintf(lcbuf, sizeof lcbuf, "%08X", ms->lastsavemetachecksum);
            row[13] = ca(lcbuf, ccol);
        } else {
            row[12] = c1("-"); row[13] = c1("-");
        }
        /* exports checksum */
        if (ms->hasExportsChecksum) {
            const char *ecol = (ms->exportschecksum != cl->masterExportschecksum) ? "1" : "4";
            snprintf(ecbuf, sizeof ecbuf, "%016llX", (unsigned long long)ms->exportschecksum);
            row[14] = ca(ecbuf, ecol);
        } else {
            row[14] = c1("-");
        }
        table_append(t, 15, row);
    }
    free(list);
    table_print(t);
}

/* pctCell (sections.go): percentage cell colored by usage threshold. */
static cell pct_cell(const char *text, uint64_t used, uint64_t total) {
    const char *c = usage_color(used, total);
    return c[0] ? ca(text, c) : c1(text);
}

/* ---------- MB: metadata backup loggers ---------- */
void section_MB(DataProvider *dp, int order, int rev) {
    Table *t;
    if (!g_ttymode) t = table_new("metadata backup loggers", 2, "");
    else { t = table_new("Metadata Backup Loggers", 2, "r"); table_header(t, 2, (cell[]){ c1("ip/host"), c1("version") }); }
    int n = 0;
    Metalogger *mls = dp_get_metaloggers(dp, &n);
    sort_metaloggers(mls, n, order, rev);
    for (int i = 0; i < n; i++)
        table_append(t, 2, (cell[]){ c1(mls[i].host), c1(mls[i].strver) });
    table_print(t);
}

/* maintStr (sections.go). */
static const char *maint_str(const ChunkServer *cs, int leaderfound, int tty, char *buf, size_t sz) {
    if (!leaderfound) return tty ? "not available" : "-";
    if ((cs->flags & 6) == 0) return tty ? "off" : "maintenance_off";
    if ((cs->flags & 6) == 2) { if (tty) { snprintf(buf, sz, "on (%s)", cs->mmto); return buf; } return "maintenance_on"; }
    if (tty) { snprintf(buf, sz, "on (temp ; %s)", cs->mmto); return buf; }
    return "maintenance_tmp_on";
}

/* ---------- CS: chunkservers ---------- */
void section_CS(DataProvider *dp, Cluster *cl, int order, int rev) {
    int n = 0;
    ChunkServer *css = dp_get_chunkservers(dp, &n);
    sort_chunkservers(css, n, order, rev);
    int leaderfound = cl->leaderfound;
    MasterConn *master = cluster_master(cl);
    char b1[40], b2[40], b3[40], b4[40], mbuf[48];

    Table *t;
    if (g_ttymode) {
        t = table_new("Chunkservers", 17, "r");
        table_header(t, 10, (cell[]){ c1(""),c1(""),c1(""),c1(""),c1(""),c1(""),c1(""),c1(""),
            cspan("'regular' hdd space","",4), cspan("'marked for removal' hdd space","",5) });
        table_header(t, 9, (cell[]){ c1("ip/host"),c1("port"),c1("id"),c1("labels"),c1("version"),
            c1("queue"),c1("queue state"),c1("maintenance"), cspan("---","",9) });
        table_header(t, 17, (cell[]){ c1(""),c1(""),c1(""),c1(""),c1(""),c1(""),c1(""),c1(""),
            c1("chunks"),c1("used"),c1("total"),c1("% used"),c1("status"),c1("chunks"),c1("used"),c1("total"),c1("% used") });
    } else {
        t = table_new("chunkservers", 15, "");
    }
    for (int i = 0; i < n; i++) {
        ChunkServer *cs = &css[i];
        if (!cs_is_connected(cs)) continue;
        char ipd[300];
        if (strcmp(cs->strip, cs->stroip) != 0 && !g_ttymode) snprintf(ipd, sizeof ipd, "%s -> %s", cs->stroip, cs->strip);
        else snprintf(ipd, sizeof ipd, "%s", cs->host);
        char regperc[16] = "-", tdperc[16] = "-";
        if (cs->total > 0) snprintf(regperc, sizeof regperc, "%.2f%%", (double)cs->used * 100.0 / (double)cs->total);
        if (cs->tdtotal > 0) snprintf(tdperc, sizeof tdperc, "%.2f%%", (double)cs->tdused * 100.0 / (double)cs->tdtotal);
        const char *maint = maint_str(cs, leaderfound, g_ttymode, mbuf, sizeof mbuf);

        cell verCell, queueCell, maintCell;
        if (g_ttymode) {
            if (master && ver_cmp(cs->version, master->version) < 0) verCell = ca(cs->strver, "3");
            else if (master) verCell = ca(cs->strver, "4");
            else verCell = c1(cs->strver);
            switch (cs->queueState) {
            case CS_LOAD_OVERLOADED:     queueCell = ca(cs->queueStateStr, "1"); break;
            case CS_LOAD_REBALANCE:      queueCell = ca(cs->queueStateStr, "5"); break;
            case CS_LOAD_FAST_REBALANCE: queueCell = ca(cs->queueStateStr, "6"); break;
            case CS_LOAD_GRACEFUL:       queueCell = ca(cs->queueStateStr, "3"); break;
            default:                     queueCell = ca(cs->queueStateStr, "4"); break;
            }
            if (leaderfound && (cs->flags & 6) != 0) maintCell = ca(maint, "3");
            else if (leaderfound) maintCell = ca(maint, "4");
            else maintCell = c1(maint);
        } else {
            verCell = c1(cs->strver); queueCell = c1(cs->queueStateStr); maintCell = c1(maint);
        }
        char portb[12], csidb[12], qb[16];
        snprintf(portb, sizeof portb, "%d", cs->port);
        snprintf(csidb, sizeof csidb, "%d", cs->csid);
        snprintf(qb, sizeof qb, "%u", cs->queue);

        cell mfr = c1("-");
        if (cs->tdchunks != 0 && leaderfound) {
            if (cs->mfrstatus == MFRSTATUS_INPROGRESS) mfr = ca("NOT READY", "3");
            else if (cs->mfrstatus == MFRSTATUS_READY) mfr = ca("READY", "4");
            else mfr = c1("NOT READY");
        }
        char chb[16], tdchb[16];
        snprintf(chb, sizeof chb, "%u", cs->chunks);
        snprintf(tdchb, sizeof tdchb, "%u", cs->tdchunks);
        if (g_ttymode) {
            hn(cs->used, b1, sizeof b1); hn(cs->total, b2, sizeof b2);
            hn(cs->tdused, b3, sizeof b3); hn(cs->tdtotal, b4, sizeof b4);
            table_append(t, 17, (cell[]){ c1(ipd), c1(portb), c1(csidb), c1(cs->labelstr), verCell, c1(qb), queueCell, maintCell,
                c1(chb), c1(b1), c1(b2), pct_cell(regperc, cs->used, cs->total), mfr,
                c1(tdchb), c1(b3), c1(b4), pct_cell(tdperc, cs->tdused, cs->tdtotal) });
        } else {
            snprintf(b1, sizeof b1, "%llu", (unsigned long long)cs->used);
            snprintf(b2, sizeof b2, "%llu", (unsigned long long)cs->total);
            snprintf(b3, sizeof b3, "%llu", (unsigned long long)cs->tdused);
            snprintf(b4, sizeof b4, "%llu", (unsigned long long)cs->tdtotal);
            table_append(t, 15, (cell[]){ c1(ipd), c1(portb), c1(csidb), c1(cs->labelstr), verCell, c1(qb), queueCell, maintCell,
                c1(chb), c1(b1), c1(b2), mfr, c1(tdchb), c1(b3), c1(b4) });
        }
    }
    table_print(t);

    /* disconnected */
    int nd = 0;
    for (int i = 0; i < n; i++) if (!cs_is_connected(&css[i])) nd++;
    if (nd > 0) {
        Table *dt;
        if (!g_ttymode) dt = table_new("disconnected chunk servers", 4, "");
        else { dt = table_new("Disconnected chunkservers", 4, ""); table_header(dt, 4, (cell[]){ c1("ip/host"),c1("port"),c1("id"),c1("maintenance") }); }
        for (int i = 0; i < n; i++) {
            ChunkServer *cs = &css[i];
            if (cs_is_connected(cs)) continue;
            char ipd[300];
            if (strcmp(cs->strip, cs->stroip) != 0) snprintf(ipd, sizeof ipd, "%s -> %s", cs->stroip, cs->strip);
            else snprintf(ipd, sizeof ipd, "%s", cs->strip);
            char portb[12], csidb[12];
            snprintf(portb, sizeof portb, "%d", cs->port);
            snprintf(csidb, sizeof csidb, "%d", cs->csid);
            table_append(dt, 4, (cell[]){ c1(ipd), c1(portb), c1(csidb), c1(maint_str(cs, leaderfound, g_ttymode, mbuf, sizeof mbuf)) });
        }
        table_print(dt);
    }
}

/* ---------- HD: disks ---------- */
const char *hdd_status_str(const HDD *h, char *out, size_t sz) {
    out[0] = 0; size_t pos = 0; int first = 1;
    #define ADD(s) do { int w = snprintf(out+pos, sz-pos, "%s%s", first?"":", ", s); if (w>0){pos+=(size_t)w;first=0;} } while (0)
    if (h->csvalid == CS_HDD_CS_TOO_OLD) { ADD("unknown (too old chunkserver)"); return out; }
    if (h->csvalid == CS_HDD_CS_UNREACHABLE) { ADD("unknown (unreachable chunkserver)"); return out; }
    if (h->flags & CS_HDD_INVALID) ADD("invalid");
    if ((h->flags & CS_HDD_DAMAGED) && !(h->flags & CS_HDD_SCANNING) && !(h->flags & CS_HDD_INVALID)) ADD("damaged");
    if (h->flags & CS_HDD_MFR) {
        if (h->mfrstatus == MFRSTATUS_VALIDATING) ADD("removal not ready (validating)");
        else if (h->mfrstatus == MFRSTATUS_INPROGRESS) ADD("removal not ready (in progress)");
        else if (h->mfrstatus == MFRSTATUS_READY) ADD("removal ready");
        else ADD("removal not ready (unrecognized status)");
    }
    if (h->flags & CS_HDD_SCANNING) ADD("scanning");
    if (h->flags == 0) { if (hdd_has_errors(h)) ADD("ok (errors)"); else ADD("ok"); }
    #undef ADD
    return out;
}

void section_HD(DataProvider *dp, int order, int rev, int hdperiod, int hdtime) {
    (void)order;
    HDD **hdds = NULL, **scan = NULL; int nh = 0, ns = 0;
    if (dp_get_hdds(dp, "ALL", &hdds, &nh, &scan, &ns) != 0) { printf("error: getHdds failed\n"); return; }
    int total = nh + ns;
    HDD **all = malloc((total ? total : 1) * sizeof(HDD *));
    for (int i = 0; i < nh; i++) all[i] = hdds[i];
    for (int i = 0; i < ns; i++) all[nh + i] = scan[i];
    sort_hdds(all, total, rev);

    Table *t;
    if (!g_ttymode) t = table_new("disks", 14, "");
    else {
        t = table_new("Disks", 15, "r");
        table_header(t, 15, (cell[]){ c1("IP path"),c1("chunks"),c1("last error"),c1("status"),
            c1("read"),c1("write"),c1("read"),c1("write"),c1("fsync"),c1("read"),c1("write"),c1("fsync"),
            c1("used"),c1("total"),c1("used %") });
    }
    int p = hdperiod;
    for (int idx = 0; idx < total; idx++) {
        HDD *h = all[idx];
        char lerror[32] = "-";
        if (hdd_is_valid(h)) {
            if (!hdd_has_errors(h)) snprintf(lerror, sizeof lerror, "no errors");
            else if (g_ttymode) {
                time_t tt = h->errtime; struct tm tm; localtime_r(&tt, &tm);
                strftime(lerror, sizeof lerror, "%Y-%m-%d %H:%M", &tm);
            } else snprintf(lerror, sizeof lerror, "%u", h->errtime);
        }
        char chunkstxt[16] = "-", usedtxt[40] = "-", totaltxt[40] = "-";
        if (hdd_is_valid(h)) {
            snprintf(chunkstxt, sizeof chunkstxt, "%u", h->chunkscnt);
            hn(h->used, usedtxt, sizeof usedtxt);
            hn(h->total, totaltxt, sizeof totaltxt);
        }
        char statusbuf[256]; hdd_status_str(h, statusbuf, sizeof statusbuf);
        cell statusCell, errCell;
        if (g_ttymode) {
            if (h->flags & (CS_HDD_DAMAGED | CS_HDD_INVALID)) statusCell = ca(statusbuf, "1");
            else if (h->flags & CS_HDD_MFR) statusCell = ca(statusbuf, "3");
            else statusCell = ca(statusbuf, "4");
            if (hdd_is_valid(h) && hdd_has_errors(h)) errCell = ca(lerror, "1");
            else if (hdd_is_valid(h)) errCell = ca(lerror, "4");
            else errCell = c1(lerror);
        } else {
            statusCell = c1(statusbuf); errCell = c1(lerror);
        }
        cell row[15]; int nc = 0;
        row[nc++] = c1(h->ippath); row[nc++] = c1(chunkstxt); row[nc++] = errCell; row[nc++] = statusCell;
        int idle = h->rbw[p]==0 && h->wbw[p]==0 && h->usecreadmax[p]==0 && h->usecwritemax[p]==0 &&
                   h->usecfsyncmax[p]==0 && h->rops[p]==0 && h->wops[p]==0;
        uint32_t rtime = h->usecreadmax[p], wtime = h->usecwritemax[p], ftime = h->usecfsyncmax[p];
        if (hdtime == 1) { rtime = (uint32_t)h->usecreadavg[p]; wtime = (uint32_t)h->usecwriteavg[p]; ftime = (uint32_t)h->usecfsyncavg[p]; }
        char rb[48], wb[48], rt[24], wt[24], ft[24], ro[16], wo[16], fo[16];
        if (idle) {
            for (int k = 0; k < 8; k++) row[nc++] = c1("-");
        } else if (g_ttymode) {
            char rbw[40], wbw[40]; hn(h->rbw[p], rbw, sizeof rbw); hn(h->wbw[p], wbw, sizeof wbw);
            snprintf(rb, sizeof rb, "%s/s", rbw); snprintf(wb, sizeof wb, "%s/s", wbw);
            snprintf(rt, sizeof rt, "%u us", rtime); snprintf(wt, sizeof wt, "%u us", wtime); snprintf(ft, sizeof ft, "%u us", ftime);
            snprintf(ro, sizeof ro, "%u", h->rops[p]); snprintf(wo, sizeof wo, "%u", h->wops[p]); snprintf(fo, sizeof fo, "%u", h->fsyncops[p]);
            row[nc++]=c1(rb); row[nc++]=c1(wb); row[nc++]=c1(rt); row[nc++]=c1(wt); row[nc++]=c1(ft); row[nc++]=c1(ro); row[nc++]=c1(wo); row[nc++]=c1(fo);
        } else {
            snprintf(rb, sizeof rb, "%llu", (unsigned long long)h->rbw[p]);
            snprintf(wb, sizeof wb, "%llu", (unsigned long long)h->wbw[p]);
            snprintf(rt, sizeof rt, "%u", rtime); snprintf(wt, sizeof wt, "%u", wtime); snprintf(ft, sizeof ft, "%u", ftime);
            snprintf(ro, sizeof ro, "%u", h->rops[p]); snprintf(wo, sizeof wo, "%u", h->wops[p]); snprintf(fo, sizeof fo, "%u", h->fsyncops[p]);
            row[nc++]=c1(rb); row[nc++]=c1(wb); row[nc++]=c1(rt); row[nc++]=c1(wt); row[nc++]=c1(ft); row[nc++]=c1(ro); row[nc++]=c1(wo); row[nc++]=c1(fo);
        }
        if (g_ttymode) {
            if (h->flags & CS_HDD_SCANNING) {
                char sp[24]; snprintf(sp, sizeof sp, "%llu%%", (unsigned long long)h->used);
                row[nc++] = cspan(sp, "r", 3);
            } else {
                char perc[16] = "-";
                if (h->total > 0) snprintf(perc, sizeof perc, "%.2f%%", (double)h->used * 100.0 / (double)h->total);
                row[nc++] = c1(usedtxt); row[nc++] = c1(totaltxt); row[nc++] = pct_cell(perc, h->used, h->total);
            }
            table_append(t, nc, row);
        } else {
            char ub[24], tb[24];
            if (h->flags & CS_HDD_SCANNING) {
                snprintf(ub, sizeof ub, "%llu", (unsigned long long)h->used);
                row[nc++] = c1("progress:"); row[nc++] = c1(ub);
            } else if (hdd_is_valid(h)) {
                snprintf(ub, sizeof ub, "%llu", (unsigned long long)h->used);
                snprintf(tb, sizeof tb, "%llu", (unsigned long long)h->total);
                row[nc++] = c1(ub); row[nc++] = c1(tb);
            } else { row[nc++] = c1("-"); row[nc++] = c1("-"); }
            table_append(t, nc, row);
        }
    }
    table_print(t);
    for (int i = 0; i < nh; i++) free(hdds[i]);
    for (int i = 0; i < ns; i++) free(scan[i]);
    free(hdds); free(scan); free(all);
}

/* ---------- EX: exports ---------- */
void section_EX(DataProvider *dp, Cluster *cl, int order, int rev) {
    int n = 0;
    ExportsEntry *ex = dp_get_exports(dp, &n);
    sort_exports(ex, n, order, rev);
    int hasUmask = mc_has_feature(cluster_master(cl), FEATURE_EXPORT_UMASK);
    int hasDisables = mc_has_feature(cluster_master(cl), FEATURE_EXPORT_DISABLES);
    int cols = 17 + (hasUmask ? 1 : 0) + (hasDisables ? 1 : 0);

    Table *t;
    if (!g_ttymode) t = table_new("exports", cols, "");
    else {
        t = table_new("Exports", cols, "");
        cell hdr[19]; int h = 0;
        const char *base[] = {"ip from","ip to","path","minversion","alldirs","password","ro/rw",
            "restrict ip","ignore gid","admin","map root uid","map root gid","map user uid","map user gid",
            "allowed sclasses","trashretention min","trashretention max"};
        for (int i = 0; i < 17; i++) hdr[h++] = c1(base[i]);
        if (hasUmask) hdr[h++] = c1("global umask");
        if (hasDisables) hdr[h++] = c1("disables mask");
        table_header(t, cols, hdr);
    }
    for (int i = 0; i < n; i++) {
        ExportsEntry *e = &ex[i];
        cell row[19]; int c = 0;
        const char *path = e->meta == 1 ? ". (META)" : e->path;
        row[c++] = c1(e->stripfrom); row[c++] = c1(e->stripto); row[c++] = c1(path); row[c++] = c1(e->strver);
        row[c++] = e->meta == 1 ? c1("-") : c1((e->exportflags & 1) ? "yes" : "no");           /* alldirs */
        row[c++] = c1((e->exportflags & 2) ? "yes" : "no");                                      /* password */
        row[c++] = c1((e->sesflags & 1) ? "ro" : "rw");                                          /* ro/rw */
        row[c++] = c1((e->sesflags & 2) ? "no" : "yes");                                         /* restrict ip */
        if (e->meta == 1) { row[c++] = c1("-"); row[c++] = c1("-"); }
        else { row[c++] = c1((e->sesflags & 4) ? "yes" : "no"); row[c++] = c1((e->sesflags & 8) ? "yes" : "no"); }
        char ruid[16], rgid[16], muid[16], mgid[16], scg[80], trmin[40], trmax[40], um[16], dis[400];
        if (e->meta == 1) { row[c++] = c1("-"); row[c++] = c1("-"); }
        else { snprintf(ruid, sizeof ruid, "%u", e->rootuid); snprintf(rgid, sizeof rgid, "%u", e->rootgid);
               row[c++] = c1(ruid); row[c++] = c1(rgid); }
        if (e->meta == 1 || !(e->sesflags & 16)) { row[c++] = c1("-"); row[c++] = c1("-"); }
        else { snprintf(muid, sizeof muid, "%u", e->mapalluid); snprintf(mgid, sizeof mgid, "%u", e->mapallgid);
               row[c++] = c1(muid); row[c++] = c1(mgid); }
        if (g_ttymode) snprintf(scg, sizeof scg, "%04X (%s)", e->sclassgroups, e->sclassgroupsStr);
        else snprintf(scg, sizeof scg, "%04X", e->sclassgroups);
        row[c++] = c1(scg);
        if (e->mintrashretention >= 0 && e->maxtrashretention >= 0) {
            if (g_ttymode) { timeduration_to_shortstr(e->mintrashretention, "", trmin, sizeof trmin);
                             timeduration_to_shortstr(e->maxtrashretention, "", trmax, sizeof trmax); }
            else { snprintf(trmin, sizeof trmin, "%lld", (long long)e->mintrashretention);
                   snprintf(trmax, sizeof trmax, "%lld", (long long)e->maxtrashretention); }
            row[c++] = c1(trmin); row[c++] = c1(trmax);
        } else { row[c++] = c1("-"); row[c++] = c1("-"); }
        if (hasUmask) {
            if (e->umaskval < 0) row[c++] = c1("-");
            else { snprintf(um, sizeof um, "%03o", e->umaskval); row[c++] = c1(um); }
        }
        if (hasDisables) {
            if (g_ttymode) { char dn[256]; disablesmask_to_string(e->disables, dn, sizeof dn);
                             snprintf(dis, sizeof dis, "%08X (%s)", e->disables, dn); }
            else snprintf(dis, sizeof dis, "%08X", e->disables);
            row[c++] = c1(dis);
        }
        table_append(t, cols, row);
    }
    table_print(t);
}

/* ---------- MS: active mounts (parameters) ---------- */
void section_MS(DataProvider *dp, Cluster *cl, int order, int rev) {
    int n = 0;
    Session *ss = dp_get_sessions(dp, &n);
    sort_sessions(ss, n, order, rev);
    int hasUmask = mc_has_feature(cluster_master(cl), FEATURE_EXPORT_UMASK);
    int hasDisables = mc_has_feature(cluster_master(cl), FEATURE_EXPORT_DISABLES);
    int cols = 18 + (hasUmask ? 1 : 0) + (hasDisables ? 1 : 0);

    Table *t;
    if (!g_ttymode) t = table_new("active mounts, parameters", cols, "");
    else {
        t = table_new("Active mounts (parameters)", cols, "");
        cell hdr[20]; int h = 0;
        const char *base[] = {"session id","ip/host","mount point","open files","# of connections","version",
            "root dir","ro/rw","restrict ip","ignore gid","admin","map root uid","map root gid","map user uid",
            "map user gid","allowed sclasses","trashretention min","trashretention max"};
        for (int i = 0; i < 18; i++) hdr[h++] = c1(base[i]);
        if (hasUmask) hdr[h++] = c1("global umask");
        if (hasDisables) hdr[h++] = c1("disables mask");
        table_header(t, cols, hdr);
    }
    for (int i = 0; i < n; i++) {
        Session *s = &ss[i];
        if (s->nsocks == 0) continue;
        cell row[20]; int c = 0;
        char sid[24], of[16], nso[8], scg[16], trmin[40], trmax[40], um[16], dis[400], ruid[16], rgid[16], muid[16], mgid[16];
        session_str(s, sid, sizeof sid);
        snprintf(of, sizeof of, "%u", s->openfiles);
        snprintf(nso, sizeof nso, "%u", s->nsocks);
        const char *path = s->meta == 1 ? ". (META)" : s->path;
        row[c++] = c1(sid); row[c++] = c1(s->host); row[c++] = c1(s->info); row[c++] = c1(of);
        row[c++] = c1(nso); row[c++] = c1(s->strver); row[c++] = c1(path);
        row[c++] = c1((s->sesflags & 1) ? "ro" : "rw");
        row[c++] = c1((s->sesflags & 2) ? "no" : "yes");
        if (s->meta == 1) { row[c++] = c1("-"); row[c++] = c1("-"); }
        else { row[c++] = c1((s->sesflags & 4) ? "yes" : "no"); row[c++] = c1((s->sesflags & 8) ? "yes" : "no"); }
        if (s->meta == 1) { row[c++] = c1("-"); row[c++] = c1("-"); }
        else { snprintf(ruid, sizeof ruid, "%u", s->rootuid); snprintf(rgid, sizeof rgid, "%u", s->rootgid); row[c++] = c1(ruid); row[c++] = c1(rgid); }
        if (s->meta == 1 || !(s->sesflags & 16)) { row[c++] = c1("-"); row[c++] = c1("-"); }
        else { snprintf(muid, sizeof muid, "%u", s->mapalluid); snprintf(mgid, sizeof mgid, "%u", s->mapallgid); row[c++] = c1(muid); row[c++] = c1(mgid); }
        snprintf(scg, sizeof scg, "%04X", s->sclassgroups); row[c++] = c1(scg);
        if (s->mintrashretention >= 0 && s->maxtrashretention >= 0) {
            if (g_ttymode) { timeduration_to_shortstr(s->mintrashretention, "", trmin, sizeof trmin); timeduration_to_shortstr(s->maxtrashretention, "", trmax, sizeof trmax); }
            else { snprintf(trmin, sizeof trmin, "%lld", (long long)s->mintrashretention); snprintf(trmax, sizeof trmax, "%lld", (long long)s->maxtrashretention); }
            row[c++] = c1(trmin); row[c++] = c1(trmax);
        } else { row[c++] = c1("-"); row[c++] = c1("-"); }
        if (hasUmask) { if (s->umaskval < 0) row[c++] = c1("-"); else { snprintf(um, sizeof um, "%03o", s->umaskval); row[c++] = c1(um); } }
        if (hasDisables) {
            if (g_ttymode) { char dn[256]; disablesmask_to_string(s->disables, dn, sizeof dn); snprintf(dis, sizeof dis, "%08X (%s)", s->disables, dn); }
            else snprintf(dis, sizeof dis, "%08X", s->disables);
            row[c++] = c1(dis);
        }
        table_append(t, cols, row);
    }
    table_print(t);

    int ninact = 0;
    for (int i = 0; i < n; i++) if (ss[i].nsocks == 0) ninact++;
    if (ninact > 0) {
        Table *it;
        if (!g_ttymode) it = table_new("inactive mounts, parameters", 5, "");
        else { it = table_new("Inactive mounts (parameters)", 5, ""); table_header(it, 5, (cell[]){ c1("session id"),c1("ip/host"),c1("mount point"),c1("open files"),c1("expires") }); }
        for (int i = 0; i < n; i++) {
            Session *s = &ss[i];
            if (s->nsocks != 0) continue;
            char sid[24], of[16], exp[40];
            session_str(s, sid, sizeof sid);
            snprintf(of, sizeof of, "%u", s->openfiles);
            timeduration_to_shortstr((int64_t)s->expire, "", exp, sizeof exp);
            table_append(it, 5, (cell[]){ c1(sid), c1(s->host), c1(s->info), c1(of), c1(exp) });
        }
        table_print(it);
    }
}

/* ---------- MO: per-session operation counters ---------- */
static const char *mo_keys16[16] = {"statfs","getattr","setattr","lookup","mkdir","rmdir","symlink","readlink","mknod","unlink","rename","link","readdir","open","read","write"};
static const char *mo_keys28[28] = {"statfs","getattr","setattr","lookup","mkdir","rmdir","symlink","readlink","mknod","unlink","rename","link","readdir","open","rchunk","wchunk","read","write","fsync","snapshot","truncate","getxattr","setxattr","getfacl","setfacl","create","lock","meta"};

void section_MO(DataProvider *dp, int order, int rev, int data) {
    int n = 0;
    Session *ss = dp_get_sessions(dp, &n);
    /* only real mounts (path != ".") */
    Session **ms = malloc((n ? n : 1) * sizeof(Session *)); int nm = 0;
    for (int i = 0; i < n; i++) if (strcmp(ss[i].path, ".") != 0) ms[nm++] = &ss[i];
    sort_sessions_mo(ms, nm, order, rev, data);

    int sn = dp->statsToShow;
    const char *const *keys = sn <= 16 ? mo_keys16 : mo_keys28;
    int cols = 3 + sn;
    const char *period = data != 0 ? "current" : "last";

    Table *t;
    if (!g_ttymode) t = table_new("active mounts, operations", cols, "");
    else {
        t = table_new("Active mounts (operations)", cols, "");
        const char *attrs[3 + 28];
        for (int i = 0; i < cols; i++) attrs[i] = "r";
        attrs[1] = "l";
        table_defattr(t, cols, attrs);
        char ophdr[40]; snprintf(ophdr, sizeof ophdr, "operations %s hour", period);
        table_header(t, 3, (cell[]){ c1(""), c1(""), cspan(ophdr, "", sn + 1) });
        table_header(t, 3, (cell[]){ c1("host/ip"), c1("mount point"), cspan("---", "", sn + 1) });
        cell hdr[3 + 28]; int h = 0;
        hdr[h++] = c1(""); hdr[h++] = c1("");
        for (int i = 0; i < sn; i++) hdr[h++] = c1(keys[i]);
        hdr[h++] = c1("total");
        table_header(t, h, hdr);
    }
    for (int i = 0; i < nm; i++) {
        Session *s = ms[i];
        const uint32_t *stats = data != 0 ? s->statsC : s->statsL;
        cell row[3 + 28]; int c = 0;
        row[c++] = c1(s->host); row[c++] = c1(s->info);
        uint64_t total = 0;
        char nums[28][16];
        for (int k = 0; k < sn; k++) { uint32_t v = stats[k]; total += v; snprintf(nums[k], sizeof nums[k], "%u", v); row[c++] = c1(nums[k]); }
        char tb[24]; snprintf(tb, sizeof tb, "%llu", (unsigned long long)total); row[c++] = c1(tb);
        table_append(t, c, row);
    }
    free(ms);
    table_print(t);
}

/* ---------- OF: open files ---------- */
void section_OF(DataProvider *dp, uint32_t sessionid, int order, int rev) {
    int n = 0;
    OpenFile *of = dp_get_openfiles(dp, sessionid, &n);
    sort_openfiles(of, n, order, rev);
    Table *t;
    if (!g_ttymode) t = table_new("open file", 5, "");
    else { t = table_new("Open Files", 5, ""); table_header(t, 5, (cell[]){ c1("session id"),c1("ip/host"),c1("mount point"),c1("inode"),c1("path") }); }
    for (int i = 0; i < n; i++) {
        OpenFile *f = &of[i];
        char sid[16], ino[16];
        snprintf(sid, sizeof sid, "%u", f->sessionid);
        snprintf(ino, sizeof ino, "%u", f->inode);
        if (f->npaths == 0) table_append(t, 5, (cell[]){ c1(sid), c1(f->host), c1(f->info), c1(ino), c1("unknown") });
        else for (int p = 0; p < f->npaths; p++) table_append(t, 5, (cell[]){ c1(sid), c1(f->host), c1(f->info), c1(ino), c1(f->paths[p]) });
    }
    table_print(t);
}

/* ---------- AL: acquired locks ---------- */
void section_AL(DataProvider *dp, uint32_t inode, int order, int rev) {
    int n = 0;
    AcquiredLock *al = dp_get_acquiredlocks(dp, inode, &n);
    sort_acquiredlocks(al, n, order, rev);
    Table *t;
    if (!g_ttymode) t = table_new("acquired locks", 10, "");
    else { t = table_new("Acquired Locks", 10, "r"); table_header(t, 10, (cell[]){ c1("inode"),c1("session id"),c1("ip/host"),c1("mount point"),c1("lock type"),c1("owner"),c1("pid"),c1("start"),c1("end"),c1("r/w") }); }
    for (int i = 0; i < n; i++) {
        AcquiredLock *l = &al[i];
        char inob[16], sid[16], own[24], pidb[16], startb[24], endb[24];
        snprintf(inob, sizeof inob, "%u", l->inode);
        snprintf(sid, sizeof sid, "%u", l->sessionid);
        snprintf(own, sizeof own, "%llu", (unsigned long long)l->owner);
        if (l->pid == 0 && l->start == 0 && l->end == 0) { snprintf(pidb, sizeof pidb, "-1"); snprintf(startb, sizeof startb, "0"); snprintf(endb, sizeof endb, "EOF"); }
        else {
            snprintf(pidb, sizeof pidb, "%u", l->pid);
            snprintf(startb, sizeof startb, "%llu", (unsigned long long)l->start);
            if (l->end > 0x7FFFFFFFFFFFFFFFULL) snprintf(endb, sizeof endb, "EOF");
            else snprintf(endb, sizeof endb, "%llu", (unsigned long long)l->end);
        }
        const char *rw = "UNKNOWN";
        if (l->ctype == MFS_LOCK_TYPE_SHARED) rw = "READ(SHARED)";
        else if (l->ctype == MFS_LOCK_TYPE_EXCLUSIVE) rw = "WRITE(EXCLUSIVE)";
        table_append(t, 10, (cell[]){ c1(inob), c1(sid), c1(l->host), c1(l->info), c1(l->locktype), c1(own), c1(pidb), c1(startb), c1(endb), c1(rw) });
    }
    table_print(t);
}

/* ---------- PA: override patterns ---------- */
void section_PA(DataProvider *dp, int order, int rev) {
    int n = 0;
    OPattern *op = dp_get_opatterns(dp, &n);
    sort_opatterns(op, n, order, rev);
    Table *t;
    if (!g_ttymode) t = table_new("override patterns", 7, "");
    else { t = table_new("Override Patterns", 7, ""); table_header(t, 7, (cell[]){ c1("pattern"),c1("euid"),c1("egid"),c1("priority"),c1("storage class"),c1("trash retention"),c1("extra attributes") });
        const char *def[7] = {"r","r","r","r","r","r","r"}; table_defattr(t, 7, def); }
    for (int i = 0; i < n; i++) {
        OPattern *p = &op[i];
        const char *scn = p->hasSclass ? p->sclassname : "-";
        char tr[24] = "-", eat[300] = "-", prio[8];
        if (p->hasTrashretention) { if (g_ttymode) hours_to_str((int64_t)p->trashretention, "", tr, sizeof tr); else snprintf(tr, sizeof tr, "%u", p->trashretention); }
        if (strcmp(p->eattrstr, "-") != 0) {
            if (g_ttymode) snprintf(eat, sizeof eat, "%s", p->eattrstr);
            else snprintf(eat, sizeof eat, "%02X,%02X:%s", p->seteattr, p->clreattr, p->eattrstr);
        }
        snprintf(prio, sizeof prio, "%u", p->priority);
        table_append(t, 7, (cell[]){ c1(p->globname), c1(p->euidstr), c1(p->egidstr), c1(prio), c1(scn), c1(tr), c1(eat) });
    }
    table_print(t);
}

/* ---------- QU: quotas ---------- */
void section_QU(DataProvider *dp, Cluster *cl, int order, int rev) {
    int n = 0;
    Quota *qs = dp_get_quotas(dp, &n);
    sort_quotas(qs, n, order, rev);
    int hasGrace = mc_has_feature(cluster_master(cl), FEATURE_DEFAULT_GRACEPERIOD);
    Table *t;
    if (!g_ttymode) t = table_new("active quotas", 16, "");
    else {
        t = table_new("Active quotas", 23, "");
        table_header(t, 4, (cell[]){ c1("path"), cspan("soft quota","",6), cspan("hard quota","",4), cspan("current values","",12) });
        table_header(t, 23, (cell[]){ c1("path"),c1("grace period"),c1("time to expire"),c1("s.inodes"),c1("s.length"),c1("s.size"),c1("s.realsize"),
            c1("h.inodes"),c1("h.length"),c1("h.size"),c1("h.realsize"),c1("inodes"),c1("%soft"),c1("%hard"),c1("length"),c1("%soft"),c1("%hard"),
            c1("size"),c1("%soft"),c1("%hard"),c1("realsize"),c1("%soft"),c1("%hard") });
    }
    for (int i = 0; i < n; i++) {
        Quota *q = &qs[i];
        int graceDefault = 0;
        if (hasGrace && (q->exceeded & 2)) { q->exceeded &= 1; graceDefault = 1; }
        cell row[23]; int c = 0;
        row[c++] = c1(q->path);
        char gp[48];
        if (q->graceperiod > 0) { timeduration_to_shortstr((int64_t)q->graceperiod, "", gp, sizeof gp); if (graceDefault) strncat(gp, " (default)", sizeof gp - strlen(gp) - 1); row[c++] = c1(gp); }
        else row[c++] = c1("default");
        char tte[40];
        if (q->timetoblock < 0xFFFFFFFF) { if (q->timetoblock > 0) { timeduration_to_shortstr((int64_t)q->timetoblock, "", tte, sizeof tte); row[c++] = c1(tte); } else row[c++] = c1("expired"); }
        else row[c++] = c1("-");
        /* soft+hard limit cells */
        char ibuf[8][40]; int ib = 0;
        #define IVAL(flag, v) ( (q->qflags & (flag)) ? (snprintf(ibuf[ib], sizeof ibuf[0], "%u", (v)), c1(ibuf[ib++])) : c1("-") )
        #define HVAL(flag, v) ( (q->qflags & (flag)) ? (hn((v), ibuf[ib], sizeof ibuf[0]), c1(ibuf[ib++])) : c1("-") )
        row[c++] = IVAL(1, q->sinodes); row[c++] = HVAL(2, q->slength); row[c++] = HVAL(4, q->ssize); row[c++] = HVAL(8, q->srealsize);
        row[c++] = IVAL(16, q->hinodes); row[c++] = HVAL(32, q->hlength); row[c++] = HVAL(64, q->hsize); row[c++] = HVAL(128, q->hrealsize);
        #undef IVAL
        #undef HVAL
        char cur_i[16], cur_l[40], cur_s[40], cur_r[40];
        char pbuf[12][24]; int pb = 0;
        #define PCT(flag, curv, lim, hard) ({ \
            cell _r; \
            if (!(q->qflags & (flag))) _r = c1("-"); \
            else if ((lim) == 0) _r = ca("inf", "1"); \
            else { const char *_col = "4"; \
                if (hard) { if ((lim) <= (curv)) _col = "1"; } \
                else { if ((lim) < (curv)) _col = (q->timetoblock > 0) ? "2" : "1"; } \
                snprintf(pbuf[pb], sizeof pbuf[0], "%.2f", 100.0 * (double)(curv) / (double)(lim)); _r = ca(pbuf[pb++], _col); } \
            _r; })
        snprintf(cur_i, sizeof cur_i, "%u", q->cinodes);
        row[c++] = c1(cur_i); row[c++] = PCT(1, (uint64_t)q->cinodes, (uint64_t)q->sinodes, 0); row[c++] = PCT(16, (uint64_t)q->cinodes, (uint64_t)q->hinodes, 1);
        hn(q->clength, cur_l, sizeof cur_l); row[c++] = c1(cur_l); row[c++] = PCT(2, q->clength, q->slength, 0); row[c++] = PCT(32, q->clength, q->hlength, 1);
        hn(q->csize, cur_s, sizeof cur_s); row[c++] = c1(cur_s); row[c++] = PCT(4, q->csize, q->ssize, 0); row[c++] = PCT(64, q->csize, q->hsize, 1);
        hn(q->crealsize, cur_r, sizeof cur_r); row[c++] = c1(cur_r); row[c++] = PCT(8, q->crealsize, q->srealsize, 0); row[c++] = PCT(128, q->crealsize, q->hrealsize, 1);
        #undef PCT
        table_append(t, c, row);
    }
    table_print(t);
}

/* ---------- SC: storage classes ---------- */
static const char *sc_counter_label(int i, int total) {
    static const char *six[6] = {"under(COPY)","under(EC)","exact(COPY)","exact(EC)","over(COPY)","over(EC)"};
    static const char *three[3] = {"chunks under","chunks exact","chunks over"};
    return total == 6 ? six[i] : three[i];
}
static const char *canbe_color(int c) { switch (c) { case 3: return "4"; case 2: return "3"; case 1: return "2"; case 4: return "2"; default: return "1"; } }
static const char *canbe_str(int c) { switch (c) { case 3: return "YES"; case 2: return "OVERLOADED"; case 1: return "NO SPACE"; case 4: return "EC ON HOLD"; default: return "NO"; } }
static const char *lmo_str(int o, const StorageClass *sc) {
    switch (o) { case 0: return "LOOSE"; case 1: return "STD"; case 2: return "STRICT"; default: return sclass_labelsmode_str(sc); }
}
static void rl_of(const StorageClassState *st, char *out, size_t sz) {
    if (sclass_state_is_ec(st)) snprintf(out, sz, "EC %d+%d", st->ecDataParts, st->ecChksumParts);
    else snprintf(out, sz, "COPIES: %d (1+%d)", st->nlabellist, st->nlabellist - 1);
}

void section_SC(DataProvider *dp, Cluster *cl, int order, int rev) {
    int n = 0;
    StorageClass *sc = dp_get_sclasses(dp, &n);
    sort_sclasses(sc, n, order, rev);
    MasterConn *m = cluster_master(cl);
    int showCopyEc = ver_atleast(m->version, 4, 5, 0);
    int showArchMin = ver_atleast(m->version, 4, 34, 0);
    int showLMO = mc_has_feature(m, FEATURE_LABELMODE_OVERRIDES);
    int showEGP = mc_has_feature(m, FEATURE_SCLASSGROUPS);

    int commonCols = 9 + (showArchMin ? 1 : 0) + (showEGP ? 2 : 0);
    int counterCols = showCopyEc ? 6 : 3;
    int cols = commonCols + 1 + counterCols + 1 + 3 + (showLMO ? 1 : 0);
    int plainCols = counterCols + 7;

    Table *t;
    if (!g_ttymode) {
        t = table_new("storage classes", plainCols, "");
    } else {
        t = table_new("Storage Classes", cols, "r");
        cell hdr[32]; int h = 0;
        hdr[h++] = c1("id"); hdr[h++] = c1("name");
        if (showEGP) { hdr[h++] = c1("join priority"); hdr[h++] = c1("export group"); }
        hdr[h++] = c1("admin only"); hdr[h++] = c1("labels mode"); hdr[h++] = c1("arch mode"); hdr[h++] = c1("arch delay");
        if (showArchMin) hdr[h++] = c1("arch min size");
        hdr[h++] = c1("min trashretention"); hdr[h++] = c1("files"); hdr[h++] = c1("dirs"); hdr[h++] = c1("state");
        for (int i = 0; i < counterCols; i++) hdr[h++] = c1(sc_counter_label(i, counterCols));
        hdr[h++] = c1("can be fulfilled");
        if (showLMO) hdr[h++] = c1("labels mode override");
        hdr[h++] = c1("redundancy level"); hdr[h++] = c1("labels"); hdr[h++] = c1("distribution");
        table_header(t, h, hdr);
    }

    if (g_ttymode) {
        for (int si = 0; si < n; si++) {
            StorageClass *s = &sc[si];
            int first = 1;
            for (int sti = 0; sti < s->nstates; sti++) {
                StorageClassState *st = &s->states[sti];
                cell row[32]; int c = 0;
                char idb[12], pb[12], egb[12], amin[40], mtr[24], fb[16], db[16];
                char labbuf[2048], uniq[64], rl[40];
                if (first) {
                    first = 0;
                    snprintf(idb, sizeof idb, "%d", s->sclassid);
                    row[c++] = c1(idb); row[c++] = c1(s->sclassname);
                    if (showEGP) {
                        if (s->hasPriority) { snprintf(pb, sizeof pb, "%d", s->priority); row[c++] = c1(pb); }
                        else row[c++] = c1("-");
                        snprintf(egb, sizeof egb, "%d", s->exportGroup); row[c++] = c1(egb);
                    }
                    char mt[24], ad[24];
                    sclass_mintrash_str(s, mt, sizeof mt);
                    sclass_archdelay_str(s, ad, sizeof ad);
                    row[c++] = c1(sclass_adminonly_str(s)); row[c++] = c1(sclass_labelsmode_str(s));
                    row[c++] = c1(s->archModeStr); row[c++] = c1(ad);
                    if (showArchMin) { hn(s->archMinSize, amin, sizeof amin); row[c++] = c1(amin); }
                    snprintf(mtr, sizeof mtr, "%s", mt);
                    snprintf(fb, sizeof fb, "%u", s->files); snprintf(db, sizeof db, "%u", s->dirs);
                    row[c++] = c1(mtr); row[c++] = c1(fb); row[c++] = c1(db);
                } else {
                    for (int i = 0; i < commonCols; i++) row[c++] = c1("");
                }
                if (st->defined != 0) row[c++] = c1(st->name);
                else row[c++] = ca(st->name, "8");
                int real = st->defined != 0 && st->hasCounter[0];
                char cbuf[6][24];
                for (int i = 0; i < counterCols; i++) {
                    int exact = (i == 2 && !sclass_state_is_ec(st)) || (i == 3 && sclass_state_is_ec(st));
                    if (real && (st->counters[i] > 0 || exact)) {
                        const char *ccol = "6";
                        if (i == 0 || i == 1) ccol = "3";
                        else if (i == 2) ccol = sclass_state_is_ec(st) ? "5" : "4";
                        else if (i == 3) ccol = sclass_state_is_ec(st) ? "4" : "5";
                        snprintf(cbuf[i], sizeof cbuf[i], "%llu", (unsigned long long)st->counters[i]);
                        row[c++] = ca(cbuf[i], ccol);
                    } else row[c++] = c1("-");
                }
                const char *cattr = st->defined == 0 ? "8" : canbe_color(st->canbefulfilled);
                row[c++] = ca(canbe_str(st->canbefulfilled), cattr);
                if (showLMO) row[c++] = c1(lmo_str(st->labelsmodeover, s));
                rl_of(st, rl, sizeof rl);
                labellist_fold_str(st->labellist, st->nlabellist, labbuf, sizeof labbuf);
                uniqmask_to_str(st->uniqmask, uniq, sizeof uniq);
                row[c++] = c1(rl); row[c++] = c1(labbuf); row[c++] = c1(uniq);
                table_append(t, c, row);
            }
        }
        table_print(t);
        return;
    }

    /* plaintext: COMMON row + per-defined-state rows */
    for (int si = 0; si < n; si++) {
        StorageClass *s = &sc[si];
        cell row[32]; int c = 0;
        char idb[12], pb[12], egb[12], amin[24], mt[24], ad[24], fb[16], db[16];
        snprintf(idb, sizeof idb, "%d", s->sclassid);
        row[c++] = c1("COMMON"); row[c++] = c1(idb); row[c++] = c1(s->sclassname);
        if (showEGP) { snprintf(pb, sizeof pb, "%d", s->priority); snprintf(egb, sizeof egb, "%d", s->exportGroup); row[c++] = c1(pb); row[c++] = c1(egb); }
        sclass_mintrash_str(s, mt, sizeof mt); sclass_archdelay_str(s, ad, sizeof ad);
        row[c++] = c1(sclass_adminonly_str(s)); row[c++] = c1(sclass_labelsmode_str(s));
        row[c++] = c1(s->archModeStr); row[c++] = c1(ad);
        if (showArchMin) { snprintf(amin, sizeof amin, "%llu", (unsigned long long)s->archMinSize); row[c++] = c1(amin); }
        snprintf(fb, sizeof fb, "%u", s->files); snprintf(db, sizeof db, "%u", s->dirs);
        row[c++] = c1(mt); row[c++] = c1(fb); row[c++] = c1(db);
        while (c < plainCols) row[c++] = c1("");
        table_append(t, plainCols, row);

        for (int sti = 0; sti < s->nstates; sti++) {
            StorageClassState *st = &s->states[sti];
            if (st->defined == 0) continue;
            cell r2[32]; int rc = 0;
            char idb2[12], cbuf[6][24], rl[40], labbuf[2048], uniq[64];
            snprintf(idb2, sizeof idb2, "%d", s->sclassid);
            r2[rc++] = c1(st->name); r2[rc++] = c1(idb2);
            int real = st->hasCounter[0];
            for (int i = 0; i < counterCols; i++) {
                if (real) { snprintf(cbuf[i], sizeof cbuf[i], "%llu", (unsigned long long)st->counters[i]); r2[rc++] = c1(cbuf[i]); }
                else r2[rc++] = c1("-");
            }
            r2[rc++] = c1(canbe_str(st->canbefulfilled));
            if (showLMO) r2[rc++] = c1(lmo_str(st->labelsmodeover, s));
            rl_of(st, rl, sizeof rl);
            labellist_fold_str(st->labellist, st->nlabellist, labbuf, sizeof labbuf);
            uniqmask_to_str(st->uniqmask, uniq, sizeof uniq);
            r2[rc++] = c1(rl); r2[rc++] = c1(labbuf); r2[rc++] = c1(uniq);
            if (!showLMO) r2[rc++] = c1("");
            table_append(t, rc, r2);
        }
    }
    table_print(t);
}

/* ---- public wrappers for json.c ---- */
const char *last_save_status_str_pub(uint8_t s, char *buf, size_t sz) { return last_save_status_str(s, buf, sz); }
const char *mc_type_str_pub(uint8_t t) { return mc_type_str(t); }
const char *canbe_str_pub(int c) { return canbe_str(c); }
const char *lmo_str_pub(int o, const StorageClass *sc) { return lmo_str(o, sc); }
