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

/* cluster.c — port of cluster.go discovery + masterlist + delays.
 *
 * Resolves masterhost (',' / ';' lists, IPv4), probes each candidate with
 * CLTOMA_INFO to classify LEADER/ELECT/USURPER/FOLLOWER/MASTER(CE), keeps the
 * best one's connection + INFO payload, and builds the full MasterServer[]
 * masterlist consumed by -SIM/-SIN.
 */
#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <netdb.h>
#include <sys/socket.h>
#include <netinet/in.h>

#include "MFSCommunication.h"

static int valid_info_len(uint32_t l) {
    switch (l) {
    case 121: case 129: case 137: case 149:
    case 173: case 181: case 193: case 205: return 1;
    default: return 0;
    }
}

static void resolve_addresses(Cluster *c) {
    char *hosts = strdup(c->masterhost);
    for (char *p = hosts; *p; p++) if (*p == ';' || *p == ',') *p = ' ';
    char *save = NULL;
    for (char *tok = strtok_r(hosts, " \t", &save); tok;
         tok = strtok_r(NULL, " \t", &save)) {
        struct addrinfo hints, *res, *rp;
        memset(&hints, 0, sizeof hints);
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(tok, NULL, &hints, &res) != 0) continue;
        for (rp = res; rp; rp = rp->ai_next) {
            struct sockaddr_in *sin = (struct sockaddr_in *)rp->ai_addr;
            uint32_t a = ntohl(sin->sin_addr.s_addr);
            c->addresses = realloc(c->addresses, (c->naddr + 1) * sizeof(addr_t));
            addr_t *ad = &c->addresses[c->naddr++];
            ad->ip[0] = a >> 24; ad->ip[1] = a >> 16; ad->ip[2] = a >> 8; ad->ip[3] = a;
            ad->port = c->masterport;
        }
        freeaddrinfo(res);
    }
    free(hosts);
}

/* NewMasterServer (models.go): finalize derived fields on a MasterServer. */
static void ms_finalize(MasterServer *ms, const char *host) {
    int a, b, cc, d;
    if (sscanf(host, "%d.%d.%d.%d", &a, &b, &cc, &d) == 4) {
        snprintf(ms->strip, sizeof ms->strip, "%d.%d.%d.%d", a, b, cc, d);
        snprintf(ms->sortip, sizeof ms->sortip, "%03d_%03d_%03d_%03d", a, b, cc, d);
    } else {
        snprintf(ms->strip, sizeof ms->strip, "%s", host);
        snprintf(ms->sortip, sizeof ms->sortip, "%s", host);
    }
    ms->pro = version_str_sort_pro(ms->version, ms->strver, sizeof ms->strver,
                                   ms->sortver, sizeof ms->sortver);
    if (ms->workingstate == STATE_FOLLOWER) {
        switch (ms->sync) {
        case 0: strncat(ms->statestr, " (DESYNC)",  sizeof ms->statestr - strlen(ms->statestr) - 1); break;
        case 2: strncat(ms->statestr, " (DELAYED)", sizeof ms->statestr - strlen(ms->statestr) - 1); break;
        case 3: strncat(ms->statestr, " (INIT)",    sizeof ms->statestr - strlen(ms->statestr) - 1); break;
        }
    }
}

typedef struct { MasterConn *conn; uint8_t *info; uint32_t len;
                 uint64_t metaid, xc, usectime; int hasUsec; } cand;

static void find_masters(Cluster *c) {
    c->masterconn = NULL; c->masterinfo = NULL; c->masterinfo_len = 0;
    c->leaderfound = c->electfound = c->usurperfound = c->followerfound = c->deputyfound = 0;
    free(c->masterlist); c->masterlist = NULL; c->nmasters = 0;

    cand leader = {0}, elect = {0}, usurper = {0}, follower = {0};

    for (int i = 0; i < c->naddr; i++) {
        char ipbuf[16];
        ip_str(c->addresses[i].ip, ipbuf, sizeof ipbuf);

        MasterServer ms; memset(&ms, 0, sizeof ms);
        ms.workingstate = STATE_DUMMY;
        ms.statecolor = 1;
        snprintf(ms.statestr, sizeof ms.statestr, "???");

        MasterConn *conn = mfs_open(ipbuf, c->addresses[i].port);
        uint8_t *data = NULL; uint32_t len = 0;
        cand *keep = NULL;
        uint64_t metaid = 0, xc = 0, usectime = 0; int hasUsec = 0;

        if (!conn) {
            ms.workingstate = STATE_UNREACHABLE;
            snprintf(ms.statestr, sizeof ms.statestr, "%s", STATE_STR_UNREACHABLE);
        } else {
            int bad = 0;
            data = mfs_command(conn, CLTOMA_INFO, MATOCL_INFO, NULL, 0, &len, &bad);
            if (!data) {
                snprintf(ms.statestr, sizeof ms.statestr, "%s", STATE_STR_BUSY);
                ms.statecolor = 7;
            } else if (!valid_info_len(len)) {
                snprintf(c->errormsg, sizeof c->errormsg,
                         c->naddr == 1
                           ? "Got wrong answer from the MooseFS Master server (%s) - likely the master version is too new"
                           : "Got wrong answer from MooseFS Master servers (%s) - likely the masters version is too new",
                         c->masterhost);
                snprintf(ms.statestr, sizeof ms.statestr, "%s", STATE_STR_WRONGANSWER);
                ms.statecolor = 1;
            } else {
                cursor cur; cur_init(&cur, data, len);
                ms.version.x = cur_u16(&cur);
                ms.version.y = cur_u8(&cur);
                ms.version.z = cur_u8(&cur);
                mc_set_version(conn, ms.version);
                /* ms.version stays RAW (like cluster.go NewMasterServer arg);
                 * version_str_sort_pro converts it once. conn->version holds the
                 * already-converted display version. */
                ms.memusage = cur_u64(&cur);
                ms.syscpu = (double)cur_u64(&cur) / 10000000.0;
                ms.usercpu = (double)cur_u64(&cur) / 10000000.0;

                int offset = (len >= 137 && len != 173) ? 8 : 0;
                if (len == 205) offset += 4;

                cursor ls; cur_init(&ls, data, len); cur_seek(&ls, offset + 92);
                ms.lastsuccessfulstore = cur_u32(&ls);
                uint32_t lss = cur_u32(&ls);
                ms.lastsavestatus = cur_u8(&ls);
                ms.lastsaveseconds = ver_atleast(conn->version, 2, 0, 14)
                                       ? (double)lss / 1000.0 : (double)lss;

                cursor st; cur_init(&st, data, len); cur_seek(&st, offset + 101);
                int workingstate = cur_u8(&st);
                int nextstate    = cur_u8(&st);
                int stablestate  = cur_u8(&st);
                int sync         = cur_u8(&st);
                (void)cur_u32(&st);   /* leaderip */
                (void)cur_u32(&st);   /* changetime */
                ms.metaversion = cur_u64(&st);
                ms.workingstate = workingstate;
                ms.sync = sync;

                if (len >= 129) {
                    cursor xcc; cur_init(&xcc, data, len); cur_seek(&xcc, offset + 121);
                    ms.exportschecksum = cur_u64(&xcc); ms.hasExportsChecksum = 1;
                    xc = ms.exportschecksum;
                }
                if (len >= 173) {
                    cursor mc2; cur_init(&mc2, data, len); cur_seek(&mc2, offset + 129);
                    ms.metaid = cur_u64(&mc2); ms.hasMetaid = 1; metaid = ms.metaid;
                    ms.lastsavemetaversion = cur_u64(&mc2);
                    ms.lastsavemetachecksum = cur_u32(&mc2);
                    ms.hasLastSaveMeta = 1;
                }
                if (len == 149 || len == 193 || len == 205) {
                    cursor uc; cur_init(&uc, data, len); cur_seek(&uc, len - 12);
                    ms.usectime = cur_u64(&uc); ms.hasUsectime = 1;
                    usectime = ms.usectime; hasUsec = 1;
                }

                if (workingstate == STATE_MASTERCE && nextstate == STATE_MASTERCE &&
                    stablestate == STATE_MASTERCE && sync == 0xFF) {
                    if (!c->leaderfound) {
                        keep = &leader; c->leaderfound = 1;
                        c->leaderUsectime = usectime; c->hasLeaderUsectime = hasUsec;
                    }
                    snprintf(ms.statestr, sizeof ms.statestr, "%s", state_name(workingstate));
                    ms.statecolor = 0;
                } else if (stablestate == 0 || workingstate != nextstate) {
                    snprintf(ms.statestr, sizeof ms.statestr, "transition %s -> %s",
                             state_name(workingstate), state_name(nextstate));
                    ms.statecolor = 8;
                } else {
                    snprintf(ms.statestr, sizeof ms.statestr, "%s", state_name(workingstate));
                    ms.statecolor = state_color(workingstate, sync);
                    if (workingstate == STATE_FOLLOWER) { c->followerfound = 1; keep = &follower; }
                    else if (workingstate == STATE_USURPER && !c->usurperfound) { c->usurperfound = 1; keep = &usurper; }
                    else if (workingstate == STATE_ELECT && !c->electfound) { c->electfound = 1; keep = &elect; }
                    else if ((workingstate == STATE_LEADER || workingstate == STATE_DEPUTY) && !c->leaderfound) {
                        c->leaderfound = 1;
                        if (workingstate == STATE_DEPUTY) c->deputyfound = 1;
                        keep = &leader;
                        c->leaderUsectime = usectime; c->hasLeaderUsectime = hasUsec;
                    }
                }
            }
        }

        ms_finalize(&ms, ipbuf);
        c->masterlist = realloc(c->masterlist, (c->nmasters + 1) * sizeof(MasterServer));
        c->masterlist[c->nmasters++] = ms;

        if (keep && keep->conn == NULL) {
            keep->conn = conn; keep->info = data; keep->len = len;
            keep->metaid = metaid; keep->xc = xc; keep->usectime = usectime; keep->hasUsec = hasUsec;
        } else {
            free(data);
            if (conn) mfs_close(conn);
        }
    }

    cand *chosen = NULL;
    if (c->leaderfound && leader.conn)          chosen = &leader;
    else if (c->electfound && elect.conn)       chosen = &elect;
    else if (c->usurperfound && usurper.conn)   chosen = &usurper;
    else if (c->followerfound && follower.conn) chosen = &follower;

    cand *all[4] = { &leader, &elect, &usurper, &follower };
    for (int i = 0; i < 4; i++)
        if (all[i]->conn && all[i] != chosen) { free(all[i]->info); mfs_close(all[i]->conn); }

    if (chosen) {
        c->masterconn = chosen->conn;
        c->masterinfo = chosen->info;
        c->masterinfo_len = chosen->len;
        c->masterMetaid = chosen->metaid;
        c->masterExportschecksum = chosen->xc;
    }
}

/* updateMasterserversDelays (cluster.go). chlogtime is never set -> metadelay
 * stays "not available". */
void cluster_update_delays(Cluster *c) {
    uint64_t leaderU = c->leaderUsectime;
    int leaderKnown = c->hasLeaderUsectime && leaderU != 0;

    c->highestSavedMetaversion = 0;
    c->highestMetaversionChecksum = 0;
    for (int i = 0; i < c->nmasters; i++) {
        MasterServer *ms = &c->masterlist[i];
        if (ms->hasLastSaveMeta) {
            if (ms->lastsavemetaversion > c->highestSavedMetaversion) {
                c->highestSavedMetaversion = ms->lastsavemetaversion;
                c->highestMetaversionChecksum = ms->lastsavemetachecksum;
            } else if (ms->lastsavemetaversion == c->highestSavedMetaversion) {
                c->highestMetaversionChecksum |= ms->lastsavemetachecksum;
            }
        }
    }
    uint64_t minU = 0, maxU = 0; int haveMin = 0, haveMax = 0;
    if (!leaderKnown) {
        for (int i = 0; i < c->nmasters; i++) {
            MasterServer *ms = &c->masterlist[i];
            if (ms->hasUsectime && ms->usectime > 0) {
                if (!haveMin || ms->usectime < minU) { minU = ms->usectime; haveMin = 1; }
                if (!haveMax || ms->usectime > maxU) { maxU = ms->usectime; haveMax = 1; }
            }
        }
    }
    for (int i = 0; i < c->nmasters; i++) {
        MasterServer *ms = &c->masterlist[i];
        double secdelta = 0.0;
        if (ms->hasUsectime && ms->usectime != 0) {
            if (!leaderKnown) {
                if (haveMin && haveMax) secdelta = (double)(maxU - minU) / 1000000.0;
            } else if (leaderU > ms->usectime) {
                secdelta = (double)(leaderU - ms->usectime) / 1000000.0;
            } else {
                secdelta = (double)(ms->usectime - leaderU) / 1000000.0;
            }
        }
        ms->secdelta = secdelta;
        if (ms->chlogtime == 0 || !leaderKnown) {
            ms->hasMetadelay = 0;
        } else {
            double md = (double)leaderU / 1000000.0 - (double)ms->chlogtime;
            md = md > 1.0 ? md - 1.0 : 0.0;
            ms->metadelay = md;
            ms->hasMetadelay = 1;
        }
    }
}

/* ---- getMasterservers sort (cluster.go getMasterservers) ---- */
static int cmp_order(const MasterServer *a, const MasterServer *b, int order) {
    switch (order) {
    case 0: {
        int r = strcmp(a->sortip, b->sortip);
        if (r) return r;
        return 0; /* port equal (single port) */
    }
    case 1: return strcmp(a->sortip, b->sortip);
    case 2: return strcmp(a->sortver, b->sortver);
    case 3: return (a->statecolor > b->statecolor) - (a->statecolor < b->statecolor);
    case 5: return (a->metaversion > b->metaversion) - (a->metaversion < b->metaversion);
    case 8: return (a->memusage > b->memusage) - (a->memusage < b->memusage);
    case 9: {
        double ca = a->syscpu + a->usercpu, cb = b->syscpu + b->usercpu;
        return (ca > cb) - (ca < cb);
    }
    case 10: return (a->lastsuccessfulstore > b->lastsuccessfulstore) -
                    (a->lastsuccessfulstore < b->lastsuccessfulstore);
    default: return 0;
    }
}

MasterServer **cluster_get_masterservers(Cluster *c, int order, int rev, int *n) {
    MasterServer **out = malloc((c->nmasters ? c->nmasters : 1) * sizeof(MasterServer *));
    for (int i = 0; i < c->nmasters; i++) out[i] = &c->masterlist[i];
    /* stable sort: insertion sort preserves input order for equal keys
     * (matches Go's sort.SliceStable) */
    for (int i = 1; i < c->nmasters; i++) {
        MasterServer *key = out[i];
        int j = i - 1;
        while (j >= 0 && cmp_order(out[j], key, order) > 0) { out[j + 1] = out[j]; j--; }
        out[j + 1] = key;
    }
    if (rev)
        for (int i = 0, j = c->nmasters - 1; i < j; i++, j--) {
            MasterServer *t = out[i]; out[i] = out[j]; out[j] = t;
        }
    *n = c->nmasters;
    return out;
}

Cluster *cluster_new(const char *masterhost, int masterport, int donotresolve) {
    Cluster *c = calloc(1, sizeof *c);
    c->masterhost = strdup(masterhost);
    c->masterport = masterport;
    c->donotresolve = donotresolve;
    resolve_addresses(c);
    switch (c->naddr) {
    case 0:  snprintf(c->errormsg, sizeof c->errormsg, "Can't resolve the MooseFS Master hostname (%s)", masterhost); break;
    case 1:  snprintf(c->errormsg, sizeof c->errormsg, "Can't connect to the MooseFS Master server (%s)", masterhost); break;
    default: snprintf(c->errormsg, sizeof c->errormsg, "Can't connect to MooseFS Master servers (%s)", masterhost); break;
    }
    find_masters(c);
    return c;
}

void cluster_free(Cluster *c) {
    if (!c) return;
    if (c->masterconn) mfs_close(c->masterconn);
    free(c->masterinfo);
    free(c->addresses);
    free(c->masterlist);
    free(c->masterhost);
    free(c);
}

int cluster_anyfound(const Cluster *c) {
    return c->leaderfound || c->electfound || c->usurperfound || c->followerfound || c->deputyfound;
}
int cluster_leadingfound(const Cluster *c) {
    return c->leaderfound || c->electfound || c->usurperfound || c->deputyfound;
}
MasterConn *cluster_master(const Cluster *c) { return c->masterconn; }
