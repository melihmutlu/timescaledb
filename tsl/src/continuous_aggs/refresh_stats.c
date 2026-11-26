/*
 * This file and its contents are licensed under the Timescale License.
 * Please see the included NOTICE for copyright information and
 * LICENSE-TIMESCALE for a copy of the license.
 */
#include <postgres.h>

#include <catalog/pg_type.h>
#include <lib/stringinfo.h>
#include <utils/json.h>
#include <utils/jsonb.h>

#include "compat/compat.h"
#include "bgw/job_stat_history.h"
#include "guc.h"
#include "jsonb_utils.h"
#include "refresh_stats.h"
#include "time_utils.h"
#include "utils.h"

/*
 * Add a boundary of the range a refresh processed so far.
 *
 * The boundary is reported in the time type of the refreshed hypertable, so
 * integer based ranges show up as JSON numbers. The timestamp types are
 * rendered as ISO-8601 strings, the same representation `to_jsonb` produces,
 * so that the value does not depend on the DateStyle of the background worker
 * that happened to run the refresh.
 */
static void
cagg_refresh_stats_add_boundary(JsonbInState *state, const char *key, Oid range_type,
								int64 boundary)
{
	switch (range_type)
	{
		case DATEOID:
		case TIMESTAMPOID:
		case TIMESTAMPTZOID:
			ts_jsonb_add_str(state,
							 key,
							 JsonEncodeDateTime(NULL,
												ts_internal_to_time_value(boundary, range_type),
												range_type,
												NULL));
			break;

		default:
			/* The internal time of an integer type is its value */
			ts_jsonb_add_int64(state, key, boundary);
			break;
	}
}

/*
 * Collect what a refresh did so far in the execution history of the job that
 * runs it.
 *
 * Called after each batch, so that a job that fails in a later batch still
 * shows how far it got. The batches commit individually, so what is collected
 * was committed. Nothing is collected until a batch materialized something, so
 * an up-to-date refresh leaves no information.
 */
void
cagg_refresh_stats_collect(int32 job_id, const CaggRefreshStats *stats)
{
	/* Only jobs have an execution history, manual refreshes don't have a job id */
	if (job_id <= 0 || ts_guc_cagg_refresh_stats_level == CAGG_REFRESH_STATS_OFF)
	{
		return;
	}

	JsonbInState state = { 0 };
	JsonbValue key = {
		.type = jbvString,
		.val.string.val = "cagg_refresh",
		.val.string.len = strlen("cagg_refresh"),
	};

	/* Nested under its own key so that the information of a refresh can be
	 * told apart from what other parts of a job record */
	pushJsonbValueCompat(&state, WJB_BEGIN_OBJECT, NULL);
	pushJsonbValueCompat(&state, WJB_KEY, &key);
	pushJsonbValueCompat(&state, WJB_BEGIN_OBJECT, NULL);
	ts_jsonb_add_int32(&state, "total_batches", stats->total_batches);
	ts_jsonb_add_int32(&state, "batches_processed", stats->batches_processed);
	cagg_refresh_stats_add_boundary(&state, "range_start", stats->range_type, stats->range_start);
	cagg_refresh_stats_add_boundary(&state, "range_end", stats->range_type, stats->range_end);
	ts_jsonb_add_int64(&state, "rows_materialized", (int64) stats->mat_stats.rows_materialized);
	ts_jsonb_add_int64(&state, "rows_deleted", (int64) stats->mat_stats.rows_deleted);

	/* If granular refresh is enabled, track whether it was used or not */
	const char *granular_refresh = cagg_refresh_stats_granular_label(stats);

	if (granular_refresh != NULL)
	{
		ts_jsonb_add_str(&state, "granular_refresh", granular_refresh);
	}

	pushJsonbValueCompat(&state, WJB_END_OBJECT, NULL);
	pushJsonbValueCompat(&state, WJB_END_OBJECT, NULL);

	Jsonb *info = JsonbValueToJsonb(state.result);
	ts_bgw_job_execution_set_info(info);
	pfree(info);
}

/*
 * Report what a refresh did.
 */
void
cagg_refresh_stats_report(const CaggRefreshStats *stats)
{
	if (ts_guc_cagg_refresh_stats_level == CAGG_REFRESH_STATS_OFF)
	{
		return;
	}

	StringInfoData msg;

	initStringInfo(&msg);
	appendStringInfo(&msg,
					 "processed %d batch(es) of %d in window [ %s, %s ], "
					 "materialized " UINT64_FORMAT " row(s), deleted " UINT64_FORMAT " row(s)",
					 stats->batches_processed,
					 stats->total_batches,
					 ts_internal_to_time_string(stats->range_start, stats->range_type),
					 ts_internal_to_time_string(stats->range_end, stats->range_type),
					 stats->mat_stats.rows_materialized,
					 stats->mat_stats.rows_deleted);

	/* How the ranges that changed rows were materialized. Said only for a cagg
	 * that does granular refresh. */
	if (stats->granular_enabled)
	{
		if (stats->mat_stats.any_granular)
		{
			appendStringInfoString(&msg,
								   stats->mat_stats.any_full ? ", partly granular" :
															   ", fully granular");
		}
		else if (stats->mat_stats.any_full)
		{
			appendStringInfoString(&msg, ", no granular refresh");
		}
	}

	/*
	 * Reported both as NOTICE and to the server log. A background worker has
	 * no client, so a refresh policy job only has the log.
	 * LOG_SERVER_ONLY is never sent to the client, so each audience sees the
	 * summary exactly once whatever client_min_messages is set to.
	 */
	elog(NOTICE, "continuous aggregate refresh: %s", msg.data);
	elog(LOG_SERVER_ONLY, "continuous aggregate refresh: %s", msg.data);

	pfree(msg.data);
}
