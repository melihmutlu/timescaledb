/*
 * This file and its contents are licensed under the Apache License 2.0.
 * Please see the included NOTICE for copyright information and
 * LICENSE-APACHE for a copy of the license.
 */
#pragma once

#include <postgres.h>
#include <port/atomics.h>
#include <storage/shmem.h>

#include "export.h"

/*
 * Statistics of the continuous aggregate refresh policies that are running
 * right now, kept in shared memory so that other backends can watch them.
 * Refreshes that are not run by a policy job are not tracked.
 *
 * Each database has a pool of slots, one for each background worker that
 * timescaledb.max_background_workers allows. A refresh claims a free slot
 * when it starts, accumulates its statistics directly in the slot while it
 * runs and releases the slot when it ends. Nothing is kept after the refresh.
 */

/* Upper limit of timescaledb.max_background_workers, which is defined in the
 * loader */
#define TS_STATS_REFRESH_MAX_SLOTS 1000

/* Stats about cagg materializations */
typedef struct MaterializationStats
{
	/* Whether any range that changed rows was materialized tenant-scoped, and
	 * whether any was materialized in full. A range that changed nothing is skipped */
	bool any_granular;
	bool any_full;
	uint64 rows_materialized;
	uint64 rows_deleted;
} MaterializationStats;

typedef struct CaggRefreshStats
{
	/* Number of batches the refresh window was split into */
	int32 total_batches;
	/* Number of those batches this execution actually processed. It is lower
	 * than total_batches when max_batches_per_execution ended the execution
	 * early. */
	int32 batches_processed;
	/* Time range covered by the batches that were processed, i.e. what this
	 * execution worked on rather than the window that was requested */
	Oid range_type;
	int64 range_start;
	int64 range_end;
	/* The window that was requested and the window of the batch that started
	 * last, for watching the refresh while it runs */
	int64 window_start;
	int64 window_end;
	int64 batch_start;
	int64 batch_end;
	/* Whether the cagg does granular refresh. */
	bool granular_enabled;
	/* Accumulated, per-refresh materialization stats. */
	MaterializationStats mat_stats;
} CaggRefreshStats;

/* How the ranges that changed rows were materialized. NULL when the cagg
 * does not do granular refresh or nothing was materialized yet. */
static inline const char *
cagg_refresh_stats_granular_label(const CaggRefreshStats *stats)
{
	if (!stats->granular_enabled || !(stats->mat_stats.any_granular || stats->mat_stats.any_full))
	{
		return NULL;
	}

	if (!stats->mat_stats.any_granular)
	{
		return "none";
	}

	return stats->mat_stats.any_full ? "partial" : "full";
}

typedef struct TsStatsRefreshSlot
{
	/* Backend running the refresh, 0 when the slot is free. Claiming and
	 * releasing a slot is a compare-and-swap on this field. */
	pg_atomic_uint32 pid;
	int32 job_id;
	int32 mat_hypertable_id;
	/* Written in place by the owner without locking. Readers copy it as it
	 * is, so they can see values from two different moments. */
	CaggRefreshStats stats;
} TsStatsRefreshSlot;

typedef struct TsStatsRefreshSegment
{
	uint32 magic; /* TS_STATS_SHMEM_MAGIC; must stay the first field */
	Oid dboid;
	uint32 num_slots;
	TsStatsRefreshSlot slots[FLEXIBLE_ARRAY_MEMBER];
} TsStatsRefreshSegment;

static inline Size
ts_stats_refresh_segment_size(uint32 num_slots)
{
	return add_size(offsetof(TsStatsRefreshSegment, slots),
					mul_size(num_slots, sizeof(TsStatsRefreshSlot)));
}

/*
 * Returns the refresh statistics segment of the current database, or NULL if
 * there is none to use. With create set, the segment is created on first use,
 * which must happen inside a transaction; otherwise only an existing segment
 * is attached.
 */
TsStatsRefreshSegment *ts_get_stats_refresh_segment(bool create);

/*
 * Claim a slot for a refresh that starts in this backend and return the
 * statistics to accumulate in. Returns NULL when the refresh is not tracked:
 * the refresh is not run by a policy job (job_id is 0),
 * timescaledb.max_background_workers is 0, there is no shared memory to use,
 * or all slots are taken.
 *
 * Must be called inside a transaction, since the shared memory segment of the
 * database is created on first use.
 */
extern TSDLLEXPORT CaggRefreshStats *ts_stats_refresh_begin(int32 job_id, int32 mat_hypertable_id);

/* Release the slot claimed by ts_stats_refresh_begin(), if any. */
extern TSDLLEXPORT void ts_stats_refresh_end(void);

/* Slot level operations, exposed for the unit tests */
extern TSDLLEXPORT TsStatsRefreshSlot *
ts_stats_refresh_slot_claim(TsStatsRefreshSegment *seg, int32 job_id, int32 mat_hypertable_id);
extern TSDLLEXPORT void ts_stats_refresh_slot_release(TsStatsRefreshSlot *slot);
