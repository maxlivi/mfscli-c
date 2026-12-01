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

/* dataprovider.c — port of dataprovider.go decoders.
 *
 * For now: getClusterInfo (the MATOCL_INFO decode used by -SIG/-SHE/-SMU).
 * List decoders (CS/HD/MS/…) get added alongside their sections.
 */
#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "MFSCommunication.h"

#define MASTER(dp) ((dp)->cluster->masterconn)

DataProvider *dp_new(Cluster *cluster, int donotresolve) {
    DataProvider *dp = calloc(1, sizeof *dp);
    dp->cluster = cluster;
    dp->donotresolve = donotresolve;
    dp->statsToShow = (cluster->masterconn && mc_has_feature(cluster->masterconn, FEATURE_SESSION_STATS_28)) ? 28 : 16;
    return dp;
}

void dp_free(DataProvider *dp) {
    if (!dp) return;
    free(dp->clusterinfo);
    if (dp->missingChunks) {
        for (int i = 0; i < dp->nMissingChunks; i++) {
            for (int p = 0; p < dp->missingChunks[i].npaths; p++)
                free(dp->missingChunks[i].paths[p]);
            free(dp->missingChunks[i].paths);
        }
        free(dp->missingChunks);
    }
    free(dp->chunkservers);
    free(dp->metaloggers);
    free(dp->exports);
    free(dp->sessions);
    free(dp->opatterns);
    if (dp->openfiles) {
        for (int i = 0; i < dp->nOpenfiles; i++) {
            for (int p = 0; p < dp->openfiles[i].npaths; p++) free(dp->openfiles[i].paths[p]);
            free(dp->openfiles[i].paths);
        }
        free(dp->openfiles);
    }
    free(dp->acqlocks);
    free(dp->quotas);
    if (dp->sclasses) {
        for (int i = 0; i < dp->nSclasses; i++)
            for (int s = 0; s < dp->sclasses[i].nstates; s++)
                free(dp->sclasses[i].states[s].labellist);
        free(dp->sclasses);
    }
    free(dp);
}

/* ---- chunk test field name tables (chunktest.go) ---- */
const char *const chunk_test_fields72[16] = {
    "del_invalid","ndel_invalid","del_unused","ndel_unused","del_dclean","ndel_dclean",
    "del_ogoal","ndel_ogoal","rep_ugoal","nrep_ugoal","rep_wlab","nrep_wlab",
    "rebalance","labels_dont_match","locked_unused","locked_used"
};
const char *const chunk_test_fields96[22] = {
    "fixed","forcekeep","delete_invalid","delete_no_longer_needed","delete_wrong_version",
    "delete_duplicated_ecpart","delete_excess_ecpart","delete_excess_copy","delete_diskclean_ecpart",
    "delete_diskclean_copy","replicate_dupserver_ecpart","replicate_needed_ecpart","replicate_needed_copy",
    "replicate_wronglabels_ecpart","replicate_wronglabels_copy","split_copy_into_ecparts",
    "join_ecparts_into_copy","recover_ecpart","calculate_ecchksum","locked_unused","locked_used",
    "replicate_rebalance"
};

uint32_t cti_field(const ChunkTestInfo *cti, const char *name) {
    const char *const *list = cti->variant == 72 ? chunk_test_fields72 : chunk_test_fields96;
    int n = cti->variant == 72 ? 16 : 22;
    for (int i = 0; i < n; i++)
        if (strcmp(list[i], name) == 0) return cti->fields[i];
    return 0;
}

/* getMemoryUsage (dataprovider.go). */
MemoryUsage *dp_get_memoryusage(DataProvider *dp) {
    uint32_t len = 0; int bad = 0;
    uint8_t *data = mfs_command(MASTER(dp), CLTOMA_MEMORY_INFO, MATOCL_MEMORY_INFO,
                                NULL, 0, &len, &bad);
    if (!data) return NULL;
    if (len >= 176 && len % 16 == 0) {
        MemoryUsage *mu = calloc(1, sizeof *mu);
        mu->npairs = 11;
        cursor cur; cur_init(&cur, data, len);
        for (int i = 0; i < 22; i++) mu->memusage[i] = cur_u64(&cur);
        for (int i = 0; i < 11; i++) {
            mu->totalused += mu->memusage[1 + i * 2];
            mu->totalallocated += mu->memusage[i * 2];
        }
        free(data);
        return mu;
    }
    free(data);
    return NULL;
}

/* getHealthSelfcheck (dataprovider.go). */
HealthSelfCheck *dp_get_healthselfcheck(DataProvider *dp) {
    MasterConn *m = MASTER(dp);
    int pver = 0;
    uint8_t arg = 0;
    uint32_t len = 0; int bad = 0;
    uint8_t *data;
    if ((ver_atleast(m->version, 2, 0, 66) && ver_lessthan(m->version, 3, 0, 0)) ||
        ver_atleast(m->version, 3, 0, 19)) {
        data = mfs_command(m, CLTOMA_FSTEST_INFO, MATOCL_FSTEST_INFO, &arg, 1, &len, &bad);
        pver = 1;
    } else {
        data = mfs_command(m, CLTOMA_FSTEST_INFO, MATOCL_FSTEST_INFO, NULL, 0, &len, &bad);
    }
    if (!data) return NULL;
    if (len < (uint32_t)(36 + pver * 8)) { free(data); return NULL; }
    HealthSelfCheck *h = calloc(1, sizeof *h);
    cursor cur; cur_init(&cur, data, len);
    h->loopstart = cur_u32(&cur);
    h->loopend   = cur_u32(&cur);
    h->files     = cur_u32(&cur);
    h->ugfiles   = cur_u32(&cur);
    h->mfiles    = cur_u32(&cur);
    if (pver == 1) {
        h->mtfiles = cur_u32(&cur);
        h->msfiles = cur_u32(&cur);
        h->hasMtMs = 1;
    }
    h->chunks    = cur_u32(&cur);
    h->ugchunks  = cur_u32(&cur);
    h->mchunks   = cur_u32(&cur);
    h->msgbuffleng = cur_u32(&cur);
    uint32_t doff = pver == 1 ? 44 : 36;
    uint32_t dlen = len > doff ? len - doff : 0;
    h->datastr = malloc(dlen + 1);
    if (dlen) memcpy(h->datastr, data + doff, dlen);
    h->datastr[dlen] = 0;
    free(data);
    return h;
}

void hsc_free(HealthSelfCheck *h) {
    if (!h) return;
    free(h->datastr);
    free(h);
}

/* getChunktestinfo (dataprovider3.go). */
ChunkTestInfo *dp_get_chunktestinfo(DataProvider *dp) {
    uint32_t len = 0; int bad = 0;
    uint8_t *data = mfs_command(MASTER(dp), CLTOMA_CHUNKSTEST_INFO, MATOCL_CHUNKSTEST_INFO,
                                NULL, 0, &len, &bad);
    if (!data) return NULL;
    ChunkTestInfo *cti = calloc(1, sizeof *cti);
    cursor cur; cur_init(&cur, data, len);
    if (len == 72) {
        cti->variant = 72;
        cti->loopstart = cur_u32(&cur);
        cti->loopend   = cur_u32(&cur);
        for (int i = 0; i < 16; i++) cti->fields[i] = cur_u32(&cur);
    } else if (len == 96) {
        cti->variant = 96;
        cti->loopstart = cur_u32(&cur);
        cti->loopend   = cur_u32(&cur);
        for (int i = 0; i < 22; i++) cti->fields[i] = cur_u32(&cur);
    } else {
        free(data); free(cti); return NULL;
    }
    free(data);
    return cti;
}

/* ---- missing chunks (dataprovider.go getMissingChunks + resolveInodesPaths) ---- */
typedef struct { uint64_t chunkid; uint32_t inode, indx; uint8_t mtype; } mtuple;

char **dp_resolve_paths_for_inode(DataProvider *dp, uint32_t inode, int *npaths_out);
#define resolve_paths_for_inode dp_resolve_paths_for_inode

MissingChunk *dp_get_missingchunks(DataProvider *dp, int *nout) {
    if (dp->haveMissing) { *nout = dp->nMissingChunks; return dp->missingChunks; }
    dp->haveMissing = 1;
    dp->missingChunks = NULL;
    dp->nMissingChunks = 0;

    MasterConn *m = MASTER(dp);
    mtuple *missings = NULL; int nm = 0;
    if (ver_atleast(m->version, 3, 0, 25)) {
        uint8_t arg = 1; uint32_t len = 0; int bad = 0;
        uint8_t *data = mfs_command(m, CLTOMA_MISSING_CHUNKS, MATOCL_MISSING_CHUNKS,
                                    &arg, 1, &len, &bad);
        if (data && len % 17 == 0) {
            int n = len / 17;
            cursor cur; cur_init(&cur, data, len);
            missings = malloc((n ? n : 1) * sizeof(mtuple));
            for (int x = 0; x < n; x++) {
                missings[nm].chunkid = cur_u64(&cur);
                missings[nm].inode   = cur_u32(&cur);
                missings[nm].indx    = cur_u32(&cur);
                missings[nm].mtype   = cur_u8(&cur);
                nm++;
            }
        }
        free(data);
    }

    dp->missingChunks = malloc((nm ? nm : 1) * sizeof(MissingChunk));
    for (int i = 0; i < nm; i++) {
        int np = 0;
        char **paths = resolve_paths_for_inode(dp, missings[i].inode, &np);
        dp->missingChunks[i].paths   = paths;
        dp->missingChunks[i].npaths  = np;
        dp->missingChunks[i].inode   = missings[i].inode;
        dp->missingChunks[i].indx    = missings[i].indx;
        dp->missingChunks[i].chunkid = missings[i].chunkid;
        dp->missingChunks[i].mtype   = missings[i].mtype;
    }
    dp->nMissingChunks = nm;
    free(missings);
    *nout = nm;
    return dp->missingChunks;
}

/* getMatrix (dataprovider.go) — decode the chunks redundancy matrix. */
Matrix *dp_get_matrix(DataProvider *dp, int sclassid, char *err, size_t errsz) {
    MasterConn *m = MASTER(dp);
    uint32_t len = 0; int bad = 0;
    uint8_t *data;
    if (mc_has_feature(m, FEATURE_SCLASS_IN_MATRIX)) {
        if (sclassid >= 0) {
            uint8_t arg[2] = { 0, (uint8_t)sclassid };
            data = mfs_command(m, CLTOMA_CHUNKS_MATRIX, MATOCL_CHUNKS_MATRIX, arg, 2, &len, &bad);
        } else {
            data = mfs_command(m, CLTOMA_CHUNKS_MATRIX, MATOCL_CHUNKS_MATRIX, NULL, 0, &len, &bad);
        }
    } else {
        if (sclassid >= 0) {
            snprintf(err, errsz, "storage class id in matrix is not supported by your master");
            return NULL;
        }
        data = mfs_command(m, CLTOMA_CHUNKS_MATRIX, MATOCL_CHUNKS_MATRIX, NULL, 0, &len, &bad);
    }
    if (!data) { snprintf(err, errsz, "MooseFS communication error"); return NULL; }
    int planes;
    if (len == 1 + 484 * 2) planes = 2;
    else if (len == 1 + 484 * 6) planes = 6;
    else if (len == 1 + 484 * 8) planes = 8;
    else { snprintf(err, errsz, "invalid chunks matrix length %u", len); free(data); return NULL; }

    Matrix *mat = calloc(1, sizeof *mat);
    mat->planes = planes;
    mat->progress = data[0];
    for (int x = 0; x < planes; x++)
        for (int i = 0; i < 11; i++) {
            int base = 1 + x * 484 + i * 44;
            for (int j = 0; j < 11; j++) {
                int b = base + j * 4;
                mat->m[x][i][j] = ((uint32_t)data[b] << 24) | ((uint32_t)data[b+1] << 16) |
                                  ((uint32_t)data[b+2] << 8) | data[b+3];
            }
        }
    free(data);
    return mat;
}

/* getMetaloggers (dataprovider.go). */
Metalogger *dp_get_metaloggers(DataProvider *dp, int *n) {
    if (dp->haveML) { *n = dp->nMetaloggers; return dp->metaloggers; }
    dp->haveML = 1;
    uint32_t len = 0; int bad = 0;
    uint8_t *data = mfs_command(MASTER(dp), CLTOMA_MLOG_LIST, MATOCL_MLOG_LIST, NULL, 0, &len, &bad);
    if (!data) { *n = 0; return NULL; }
    if (len % 8 == 0) {
        int cnt = len / 8;
        dp->metaloggers = calloc(cnt ? cnt : 1, sizeof(Metalogger));
        cursor cur; cur_init(&cur, data, len);
        for (int i = 0; i < cnt; i++) {
            Version v; v.x = cur_u16(&cur); v.y = cur_u8(&cur); v.z = cur_u8(&cur);
            uint8_t ip[4]; ip[0]=cur_u8(&cur); ip[1]=cur_u8(&cur); ip[2]=cur_u8(&cur); ip[3]=cur_u8(&cur);
            Metalogger *ml = &dp->metaloggers[i];
            ip_str(ip, ml->strip, sizeof ml->strip);
            ip_sort(ip, ml->sortip, sizeof ml->sortip);
            resolve_addr(ml->strip, dp->donotresolve, ml->host, sizeof ml->host);
            ml->pro = version_str_sort_pro(v, ml->strver, sizeof ml->strver, ml->sortver, sizeof ml->sortver);
        }
        dp->nMetaloggers = cnt;
    }
    free(data);
    *n = dp->nMetaloggers;
    return dp->metaloggers;
}

/* getMatrixSummary (dataprovider.go): per-colclass totals over plane 0. */
int dp_get_matrix_summary(DataProvider *dp, uint64_t sum[8]) {
    char err[128];
    Matrix *mat = dp_get_matrix(dp, -1, err, sizeof err);
    if (!mat) return -1;
    for (int i = 0; i < 8; i++) sum[i] = 0;
    for (int goal = 0; goal < 11; goal++)
        for (int actual = 0; actual < 11; actual++) {
            int col = redundancy2colclass(goal, actual, NULL);
            sum[col] += mat->m[0][goal][actual];
            sum[MX_COL_TOTAL] += mat->m[0][goal][actual];
        }
    free(mat);
    return 0;
}

/* one-inode path resolution (CLTOMA_MASS_RESOLVE_PATHS for a single inode). */
char **dp_resolve_paths_for_inode(DataProvider *dp, uint32_t inode, int *npaths_out) {
    *npaths_out = 0;
    uint8_t out[4] = { inode >> 24, inode >> 16, inode >> 8, inode };
    uint32_t len = 0; int bad = 0;
    uint8_t *data = mfs_command(MASTER(dp), CLTOMA_MASS_RESOLVE_PATHS, MATOCL_MASS_RESOLVE_PATHS,
                                out, 4, &len, &bad);
    if (!data) return NULL;
    char **paths = NULL; int np = 0;
    uint32_t pos = 0;
    while (pos + 8 <= len) {
        /* uint32 inode (ignored, single), uint32 psize */
        uint32_t psize = ((uint32_t)data[pos + 4] << 24) | ((uint32_t)data[pos + 5] << 16) |
                         ((uint32_t)data[pos + 6] << 8) | data[pos + 7];
        pos += 8;
        if (psize == 0) {
            paths = realloc(paths, (np + 1) * sizeof(char *));
            paths[np++] = strdup("./META");
        } else if (pos + psize <= len) {
            while (psize >= 4) {
                uint32_t pleng = ((uint32_t)data[pos] << 24) | ((uint32_t)data[pos + 1] << 16) |
                                 ((uint32_t)data[pos + 2] << 8) | data[pos + 3];
                pos += 4; psize -= 4;
                char *path = malloc(pleng + 1);
                memcpy(path, data + pos, pleng);
                path[pleng] = 0;
                pos += pleng; psize -= pleng;
                paths = realloc(paths, (np + 1) * sizeof(char *));
                paths[np++] = path;
            }
        }
    }
    free(data);
    *npaths_out = np;
    return paths;
}

/* getClusterInfo (dataprovider.go) — decode of MATOCL_INFO into ClusterInfo. */
ClusterInfo *dp_get_clusterinfo(DataProvider *dp) {
    if (dp->clusterinfo) return dp->clusterinfo;

    const uint8_t *mi = dp->cluster->masterinfo;
    uint32_t length = dp->cluster->masterinfo_len;
    if (!mi) return NULL;
    switch (length) {
    case 121: case 129: case 137: case 149:
    case 173: case 181: case 193: case 205: break;
    default: return NULL;
    }

    int offset = (length >= 137 && length != 173) ? 8 : 0;
    ClusterInfo *ci = calloc(1, sizeof *ci);

    cursor cur; cur_init(&cur, mi, length);
    ci->version.x = cur_u16(&cur);
    ci->version.y = cur_u8(&cur);
    ci->version.z = cur_u8(&cur);
    ci->memusage = cur_u64(&cur);
    ci->syscpu  = (double)cur_u64(&cur) / 10000000.0;
    ci->usercpu = (double)cur_u64(&cur) / 10000000.0;

    cur_seek(&cur, 28);
    if (offset == 8) {
        ci->totalspace = cur_u64(&cur);
        ci->availspace = cur_u64(&cur);
        ci->freespace  = cur_u64(&cur); ci->hasFreespace = 1;
        ci->trspace    = cur_u64(&cur);
        ci->trfiles    = cur_u32(&cur);
        ci->respace    = cur_u64(&cur);
        ci->refiles    = cur_u32(&cur);
    } else {
        ci->totalspace = cur_u64(&cur);
        ci->availspace = cur_u64(&cur);
        ci->trspace    = cur_u64(&cur);
        ci->trfiles    = cur_u32(&cur);
        ci->respace    = cur_u64(&cur);
        ci->refiles    = cur_u32(&cur);
    }
    ci->nodes  = cur_u32(&cur);
    ci->dirs   = cur_u32(&cur);
    ci->files  = cur_u32(&cur);
    ci->chunks = cur_u32(&cur);

    version_str_sort_pro(ci->version, ci->strver, sizeof ci->strver,
                         ci->sortver, sizeof ci->sortver);

    cursor ss; cur_init(&ss, mi, length);
    cur_seek(&ss, length == 205 ? (uint32_t)(offset + 96) : (uint32_t)(offset + 92));
    ci->lastsuccessfulstore = cur_u32(&ss);
    ci->lastsaveseconds = (double)cur_u32(&ss) / 1000.0;
    ci->lastsavestatus = cur_u8(&ss);

    if (length >= 173) {
        ci->metainfomode = 1;
        cursor ec; cur_init(&ec, mi, length);
        cur_seek(&ec, offset + 84);
        if (length == 205) {
            ci->copychunks = cur_u32(&ec);
            ci->ec8chunks  = cur_u32(&ec);
            ci->ec4chunks  = cur_u32(&ec);
        } else {
            ci->copychunks = cur_u32(&ec);
            ci->ec8chunks  = cur_u32(&ec);
        }
        cursor cc; cur_init(&cc, mi, length);
        if (length == 205) {
            cur_seek(&cc, offset + 153);
            ci->chunkcopies   = cur_u64(&cc);
            ci->chunkec8parts = cur_u64(&cc);
            ci->chunkec4parts = cur_u64(&cc);
            ci->chunkhypcopies = cur_u64(&cc);
        } else {
            cur_seek(&cc, offset + 149);
            ci->chunkcopies   = cur_u64(&cc);
            ci->chunkec8parts = cur_u64(&cc);
            ci->chunkhypcopies = cur_u64(&cc);
        }
        double denom = (double)(ci->copychunks + ci->ec8chunks + ci->ec4chunks);
        if (denom > 0) {
            ci->ecchunkspercent = 100.0 * (double)(ci->ec8chunks + ci->ec4chunks) / denom;
            ci->hasEcpercent = 1;
            ci->dataredundancyratio =
                ((double)ci->chunkcopies + 0.125 * (double)ci->chunkec8parts +
                 0.25 * (double)ci->chunkec4parts) / denom;
        }
        double base = (double)ci->chunkcopies + 0.125 * (double)ci->chunkec8parts +
                      0.25 * (double)ci->chunkec4parts;
        if (base > 0.0) {
            double noecratio = (double)ci->chunkhypcopies / base;
            double extra = noecratio > 1.0 ? noecratio - 1.0 : 0.0;
            if (ci->hasFreespace)
                ci->savedbyec = (int64_t)((double)(ci->totalspace - ci->freespace) * extra);
            else
                ci->savedbyec = (int64_t)((double)(ci->totalspace - ci->availspace) * extra);
            ci->hasSavedbyec = 1;
        }
    } else {
        ci->metainfomode = 0;
        cursor ac; cur_init(&ac, mi, length);
        cur_seek(&ac, offset + 84);
        ci->allcopies = cur_u32(&ac);
        ci->regularcopies = cur_u32(&ac);
    }

    dp->clusterinfo = ci;
    return ci;
}
