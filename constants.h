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

/* constants.h — project-specific constants from mfscli-go's constants.go that
 * are NOT in MFSCommunication.h. Grown as sections are ported. */
#ifndef MFSCLI_CONSTANTS_H
#define MFSCLI_CONSTANTS_H

/* missing chunk types (constants.go) */
#ifndef MISSING_CHUNK_TYPE_NOCOPY
#define MISSING_CHUNK_TYPE_NOCOPY         0
#endif
#define MISSING_CHUNK_TYPE_INVALID_COPIES 1
#define MISSING_CHUNK_TYPE_WRONG_VERSIONS 2
#define MISSING_CHUNK_TYPE_PARTIAL_EC     3

/* chunkserver HDD flags / states (constants.go) */
#define CS_HDD_MFR              0x01
#define CS_HDD_DAMAGED         0x02
#define CS_HDD_SCANNING        0x04
#define CS_HDD_INVALID         0x08
#define MFRSTATUS_VALIDATING   0
#define MFRSTATUS_INPROGRESS   1
#define MFRSTATUS_READY        2
#define CS_HDD_CS_VALID        0
#define CS_HDD_CS_TOO_OLD      1
#define CS_HDD_CS_UNREACHABLE  2
#define CS_LOAD_NORMAL         0
#define CS_LOAD_OVERLOADED     1
#define CS_LOAD_REBALANCE      2
#define CS_LOAD_FAST_REBALANCE 3
#define CS_LOAD_GRACEFUL       4

/* NB: the PATTERN_, MFS_LOCK_TYPE_ and CS_HDD_ macros live in
 * MFSCommunication.h; include that header in TUs that need them. */

/* command status codes (constants.go) */
#define STATUS_OK_C      0
#define ERROR_NOTFOUND_C 41
#define ERROR_ACTIVE_C   42

/* chunk matrix column classes (constants.go) */
#define MX_COL_MISSING       0
#define MX_COL_ENDANGERED    1
#define MX_COL_UNDERGOAL     2
#define MX_COL_STABLE        3
#define MX_COL_OVERGOAL      4
#define MX_COL_DELETEPENDING 5
#define MX_COL_DELETEREADY   6
#define MX_COL_TOTAL         7

#endif /* MFSCLI_CONSTANTS_H */
