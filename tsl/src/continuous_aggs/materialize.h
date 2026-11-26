/*
 * This file and its contents are licensed under the Timescale License.
 * Please see the included NOTICE for copyright information and
 * LICENSE-TIMESCALE for a copy of the license.
 */
#pragma once

#include <postgres.h>
#include "common.h"
#include "ts_catalog/continuous_agg.h"
#include "ts_stats/ts_stats_refresh.h"
#include <fmgr.h>
#include <nodes/pg_list.h>

typedef struct SchemaAndName
{
	Name schema;
	Name name;
} SchemaAndName;

/***********************
 * Time ranges
 ***********************/

typedef struct TimeRange
{
	Oid type;
	Datum start;
	Datum end;
} TimeRange;

typedef struct InternalTimeRange
{
	Oid type;
	int64 start; /* inclusive */
	int64 end;	 /* exclusive */
	bool start_isnull;
	bool end_isnull;
} InternalTimeRange;

/* MaterializationStats is defined in ts_stats/ts_stats_refresh.h */

/*
 * stats accumulates what this materialization did; pass NULL to not collect.
 */
void continuous_agg_update_materialization(
	Hypertable *mat_ht, const ContinuousAgg *cagg, SchemaAndName partial_view,
	SchemaAndName materialization_table, const NameData *time_column_name,
	InternalTimeRange materialization_range, const char *tenant_column, const char *tenant_coltype,
	int32 raw_hypertable_id, int32 tenant_seqnum, MaterializationStats *stats);
void continuous_agg_update_watermark(Hypertable *mat_ht, SchemaAndName materialization_table,
									 const NameData *time_column_name, InternalTimeRange range);
