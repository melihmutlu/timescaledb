/*
 * This file and its contents are licensed under the Timescale License.
 * Please see the included NOTICE for copyright information and
 * LICENSE-TIMESCALE for a copy of the license.
 */
#pragma once

#include <postgres.h>

#include "ts_stats/ts_stats_refresh.h"

/*
 * What a continuous aggregate refresh did, and the ways it is reported: in the
 * execution history of the job that runs it and as a message.
 */

extern void cagg_refresh_stats_collect(int32 job_id, const CaggRefreshStats *stats);
extern void cagg_refresh_stats_report(const CaggRefreshStats *stats);
