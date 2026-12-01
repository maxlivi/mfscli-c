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

/* dataprovider2.c — port of dataprovider2.go (chunkservers + disks data).
 *
 * Provides getChunkservers / getChunkserversByState / getHdds, used by the
 * health assessment (and later by the -SCS / -SHD sections). HDD entries are
 * decoded for their health-relevant header fields; per-disk I/O stats will be
 * added with the -SHD section.
 */
#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "MFSCommunication.h"

int cs_is_connected(const ChunkServer *cs) { return (cs->flags & 1) == 0; }
static int cs_maint_off(const ChunkServer *cs) { return (cs->flags & 6) == 0; }
int hdd_is_valid(const HDD *h)   { return h->csvalid == CS_HDD_CS_VALID; }
int hdd_has_errors(const HDD *h) { return h->errtime != 0 || h->errchunkid != 0; }

/* NewChunkServer (models.go): derive display fields. */
static void cs_finalize(ChunkServer *cs, int donotresolve) {
    ip_str(cs->oip, cs->stroip, sizeof cs->stroip);
    ip_str(cs->ip, cs->strip, sizeof cs->strip);
    ip_sort(cs->ip, cs->sortip, sizeof cs->sortip);
    cs->pro = version_str_sort_pro(cs->version, cs->strver, sizeof cs->strver,
                                   cs->sortver, sizeof cs->sortver);
    resolve_addr(cs->strip, donotresolve, cs->host, sizeof cs->host);
    snprintf(cs->hostkey, sizeof cs->hostkey, "%s:%d", cs->strip, cs->port);

    if (cs_maint_off(cs))            snprintf(cs->mmto, sizeof cs->mmto, "n/a");
    else if (!cs->hasMaintenanceto)  snprintf(cs->mmto, sizeof cs->mmto, "unknown");
    else if (cs->maintenanceto == 0xFFFFFFFF) snprintf(cs->mmto, sizeof cs->mmto, "permanent");
    else snprintf(cs->mmto, sizeof cs->mmto, "%u seconds left", cs->maintenanceto);

    if (cs->gracetime >= 0xC0000000u)      { cs->queueState = CS_LOAD_OVERLOADED;     snprintf(cs->queueStateStr, sizeof cs->queueStateStr, "Overloaded"); }
    else if (cs->gracetime >= 0x80000000u) { cs->queueState = CS_LOAD_REBALANCE;      snprintf(cs->queueStateStr, sizeof cs->queueStateStr, "Rebalance"); }
    else if (cs->gracetime >= 0x40000000u) { cs->queueState = CS_LOAD_FAST_REBALANCE; snprintf(cs->queueStateStr, sizeof cs->queueStateStr, "Fast rebalance"); }
    else if (cs->gracetime > 0)            { cs->queueState = CS_LOAD_GRACEFUL;       snprintf(cs->queueStateStr, sizeof cs->queueStateStr, "G(%u)", cs->gracetime); }
    else                                   { cs->queueState = CS_LOAD_NORMAL;         snprintf(cs->queueStateStr, sizeof cs->queueStateStr, "Normal"); }

    if (cs->labels == 0xFFFFFFFF || cs->labels == 0) {
        snprintf(cs->labelstr, sizeof cs->labelstr, "-");
    } else {
        char b[40]; int p = 0;
        for (int bit = 0; bit < 26; bit++)
            if (cs->labels & (1u << bit)) {
                if (p && p < (int)sizeof b - 1) b[p++] = ',';
                if (p < (int)sizeof b - 1) b[p++] = (char)('A' + bit);
            }
        b[p] = 0;
        snprintf(cs->labelstr, sizeof cs->labelstr, "%s", b);
    }
}

static void read_ip(cursor *cur, uint8_t out[4]) {
    out[0] = cur_u8(cur); out[1] = cur_u8(cur); out[2] = cur_u8(cur); out[3] = cur_u8(cur);
}

ChunkServer *dp_get_chunkservers(DataProvider *dp, int *n) {
    if (dp->haveCS) { *n = dp->nChunkservers; return dp->chunkservers; }
    dp->haveCS = 1;
    MasterConn *m = dp->cluster->masterconn;
    uint32_t len = 0; int bad = 0;
    uint8_t *data;
    if (mc_has_feature(m, FEATURE_CSLIST_MODE)) {
        uint8_t arg = 1;
        data = mfs_command(m, CLTOMA_CSERV_LIST, MATOCL_CSERV_LIST, &arg, 1, &len, &bad);
    } else {
        data = mfs_command(m, CLTOMA_CSERV_LIST, MATOCL_CSERV_LIST, NULL, 0, &len, &bad);
    }
    if (!data) { *n = 0; return NULL; }

    int recsz = 0, mode = 0; /* mode: 3=77(>=4.35),2=73(>=4.26),1=69(>=3.0.38) */
    if (ver_atleast(m->version, 4, 35, 0) && len % 77 == 0) { recsz = 77; mode = 3; }
    else if (ver_atleast(m->version, 4, 26, 0) && ver_lessthan(m->version, 4, 35, 0) && len % 73 == 0) { recsz = 73; mode = 2; }
    else if (ver_atleast(m->version, 3, 0, 38) && ver_lessthan(m->version, 4, 26, 0) && len % 69 == 0) { recsz = 69; mode = 1; }
    else { free(data); *n = 0; return NULL; }

    int count = len / recsz;
    dp->chunkservers = calloc(count ? count : 1, sizeof(ChunkServer));
    cursor cur; cur_init(&cur, data, len);
    for (int i = 0; i < count; i++) {
        ChunkServer cs; memset(&cs, 0, sizeof cs);
        cs.flags = cur_u8(&cur);
        cs.version.x = cur_u8(&cur); cs.version.y = cur_u8(&cur); cs.version.z = cur_u8(&cur);
        if (mode >= 2) { read_ip(&cur, cs.oip); read_ip(&cur, cs.ip); }
        else { read_ip(&cur, cs.ip); cs.oip[0]=cs.ip[0];cs.oip[1]=cs.ip[1];cs.oip[2]=cs.ip[2];cs.oip[3]=cs.ip[3]; }
        cs.port = cur_u16(&cur);
        cs.csid = cur_u16(&cur);
        cs.used = cur_u64(&cur);
        cs.total = cur_u64(&cur);
        cs.chunks = cur_u32(&cur);
        cs.tdused = cur_u64(&cur);
        cs.tdtotal = cur_u64(&cur);
        cs.tdchunks = cur_u32(&cur);
        cs.errcnt = cur_u32(&cur);
        cs.queue = cur_u32(&cur);
        cs.gracetime = cur_u32(&cur);
        cs.labels = cur_u32(&cur);
        cs.mfrstatus = cur_u8(&cur); cs.hasMfrstatus = 1;
        if (mode == 3) { cs.maintenanceto = cur_u32(&cur); cs.hasMaintenanceto = 1; }
        cs_finalize(&cs, dp->donotresolve);
        dp->chunkservers[i] = cs;
    }
    dp->nChunkservers = count;
    free(data);
    *n = count;
    return dp->chunkservers;
}

int dp_get_chunkservers_by_state(DataProvider *dp, ChunkServer ***connp, int *nconn,
                                 ChunkServer ***discp, int *ndisc) {
    int n = 0;
    ChunkServer *css = dp_get_chunkservers(dp, &n);
    if (!css && n == 0 && !dp->haveCS) return -1;
    ChunkServer **conn = malloc((n ? n : 1) * sizeof(ChunkServer *));
    ChunkServer **disc = malloc((n ? n : 1) * sizeof(ChunkServer *));
    int nc = 0, nd = 0;
    for (int i = 0; i < n; i++) {
        if (cs_is_connected(&css[i])) conn[nc++] = &css[i];
        else disc[nd++] = &css[i];
    }
    *connp = conn; *nconn = nc; *discp = disc; *ndisc = nd;
    return 0;
}

/* getHdds (dataprovider2.go) — sequential per-chunkserver queries. */
int dp_get_hdds(DataProvider *dp, const char *HDdata,
                HDD ***hddsp, int *nhdds, HDD ***scanp, int *nscan) {
    int n = 0;
    ChunkServer *css = dp_get_chunkservers(dp, &n);
    if (!css && n == 0 && !dp->haveCS) return -1;

    HDD **hdds = NULL; int nh = 0;
    HDD **scan = NULL; int ns = 0;
    #define PUSH(arr, cnt, e) do { (arr) = realloc((arr), ((cnt) + 1) * sizeof(HDD *)); (arr)[(cnt)++] = (e); } while (0)

    for (int i = 0; i < n; i++) {
        ChunkServer *cs = &css[i];
        if (cs->port <= 0 || !cs_is_connected(cs)) continue;
        char hostip[16]; ip_str(cs->ip, hostip, sizeof hostip);
        char hostkey[64]; snprintf(hostkey, sizeof hostkey, "%s:%d", hostip, cs->port);
        char sortip[32];
        snprintf(sortip, sizeof sortip, "%03u.%03u.%03u.%03u:%05d",
                 cs->ip[0], cs->ip[1], cs->ip[2], cs->ip[3], cs->port);
        if (!(strcmp(HDdata,"ALL")==0 || strcmp(HDdata,"ERR")==0 ||
              strcmp(HDdata,"NOK")==0 || strcmp(HDdata,hostkey)==0))
            continue;

        char hoststr[256]; resolve_addr(hostip, dp->donotresolve, hoststr, sizeof hoststr);

        /* version too old -> sentinel entry */
        if (ver_cmp(cs->version, (Version){1,6,8}) <= 0) {
            HDD *h = calloc(1, sizeof *h);
            h->csvalid = CS_HDD_CS_TOO_OLD;
            snprintf(h->hostkey, sizeof h->hostkey, "%s", hostkey);
            snprintf(h->hoststr, sizeof h->hoststr, "%s", hoststr);
            snprintf(h->hostip, sizeof h->hostip, "%s", hostip);
            h->port = cs->port;
            snprintf(h->sortippath, sizeof h->sortippath, "%s", sortip);
            snprintf(h->ippath, sizeof h->ippath, "%s", hostkey);
            snprintf(h->hostpath, sizeof h->hostpath, "%s", hoststr);
            PUSH(hdds, nh, h);
            continue;
        }

        MasterConn *conn = mfs_open(hostip, cs->port);
        uint8_t *data = NULL; uint32_t dlen = 0;
        if (conn) { int bad = 0; data = mfs_command(conn, CLTOCS_HDD_LIST, CSTOCL_HDD_LIST, NULL, 0, &dlen, &bad); }
        if (conn) mfs_close(conn);
        if (!data) {
            HDD *h = calloc(1, sizeof *h);
            h->csvalid = CS_HDD_CS_UNREACHABLE;
            snprintf(h->hostkey, sizeof h->hostkey, "%s", hostkey);
            snprintf(h->hoststr, sizeof h->hoststr, "%s", hoststr);
            snprintf(h->hostip, sizeof h->hostip, "%s", hostip);
            h->port = cs->port;
            snprintf(h->sortippath, sizeof h->sortippath, "%s", sortip);
            snprintf(h->ippath, sizeof h->ippath, "%s", hostkey);
            snprintf(h->hostpath, sizeof h->hostpath, "%s", hoststr);
            PUSH(hdds, nh, h);
            continue;
        }

        uint32_t pos = 0;
        while (pos < dlen) {
            if (pos + 2 > dlen) break;
            int entrysize = (data[pos] << 8) | data[pos + 1];
            const uint8_t *entry = data + pos + 2;
            if (pos + 2 + (uint32_t)entrysize > dlen) break;
            pos += 2 + entrysize;

            cursor ec; cur_init(&ec, entry, entrysize);
            int plen = cur_u8(&ec);
            char hddpath[256]; int pl = plen < 255 ? plen : 255;
            memcpy(hddpath, entry + 1, pl); hddpath[pl] = 0;
            char hddpathhex[512]; int hp = 0;
            for (int k = 0; k < plen; k++) hp += snprintf(hddpathhex + hp, sizeof hddpathhex - hp, "%02x", entry[1 + k]);

            cur_seek(&ec, plen + 1);
            uint8_t flags = cur_u8(&ec);
            uint64_t errchunkid = cur_u64(&ec);
            uint32_t errtime = cur_u32(&ec);
            uint64_t used = cur_u64(&ec);
            uint64_t total = cur_u64(&ec);
            uint32_t chunkscnt = cur_u32(&ec);

            /* per-period I/O stats (two packet layouts) */
            uint64_t rbytes[3]={0}, wbytes[3]={0}, usecreadsum[3]={0}, usecwritesum[3]={0}, usecfsyncsum[3]={0};
            uint32_t rops[3]={0}, wops[3]={0}, fsyncops[3]={0}, usecreadmax[3]={0}, usecwritemax[3]={0}, usecfsyncmax[3]={0};
            if (entrysize == plen + 34 + 144) {
                for (int k = 0; k < 3; k++) {
                    rbytes[k]=cur_u64(&ec); wbytes[k]=cur_u64(&ec);
                    usecreadsum[k]=cur_u64(&ec); usecwritesum[k]=cur_u64(&ec);
                    rops[k]=cur_u32(&ec); wops[k]=cur_u32(&ec);
                    usecreadmax[k]=cur_u32(&ec); usecwritemax[k]=cur_u32(&ec);
                }
            } else if (entrysize == plen + 34 + 192) {
                for (int k = 0; k < 3; k++) {
                    rbytes[k]=cur_u64(&ec); wbytes[k]=cur_u64(&ec);
                    usecreadsum[k]=cur_u64(&ec); usecwritesum[k]=cur_u64(&ec); usecfsyncsum[k]=cur_u64(&ec);
                    rops[k]=cur_u32(&ec); wops[k]=cur_u32(&ec); fsyncops[k]=cur_u32(&ec);
                    usecreadmax[k]=cur_u32(&ec); usecwritemax[k]=cur_u32(&ec); usecfsyncmax[k]=cur_u32(&ec);
                }
            }
            uint64_t rbw[3]={0}, wbw[3]={0}, usecreadavg[3]={0}, usecwriteavg[3]={0}, usecfsyncavg[3]={0};
            for (int k = 0; k < 3; k++) {
                if (usecreadsum[k] > 0) rbw[k] = rbytes[k] * 1000000 / usecreadsum[k];
                if (usecwritesum[k] + usecfsyncsum[k] > 0) wbw[k] = wbytes[k] * 1000000 / (usecwritesum[k] + usecfsyncsum[k]);
                if (rops[k] > 0) usecreadavg[k] = usecreadsum[k] / rops[k];
                if (wops[k] > 0) usecwriteavg[k] = usecwritesum[k] / wops[k];
                if (fsyncops[k] > 0) usecfsyncavg[k] = usecfsyncsum[k] / fsyncops[k];
            }

            if ((strcmp(HDdata,"ERR")==0 && errtime>0) ||
                (strcmp(HDdata,"NOK")==0 && flags!=0) ||
                (strcmp(HDdata,"ERR")!=0 && strcmp(HDdata,"NOK")!=0)) {
                HDD *h = calloc(1, sizeof *h);
                h->csvalid = CS_HDD_CS_VALID;
                snprintf(h->hostkey, sizeof h->hostkey, "%s", hostkey);
                snprintf(h->hoststr, sizeof h->hoststr, "%s", hoststr);
                snprintf(h->hostip, sizeof h->hostip, "%s", hostip);
                h->port = cs->port;
                snprintf(h->hddpath, sizeof h->hddpath, "%s", hddpath);
                snprintf(h->sortippath, sizeof h->sortippath, "%s:%s", sortip, hddpath);
                snprintf(h->ippath, sizeof h->ippath, "%s:%d:%s", hostip, cs->port, hddpath);
                snprintf(h->hostpath, sizeof h->hostpath, "%s:%d:%s", hoststr, cs->port, hddpath);
                snprintf(h->clearerrorarg, sizeof h->clearerrorarg, "%s:%d:%s", hostip, cs->port, hddpathhex);
                h->flags = flags;
                h->errchunkid = errchunkid;
                h->errtime = errtime;
                h->used = used;
                h->total = total;
                h->chunkscnt = chunkscnt;
                h->mfrstatus = cs->mfrstatus;
                for (int k = 0; k < 3; k++) {
                    h->rbw[k]=rbw[k]; h->wbw[k]=wbw[k];
                    h->usecreadavg[k]=usecreadavg[k]; h->usecwriteavg[k]=usecwriteavg[k]; h->usecfsyncavg[k]=usecfsyncavg[k];
                    h->usecreadmax[k]=usecreadmax[k]; h->usecwritemax[k]=usecwritemax[k]; h->usecfsyncmax[k]=usecfsyncmax[k];
                    h->rops[k]=rops[k]; h->wops[k]=wops[k]; h->fsyncops[k]=fsyncops[k];
                    h->rbytes[k]=rbytes[k]; h->wbytes[k]=wbytes[k];
                }
                if (flags & CS_HDD_SCANNING) PUSH(scan, ns, h);
                else PUSH(hdds, nh, h);
            }
        }
        free(data);
    }
    #undef PUSH
    *hddsp = hdds; *nhdds = nh; *scanp = scan; *nscan = ns;
    return 0;
}

/* computeSclassgroups (models.go). */
uint32_t compute_sclassgroups_pub(int64_t sclassgroups, int mingoal, int maxgoal);
static uint32_t compute_sclassgroups(int64_t sclassgroups, int mingoal, int maxgoal) {
    if (sclassgroups < 0) {
        if (mingoal < 0 && maxgoal < 0) return 0xFFFF;
        return (uint32_t)((((0xFFFF << (unsigned)mingoal) &
                (((0xFFFF << (unsigned)(maxgoal + 1)) & 0xFFFF) ^ 0xFFFF)) | 1));
    }
    return (uint32_t)sclassgroups;
}
static uint32_t sclassgroups_str_sort(uint32_t sg, char *out, size_t sz);
uint32_t compute_sclassgroups_pub(int64_t sg, int mingoal, int maxgoal) {
    return compute_sclassgroups(sg, mingoal, maxgoal);
}
uint32_t sclassgroups_str_sort_pub(uint32_t sg, char *out, size_t sz) {
    return sclassgroups_str_sort(sg, out, sz);
}

/* sclassgroupsStrSort (models.go): returns sort key, fills str. */
static uint32_t sclassgroups_str_sort(uint32_t sg, char *out, size_t sz) {
    if (sg == 0) { snprintf(out, sz, "NONE"); return 0; }
    if (sg == 0xFFFF) { snprintf(out, sz, "ALL"); return 0xFFFF; }
    uint32_t sort = 0; size_t pos = 0; int first = 1; out[0] = 0;
    for (int b = 0; b < 16; b++) {
        sort <<= 1;
        if (sg & (1u << b)) {
            int w = snprintf(out + pos, sz - pos, "%s%d", first ? "" : ",", b);
            if (w > 0) { pos += (size_t)w; first = 0; }
            sort |= 1;
        }
    }
    return sort;
}

/* getExports (dataprovider2.go). */
ExportsEntry *dp_get_exports(DataProvider *dp, int *n) {
    if (dp->haveEX) { *n = dp->nExports; return dp->exports; }
    dp->haveEX = 1;
    MasterConn *m = dp->cluster->masterconn;
    uint8_t arg;
    if (mc_has_feature(m, FEATURE_SCLASSGROUPS))      arg = 4;
    else if (mc_has_feature(m, FEATURE_EXPORT_DISABLES)) arg = 3;
    else if (mc_has_feature(m, FEATURE_EXPORT_UMASK))    arg = 2;
    else arg = 1;
    uint32_t len = 0; int bad = 0;
    uint8_t *data = mfs_command(m, CLTOMA_EXPORTS_INFO, MATOCL_EXPORTS_INFO, &arg, 1, &len, &bad);
    if (!data) { *n = 0; return NULL; }

    cursor cur; cur_init(&cur, data, len);
    int cap = 0;
    while (cur.off < cur.len) {
        uint8_t fip[4], tip[4];
        fip[0]=cur_u8(&cur); fip[1]=cur_u8(&cur); fip[2]=cur_u8(&cur); fip[3]=cur_u8(&cur);
        tip[0]=cur_u8(&cur); tip[1]=cur_u8(&cur); tip[2]=cur_u8(&cur); tip[3]=cur_u8(&cur);
        uint32_t plen = cur_u32(&cur);
        char path[1024]; uint32_t pl = plen < sizeof path - 1 ? plen : (uint32_t)sizeof path - 1;
        for (uint32_t i = 0; i < plen; i++) { uint8_t c = cur_u8(&cur); if (i < pl) path[i] = (char)c; }
        path[pl] = 0;

        Version v; uint8_t exportflags = 0, sesflags = 0;
        int umaskval = -1;
        uint32_t rootuid=0, rootgid=0, mapalluid=0, mapallgid=0, disables=0;
        int64_t sclassgroups = -1;
        int mingoal = -1, maxgoal = -1;
        int64_t mintr = -1, maxtr = -1;

        v.x = cur_u16(&cur); v.y = cur_u8(&cur); v.z = cur_u8(&cur);
        exportflags = cur_u8(&cur);
        sesflags = cur_u8(&cur);
        if (arg >= 2) umaskval = cur_u16(&cur);
        rootuid = cur_u32(&cur); rootgid = cur_u32(&cur);
        mapalluid = cur_u32(&cur); mapallgid = cur_u32(&cur);
        if (arg == 4) {
            sclassgroups = cur_u16(&cur);
        } else {
            mingoal = cur_u8(&cur); maxgoal = cur_u8(&cur);
        }
        uint32_t mtr = cur_u32(&cur), xtr = cur_u32(&cur);
        if (arg >= 3) disables = cur_u32(&cur);
        if (arg != 4) { if (mingoal <= 1 && maxgoal >= 9) { mingoal = -1; maxgoal = -1; } }
        if (mtr == 0 && xtr == 0xFFFFFFFF) { mintr = -1; maxtr = -1; }
        else { mintr = (int64_t)mtr; maxtr = (int64_t)xtr; }

        int meta = 0;
        if (strcmp(path, ".") == 0) { meta = 1; umaskval = -1; disables = 0; }

        if (dp->nExports == cap) { cap = cap ? cap * 2 : 16; dp->exports = realloc(dp->exports, cap * sizeof(ExportsEntry)); }
        ExportsEntry *e = &dp->exports[dp->nExports++];
        memset(e, 0, sizeof *e);
        memcpy(e->ipfrom, fip, 4); memcpy(e->ipto, tip, 4);
        e->version = v; e->meta = meta;
        snprintf(e->path, sizeof e->path, "%s", path);
        e->exportflags = exportflags; e->sesflags = sesflags; e->umaskval = umaskval;
        e->rootuid = rootuid; e->rootgid = rootgid; e->mapalluid = mapalluid; e->mapallgid = mapallgid;
        e->mintrashretention = mintr; e->maxtrashretention = maxtr; e->disables = disables;
        ip_str(fip, e->stripfrom, sizeof e->stripfrom); ip_sort(fip, e->sortipfrom, sizeof e->sortipfrom);
        ip_str(tip, e->stripto, sizeof e->stripto); ip_sort(tip, e->sortipto, sizeof e->sortipto);
        e->pro = version_str_sort_pro(v, e->strver, sizeof e->strver, e->sortver, sizeof e->sortver);
        e->sclassgroups = compute_sclassgroups(sclassgroups, mingoal, maxgoal);
        e->sclassgroupsSort = sclassgroups_str_sort(e->sclassgroups, e->sclassgroupsStr, sizeof e->sclassgroupsStr);
    }
    free(data);
    *n = dp->nExports;
    return dp->exports;
}
