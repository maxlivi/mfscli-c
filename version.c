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

/* version.c — port of version.go (version triple + version_convert). */
#include "mfs.h"

int ver_cmp(Version a, Version b) {
    if (a.x != b.x) return a.x - b.x;
    if (a.y != b.y) return a.y - b.y;
    return a.z - b.z;
}

int ver_atleast(Version v, int x, int y, int z) {
    Version o = { x, y, z };
    return ver_cmp(v, o) >= 0;
}

int ver_lessthan(Version v, int x, int y, int z) {
    Version o = { x, y, z };
    return ver_cmp(v, o) < 0;
}

#include <stdio.h>
#include <string.h>

/* versionStrSortPro (utils.py version_str_sort_pro): fills strver/sortver,
 * returns pro flag. strver is "" for an unknown (0.0.0) version. */
int version_str_sort_pro(Version v, char *strver, size_t ss,
                         char *sortver, size_t sz) {
    Version xyz;
    int pro = version_convert(v, &xyz);
    snprintf(strver, ss, "%d.%d.%d", xyz.x, xyz.y, xyz.z);
    char sv[40];
    snprintf(sv, sizeof sv, "%05d_%03d_%03d", xyz.x, xyz.y, xyz.z);
    if (pro == 1) {
        if (strlen(strver) + 4 < ss) strcat(strver, " PRO");
        strncat(sv, "_2", sizeof sv - strlen(sv) - 1);
    } else if (pro == 0) {
        strncat(sv, "_1", sizeof sv - strlen(sv) - 1);
    } else {
        strncat(sv, "_0", sizeof sv - strlen(sv) - 1);
    }
    if (strcmp(strver, "0.0.0") == 0) strver[0] = 0;
    snprintf(sortver, sz, "%s", sv);
    return pro;
}

/* versionConvert (utils.py version_convert): returns pro flag, fills *out. */
int version_convert(Version v, Version *out) {
    if (ver_atleast(v, 4, 0, 0) && ver_lessthan(v, 4, 11, 0)) {
        *out = v;
        return 0;
    }
    if (ver_atleast(v, 2, 0, 0)) {
        out->x = v.x; out->y = v.y; out->z = v.z / 2;
        return v.z & 1;
    }
    if (ver_atleast(v, 1, 7, 0)) {
        *out = v;
        return 1;
    }
    if (ver_cmp(v, (Version){0, 0, 0}) > 0) {
        *out = v;
        return 0;
    }
    *out = v;
    return -1;
}
