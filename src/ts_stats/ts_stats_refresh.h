/*
 * This file and its contents are licensed under the Apache License 2.0.
 * Please see the included NOTICE for copyright information and
 * LICENSE-APACHE for a copy of the license.
 */
#pragma once

#include <postgres.h>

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
