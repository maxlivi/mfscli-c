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

/* model.h — data structures (models.go) + cluster/dataprovider state.
 *
 * Sections read these fields directly, so the structs are public (not opaque).
 * Dynamic lists (CS/HD/MS/…) get added here as their sections are ported.
 */
#ifndef MODEL_H
#define MODEL_H

#include "mfs.h"
#include "constants.h"

/* ---- ClusterInfo (models.go) ---- */
typedef struct {
    Version  version;
    char     strver[40], sortver[40];
    uint64_t memusage;
    double   syscpu, usercpu;
    uint64_t totalspace, availspace, freespace;
    int      hasFreespace;
    uint64_t trspace;
    uint32_t trfiles;
    uint64_t respace;
    uint32_t refiles, nodes, dirs, files, chunks;
    uint32_t lastsuccessfulstore;
    double   lastsaveseconds;
    uint8_t  lastsavestatus;
    int      metainfomode;
    uint32_t allcopies, regularcopies;
    uint32_t copychunks, ec8chunks, ec4chunks;
    uint64_t chunkcopies, chunkec8parts, chunkec4parts, chunkhypcopies;
    double   ecchunkspercent;
    int      hasEcpercent;
    double   dataredundancyratio;
    int64_t  savedbyec;
    int      hasSavedbyec;
} ClusterInfo;

/* ---- MasterServer (models.go) ---- */
typedef struct {
    char     strip[64], sortip[64];
    Version  version;
    char     strver[40], sortver[40];
    int      pro;
    int      workingstate;
    int      sync;
    char     statestr[80];
    int      statecolor;
    uint64_t metaversion;
    uint64_t memusage;
    double   syscpu, usercpu;
    uint32_t lastsuccessfulstore;
    double   lastsaveseconds;
    uint8_t  lastsavestatus;
    uint64_t exportschecksum;     int hasExportsChecksum;
    uint64_t metaid;              int hasMetaid;
    uint64_t lastsavemetaversion;
    uint32_t lastsavemetachecksum; int hasLastSaveMeta;
    uint64_t usectime;            int hasUsectime;
    uint32_t chlogtime;           /* never populated upstream -> 0 */
    double   secdelta;
    double   metadelay;           int hasMetadelay;
} MasterServer;

/* ---- Cluster (cluster.go) ---- */
typedef struct { uint8_t ip[4]; int port; } addr_t;

typedef struct {
    char    *masterhost;
    int      masterport;
    int      donotresolve;

    addr_t  *addresses; int naddr;

    MasterConn *masterconn;     /* chosen leading/best master */
    uint8_t    *masterinfo;     /* its MATOCL_INFO payload */
    uint32_t    masterinfo_len;

    char     errormsg[256];

    int leaderfound, electfound, usurperfound, followerfound, deputyfound;

    MasterServer *masterlist; int nmasters;
    uint64_t masterMetaid, masterExportschecksum;
    uint64_t leaderUsectime; int hasLeaderUsectime;
    uint64_t highestSavedMetaversion; uint32_t highestMetaversionChecksum;
} Cluster;

Cluster *cluster_new(const char *masterhost, int masterport, int donotresolve);
void     cluster_free(Cluster *c);
int      cluster_anyfound(const Cluster *c);
int      cluster_leadingfound(const Cluster *c);
MasterConn *cluster_master(const Cluster *c);
void     cluster_update_delays(Cluster *c);
/* returns malloc'd array of MasterServer* (into masterlist), sorted; *n set. */
MasterServer **cluster_get_masterservers(Cluster *c, int order, int rev, int *n);

/* ---- MemoryUsage (models.go) ---- */
typedef struct {
    uint64_t memusage[22];   /* 11 (allocated,used) pairs */
    int      npairs;
    uint64_t totalused, totalallocated;
} MemoryUsage;

/* ---- MissingChunk (models.go) ---- */
typedef struct {
    char   **paths; int npaths;
    uint32_t inode, indx;
    uint64_t chunkid;
    uint8_t  mtype;
} MissingChunk;

/* ---- HealthSelfCheck (models.go) ---- */
typedef struct {
    uint32_t loopstart, loopend;
    uint32_t files, ugfiles, mfiles;
    uint32_t mtfiles, msfiles;
    int      hasMtMs;
    uint32_t chunks, ugchunks, mchunks;
    uint32_t msgbuffleng;
    char    *datastr;        /* malloc'd */
} HealthSelfCheck;

/* ---- ChunkTestInfo (chunktest.go) ---- */
typedef struct {
    int      variant;        /* 72 or 96 */
    uint32_t loopstart, loopend;
    uint32_t fields[22];     /* in the variant's field order */
} ChunkTestInfo;

extern const char *const chunk_test_fields72[16];
extern const char *const chunk_test_fields96[22];
uint32_t cti_field(const ChunkTestInfo *cti, const char *name);

/* ---- chunks matrix (getMatrix) ---- */
typedef struct {
    int      planes;        /* 2, 6 or 8 */
    int      progress;      /* loop-in-progress status byte */
    uint32_t m[8][11][11];
} Matrix;

/* ---- ChunkServer (models.go) ---- */
typedef struct {
    uint8_t  oip[4], ip[4];
    Version  version;
    char     stroip[16], strip[16], sortip[40];
    char     strver[40], sortver[40];
    int      pro;
    char     host[256];
    int      port, csid;
    uint8_t  flags;
    uint64_t used, total;
    uint32_t chunks;
    uint64_t tdused, tdtotal;
    uint32_t tdchunks, errcnt, queue, gracetime, labels;
    int      mfrstatus, hasMfrstatus;
    uint32_t maintenanceto; int hasMaintenanceto;
    char     hostkey[64], mmto[32];
    int      queueState; char queueStateStr[16];
    char     labelstr[40];
} ChunkServer;

int cs_is_connected(const ChunkServer *cs);

/* ---- Metalogger (models.go) ---- */
typedef struct {
    char strip[16], sortip[40], host[256], strver[40], sortver[40];
    int  pro;
} Metalogger;

/* ---- HDD (models.go) ---- */
typedef struct {
    int      csvalid;
    char     hostkey[64], hoststr[256], hostip[16];
    int      port;
    char     hddpath[256];
    char     sortippath[320], ippath[320], hostpath[320];
    uint8_t  flags;
    char     clearerrorarg[600];
    uint64_t errchunkid;
    uint32_t errtime;
    uint64_t used, total;
    uint32_t chunkscnt;
    int      mfrstatus;
    /* per-period I/O stats (index 0/1/2 = HDperiod) */
    uint64_t rbw[3], wbw[3];
    uint64_t usecreadavg[3], usecwriteavg[3], usecfsyncavg[3];
    uint32_t usecreadmax[3], usecwritemax[3], usecfsyncmax[3];
    uint32_t rops[3], wops[3], fsyncops[3];
    uint64_t rbytes[3], wbytes[3];
} HDD;

/* ---- ExportsEntry (models.go) ---- */
typedef struct {
    uint8_t  ipfrom[4], ipto[4];
    Version  version;
    char     stripfrom[16], sortipfrom[40], stripto[16], sortipto[40];
    char     strver[40], sortver[40];
    int      pro, meta;
    char     path[1024];
    uint8_t  exportflags, sesflags;
    int      umaskval;          /* -1 = none */
    uint32_t rootuid, rootgid, mapalluid, mapallgid;
    uint32_t sclassgroups;
    int64_t  mintrashretention, maxtrashretention;  /* -1 = none */
    uint32_t disables, sclassgroupsSort;
    char     sclassgroupsStr[64];
} ExportsEntry;

int hdd_is_valid(const HDD *h);
int hdd_has_errors(const HDD *h);

/* ---- Session (models.go) ---- */
typedef struct {
    uint8_t  ip[4];
    Version  version;
    char     strip[16], sortip[40], strver[40], sortver[40], host[256];
    int      pro;
    uint32_t sessionid;
    char     info[256];
    uint32_t openfiles;
    uint8_t  nsocks;
    uint32_t expire;
    int      meta;
    char     path[1024];
    uint8_t  sesflags;
    int      umaskval;
    uint32_t rootuid, rootgid, mapalluid, mapallgid, sclassgroups;
    int64_t  mintrashretention, maxtrashretention;
    uint32_t disables;
    uint32_t statsC[28], statsL[28];
} Session;
void session_str(const Session *s, char *out, size_t sz);

/* ---- OPattern (models.go) ---- */
typedef struct {
    char     globname[256];
    uint32_t euid, egid;
    uint8_t  priority;
    char     sclassname[256];
    int      hasSclass;
    uint16_t trashretention;
    int      hasTrashretention;
    uint32_t seteattr, clreattr;
    char     euidstr[16], egidstr[16], eattrstr[256];
} OPattern;

/* ---- OpenFile / AcquiredLock (models.go) ---- */
typedef struct {
    uint32_t sessionid;
    char     host[256], sortipnum[40], ipnum[16], info[256];
    uint32_t inode;
    char   **paths; int npaths;
} OpenFile;

typedef struct {
    uint32_t inode, sessionid;
    char     host[256], sortipnum[40], ipnum[16], info[256];
    uint64_t owner;
    uint32_t pid;
    uint64_t start, end;
    uint8_t  ctype;
    char     locktype[8];
} AcquiredLock;

/* ---- Quota (models.go) ---- */
typedef struct {
    char     path[1024];
    uint8_t  exceeded, qflags;
    uint32_t graceperiod, timetoblock;
    uint32_t sinodes; uint64_t slength, ssize, srealsize;
    uint32_t hinodes; uint64_t hlength, hsize, hrealsize;
    uint32_t cinodes; uint64_t clength, csize, crealsize;
} Quota;

/* ---- StorageClass (models.go) ---- */
typedef struct { char str[256]; uint16_t matchingservers; } LabelEntry;

typedef struct {
    int       defined;
    char      name[8];
    uint64_t  counters[6];
    int       hasCounter[6];
    int       ecLevel, hasEcLevel;
    LabelEntry *labellist; int nlabellist;
    uint32_t  uniqmask;
    int       labelsmodeover, canbefulfilled, hasCanbe;
    char      fullname[12];
    int       ecDataParts, ecChksumParts;
} StorageClassState;

typedef struct {
    int       sclassid;
    char      sclassname[256], sclassdesc[256];
    int       priority, hasPriority, exportGroup;
    int       adminOnly, labelsMode, archMode, archDelay;
    uint64_t  archMinSize;
    int       minTrashretention;
    uint32_t  files, dirs;
    StorageClassState states[4]; int nstates;
    uint16_t  availableservers;
    int       labelsVer;
    char      archModeStr[64];
    int       definedCreate, definedArchive, definedTrash;
} StorageClass;

void labellist_fold_str(const LabelEntry *ll, int n, char *out, size_t sz);
int sclass_state_is_ec(const StorageClassState *s);
const char *sclass_adminonly_str(const StorageClass *sc);
const char *sclass_labelsmode_str(const StorageClass *sc);
void sclass_mintrash_str(const StorageClass *sc, char *out, size_t sz);
void sclass_archdelay_str(const StorageClass *sc, char *out, size_t sz);

/* ---- DataProvider (dataprovider.go) ---- */
typedef struct {
    Cluster     *cluster;
    int          donotresolve;
    ClusterInfo *clusterinfo;       /* cached */
    MissingChunk *missingChunks; int nMissingChunks; int haveMissing;
    ChunkServer *chunkservers; int nChunkservers; int haveCS;
    Metalogger  *metaloggers; int nMetaloggers; int haveML;
    ExportsEntry *exports; int nExports; int haveEX;
    int          statsToShow;
    Session     *sessions; int nSessions; int haveSess;
    OPattern    *opatterns; int nOpatterns; int haveOP;
    OpenFile    *openfiles; int nOpenfiles; int haveOF;
    AcquiredLock *acqlocks; int nAcqlocks; int haveAL;
    Quota       *quotas; int nQuotas; int haveQU;
    StorageClass *sclasses; int nSclasses; int haveSC;
} DataProvider;

DataProvider *dp_new(Cluster *cluster, int donotresolve);
void          dp_free(DataProvider *dp);
/* returns cached ClusterInfo (owned by dp) or NULL on error. */
ClusterInfo  *dp_get_clusterinfo(DataProvider *dp);
/* MemoryUsage / HealthSelfCheck / ChunkTestInfo: caller frees (free_*). */
MemoryUsage     *dp_get_memoryusage(DataProvider *dp);
HealthSelfCheck *dp_get_healthselfcheck(DataProvider *dp);
ChunkTestInfo   *dp_get_chunktestinfo(DataProvider *dp);
void hsc_free(HealthSelfCheck *h);
/* missing chunks: returns array (owned by dp), sets *n. */
MissingChunk *dp_get_missingchunks(DataProvider *dp, int *n);
/* chunks matrix: caller frees; NULL + err on failure. */
Matrix *dp_get_matrix(DataProvider *dp, int sclassid, char *err, size_t errsz);
/* matrix summary: fills sum[MX_COL_TOTAL+1]; returns 0 ok / -1 err. */
int dp_get_matrix_summary(DataProvider *dp, uint64_t sum[8]);
/* chunkservers (owned by dp); *n set. NULL on error. */
ChunkServer *dp_get_chunkservers(DataProvider *dp, int *n);
/* split connected/disconnected (pointers into dp's array). */
int dp_get_chunkservers_by_state(DataProvider *dp, ChunkServer ***conn, int *nconn,
                                 ChunkServer ***disc, int *ndisc);
/* hdds: caller frees arrays (not entries; entries malloc'd, freed by free()).
 * HDdata: "ALL"/"ERR"/"NOK"/"ip:port". returns 0 ok / -1 err. */
int dp_get_hdds(DataProvider *dp, const char *HDdata,
                HDD ***hdds, int *nhdds, HDD ***scan, int *nscan);
/* metaloggers / exports (owned by dp); *n set. NULL on error. */
Metalogger  *dp_get_metaloggers(DataProvider *dp, int *n);
ExportsEntry *dp_get_exports(DataProvider *dp, int *n);
Session     *dp_get_sessions(DataProvider *dp, int *n);
OPattern    *dp_get_opatterns(DataProvider *dp, int *n);
OpenFile    *dp_get_openfiles(DataProvider *dp, uint32_t sessionid, int *n);
AcquiredLock *dp_get_acquiredlocks(DataProvider *dp, uint32_t inode, int *n);
Quota       *dp_get_quotas(DataProvider *dp, int *n);
char **dp_resolve_paths_for_inode(DataProvider *dp, uint32_t inode, int *npaths_out);
StorageClass *dp_get_sclasses(DataProvider *dp, int *n);
void sort_sclasses(StorageClass *sc, int n, int order, int rev);

/* sorts (sorts.go) */
void sort_metaloggers(Metalogger *ml, int n, int order, int rev);
void sort_chunkservers(ChunkServer *cs, int n, int order, int rev);
void sort_exports(ExportsEntry *ex, int n, int order, int rev);
void sort_hdds(HDD **all, int n, int rev);
void sort_sessions(Session *ss, int n, int order, int rev);
void sort_sessions_mo(Session **ss, int n, int order, int rev, int data);
void sort_opatterns(OPattern *op, int n, int order, int rev);
void sort_openfiles(OpenFile *of, int n, int order, int rev);
void sort_acquiredlocks(AcquiredLock *al, int n, int order, int rev);
void sort_quotas(Quota *qu, int n, int order, int rev);

/* ---- sections ---- */
void section_IG(DataProvider *dp);
void section_MU(DataProvider *dp);
void section_MF(DataProvider *dp);
void section_IL(DataProvider *dp);
void section_IC(DataProvider *dp, int sclassid, int matrixsel);
void section_IM(Cluster *cl, int order, int rev);
void section_HE(DataProvider *dp, Cluster *cl);
void section_MB(DataProvider *dp, int order, int rev);
void section_CS(DataProvider *dp, Cluster *cl, int order, int rev);
void section_HD(DataProvider *dp, int order, int rev, int hdperiod, int hdtime);
void section_EX(DataProvider *dp, Cluster *cl, int order, int rev);
void section_MS(DataProvider *dp, Cluster *cl, int order, int rev);
void section_MO(DataProvider *dp, int order, int rev, int data);
void section_OF(DataProvider *dp, uint32_t sessionid, int order, int rev);
void section_AL(DataProvider *dp, uint32_t inode, int order, int rev);
void section_PA(DataProvider *dp, int order, int rev);
void section_QU(DataProvider *dp, Cluster *cl, int order, int rev);
void section_SC(DataProvider *dp, Cluster *cl, int order, int rev);

/* ---- charts (charts.go) ---- */
typedef struct {
    char host[300];
    int  port, no, mode;
    const char *desc;
    char name[300];
    int  raw;
} ChartReq;
/* which: 0=master charts, 1=chunkserver charts. returns 0 ok / -1 err. */
int  parse_chart_spec(const char *val, int which, int default_port,
                      ChartReq **out, int *nout, char *err, size_t errsz);
void section_MC(DataProvider *dp, Cluster *cl, ChartReq *chdata, int n, int range, int count);
void section_CC(DataProvider *dp, ChartReq *chdata, int n, int range, int count);

/* ---- -C commands (main.go runCliCommand) ---- */
void run_cli_command(Cluster *cl, const char *cmd);

/* chart helpers (charts.c) for the influx exporter / gui */
double chart_value_number(uint64_t data, int mode, int step);
int    chart_cc_def(const char *name, int *no, int *mode);
int    chart_fetch_one(const char *host, int port, int no, uint64_t *out);
const char *hdd_status_str(const HDD *h, char *out, size_t sz);

/* ---- influx exporter (influx.go) ---- */
/* returns malloc'd array of malloc'd lines; *n set. caller frees. */
char **build_influx(Cluster *cl, DataProvider *dp, int *n);

/* ---- public wrappers used by json.c ---- */
const char *last_save_status_str_pub(uint8_t s, char *buf, size_t sz);
const char *mc_type_str_pub(uint8_t t);
const char *canbe_str_pub(int c);
const char *lmo_str_pub(int o, const StorageClass *sc);
uint32_t    sclassgroups_str_sort_pub(uint32_t sg, char *out, size_t sz);
int         mfs_sec_index(const char *code);   /* index in valid_sections (main.c) */

/* ---- JSON output (-j) ---- */
void print_json(DataProvider *dp, Cluster *cl, int *eff_sections,
                int gen_order, int gen_rev, int gen_mode, int gen_id, int mo_order);

/* ---- JSON value API + builders (used by the GUI, gui.c) ---- */
typedef struct JV JV;
JV  *jv_obj(void); JV *jv_arr(void); JV *jv_null(void);
JV  *jv_bool(int b); JV *jv_int(long long i); JV *jv_uint(unsigned long long u);
JV  *jv_double(double d); JV *jv_str(const char *s);
void jv_set(JV *o, const char *k, JV *x); void jv_push(JV *a, JV *x);
char *jv_render(JV *v, int indent);   /* malloc'd; indent=1 pretty, 0 compact */
void jv_free(JV *v);
int  jv_len(JV *v);
JV  *json_build_all(DataProvider *dp, Cluster *cl, int *eff, int order, int rev, int mode, int id, int mo_order, int add_err);
JV  *json_chunks_build(DataProvider *dp, int sclassid);

/* ---- chart helpers for the GUI ---- */
int  chart_def_lookup(int which, const char *name, int *no, int *mode, const char **desc);
const char *chart_unit(int mode);
int  chart_fetch_series_pub(MasterConn *master, const char *host, int port, int no,
                            int chrange, int count, uint32_t *ts, uint64_t **vals, int *nv);

/* ---- web GUI (gui.go) ---- */
void run_gui(const char *addr, const char *masterhost, int masterport, int donotresolve);

/* print the -SMC/-SCC available chart column help blocks (charts.c) */
void chart_print_help_columns(void);

/* ---- health (health.go) ---- */
enum { hOK = 0, hWARN = 1, hCRIT = 2 };
typedef struct { int level; char msg[256]; } HealthIssue;
/* allocates *issues (caller frees), returns worst level; *nout set. */
int assess_health(DataProvider *dp, Cluster *cl, HealthIssue **issues, int *nout);
int run_check(const char *host, int port, int donotresolve);
/* fileinfo.c — "mfsfileinfo -p" mount-less: chunk + path su disco di un file MFS. */
int run_fileinfo(const char *host, int port, int donotresolve, const char *path);
/* stessa raccolta, serializzata in JSON (caller free); per la GUI (/fileinfo.json). */
char *fileinfo_json(const char *host, int port, int donotresolve, const char *path);
/* ricerca per nome (walk ricorsivo READDIR); JSON con i path che combaciano (caller free). */
char *findfile_json(const char *host, int port, int donotresolve, const char *name);
/* ricerca per nome, output testo (un path per riga) — CLI --findfile. */
int run_findfile(const char *host, int port, int donotresolve, const char *name);
/* risk scan (fileinfo.c): --riskfiles / --csfiles. maxrl < -1 = non specificato;
 * csfilter NULL = scan puro, altrimenti what-if sui CS elencati;
 * summary = raggruppa per worst RL e stampa la distribuzione. */
int run_riskscan(const char *host, int port, int donotresolve, int maxrl, const char *csfilter, int summary);
const char *health_level_str(int l);
const char *health_level_color(int l);

#endif /* MODEL_H */
