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

/* util.c — port of the section-independent helpers in utils.go.
 *
 * (label/eattr/uniqmask/labelexpr decoders live with their sections, since
 *  they need constants.go bits; ported alongside those sections.)
 */
#include "mfs.h"
#include "constants.h"
#include "model.h"
#include "MFSCommunication.h"

#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <stdlib.h>
#include <netdb.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/* UTF-8 rune count (utf8.RuneCountInString). */
int slen(const char *s) {
    int n = 0;
    for (; *s; s++)
        if ((*s & 0xC0) != 0x80) n++;
    return n;
}

/* humanizeNumber (utils.py humanize_number, binary IEC scaling). */
void humanize_number(int64_t number, const char *sep, const char *suff,
                     char *out, size_t sz) {
    int64_t n = number * 100;
    int scale = 0;
    while (n >= 99950) { n /= 1024; scale++; }
    char nstr[32];
    if (n < 995 && scale > 0) {
        int64_t b = (n + 5) / 10;
        snprintf(nstr, sizeof nstr, "%lld.%lld",
                 (long long)(b / 10), (long long)(b % 10));
    } else {
        int64_t b = (n + 50) / 100;
        snprintf(nstr, sizeof nstr, "%lld", (long long)b);
    }
    if (scale > 0)
        snprintf(out, sz, "%s%s%ci%s", nstr, sep, "-KMGTPEZY"[scale], suff);
    else
        snprintf(out, sz, "%s%s%s", nstr, sep, suff);
}

/* decimalNumber (utils.py): thousands-grouped integer. */
void decimal_number(int64_t number, const char *sep, char *out, size_t sz) {
    int neg = 0;
    if (number < 0) { neg = 1; number = -number; }
    char parts[8][8];   /* up to ~ 7 groups for int64 */
    int np = 0;
    while (number >= 1000) {
        int rest = (int)(number % 1000);
        number /= 1000;
        snprintf(parts[np++], sizeof parts[0], "%03d", rest);
    }
    snprintf(parts[np++], sizeof parts[0], "%lld", (long long)number);
    /* parts collected least-significant first; emit reversed */
    char buf[128]; size_t pos = 0;
    if (neg && pos < sizeof buf - 1) buf[pos++] = '-';
    for (int i = np - 1; i >= 0; i--) {
        int w = snprintf(buf + pos, sizeof buf - pos, "%s%s",
                         parts[i], i > 0 ? sep : "");
        if (w < 0) break;
        pos += (size_t)w;
        if (pos >= sizeof buf) break;
    }
    snprintf(out, sz, "%s", buf);
}

/* asctime: "Mon Jan _2 15:04:05 2006" (sections.go asctime) or "-". */
void asctime_str(int64_t t, char *out, size_t sz) {
    if (t == 0) { snprintf(out, sz, "-"); return; }
    time_t tt = (time_t)t;
    struct tm tm;
    localtime_r(&tt, &tm);
    char buf[64];
    strftime(buf, sizeof buf, "%a %b %e %H:%M:%S %Y", &tm);
    snprintf(out, sz, "%s", buf);
}

/* datetimeToStr (utils.go): "2006-01-02 15:04:05" or "???". */
void datetime_str(int64_t t, char *out, size_t sz) {
    if (t == 0) { snprintf(out, sz, "???"); return; }
    time_t tt = (time_t)t;
    struct tm tm;
    localtime_r(&tt, &tm);
    char buf[32];
    strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S", &tm);
    snprintf(out, sz, "%s", buf);
}

void ip_str(const uint8_t ip[4], char *out, size_t sz) {
    snprintf(out, sz, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
}

void ip_sort(const uint8_t ip[4], char *out, size_t sz) {
    snprintf(out, sz, "%03u_%03u_%03u_%03u", ip[0], ip[1], ip[2], ip[3]);
}

/* stateName / stateColor (utils.go). */
const char *state_name(int s) {
    switch (s) {
    case STATE_DUMMY:    return "DUMMY";
    case STATE_USURPER:  return "USURPER";
    case STATE_FOLLOWER: return "FOLLOWER";
    case STATE_ELECT:    return "ELECT";
    case STATE_DEPUTY:   return "DEPUTY";
    case STATE_LEADER:   return "LEADER";
    case STATE_MASTERCE: return "MASTER";
    default:             return "???";
    }
}

int state_color(int stateid, int sync) {
    switch (stateid) {
    case STATE_DUMMY:    return 8;
    case STATE_FOLLOWER:
    case STATE_USURPER:  return sync != 0 ? 5 : 6;
    case STATE_ELECT:    return 3;
    case STATE_DEPUTY:   return 2;
    case STATE_LEADER:   return 4;
    default:             return 1;
    }
}

/* roundTo (utils.go): round to N decimal digits, half away from zero. */
double round_to(double v, int digits) {
    double p = 1.0;
    for (int i = 0; i < digits; i++) p *= 10;
    if (v >= 0) return (double)(long long)(v * p + 0.5) / p;
    return (double)(long long)(v * p - 0.5) / p;
}

/* timedurationToShortstr (utils.go): largest unit w/ "~"-prefix when rounded. */
void timeduration_to_shortstr(int64_t d, const char *sep, char *out, size_t sz) {
    static const struct { int64_t l; const char *s; } lv[] = {
        {604800,"w"},{86400,"d"},{3600,"h"},{60,"m"},{0,"s"}
    };
    for (size_t i = 0; i < sizeof lv / sizeof lv[0]; i++) {
        if (d >= lv[i].l) {
            double n = lv[i].l > 0 ? (double)d / (double)lv[i].l : (double)d;
            double rn = round_to(n, 1);
            if (n == round_to(n, 0)) {
                snprintf(out, sz, "%.0f%s%s", n, sep, lv[i].s);
                return;
            }
            const char *pre = "";
            char prebuf[8] = "";
            if (n != rn) { snprintf(prebuf, sizeof prebuf, "~%s", sep); pre = prebuf; }
            snprintf(out, sz, "%s%.1f%s%s", pre, rn, sep, lv[i].s);
            return;
        }
    }
    snprintf(out, sz, "???");
}

/* redundancy2colclass (utils.go): returns MX_COL_* and sets *name. */
int redundancy2colclass(int goal, int actual, const char **name) {
    if (goal == 0) {
        if (actual == 0) { if (name) *name = "DELETEREADY"; return MX_COL_DELETEREADY; }
        if (name) *name = "DELETEPENDING";
        return MX_COL_DELETEPENDING;
    }
    if (actual == 0) { if (name) *name = "MISSING"; return MX_COL_MISSING; }
    if (actual > goal) { if (name) *name = "OVERGOAL"; return MX_COL_OVERGOAL; }
    if (actual < goal) {
        if (actual == 1) { if (name) *name = "ENDANGERED"; return MX_COL_ENDANGERED; }
        if (name) *name = "UNDERGOAL";
        return MX_COL_UNDERGOAL;
    }
    if (name) *name = "NORMAL";
    return MX_COL_STABLE;
}

/* disablesmaskToString (utils.go): comma-joined disabled-op names. */
static const char *disables_cmds[25] = {
    "chown","chmod","symlink","mkfifo","mkdev","mksock","mkdir","unlink","rmdir",
    "rename","move","link","create","readdir","read","write","truncate","setlength",
    "appendchunks","snapshot","settrash","setsclass","seteattr","setxattr","setfacl"
};
void disablesmask_to_string(uint32_t mask, char *out, size_t sz) {
    out[0] = 0; size_t pos = 0; int first = 1;
    for (int i = 0; i < 25; i++) {
        if (mask & (1u << i)) {
            int w = snprintf(out + pos, sz - pos, "%s%s", first ? "" : ",", disables_cmds[i]);
            if (w < 0) break;
            pos += (size_t)w; first = 0;
            if (pos >= sz) break;
        }
    }
}

/* labelexprToStr (utils.go): decode an RPN label expression into a string. */
void labelexpr_to_str(const uint8_t *expr, int exprlen, char *out, size_t sz) {
    typedef struct { int l; char *s; } item;
    if (exprlen == 0 || expr[0] == 0) { snprintf(out, sz, "*"); return; }
    item *st = malloc(sizeof(item) * (exprlen + 4));
    int sp = 0;
    const char *err = NULL;
    #define PUSH(L, S) do { st[sp].l = (L); st[sp].s = strdup(S); sp++; } while (0)
    for (int idx = 0; idx < exprlen && !err; idx++) {
        uint8_t i = expr[idx];
        if (i == 255) { PUSH(0, "*"); }
        else if (i >= 192 && i < 255) { char b[2] = { (char)('A' + (i - 192)), 0 }; PUSH(0, b); }
        else if ((i >= 128 && i < 192) || (i >= 64 && i < 128)) {
            int isand = (i >= 128);
            int n = (isand ? i - 128 : i - 64) + 2;
            int wraplvl = isand ? 1 : 2;
            const char *op = isand ? "&" : "|";
            if (n > sp) { err = "EXPR ERROR"; break; }
            /* pop n, wrap if level>wraplvl, reverse, join */
            char **parts = malloc(sizeof(char *) * n);
            for (int k = 0; k < n; k++) {
                item it = st[--sp];
                if (it.l > wraplvl) { char *w = malloc(strlen(it.s) + 3); sprintf(w, "(%s)", it.s); free(it.s); parts[k] = w; }
                else parts[k] = it.s;
            }
            /* parts[0] is last popped (top); reverse to original order */
            size_t tot = 1; for (int k = 0; k < n; k++) tot += strlen(parts[k]) + 1;
            char *joined = malloc(tot); joined[0] = 0;
            for (int k = n - 1; k >= 0; k--) { strcat(joined, parts[k]); if (k > 0) strcat(joined, op); }
            for (int k = 0; k < n; k++) free(parts[k]);
            free(parts);
            st[sp].l = isand ? 1 : 2; st[sp].s = joined; sp++;
        }
        else if (i == 1) {
            if (sp == 0) { err = "EXPR ERROR"; break; }
            item it = st[--sp];
            char *r;
            if (it.l > 0) { r = malloc(strlen(it.s) + 4); sprintf(r, "~(%s)", it.s); }
            else { r = malloc(strlen(it.s) + 2); sprintf(r, "~%s", it.s); }
            free(it.s);
            st[sp].l = 0; st[sp].s = r; sp++;
        }
        else if (i == 0) break;
        else { err = "EXPR ERROR"; break; }
    }
    #undef PUSH
    if (!err && sp == 1) snprintf(out, sz, "%s", st[0].s);
    else snprintf(out, sz, "EXPR ERROR");
    for (int k = 0; k < sp; k++) free(st[k].s);
    free(st);
}

/* uniqmaskToStr (utils.go). */
void uniqmask_to_str(uint32_t uniqmask, char *out, size_t sz) {
    if (uniqmask == 0) { snprintf(out, sz, "-"); return; }
    if (uniqmask & UNIQ_MASK_IP) { snprintf(out, sz, "[IP]"); return; }
    if (uniqmask & UNIQ_MASK_RACK) { snprintf(out, sz, "[RACK]"); return; }
    char b[64]; int p = 0; int inrange = 0;
    for (int i = 0; i < 26; i++) {
        if (uniqmask & (1u << i)) {
            if (!inrange) {
                b[p++] = (char)('A' + i);
                if (i < 24 && ((uniqmask >> i) & 7) == 7) inrange = 1;
            }
        } else {
            if (inrange) { b[p++] = '-'; b[p++] = (char)('A' + (i - 1)); inrange = 0; }
        }
    }
    if (inrange) { b[p++] = '-'; b[p++] = (char)('A' + 25); }
    b[p] = 0;
    snprintf(out, sz, "%s", b);
}

/* labellistFold (utils.go) joined with "," for display. */
void labellist_fold_str(const LabelEntry *ll, int n, char *out, size_t sz) {
    out[0] = 0; size_t pos = 0; int first = 1;
    const char *prev = NULL; int count = 0;
    #define FLUSH() do { if (count > 1) { int w = snprintf(out+pos, sz-pos, "%s%d%s", first?"":",", count, prev); if (w>0){pos+=(size_t)w;first=0;} } \
                         else if (count == 1) { int w = snprintf(out+pos, sz-pos, "%s%s", first?"":",", prev); if (w>0){pos+=(size_t)w;first=0;} } } while (0)
    for (int i = 0; i < n; i++) {
        if (prev == NULL || strcmp(ll[i].str, prev) != 0) { FLUSH(); prev = ll[i].str; count = 1; }
        else count++;
    }
    FLUSH();
    #undef FLUSH
}

/* hoursToStr (utils.go). */
void hours_to_str(int64_t hours, const char *sep, char *out, size_t sz) {
    int64_t days = hours / 24, hoursinday = hours % 24;
    if (days > 0 && hours != 24) {
        if (hoursinday > 0) snprintf(out, sz, "%lld%sd %lld%sh", (long long)days, sep, (long long)hoursinday, sep);
        else snprintf(out, sz, "%lld%sd", (long long)days, sep);
    } else {
        snprintf(out, sz, "%lld%sh", (long long)hours, sep);
    }
}

/* eattrToStr (utils.go). */
void eattr_to_str(uint32_t seteattr, uint32_t clreattr, char *out, size_t sz) {
    static const char *names[8] = {"noowner","noattrcache","noentrycache","nodatacache",
                                   "snapshot","undeletable","appendonly","immutable"};
    out[0] = 0; size_t pos = 0; int first = 1; uint32_t mask = 1;
    for (int i = 0; i < 8; i++) {
        if (seteattr & mask) { int w = snprintf(out+pos, sz-pos, "%s+%s", first?"":",", names[i]); if (w>0){pos+=(size_t)w;first=0;} }
        if (clreattr & mask) { int w = snprintf(out+pos, sz-pos, "%s-%s", first?"":",", names[i]); if (w>0){pos+=(size_t)w;first=0;} }
        mask <<= 1;
    }
    if (first) snprintf(out, sz, "-");
}

/* resolve (utils.go): reverse DNS unless donotresolve; trailing '.' stripped. */
void resolve_addr(const char *strip, int donotresolve, char *out, size_t sz) {
    if (donotresolve) { snprintf(out, sz, "%s", strip); return; }
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    if (inet_pton(AF_INET, strip, &sa.sin_addr) != 1) { snprintf(out, sz, "%s", strip); return; }
    char host[256];
    if (getnameinfo((struct sockaddr *)&sa, sizeof sa, host, sizeof host, NULL, 0, NI_NAMEREQD) != 0) {
        snprintf(out, sz, "%s", strip);
        return;
    }
    size_t l = strlen(host);
    if (l && host[l - 1] == '.') host[l - 1] = 0;
    snprintf(out, sz, "%s", host);
}

int out_is_tty(int fd) { return isatty(fd); }

const char *env_term(void) {
    const char *t = getenv("TERM");
    return t ? t : "";
}

int term_has_256(void) { return strstr(env_term(), "256") != NULL; }
