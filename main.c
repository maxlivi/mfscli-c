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

/* main.c — CLI entry: flag parsing and dispatch (port of main.go). */
#include "model.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define VERSION "0.1.0-c"
#define DEFAULT_MASTER "mfsmaster"
#define DEFAULT_PORT   9421

/* section codes recognised in -S (substring match, like mfscli). */
static const char *valid_sections[] = {
    "IN","IG","IM","LI","IC","IL","MF","MU","HE",
    "CS","MB","HD","EX","MD","MS","MO","OF","AL",
    "RP","RS","SC","PA","QU","MC","CC", NULL
};

/* applyOrder MO remap (main.go): user column -> internal MO order key. */
static int mo_order_remap(int v) {
    if (v == 2) return 3;
    if (v >= 3 && v <= 18) return v + 97;
    if (v == 19) return 150;
    if (v != 1) return 0;
    return 1;
}

int mfs_sec_index(const char *code) {
    for (int i = 0; valid_sections[i]; i++)
        if (!strcmp(valid_sections[i], code)) return i;
    return -1;
}
static void eff_set(int *eff, const char *code) {
    int i = mfs_sec_index(code);
    if (i >= 0) eff[i] = 1;
}
static int effective_has(const int *eff, const char *code) {
    int i = mfs_sec_index(code);
    return i >= 0 && eff[i];
}
/* main.go menuTree: expand a top-level code into its leaf sections. */
static void set_effective(int *eff, const char *code) {
    eff_set(eff, code);
    if (!strcmp(code, "IN")) {
        const char *leaves[] = {"HE","IG","IM","LI","IC","IL","MF","MU",NULL};
        for (int i = 0; leaves[i]; i++) eff_set(eff, leaves[i]);
    } else if (!strcmp(code, "MD")) {
        const char *leaves[] = {"MS","OF","AL","MO",NULL};
        for (int i = 0; leaves[i]; i++) eff_set(eff, leaves[i]);
    } else if (!strcmp(code, "RP")) {
        eff_set(eff, "SC"); eff_set(eff, "PA");
    } else if (!strcmp(code, "RS")) {
        const char *leaves[] = {"SC","PA","OF","AL",NULL};
        for (int i = 0; leaves[i]; i++) eff_set(eff, leaves[i]);
    }
    /* CS/MB/HD/EX/QU/MC/CC expand to themselves (already set) */
}
/* main.go cond[]: whether a section can render given the cluster state. */
static int section_allowed(const char *c, int leader, int hasMaster, int mfsOK, int paOK) {
    if (!strcmp(c,"HE")||!strcmp(c,"IG")||!strcmp(c,"CS")||!strcmp(c,"HD")||
        !strcmp(c,"EX")||!strcmp(c,"QU")||!strcmp(c,"MC")||!strcmp(c,"CC")) return hasMaster;
    if (!strcmp(c,"IM")) return 1;
    if (!strcmp(c,"IC")||!strcmp(c,"IL")||!strcmp(c,"MU")||!strcmp(c,"MB")||
        !strcmp(c,"MS")||!strcmp(c,"MO")||!strcmp(c,"OF")||!strcmp(c,"AL")||!strcmp(c,"SC")) return leader;
    if (!strcmp(c,"MF")) return leader && mfsOK;
    if (!strcmp(c,"PA")) return paOK;
    return 1;
}

static const char *USAGE =
"usage:\n"
"\tmfscli [-hjpn28] [-H master_host] [-P master_port] [-f 0..3] -S(IN|IG|IM|IC|IL|MF|MU|CS|MB|HD|EX|MD|MS|MO|OF|AL|RP|SC|PA|QU|MC|CC) [-s separator] [-o order_id [-r]] [-m mode_id] [-i id] [-a master_data_count] [-b master_data_desc] [-c chunkserver_data_count] [-d chunkserver_data_desc]\n"
"\tmfscli [-hjpn28] [-H master_host] [-P master_port] [-f 0..3] -C(RC/ip/port|BW/ip/port|M[01]/ip/port|RS/sessionid)\n"
"\tmfscli --check | --export influx | --serve [addr]\n"
"\tmfscli [-H master_host] (--fileinfo <mfs_file_path> | --findfile <name>)\n"
"\tmfscli [-H master_host] (--riskfiles [max_rl] | --csfiles <cs_list> [--riskfiles max_rl])\n"
"\tmfscli -v\n"
"Use -h for the full help.\n";

static void usage(void) { fputs(USAGE, stdout); }

static void print_help(void) {
    fputs(USAGE, stdout);
    printf(
"\n"
"common:\n"
"\t-h : print this message and exit\n"
"\t-v : print version number and exit\n"
"\t-j : print result in JSON format\n"
"\t-p : force plain text format on tty devices\n"
"\t-s separator : field separator to use in plain text format (forces -p)\n"
"\t-2 / -8 : request 28 / 16 session stats\n"
"\t-H master_host : master address (default: " DEFAULT_MASTER ")\n"
"\t-P master_port : master client port (default: 9421)\n"
"\t-n : do not resolve ip addresses (default when output is not a tty)\n"
"\t-f N : frame charset: 0 ascii (default), 1 heavy unicode, 2 light unicode, 3 double unicode\n"
"\n"
"monitoring:\n"
"\t-S data set : defines data set to be displayed\n"
"\t\t-SHE : cluster health summary (extra)\n"
"\t\t-SIN : full master info (SHE, SIG, SIM, SIC, SIL, SMF, SMU)\n"
"\t\t-SIG : general cluster summary\n"
"\t\t-SIM : masters states\n"
"\t\t-SIC : chunks matrix (target/current redundancy)\n"
"\t\t-SIL : self-check loops info\n"
"\t\t-SMF : missing chunks/files\n"
"\t\t-SMU : master memory usage\n"
"\t\t-SCS : connected chunk servers\n"
"\t\t-SMB : metadata backup loggers\n"
"\t\t-SHD : hdd data\n"
"\t\t-SEX : exports\n"
"\t\t-SMD : mounts details (SMS, SOF, SAL)\n"
"\t\t-SMS : active mounts\n"
"\t\t-SMO : mounts operations\n"
"\t\t-SOF : open files\n"
"\t\t-SAL : acquired locks\n"
"\t\t-SRP : redundancy policy (SSC, SPA)\n"
"\t\t-SSC : storage classes\n"
"\t\t-SPA : pattern overrides\n"
"\t\t-SQU : quota info\n"
"\t\t-SMC : master charts data (use with -a and -b)\n"
"\t\t-SCC : chunkserver charts data (use with -c and -d)\n"
"\t-o order_id : sort by column (depends on data set)\n"
"\t-r : reverse order\n"
"\t-m mode_id : mode (HD i/o period, IC matrix type, MC/CC time range)\n"
"\t-i id : storage class id for -SIC, sessionid for -SOF, inode for -SAL\n"
"\t-a N : number of master chart entries (-SMC)\n"
"\t-b spec : master chart columns (-SMC); 'all' for all; '+' prefix = raw; 'ip:[port:]' prefix selects server\n"
"\t-c N : number of chunkserver chart entries (-SCC)\n"
"\t-d spec : chunkserver chart columns (-SCC); 'all' for all; '+' = raw; 'ip:[port:]' selects server\n"
"\n"
"health check (extra):\n"
"\t--check : print a one-line health verdict and exit with a Nagios-style code\n"
"\t          (0 = OK, 1 = WARNING, 2 = CRITICAL); great for Monit/Nagios/cron\n"
"\n"
"web GUI (extra):\n"
"\t--serve [addr] : run a single-binary web dashboard (default addr :9425);\n"
"\t                 no Python/CGI needed, charts drawn client-side\n"
"\t                 (also exposes /data.json, /matrix.json, /chartdata.json, /influx)\n"
"\n"
"metrics export (extra):\n"
"\t--export influx : print InfluxDB line-protocol metrics (measurement \"moosefs\")\n"
"\t                  to stdout for Telegraf; same data is served at /influx under --serve\n"
"\n"
"file inspection (extra):\n"
"\t--fileinfo <path> : list the chunks of an MFS file and, per copy, the chunkserver\n"
"\t                    and on-disk path (like mfsfileinfo -p) without a mounted client.\n"
"\t                    <path> is relative to the MFS root (leading / optional).\n"
"\t--findfile <name> : search the MFS tree for files matching <name> (case-insensitive)\n"
"\t                    and print the matching paths (one per line). <name> may contain\n"
"\t                    shell wildcards * and ? (e.g. 'picture_22*'); matched on the\n"
"\t                    basename. A full path (--fileinfo) is faster: it skips the walk.\n"
"\t--riskfiles [N] : scan the whole tree and list files whose least-redundant chunk\n"
"\t                  can survive at most N more copy/part losses (default 0 = lost\n"
"\t                  chunks or no safety margin left: single copy / EC at minimum\n"
"\t                  parts; N = -1: lost chunks only). RL = redundancy level, same\n"
"\t                  semantics as -SIC.\n"
"\t--csfiles <list> : list files that have chunk copies / EC parts on the given\n"
"\t                   chunkserver(s), with the RL they would retain if those\n"
"\t                   chunkservers failed (what-if). <list> = comma-separated\n"
"\t                   port, host, ip, host:port or ip:port (same syntax as the\n"
"\t                   GUI charts host box). Add --riskfiles N to list only files\n"
"\t                   that would drop to RL <= N (-1 = would be lost).\n"
"\t--risksummary : group the files by worst RL (lost, RL 0, RL 1, ...) instead of\n"
"\t                one flat list, and print an RL distribution in the summary.\n"
"\t                Alone: whole-tree report; with --csfiles: post-failure RLs.\n"
"\n"
"commands:\n"
"\t-C command\n"
"\t\t-CRC/ip/port : remove given (dead) chunkserver\n"
"\t\t-CBW/ip/port : send chunkserver back to work (from grace state)\n"
"\t\t-CM1/ip/port : switch chunkserver to maintenance mode\n"
"\t\t-CM0/ip/port : switch chunkserver to standard mode\n"
"\t\t-CRS/sessionid : remove given session\n");
    chart_print_help_columns();
    printf(
"\n"
"examples:\n"
"\tmfscli -SIN                                  # full master overview\n"
"\tmfscli -SIC -f1                              # chunk matrix, heavy unicode frames\n"
"\tmfscli -SCS -p -s ','                        # chunkservers as CSV\n"
"\tmfscli -SCS -o11 -r                          # chunkservers by used space, desc\n"
"\tmfscli -SHD -m3                              # disks, i/o stats for the last day\n"
"\tmfscli -SOF -i 123                           # open files of session 123\n"
"\tmfscli -SMC -a 10 -b cpu,memoryrss,delete,replicate\n"
"\tmfscli -SCC -c 15 -d 192.168.1.10:9422:cpu,192.168.1.11:9422:cpu\n"
"\tmfscli -SCC -d mem                           # memory of all chunkservers\n"
"\tmfscli -SIN -j | jq .                        # full info as JSON\n"
"\tmfscli --check                               # health verdict (Nagios exit code)\n"
"\tmfscli --serve :9425                         # web dashboard on port 9425\n"
"\tmfscli --export influx                       # metrics for Telegraf/InfluxDB\n"
"\tmfscli -H hp3 --riskfiles                    # files with lost or zero-margin chunks\n"
"\tmfscli -H hp3 --csfiles 50001,50003 --riskfiles -1  # what dies if these CS fail\n"
"\tmfscli -H hp3 --csfiles 50001,50003 --risksummary   # same, grouped by residual RL\n"
"\tmfscli -CM1/10.0.0.5/9422                    # put a chunkserver in maintenance\n"
"\n"
"Note: this is a C reimplementation of mfscli targeting MooseFS 4.x masters.\n");
}

int main(int argc, char **argv) {
    const char *host = DEFAULT_MASTER;
    int port = DEFAULT_PORT;
    int donotresolve = 0, forceplain = 0, force256 = 0, force8 = 0;
    int sel[64] = {0};   /* index into valid_sections */
    int gen_mode = 0, gen_id = -1;         /* -m / -i (per-section meaning) */
    int gen_order = 0, gen_rev = 0;        /* -o / -r */
    int checkmode = 0, jsonmode = 0, servemode = 0;
    const char *exportfmt = NULL;
    const char *fileinfopath = NULL;
    const char *findfilename = NULL;
    const char *csfilter = NULL;
    int riskmode = 0, riskmaxrl = -2;      /* -2 = unset; -1 is a valid threshold (lost) */
    int risksummary = 0;
    const char *serveaddr = ":9425";
    ChartReq *mc_reqs = NULL; int mc_n = 0; int mc_count = 25;
    ChartReq *cc_reqs = NULL; int cc_n = 0; int cc_count = 25;
    const char *clicmds[64]; int nclicmds = 0;

    char *args[256]; int na = 0;
    for (int i = 1; i < argc && na < 256; i++) args[na++] = argv[i];

    for (int i = 0; i < na; i++) {
        char *a = args[i];
        if (a[0] != '-' || a[1] == 0) continue;
        if (a[1] == '-') {                 /* long options */
            if (!strcmp(a, "--check")) { checkmode = 1; continue; }
            if (!strcmp(a, "--help")) { print_help(); return 0; }
            if (!strncmp(a, "--fileinfo=", 11)) { fileinfopath = a + 11; continue; }
            if (!strcmp(a, "--fileinfo")) {
                if (i + 1 < na) fileinfopath = args[++i];
                else { fprintf(stderr, "--fileinfo requires a file path\n"); return 1; }
                continue;
            }
            if (!strncmp(a, "--findfile=", 11)) { findfilename = a + 11; continue; }
            if (!strcmp(a, "--findfile")) {
                if (i + 1 < na) findfilename = args[++i];
                else { fprintf(stderr, "--findfile requires a name\n"); return 1; }
                continue;
            }
            if (!strcmp(a, "--risksummary")) { risksummary = 1; continue; }
            if (!strncmp(a, "--riskfiles=", 12)) { riskmode = 1; riskmaxrl = atoi(a + 12); continue; }
            if (!strcmp(a, "--riskfiles")) {
                riskmode = 1;
                if (i + 1 < na && (isdigit((unsigned char)args[i+1][0]) ||
                    (args[i+1][0] == '-' && isdigit((unsigned char)args[i+1][1]))))
                    riskmaxrl = atoi(args[++i]);
                continue;
            }
            if (!strncmp(a, "--csfiles=", 10)) { csfilter = a + 10; continue; }
            if (!strcmp(a, "--csfiles")) {
                if (i + 1 < na) csfilter = args[++i];
                else { fprintf(stderr, "--csfiles requires a chunkserver list\n"); return 1; }
                continue;
            }
            if (!strncmp(a, "--export=", 9)) { exportfmt = a + 9; continue; }
            if (!strcmp(a, "--export")) {
                if (i + 1 < na && args[i+1][0] != '-') exportfmt = args[++i];
                continue;
            }
            if (!strncmp(a, "--serve=", 8)) { servemode = 1; serveaddr = a + 8; continue; }
            if (!strcmp(a, "--serve")) {
                servemode = 1;
                if (i + 1 < na && args[i+1][0] != '-') serveaddr = args[++i];
                continue;
            }
            fprintf(stderr, "unknown option %s\n", a);
            return 1;
        }
        char *chars = a + 1;
        for (int ci = 0; chars[ci]; ci++) {
            char c = chars[ci];
            char *rest = chars + ci + 1;
            char *val = NULL;
            #define TAKEVAL() (val = (*rest ? rest : (++i < na ? args[i] : "")), ci = (int)strlen(chars) - 1)
            switch (c) {
            case 'h': print_help(); return 0;
            case 'v': printf("mfscli (c) version %s\n", VERSION); return 0;
            case 'j': jsonmode = 1; break;
            case 'p': forceplain = 1; break;
            case 'n': donotresolve = 1; break;
            case '2': force256 = 1; break;
            case '8': force8 = 1; break;
            case 's': TAKEVAL(); snprintf(g_ptxtsep, sizeof g_ptxtsep, "%s", val); forceplain = 1; break;
            case 'f': TAKEVAL(); g_tableframes = atoi(val); break;
            case 'm': TAKEVAL(); gen_mode = atoi(val); break;    /* IC matrix / HD i-o period */
            case 'i': TAKEVAL(); gen_id = atoi(val); break;      /* IC sclass id */
            case 'o': TAKEVAL(); gen_order = atoi(val); break;   /* sort column */
            case 'r': gen_rev = 1; break;                         /* reverse sort */
            case 'a': TAKEVAL(); mc_count = atoi(val); break;    /* MC entries */
            case 'c': TAKEVAL(); cc_count = atoi(val); break;    /* CC entries */
            case 'b': { TAKEVAL(); char e[128] = "";
                if (parse_chart_spec(val, 0, DEFAULT_PORT, &mc_reqs, &mc_n, e, sizeof e) != 0) { fprintf(stderr, "%s\n", e); return 1; } break; }
            case 'd': { TAKEVAL(); char e[128] = "";
                if (parse_chart_spec(val, 1, 9422, &cc_reqs, &cc_n, e, sizeof e) != 0) { fprintf(stderr, "%s\n", e); return 1; } break; }
            case 'C': TAKEVAL(); if (nclicmds < 64) clicmds[nclicmds++] = val; break;
            case 'H': TAKEVAL(); host = val; break;
            case 'P': TAKEVAL(); port = atoi(val); break;
            case 'S':
                TAKEVAL();
                for (int s = 0; valid_sections[s]; s++)
                    if (strstr(val, valid_sections[s])) sel[s] = 1;
                break;
            default:
                fprintf(stderr, "unknown option -%c\n", c);
                return 1;
            }
            #undef TAKEVAL
        }
    }

    if (exportfmt) {
        if (strcmp(exportfmt, "influx") != 0) {
            fprintf(stderr, "unknown export format \"%s\" (supported: influx)\n", exportfmt);
            return 1;
        }
        Cluster *cl = cluster_new(host, port, donotresolve);
        if (!cluster_anyfound(cl)) { fprintf(stderr, "%s\n", cl->errormsg); cluster_free(cl); return 1; }
        DataProvider *dp = dp_new(cl, donotresolve);
        int nl = 0; char **lns = build_influx(cl, dp, &nl);
        for (int i = 0; i < nl; i++) { printf("%s\n", lns[i]); free(lns[i]); }
        free(lns);
        dp_free(dp); cluster_free(cl);
        return 0;
    }

    if (servemode) { run_gui(serveaddr, host, port, donotresolve); return 0; }

    if (checkmode) return run_check(host, port, donotresolve);

    if (fileinfopath) return run_fileinfo(host, port, donotresolve, fileinfopath);

    if (findfilename) return run_findfile(host, port, donotresolve, findfilename);

    if (riskmode || csfilter || risksummary)
        return run_riskscan(host, port, donotresolve,
                            riskmode && riskmaxrl < -1 ? 0 : riskmaxrl, csfilter, risksummary);

    int any = 0;
    for (int s = 0; valid_sections[s]; s++) if (sel[s]) any = 1;
    if (!any && nclicmds == 0) { usage(); return 0; }

    g_ttymode = !forceplain && out_is_tty(STDOUT_FILENO);
    setup_colors(force256, force8);

    Cluster *cl = cluster_new(host, port, donotresolve);
    if (!cluster_anyfound(cl)) {
        fprintf(stderr, "%s\n", cl->errormsg);
        cluster_free(cl);
        return 1;
    }
    DataProvider *dp = dp_new(cl, donotresolve);

    /* one-shot -C commands (main.go) */
    if (nclicmds > 0) {
        if (!cluster_leadingfound(cl)) {
            printf("Can't perform any operation because there is no leading master\n");
        } else {
            for (int i = 0; i < nclicmds; i++) run_cli_command(cl, clicmds[i]);
        }
        if (!any) { dp_free(dp); cluster_free(cl); return 0; }
    }

    /* expand selected top-level codes into effective leaf sections
     * (main.go menuTree), then render in canonical order (renderOrder). */
    int eff[64] = {0};
    for (int s = 0; valid_sections[s]; s++) {
        if (!sel[s]) continue;
        const char *code = valid_sections[s];
        set_effective(eff, code);   /* sets code + its menuTree expansion */
    }

    if (jsonmode) {
        print_json(dp, cl, eff, gen_order, gen_rev, gen_mode, gen_id, mo_order_remap(gen_order));
        free(mc_reqs); free(cc_reqs); dp_free(dp); cluster_free(cl);
        return 0;
    }

    MasterConn *master = cluster_master(cl);
    int leader = cl->leaderfound;
    int hasMaster = master != NULL;
    int mfsOK = hasMaster && ver_atleast(master->version, 3, 0, 19);
    int paOK  = leader && hasMaster && ver_atleast(master->version, 4, 2, 0);

    static const char *render_order[] = {
        "HE","IG","IM","IC","IL","MF","MU","CS","MB","HD","EX",
        "MS","MO","OF","AL","SC","PA","QU","MC","CC", NULL
    };
    for (int r = 0; render_order[r]; r++) {
        const char *code = render_order[r];
        if (!effective_has(eff, code)) continue;
        if (!section_allowed(code, leader, hasMaster, mfsOK, paOK)) continue;
        if (!strcmp(code, "HE"))      section_HE(dp, cl);
        else if (!strcmp(code, "IG")) section_IG(dp);
        else if (!strcmp(code, "IM")) section_IM(cl, gen_order, gen_rev);
        else if (!strcmp(code, "IC")) section_IC(dp, gen_id, gen_mode);
        else if (!strcmp(code, "IL")) section_IL(dp);
        else if (!strcmp(code, "MF")) section_MF(dp);
        else if (!strcmp(code, "MU")) section_MU(dp);
        else if (!strcmp(code, "CS")) section_CS(dp, cl, gen_order, gen_rev);
        else if (!strcmp(code, "MB")) section_MB(dp, gen_order, gen_rev);
        else if (!strcmp(code, "HD")) section_HD(dp, gen_order, gen_rev,
                                                 (gen_mode >= 0 && gen_mode < 6) ? gen_mode / 2 : 0,
                                                 (gen_mode >= 0 && gen_mode < 6) ? gen_mode % 2 : 0);
        else if (!strcmp(code, "EX")) section_EX(dp, cl, gen_order, gen_rev);
        else if (!strcmp(code, "MS")) section_MS(dp, cl, gen_order, gen_rev);
        else if (!strcmp(code, "MO")) section_MO(dp, mo_order_remap(gen_order), gen_rev, gen_mode);
        else if (!strcmp(code, "OF")) section_OF(dp, gen_id < 0 ? 0 : (uint32_t)gen_id, gen_order, gen_rev);
        else if (!strcmp(code, "AL")) section_AL(dp, gen_id < 0 ? 0 : (uint32_t)gen_id, gen_order, gen_rev);
        else if (!strcmp(code, "PA")) section_PA(dp, gen_order, gen_rev);
        else if (!strcmp(code, "QU")) section_QU(dp, cl, gen_order, gen_rev);
        else if (!strcmp(code, "SC")) section_SC(dp, cl, gen_order, gen_rev);
        else if (!strcmp(code, "MC")) section_MC(dp, cl, mc_reqs, mc_n, gen_mode, mc_count);
        else if (!strcmp(code, "CC")) section_CC(dp, cc_reqs, cc_n, gen_mode, cc_count);
        else fprintf(stderr, "(section -S%s not yet ported)\n", code);
    }

    free(mc_reqs);
    free(cc_reqs);
    dp_free(dp);
    cluster_free(cl);
    return 0;
}
