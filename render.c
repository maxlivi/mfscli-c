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

/* render.c — faithful port of render.go (the Table box-drawing engine).
 *
 * Every -S section builds a Table via table_new/table_header/table_append and
 * emits it with table_print. Output matches mfscli-go for tty (4 frame sets +
 * colors) and plain-text (-p/-s) modes.
 */
#include "mfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- output-mode globals (set from CLI flags) ---- */
int   g_ttymode = 0;
char  g_ptxtsep[16] = "\t";
int   g_tableframes = 0;
int   g_color_enabled = 0;
char *g_color_codes[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
char *g_tty_reset = (char *)"";
int   g_table_need_separator = 0;

/* frame glyph sets (render.go frameSets). 16 glyphs each. */
static const char *frame_ascii[16] = {
    "+","+","+","+","+","+","+","+","+","-","|"," ","|"," ","|"," "
};
static const char *frame_heavy[16] = {
    "┏","┳","┓","┣","╋","┫","┗","┻","┛",
    "━","┃","╸","╹","╺","╻"," "
};
static const char *frame_light[16] = {
    "┌","┬","┐","├","┼","┤","└","┴","┘",
    "─","│","╴","╵","╶","╷"," "
};
static const char *frame_double[16] = {
    "╔","╦","╗","╠","╬","╣","╚","╩","╝",
    "═","║"," ","║"," ","║"," "
};
static const char *const *frame_sets[4] = {
    frame_ascii, frame_heavy, frame_light, frame_double
};

/* ---- colors (render.go setupColors) ---- */
void setup_colors(int force256, int force8) {
    if (!g_ttymode) return;
    g_color_enabled = 1;
    static const char *CSI = "\x1b[";
    g_tty_reset = (char *)"\x1b[0m";
    int colors256 = force256 || (!force8 && term_has_256());
    static char buf256[8][16];
    static char buf8[8][8];
    if (colors256) {
        const char *codes[8] = {
            "38;5;196m","38;5;208m","38;5;226m","38;5;34m",
            "38;5;30m","38;5;19m","38;5;55m","38;5;244m"
        };
        for (int i = 0; i < 8; i++) {
            snprintf(buf256[i], sizeof buf256[i], "%s%s", CSI, codes[i]);
            g_color_codes[i] = buf256[i];
        }
    } else {
        /* 8-color: no orange (->red), no gray (->none) */
        const char *codes[8] = { "31m","31m","33m","32m","36m","34m","35m","" };
        for (int i = 0; i < 8; i++) {
            if (codes[i][0])
                snprintf(buf8[i], sizeof buf8[i], "%s%s", CSI, codes[i]);
            else
                buf8[i][0] = 0;
            g_color_codes[i] = buf8[i];
        }
    }
}

int color_attr_index(const char *attr) {
    if (!attr) return -1;
    for (const char *c = attr; *c; c++)
        if (*c >= '1' && *c <= '8') return *c - '1';
    return -1;
}

/* ---- cell ---- */
static char *xstrdup(const char *s) {
    char *r = strdup(s ? s : "");
    return r;
}

cell c1(const char *s)                       { cell c = { xstrdup(s), xstrdup(""),  0 }; return c; }
cell ca(const char *s, const char *attr)     { cell c = { xstrdup(s), xstrdup(attr),0 }; return c; }
cell cspan(const char *s, const char *attr, int n) { cell c = { xstrdup(s), xstrdup(attr), n }; return c; }

/* combineattr (render.go): color from defattr then attr (last wins), same for
 * justification. Returns a malloc'd "color"+"just" string. */
static char *combine_attr(const char *attr, const char *defattr) {
    char color = 0, just = 0;
    for (const char *c = defattr; *c; c++) if (*c >= '0' && *c <= '8') color = *c;
    for (const char *c = attr;    *c; c++) if (*c >= '0' && *c <= '8') color = *c;
    for (const char *c = defattr; *c; c++) if (strchr("lLrRcC", *c)) just = *c;
    for (const char *c = attr;    *c; c++) if (strchr("lLrRcC", *c)) just = *c;
    char *r = malloc(3);
    int i = 0;
    if (color) r[i++] = color;
    if (just)  r[i++] = just;
    r[i] = 0;
    return r;
}

/* ---- table ---- */
typedef struct { cell *cells; int n; } trow;

struct Table {
    const char *const *frames;
    char  *title;
    int    ccnt;
    trow  *head; int nhead;
    trow  *body; int nbody;
    char **defattrs;     /* ccnt entries */
    int   *cwidth;       /* ccnt entries */
};

Table *table_new(const char *title, int ccnt, const char *defattr) {
    if (g_tableframes < 0 || g_tableframes >= 4) g_tableframes = 0;
    Table *t = calloc(1, sizeof *t);
    t->frames = frame_sets[g_tableframes];
    t->title = xstrdup(title);
    t->ccnt = ccnt;
    t->defattrs = calloc(ccnt, sizeof *t->defattrs);
    t->cwidth = calloc(ccnt, sizeof *t->cwidth);
    for (int i = 0; i < ccnt; i++) t->defattrs[i] = xstrdup(defattr);
    return t;
}

void table_defattr(Table *t, int n, const char *const *attrs) {
    for (int i = 0; i < t->ccnt; i++) free(t->defattrs[i]);
    free(t->defattrs);
    t->defattrs = calloc(n, sizeof *t->defattrs);
    for (int i = 0; i < n; i++) t->defattrs[i] = xstrdup(attrs[i]);
    /* Go replaces the slice wholesale; ccnt stays as constructed */
}

/* copy n cells (taking ownership of their heap strings) into a fresh trow */
static trow dup_row(const cell *cells, int n) {
    trow r;
    r.n = n;
    r.cells = malloc((size_t)(n > 0 ? n : 1) * sizeof(cell));
    for (int i = 0; i < n; i++) r.cells[i] = cells[i];
    return r;
}

void table_header(Table *t, int n, const cell *cells) {
    int ccnt = 0;
    for (int i = 0; i < n; i++) {
        if (cells[i].span > 0) {
            ccnt += cells[i].span;
        } else {
            int l = slen(cells[i].s);
            if (l > t->cwidth[ccnt]) t->cwidth[ccnt] = l;
            ccnt++;
        }
    }
    t->head = realloc(t->head, (t->nhead + 1) * sizeof(trow));
    t->head[t->nhead++] = dup_row(cells, n);
}

void table_append(Table *t, int n, const cell *cells) {
    int ccnt = 0;
    cell *rdata = malloc((size_t)(n > 0 ? n : 1) * sizeof(cell));
    for (int i = 0; i < n; i++) {
        cell cd = cells[i];
        if (cd.span > 0) {
            char *na = combine_attr(cd.attr, t->defattrs[ccnt]);
            free(cd.attr);
            rdata[i].s = cd.s; rdata[i].attr = na; rdata[i].span = cd.span;
            ccnt += cd.span;
        } else {
            int l = slen(cd.s);
            if (l > t->cwidth[ccnt]) t->cwidth[ccnt] = l;
            char *na;
            if (cd.attr[0] == 0) na = xstrdup(t->defattrs[ccnt]);
            else                 na = combine_attr(cd.attr, t->defattrs[ccnt]);
            free(cd.attr);
            rdata[i].s = cd.s; rdata[i].attr = na; rdata[i].span = 0;
            ccnt++;
        }
    }
    t->body = realloc(t->body, (t->nbody + 1) * sizeof(trow));
    t->body[t->nbody].cells = rdata;
    t->body[t->nbody].n = n;
    t->nbody++;
}

/* ---- justification (render.go center/ljust/rjust) ---- */
static char *pad(const char *s, int w, int mode) { /* mode: 'l','r','c' */
    int l = slen(s);
    if (l >= w) return xstrdup(s);
    int total = w - l, left, right;
    if (mode == 'l')      { left = 0; right = total; }
    else if (mode == 'r') { left = total; right = 0; }
    else                  { left = total / 2; right = total - left; }
    size_t sl = strlen(s);
    char *r = malloc(sl + total + 1);
    int p = 0;
    for (int i = 0; i < left; i++) r[p++] = ' ';
    memcpy(r + p, s, sl); p += (int)sl;
    for (int i = 0; i < right; i++) r[p++] = ' ';
    r[p] = 0;
    return r;
}

/* ---- growable string buffer ---- */
typedef struct { char *b; size_t len, cap; } sbuf;
static void sb_init(sbuf *s) { s->cap = 64; s->b = malloc(s->cap); s->b[0] = 0; s->len = 0; }
static void sb_cat(sbuf *s, const char *t) {
    size_t tl = strlen(t);
    if (s->len + tl + 1 > s->cap) {
        while (s->len + tl + 1 > s->cap) s->cap *= 2;
        s->b = realloc(s->b, s->cap);
    }
    memcpy(s->b + s->len, t, tl + 1);
    s->len += tl;
}
static void sb_rep(sbuf *s, const char *g, int k) { for (int i = 0; i < k; i++) sb_cat(s, g); }

/* attrdata (render.go): justified cell content with optional color wrap. */
static char *attrdata(const char *cstr, const char *cattr, int cwidth, const char *const *frames) {
    (void)frames;
    sbuf s; sb_init(&s);
    if (strcmp(cstr, "--") == 0) {
        sb_cat(&s, " "); sb_rep(&s, "-", cwidth); sb_cat(&s, " ");
        return s.b;
    }
    if (strcmp(cstr, "---") == 0) {
        sb_rep(&s, "-", cwidth + 2);
        return s.b;
    }
    int mode = 'c';
    if (strpbrk(cattr, "Ll")) mode = 'l';
    else if (strpbrk(cattr, "Rr")) mode = 'r';
    char *just = pad(cstr, cwidth, mode);
    sb_cat(&s, " "); sb_cat(&s, just); sb_cat(&s, " ");
    free(just);
    if (g_color_enabled) {
        int idx = color_attr_index(cattr);
        if (idx >= 0 && g_color_codes[idx] && g_color_codes[idx][0]) {
            sbuf w; sb_init(&w);
            sb_cat(&w, g_color_codes[idx]);
            sb_cat(&w, s.b);
            sb_cat(&w, g_tty_reset);
            free(s.b);
            return w.b;
        }
    }
    return s.b;
}

static int sepidx(const int *sepdata, int len, int i) {
    if (i < 0 || i >= len) return 0;
    return sepdata[i];
}

/* render the table into a malloc'd char* (caller frees). */
static char *render_lines(Table *t) {
    sbuf out; sb_init(&out);

    if (!g_ttymode) {
        for (int r = 0; r < t->nbody; r++) {
            if (r > 0) sb_cat(&out, "\n");
            sb_cat(&out, t->title); sb_cat(&out, ":"); sb_cat(&out, g_ptxtsep);
            for (int i = 0; i < t->body[r].n; i++) {
                if (i > 0) sb_cat(&out, g_ptxtsep);
                sb_cat(&out, t->body[r].cells[i].s);
            }
        }
        return out.b;
    }

    /* build tabdata: borrowed cell views (no ownership transfer) */
    int cap = t->nhead + t->nbody + 8, T = 0;
    trow *tab = malloc(cap * sizeof(trow));
    /* helper macro to push a single-cell synthetic row */
    cell *sepcell = malloc(sizeof(cell));
    sepcell->s = (char *)"---"; sepcell->attr = (char *)""; sepcell->span = t->ccnt;

#define PUSH_ROW(cs, nn) do { tab[T].cells = (cs); tab[T].n = (nn); T++; } while (0)
    PUSH_ROW(sepcell, 1);
    cell *titlecell = malloc(sizeof(cell));
    titlecell->s = t->title; titlecell->attr = (char *)""; titlecell->span = t->ccnt;
    PUSH_ROW(titlecell, 1);
    if (t->nhead > 0) {
        PUSH_ROW(sepcell, 1);
        for (int i = 0; i < t->nhead; i++) PUSH_ROW(t->head[i].cells, t->head[i].n);
    }
    PUSH_ROW(sepcell, 1);
    cell *nodatacell = NULL;
    if (t->nbody == 0) {
        nodatacell = malloc(sizeof(cell));
        nodatacell->s = (char *)"no data"; nodatacell->attr = (char *)""; nodatacell->span = t->ccnt;
        PUSH_ROW(nodatacell, 1);
    } else {
        for (int i = 0; i < t->nbody; i++) PUSH_ROW(t->body[i].cells, t->body[i].n);
    }
    PUSH_ROW(sepcell, 1);
#undef PUSH_ROW

    /* adjust widths for spanned headers */
    for (int r = 0; r < T; r++) {
        int ccnt = 0;
        for (int i = 0; i < tab[r].n; i++) {
            cell *cd = &tab[r].cells[i];
            if (cd->span > 0 && cd->s[0]) {
                int clen = slen(cd->s);
                int cwidth = 0;
                for (int k = ccnt; k < ccnt + cd->span; k++) cwidth += t->cwidth[k];
                cwidth += 3 * (cd->span - 1);
                if (clen > cwidth) {
                    int add = clen - cwidth;
                    int cadd = add / cd->span;
                    if (add % cd->span > 0) cadd++;
                    for (int k = 0; k < cd->span; k++) t->cwidth[ccnt + k] += cadd;
                }
                ccnt += cd->span;
            } else {
                ccnt++;
            }
        }
    }

    /* separators: T+2 rows, each ccnt+1 ints */
    int seplen = t->ccnt + 1;
    int **separators = malloc((T + 2) * sizeof(int *));
    separators[0] = calloc(seplen, sizeof(int));
    for (int r = 0; r < T; r++) {
        int *sl = malloc(seplen * sizeof(int));
        int p = 0;
        sl[p++] = 1;
        for (int i = 0; i < tab[r].n; i++) {
            cell *cd = &tab[r].cells[i];
            if (cd->span > 0) {
                for (int k = 0; k < cd->span - 1; k++)
                    sl[p++] = (strcmp(cd->s, "---") == 0) ? 1 : 0;
            }
            sl[p++] = 1;
        }
        /* p should equal seplen */
        separators[r + 1] = sl;
    }
    separators[T + 1] = calloc(seplen, sizeof(int));

    /* updownsep[i] = separators[i+2]*2 + separators[i] */
    int **updown = malloc(T * sizeof(int *));
    for (int i = 0; i < T; i++) {
        int *below = separators[i + 2];
        int *above = separators[i];
        int *row = malloc(seplen * sizeof(int));
        for (int k = 0; k < seplen; k++) row[k] = below[k] * 2 + above[k];
        updown[i] = row;
    }

    const char *const *F = t->frames;
    static const int CORNER_FIRST[4] = {15, 12, 14, 10}; /* normal cell, nsep==0 */
    static const int CORNER_MID[4]   = {11, 8, 2, 5};    /* normal cell, nsep==1 */
    static const int SEP_FIRST[4]    = {13, 6, 0, 3};    /* "---" cell, nsep==0 */
    static const int SEP_MID[4]      = {9, 7, 1, 4};     /* "---" cell, nsep==1 */

    for (int ri = 0; ri < T; ri++) {
        int *sepdata = updown[ri];
        int ccnt = 0, nsep = 0;
        sbuf line; sb_init(&line);
        for (int i = 0; i < tab[ri].n; i++) {
            cell *cd = &tab[ri].cells[i];
            int cpos = ccnt, cwidth;
            const char *cattr = cd->attr;
            if (cd->span > 0) {
                cwidth = 0;
                for (int k = ccnt; k < ccnt + cd->span; k++) cwidth += t->cwidth[k];
                cwidth += 3 * (cd->span - 1);
                ccnt += cd->span;
            } else {
                cwidth = t->cwidth[ccnt];
                ccnt++;
            }
            const char *cstr = cd->s;
            if (strcmp(cstr, "---") == 0) {
                if (nsep == 0) sb_cat(&line, F[SEP_FIRST[sepidx(sepdata, seplen, cpos)]]);
                else           sb_cat(&line, F[SEP_MID[sepidx(sepdata, seplen, cpos)]]);
                nsep = 1;
                for (int ci = cpos; ci < ccnt - 1; ci++) {
                    sb_rep(&line, F[9], t->cwidth[ci] + 2);
                    sb_cat(&line, F[SEP_MID[sepidx(sepdata, seplen, ci + 1)]]);
                }
                sb_rep(&line, F[9], t->cwidth[ccnt - 1] + 2);
            } else {
                if (nsep == 0) sb_cat(&line, F[CORNER_FIRST[sepidx(sepdata, seplen, cpos)]]);
                else           sb_cat(&line, F[CORNER_MID[sepidx(sepdata, seplen, cpos)]]);
                nsep = 0;
                char *ad = attrdata(cstr, cattr, cwidth, F);
                sb_cat(&line, ad);
                free(ad);
            }
        }
        if (nsep == 0) sb_cat(&line, F[CORNER_FIRST[sepidx(sepdata, seplen, ccnt)]]);
        else           sb_cat(&line, F[CORNER_MID[sepidx(sepdata, seplen, ccnt)]]);

        if (ri > 0) sb_cat(&out, "\n");
        sb_cat(&out, line.b);
        free(line.b);
    }

    for (int i = 0; i < T + 2; i++) free(separators[i]);
    free(separators);
    for (int i = 0; i < T; i++) free(updown[i]);
    free(updown);
    free(sepcell); free(titlecell); free(nodatacell);
    free(tab);
    return out.b;
}

void table_print(Table *t) {
    char *body = render_lines(t);
    const char *pre = "";
    if (g_table_need_separator) pre = "\n";
    else g_table_need_separator = 1;
    printf("%s%s\n", pre, body);
    free(body);
    table_free(t);
}

void table_free(Table *t) {
    if (!t) return;
    for (int r = 0; r < t->nhead; r++) {
        for (int i = 0; i < t->head[r].n; i++) {
            free(t->head[r].cells[i].s);
            free(t->head[r].cells[i].attr);
        }
        free(t->head[r].cells);
    }
    free(t->head);
    for (int r = 0; r < t->nbody; r++) {
        for (int i = 0; i < t->body[r].n; i++) {
            free(t->body[r].cells[i].s);
            free(t->body[r].cells[i].attr);
        }
        free(t->body[r].cells);
    }
    free(t->body);
    for (int i = 0; i < t->ccnt; i++) free(t->defattrs[i]);
    free(t->defattrs);
    free(t->cwidth);
    free(t->title);
    free(t);
}
