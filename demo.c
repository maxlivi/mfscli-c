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

/* demo.c — TEMPORARY render-engine validation harness.
 *
 * Not part of the final CLI; replaced by main.c (main.go port) once sections
 * land. Builds representative tables to eyeball box-drawing/alignment/colors
 * for all 4 frame sets + plain-text mode, offline (no master needed).
 *
 *   ./mfscli --render-demo          # frames 0..3 + plain text
 *   ./mfscli --render-demo -c       # same, with colors enabled
 */
#include "mfs.h"
#include <stdio.h>
#include <string.h>

static void sample_table(void) {
    Table *t = table_new("Cluster summary", 3, "");
    const char *def[3] = { "l", "r", "l" };
    table_defattr(t, 3, def);
    table_header(t, 3, (cell[]){ c1("field"), c1("value"), c1("note") });
    table_append(t, 3, (cell[]){ c1("master version"), c1("4.59.2 PRO"), ca("ok", "4") });
    table_append(t, 3, (cell[]){ c1("RAM used"), ca("424 MiB", "r"), ca("high", "1") });
    table_append(t, 3, (cell[]){ c1("chunks"), ca("1234567", "r"), c1("") });
    table_append(t, 1, (cell[]){ cspan("— spanned footer across all columns —", "c", 3) });
    table_print(t);
}

int main(int argc, char **argv) {
    int colors = 0;
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "-c")) colors = 1;

    g_ttymode = 1;
    if (colors) setup_colors(0, 1);
    for (int f = 0; f < 4; f++) {
        g_tableframes = f;
        printf("==== frame set %d ====\n", f);
        g_table_need_separator = 0;
        sample_table();
        printf("\n");
    }

    printf("==== plain text (-p, sep=TAB) ====\n");
    g_ttymode = 0;
    g_color_enabled = 0;
    g_table_need_separator = 0;
    snprintf(g_ptxtsep, sizeof g_ptxtsep, "%s", "\t");
    sample_table();
    printf("\n");
    return 0;
}
