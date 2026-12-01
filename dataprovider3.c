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

/* dataprovider3.c — port of dataprovider3.go (sessions, patterns, open files,
 * acquired locks, quotas). */
#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "MFSCommunication.h"

#define MASTER(dp) ((dp)->cluster->masterconn)

/* read a U32-length-prefixed string into a fixed buffer (rest skipped). */
static void read_str_n(cursor *cur, uint32_t n, char *out, size_t sz) {
    uint32_t keep = n < sz - 1 ? n : (uint32_t)sz - 1;
    for (uint32_t i = 0; i < n; i++) { uint8_t c = cur_u8(cur); if (i < keep) out[i] = (char)c; }
    out[keep] = 0;
}

uint32_t compute_sclassgroups_pub(int64_t sg, int mingoal, int maxgoal); /* fwd (defined in dp2) */

void session_str(const Session *s, char *out, size_t sz) {
    if (s->sessionid & 0x80000000u) snprintf(out, sz, "TMP/%u", s->sessionid & 0x7FFFFFFFu);
    else snprintf(out, sz, "%u", s->sessionid);
}

Session *dp_get_sessions(DataProvider *dp, int *n) {
    if (dp->haveSess) { *n = dp->nSessions; return dp->sessions; }
    dp->haveSess = 1;
    MasterConn *m = MASTER(dp);
    uint8_t arg;
    if (mc_has_feature(m, FEATURE_SCLASSGROUPS))      arg = 5;
    else if (mc_has_feature(m, FEATURE_EXPORT_DISABLES)) arg = 4;
    else if (mc_has_feature(m, FEATURE_EXPORT_UMASK))    arg = 3;
    else arg = 2;
    uint32_t len = 0; int bad = 0;
    uint8_t *data = mfs_command(m, CLTOMA_SESSION_LIST, MATOCL_SESSION_LIST, &arg, 1, &len, &bad);
    if (!data) { *n = 0; return NULL; }

    cursor cur; cur_init(&cur, data, len);
    int statscnt = cur_u16(&cur);
    int show = dp->statsToShow;
    int cap = 0;
    while (cur.off < cur.len) {
        if (dp->nSessions == cap) { cap = cap ? cap * 2 : 16; dp->sessions = realloc(dp->sessions, cap * sizeof(Session)); }
        Session *s = &dp->sessions[dp->nSessions];
        memset(s, 0, sizeof *s);
        s->sessionid = cur_u32(&cur);
        s->ip[0]=cur_u8(&cur); s->ip[1]=cur_u8(&cur); s->ip[2]=cur_u8(&cur); s->ip[3]=cur_u8(&cur);
        s->version.x = cur_u16(&cur); s->version.y = cur_u8(&cur); s->version.z = cur_u8(&cur);
        s->openfiles = cur_u32(&cur);
        s->nsocks = cur_u8(&cur);
        s->expire = cur_u32(&cur);
        uint32_t ileng = cur_u32(&cur);
        read_str_n(&cur, ileng, s->info, sizeof s->info);
        uint32_t pleng = cur_u32(&cur);
        read_str_n(&cur, pleng, s->path, sizeof s->path);

        int umaskval = -1; int64_t sclassgroups = -1; int mingoal = -1, maxgoal = -1; int64_t mintr = -1, maxtr = -1;
        s->sesflags = cur_u8(&cur);
        if (arg >= 3) umaskval = cur_u16(&cur);
        s->rootuid = cur_u32(&cur); s->rootgid = cur_u32(&cur);
        s->mapalluid = cur_u32(&cur); s->mapallgid = cur_u32(&cur);
        if (arg == 5) sclassgroups = cur_u16(&cur);
        else { mingoal = cur_u8(&cur); maxgoal = cur_u8(&cur); }
        uint32_t mtr = cur_u32(&cur), xtr = cur_u32(&cur);
        if (arg >= 4) s->disables = cur_u32(&cur);
        if (arg != 5) { if (mingoal <= 1 && maxgoal >= 9) { mingoal = -1; maxgoal = -1; } }
        if (mtr == 0 && xtr == 0xFFFFFFFF) { mintr = -1; maxtr = -1; } else { mintr = mtr; maxtr = xtr; }
        s->umaskval = umaskval; s->mintrashretention = mintr; s->maxtrashretention = maxtr;

        if (statscnt < show) {
            for (int i = 0; i < statscnt; i++) s->statsC[i] = cur_u32(&cur);
            for (int i = 0; i < statscnt; i++) s->statsL[i] = cur_u32(&cur);
        } else {
            uint32_t start = cur.off;
            for (int i = 0; i < show; i++) s->statsC[i] = cur_u32(&cur);
            cur_seek(&cur, start + statscnt * 4);
            start = cur.off;
            for (int i = 0; i < show; i++) s->statsL[i] = cur_u32(&cur);
            cur_seek(&cur, start + statscnt * 4);
        }
        s->meta = strcmp(s->path, ".") == 0 ? 1 : 0;
        ip_str(s->ip, s->strip, sizeof s->strip); ip_sort(s->ip, s->sortip, sizeof s->sortip);
        s->pro = version_str_sort_pro(s->version, s->strver, sizeof s->strver, s->sortver, sizeof s->sortver);
        resolve_addr(s->strip, dp->donotresolve, s->host, sizeof s->host);
        s->sclassgroups = compute_sclassgroups_pub(sclassgroups, mingoal, maxgoal);
        dp->nSessions++;
    }
    free(data);
    *n = dp->nSessions;
    return dp->sessions;
}

OPattern *dp_get_opatterns(DataProvider *dp, int *n) {
    if (dp->haveOP) { *n = dp->nOpatterns; return dp->opatterns; }
    dp->haveOP = 1;
    uint32_t len = 0; int bad = 0;
    uint8_t *data = mfs_command(MASTER(dp), CLTOMA_PATTERN_INFO, MATOCL_PATTERN_INFO, NULL, 0, &len, &bad);
    if (!data) { *n = 0; return NULL; }
    cursor cur; cur_init(&cur, data, len);
    int cap = 0;
    while (cur.off < cur.len) {
        if (dp->nOpatterns == cap) { cap = cap ? cap * 2 : 16; dp->opatterns = realloc(dp->opatterns, cap * sizeof(OPattern)); }
        OPattern *o = &dp->opatterns[dp->nOpatterns];
        memset(o, 0, sizeof *o);
        uint8_t gl = cur_u8(&cur); read_str_n(&cur, gl, o->globname, sizeof o->globname);
        o->euid = cur_u32(&cur);
        o->egid = cur_u32(&cur);
        o->priority = cur_u8(&cur);
        uint8_t omask = cur_u8(&cur);
        uint8_t sl = cur_u8(&cur); read_str_n(&cur, sl, o->sclassname, sizeof o->sclassname);
        o->trashretention = cur_u16(&cur);
        o->seteattr = cur_u8(&cur);
        o->clreattr = cur_u8(&cur);
        o->hasSclass = (omask & PATTERN_OMASK_SCLASS) != 0;
        o->hasTrashretention = (omask & PATTERN_OMASK_TRASHRETENTION) != 0;
        if ((omask & PATTERN_OMASK_EATTR) == 0) { o->seteattr = 0; o->clreattr = 0; }
        if (o->euid == PATTERN_EUGID_ANY) snprintf(o->euidstr, sizeof o->euidstr, "ANY");
        else snprintf(o->euidstr, sizeof o->euidstr, "%u", o->euid);
        if (o->egid == PATTERN_EUGID_ANY) snprintf(o->egidstr, sizeof o->egidstr, "ANY");
        else snprintf(o->egidstr, sizeof o->egidstr, "%u", o->egid);
        eattr_to_str(o->seteattr, o->clreattr, o->eattrstr, sizeof o->eattrstr);
        dp->nOpatterns++;
    }
    free(data);
    *n = dp->nOpatterns;
    return dp->opatterns;
}

/* find session host/info by id (linear; lists are small). */
static const Session *find_session(DataProvider *dp, uint32_t sid) {
    int n = 0; Session *ss = dp_get_sessions(dp, &n);
    for (int i = 0; i < n; i++) if (ss[i].sessionid == sid) return &ss[i];
    return NULL;
}

OpenFile *dp_get_openfiles(DataProvider *dp, uint32_t sessionid, int *n) {
    if (dp->haveOF) { *n = dp->nOpenfiles; return dp->openfiles; }
    dp->haveOF = 1;
    dp_get_sessions(dp, &(int){0});
    uint8_t out[4] = { sessionid>>24, sessionid>>16, sessionid>>8, sessionid };
    uint32_t len = 0; int bad = 0;
    uint8_t *data = mfs_command(MASTER(dp), CLTOMA_LIST_OPEN_FILES, MATOCL_LIST_OPEN_FILES, out, 4, &len, &bad);
    if (!data) { *n = 0; return NULL; }
    cursor cur; cur_init(&cur, data, len);
    int cap = 0;
    while (cur.off < cur.len) {
        uint32_t sid, ino;
        if (sessionid == 0) { sid = cur_u32(&cur); ino = cur_u32(&cur); }
        else { sid = sessionid; ino = cur_u32(&cur); }
        if (dp->nOpenfiles == cap) { cap = cap ? cap * 2 : 16; dp->openfiles = realloc(dp->openfiles, cap * sizeof(OpenFile)); }
        OpenFile *f = &dp->openfiles[dp->nOpenfiles];
        memset(f, 0, sizeof *f);
        f->sessionid = sid; f->inode = ino;
        const Session *s = find_session(dp, sid);
        if (s) { snprintf(f->host, sizeof f->host, "%s", s->host); snprintf(f->ipnum, sizeof f->ipnum, "%s", s->strip);
                 snprintf(f->sortipnum, sizeof f->sortipnum, "%s", s->sortip); snprintf(f->info, sizeof f->info, "%s", s->info); }
        else { snprintf(f->host, sizeof f->host, "unknown"); snprintf(f->info, sizeof f->info, "unknown"); }
        f->paths = dp_resolve_paths_for_inode(dp, ino, &f->npaths);
        dp->nOpenfiles++;
    }
    free(data);
    *n = dp->nOpenfiles;
    return dp->openfiles;
}

AcquiredLock *dp_get_acquiredlocks(DataProvider *dp, uint32_t inode, int *n) {
    if (dp->haveAL) { *n = dp->nAcqlocks; return dp->acqlocks; }
    dp->haveAL = 1;
    dp_get_sessions(dp, &(int){0});
    uint8_t out[4] = { inode>>24, inode>>16, inode>>8, inode };
    uint32_t len = 0; int bad = 0;
    uint8_t *data = mfs_command(MASTER(dp), CLTOMA_LIST_ACQUIRED_LOCKS, MATOCL_LIST_ACQUIRED_LOCKS, out, 4, &len, &bad);
    if (!data) { *n = 0; return NULL; }
    cursor cur; cur_init(&cur, data, len);
    int cap = 0;
    while (cur.off < cur.len) {
        if (dp->nAcqlocks == cap) { cap = cap ? cap * 2 : 16; dp->acqlocks = realloc(dp->acqlocks, cap * sizeof(AcquiredLock)); }
        AcquiredLock *l = &dp->acqlocks[dp->nAcqlocks];
        memset(l, 0, sizeof *l);
        if (inode == 0) {
            l->inode = cur_u32(&cur); l->sessionid = cur_u32(&cur); l->owner = cur_u64(&cur);
            l->pid = cur_u32(&cur); l->start = cur_u64(&cur); l->end = cur_u64(&cur); l->ctype = cur_u8(&cur);
        } else {
            l->inode = inode; l->sessionid = cur_u32(&cur); l->owner = cur_u64(&cur);
            l->pid = cur_u32(&cur); l->start = cur_u64(&cur); l->end = cur_u64(&cur); l->ctype = cur_u8(&cur);
        }
        const Session *s = find_session(dp, l->sessionid);
        if (s) { snprintf(l->host, sizeof l->host, "%s", s->host); snprintf(l->ipnum, sizeof l->ipnum, "%s", s->strip);
                 snprintf(l->sortipnum, sizeof l->sortipnum, "%s", s->sortip); snprintf(l->info, sizeof l->info, "%s", s->info); }
        else { snprintf(l->host, sizeof l->host, "unknown"); snprintf(l->info, sizeof l->info, "unknown"); }
        if (l->pid == 0 && l->start == 0 && l->end == 0) snprintf(l->locktype, sizeof l->locktype, "FLOCK");
        else snprintf(l->locktype, sizeof l->locktype, "POSIX");
        dp->nAcqlocks++;
    }
    free(data);
    *n = dp->nAcqlocks;
    return dp->acqlocks;
}

Quota *dp_get_quotas(DataProvider *dp, int *n) {
    if (dp->haveQU) { *n = dp->nQuotas; return dp->quotas; }
    dp->haveQU = 1;
    MasterConn *m = MASTER(dp);
    uint8_t arg = 1; uint32_t len = 0; int bad = 0;
    uint8_t *data;
    if (mc_has_feature(m, FEATURE_DEFAULT_GRACEPERIOD))
        data = mfs_command(m, CLTOMA_QUOTA_INFO, MATOCL_QUOTA_INFO, &arg, 1, &len, &bad);
    else
        data = mfs_command(m, CLTOMA_QUOTA_INFO, MATOCL_QUOTA_INFO, NULL, 0, &len, &bad);
    if (!data) { *n = 0; return NULL; }
    if (len >= 4) {
        cursor cur; cur_init(&cur, data, len);
        int cap = 0;
        while (cur.off < cur.len) {
            (void)cur_u32(&cur); /* inode */
            uint32_t pleng = cur_u32(&cur);
            if (dp->nQuotas == cap) { cap = cap ? cap * 2 : 16; dp->quotas = realloc(dp->quotas, cap * sizeof(Quota)); }
            Quota *q = &dp->quotas[dp->nQuotas];
            memset(q, 0, sizeof *q);
            read_str_n(&cur, pleng, q->path, sizeof q->path);
            if (ver_atleast(m->version, 3, 0, 9)) { q->graceperiod = cur_u32(&cur); q->exceeded = cur_u8(&cur); q->qflags = cur_u8(&cur); q->timetoblock = cur_u32(&cur); }
            else { q->exceeded = cur_u8(&cur); q->qflags = cur_u8(&cur); q->timetoblock = cur_u32(&cur); }
            q->sinodes = cur_u32(&cur); q->slength = cur_u64(&cur); q->ssize = cur_u64(&cur); q->srealsize = cur_u64(&cur);
            q->hinodes = cur_u32(&cur); q->hlength = cur_u64(&cur); q->hsize = cur_u64(&cur); q->hrealsize = cur_u64(&cur);
            q->cinodes = cur_u32(&cur); q->clength = cur_u64(&cur); q->csize = cur_u64(&cur); q->crealsize = cur_u64(&cur);
            dp->nQuotas++;
        }
    }
    free(data);
    *n = dp->nQuotas;
    return dp->quotas;
}
