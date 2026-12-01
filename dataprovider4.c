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

/* dataprovider4.c — port of dataprovider4.go (getSclasses) + StorageClass
 * accessor methods (models.go). */
#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "MFSCommunication.h"

int sclass_state_is_ec(const StorageClassState *s) { return s->hasEcLevel && s->ecLevel > 0; }

const char *sclass_adminonly_str(const StorageClass *sc) { return sc->adminOnly ? "YES" : "NO"; }
const char *sclass_labelsmode_str(const StorageClass *sc) {
    switch (sc->labelsMode) { case 0: return "LOOSE"; case 1: return "STD"; default: return "STRICT"; }
}
void sclass_mintrash_str(const StorageClass *sc, char *out, size_t sz) {
    if (sc->minTrashretention > 0) hours_to_str((int64_t)sc->minTrashretention, "", out, sz);
    else snprintf(out, sz, "-");
}
void sclass_archdelay_str(const StorageClass *sc, char *out, size_t sz) {
    if (sc->archDelay > 0 && (sc->archMode & SCLASS_ARCH_MODE_FAST) == 0)
        hours_to_str((int64_t)sc->archDelay, "", out, sz);
    else snprintf(out, sz, "-");
}

/* newStorageClassState (models.go) into an existing slot. */
static void make_state(StorageClassState *s, int defined, const char *name,
                       const uint64_t counters[6], const int hasCounter[6],
                       int ecLevel, int hasEcLevel,
                       const LabelEntry *labellist, int nlabel,
                       uint32_t uniqmask, int labelsmodeover, int canbefulfilled) {
    memset(s, 0, sizeof *s);
    s->defined = defined;
    snprintf(s->name, sizeof s->name, "%s", name);
    memcpy(s->counters, counters, sizeof s->counters);
    memcpy(s->hasCounter, hasCounter, sizeof s->hasCounter);
    s->ecLevel = ecLevel; s->hasEcLevel = hasEcLevel;
    s->uniqmask = uniqmask; s->labelsmodeover = labelsmodeover;
    s->canbefulfilled = canbefulfilled; s->hasCanbe = 1;
    s->nlabellist = nlabel;
    if (nlabel > 0) {
        s->labellist = malloc(nlabel * sizeof(LabelEntry));
        memcpy(s->labellist, labellist, nlabel * sizeof(LabelEntry));
    }
    snprintf(s->fullname, sizeof s->fullname, "%s", strcmp(name, "ARCH") == 0 ? "ARCHIVE" : name);
    if (hasEcLevel && ecLevel > 0) {
        s->ecDataParts = ecLevel >> 4;
        s->ecChksumParts = ecLevel & 0xF;
        if (s->ecDataParts == 0) s->ecDataParts = 8;
    }
}

static void build_archmode_str(StorageClass *sc) {
    char b[64]; int p = 0;
    #define ADD(s) do { int w = snprintf(b+p, sizeof b - p, "%s", s); if (w>0) p+=w; } while (0)
    if (sc->archMode & SCLASS_ARCH_MODE_CHUNK) ADD("CHUNK");
    else if (sc->archMode & SCLASS_ARCH_MODE_FAST) ADD("FAST");
    else {
        ADD("[");
        if (sc->archMode & SCLASS_ARCH_MODE_CTIME) ADD("C");
        if (sc->archMode & SCLASS_ARCH_MODE_MTIME) ADD("M");
        if (sc->archMode & SCLASS_ARCH_MODE_ATIME) ADD("A");
        ADD("]TIME");
        if (sc->archMode & SCLASS_ARCH_MODE_REVERSIBLE) ADD("/REVERSIBLE");
        else ADD("/ONEWAY");
    }
    #undef ADD
    snprintf(sc->archModeStr, sizeof sc->archModeStr, "%s", b);
}

StorageClass *dp_get_sclasses(DataProvider *dp, int *n) {
    if (dp->haveSC) { *n = dp->nSclasses; return dp->sclasses; }
    dp->haveSC = 1;
    MasterConn *m = dp->cluster->masterconn;
    int showCopyAndEc = ver_atleast(m->version, 4, 5, 0);
    int fver;
    uint8_t arg;
    if (mc_has_feature(m, FEATURE_SCLASSGROUPS)) { arg = 5; fver = 5; }
    else if (mc_has_feature(m, FEATURE_LABELMODE_OVERRIDES)) { arg = 4; fver = 4; }
    else if (ver_atleast(m->version, 4, 34, 0)) { arg = 3; fver = 3; }
    else if (ver_atleast(m->version, 4, 5, 0)) { arg = 2; fver = 2; }
    else if (ver_atleast(m->version, 4, 2, 0)) { arg = 1; fver = 1; }
    else { arg = 0; fver = 0; }
    uint32_t len = 0; int bad = 0;
    uint8_t *data;
    if (fver == 0) data = mfs_command(m, CLTOMA_SCLASS_INFO, MATOCL_SCLASS_INFO, NULL, 0, &len, &bad);
    else data = mfs_command(m, CLTOMA_SCLASS_INFO, MATOCL_SCLASS_INFO, &arg, 1, &len, &bad);
    if (!data) { *n = 0; return NULL; }
    if (!ver_atleast(m->version, 4, 0, 0)) { free(data); *n = 0; return NULL; }

    int ncnt = showCopyAndEc ? 6 : 3;
    cursor cur; cur_init(&cur, data, len);
    uint16_t availableservers = cur_u16(&cur);
    int cap = 0;
    while (cur.off < cur.len) {
        uint64_t keepc[6] = {0}, archc[6] = {0}, trashc[6] = {0}, createc[6] = {0};
        int hasKeep[6] = {0}, hasArch[6] = {0}, hasTrash[6] = {0}, hasCreate[6] = {0};
        (void)ncnt;

        int sclassid = cur_u8(&cur);
        int nl = cur_u8(&cur);
        char sclassname[256]; { int keep = nl < 255 ? nl : 255; for (int i = 0; i < nl; i++) { uint8_t c = cur_u8(&cur); if (i < keep) sclassname[i] = (char)c; } sclassname[keep] = 0; }
        char sclassdesc[256] = "";
        if (fver >= 5) { int dl = cur_u8(&cur); int keep = dl < 255 ? dl : 255; for (int i = 0; i < dl; i++) { uint8_t c = cur_u8(&cur); if (i < keep) sclassdesc[i] = (char)c; } sclassdesc[keep] = 0; }
        uint32_t files = cur_u32(&cur);
        uint32_t dirs = cur_u32(&cur);
        int cntn = fver >= 2 ? 6 : 3;
        for (int cntid = 0; cntid < cntn; cntid++) {
            keepc[cntid] = cur_u64(&cur); hasKeep[cntid] = 1;
            archc[cntid] = cur_u64(&cur); hasArch[cntid] = 1;
            trashc[cntid] = cur_u64(&cur); hasTrash[cntid] = 1;
        }
        int priority = 0, hasPriority = 0, exportGroup = 0;
        if (fver >= 5) { priority = (int)cur_u32(&cur); hasPriority = 1; exportGroup = cur_u8(&cur); }
        else if (sclassid < 10) exportGroup = sclassid;

        int adminOnly = 0, labelsMode = 0, archMode = 0, archDelay = 0, minTrash = 0;
        uint64_t archMinSize = 0;
        if (fver >= 3) {
            adminOnly = cur_u8(&cur); labelsMode = cur_u8(&cur); archMode = cur_u8(&cur);
            archDelay = cur_u16(&cur); archMinSize = cur_u64(&cur); minTrash = cur_u16(&cur);
        } else if (fver >= 1) {
            adminOnly = cur_u8(&cur); labelsMode = cur_u8(&cur); archMode = cur_u8(&cur);
            archDelay = cur_u16(&cur); minTrash = cur_u16(&cur);
        } else {
            adminOnly = cur_u8(&cur); labelsMode = cur_u8(&cur); archDelay = cur_u16(&cur);
            minTrash = cur_u16(&cur); archMode = 1;
        }

        int createCanbe, createLabelscnt, keepCanbe, keepLabelscnt;
        int archCanbe, archLabelscnt, archEcLevel, trashCanbe, trashLabelscnt, trashEcLevel;
        uint32_t createUniq, keepUniq, archUniq, trashUniq;
        int createLM = -1, keepLM = -1, archLM = -1, trashLM = -1;
        if (fver >= 4) {
            createCanbe = cur_u8(&cur); createLabelscnt = cur_u8(&cur); createUniq = cur_u32(&cur); createLM = cur_u8(&cur);
            keepCanbe = cur_u8(&cur); keepLabelscnt = cur_u8(&cur); keepUniq = cur_u32(&cur); keepLM = cur_u8(&cur);
            archCanbe = cur_u8(&cur); archLabelscnt = cur_u8(&cur); archEcLevel = cur_u8(&cur); archUniq = cur_u32(&cur); archLM = cur_u8(&cur);
            trashCanbe = cur_u8(&cur); trashLabelscnt = cur_u8(&cur); trashEcLevel = cur_u8(&cur); trashUniq = cur_u32(&cur); trashLM = cur_u8(&cur);
        } else {
            createCanbe = cur_u8(&cur); createLabelscnt = cur_u8(&cur); createUniq = cur_u32(&cur);
            keepCanbe = cur_u8(&cur); keepLabelscnt = cur_u8(&cur); keepUniq = cur_u32(&cur);
            archCanbe = cur_u8(&cur); archLabelscnt = cur_u8(&cur); archEcLevel = cur_u8(&cur); archUniq = cur_u32(&cur);
            trashCanbe = cur_u8(&cur); trashLabelscnt = cur_u8(&cur); trashEcLevel = cur_u8(&cur); trashUniq = cur_u32(&cur);
        }

        #define READ_LABELS(dst, dn, cnt) do { \
            (dn) = (cnt); (dst) = (cnt) ? malloc((cnt) * sizeof(LabelEntry)) : NULL; \
            for (int li = 0; li < (cnt); li++) { \
                uint8_t expr[SCLASS_EXPR_MAX_SIZE]; \
                for (int z = 0; z < SCLASS_EXPR_MAX_SIZE; z++) expr[z] = cur_u8(&cur); \
                uint16_t ms = cur_u16(&cur); \
                labelexpr_to_str(expr, SCLASS_EXPR_MAX_SIZE, (dst)[li].str, sizeof (dst)[li].str); \
                (dst)[li].matchingservers = ms; \
            } } while (0)
        LabelEntry *createLL, *keepLL, *archLL, *trashLL; int nCreate, nKeep, nArch, nTrash;
        READ_LABELS(createLL, nCreate, createLabelscnt);
        READ_LABELS(keepLL, nKeep, keepLabelscnt);
        READ_LABELS(archLL, nArch, archLabelscnt);
        READ_LABELS(trashLL, nTrash, trashLabelscnt);
        #undef READ_LABELS

        if (dp->nSclasses == cap) { cap = cap ? cap * 2 : 16; dp->sclasses = realloc(dp->sclasses, cap * sizeof(StorageClass)); }
        StorageClass *sc = &dp->sclasses[dp->nSclasses++];
        memset(sc, 0, sizeof *sc);
        sc->sclassid = sclassid;
        snprintf(sc->sclassname, sizeof sc->sclassname, "%s", sclassname);
        snprintf(sc->sclassdesc, sizeof sc->sclassdesc, "%s", sclassdesc);
        sc->priority = priority; sc->hasPriority = hasPriority; sc->exportGroup = exportGroup;
        sc->adminOnly = adminOnly; sc->labelsMode = labelsMode; sc->archMode = archMode;
        sc->archDelay = archDelay; sc->archMinSize = archMinSize; sc->minTrashretention = minTrash;
        sc->files = files; sc->dirs = dirs; sc->availableservers = availableservers; sc->labelsVer = 4;
        build_archmode_str(sc);

        /* states: CREATE, KEEP, ARCH, TRASH */
        if (nCreate > 0) make_state(&sc->states[0], 1, "CREATE", createc, hasCreate, 0, 0, createLL, nCreate, createUniq, createLM, createCanbe);
        else             make_state(&sc->states[0], 0, "CREATE", createc, hasCreate, 0, 0, keepLL, nKeep, keepUniq, keepLM, keepCanbe);
        make_state(&sc->states[1], 1, "KEEP", keepc, hasKeep, 0, 0, keepLL, nKeep, keepUniq, keepLM, keepCanbe);
        if (nArch > 0 || archEcLevel > 0) make_state(&sc->states[2], 1, "ARCH", archc, hasArch, archEcLevel, 1, archLL, nArch, archUniq, archLM, archCanbe);
        else make_state(&sc->states[2], 0, "ARCH", archc, hasArch, 0, 0, keepLL, nKeep, keepUniq, keepLM, keepCanbe);
        if (nTrash > 0 || trashEcLevel > 0) make_state(&sc->states[3], 1, "TRASH", trashc, hasTrash, trashEcLevel, 1, trashLL, nTrash, trashUniq, trashLM, trashCanbe);
        else make_state(&sc->states[3], 0, "TRASH", trashc, hasTrash, 0, 0, keepLL, nKeep, keepUniq, keepLM, keepCanbe);
        sc->nstates = 4;
        sc->definedCreate = sc->states[0].defined != 0;
        sc->definedArchive = sc->states[2].defined != 0;
        sc->definedTrash = sc->states[3].defined != 0;

        free(createLL); free(keepLL); free(archLL); free(trashLL);
    }
    free(data);
    *n = dp->nSclasses;
    return dp->sclasses;
}
