/*
 * This file and its contents are licensed under the Apache License 2.0.
 * Please see the included NOTICE for copyright information and
 * LICENSE-APACHE for a copy of the license.
 */

#include "ts_stats_refresh.h"
#include "ts_stats_segment.h"

#include <postgres.h>
#include <miscadmin.h>
#include <storage/dsm.h>
#include <storage/ipc.h>
#include <storage/procarray.h>
#include <utils/guc.h>

#include "compat/compat.h"
#include "../loader/ts_stats_handles.h"

StaticAssertDecl(offsetof(TsStatsRefreshSegment, magic) == 0, "magic must be the first field");

/*
 * Number of slots of a segment that is created now: one for each background
 * worker TimescaleDB may run. The setting belongs to the loader, so it is
 * read by name. It can only change with a server restart, which also drops
 * the segments.
 */
static uint32
ts_stats_refresh_num_slots(void)
{
	const char *value = GetConfigOption("timescaledb.max_background_workers", true, false);
	int num_slots = value != NULL ? atoi(value) : 0;

	return (uint32) Min(Max(num_slots, 0), TS_STATS_REFRESH_MAX_SLOTS);
}

/*
 * One-time init of a freshly created segment.
 */
static void
ts_stats_refresh_init_segment(void *ptr)
{
	TsStatsRefreshSegment *seg = (TsStatsRefreshSegment *) ptr;
	uint32 num_slots = ts_stats_refresh_num_slots();

	/* zeros are valid for all slots: pid 0 means free */
	memset(seg, 0, ts_stats_refresh_segment_size(num_slots));

	seg->magic = TS_STATS_SHMEM_MAGIC;
	seg->dboid = MyDatabaseId;
	seg->num_slots = num_slots;

	for (uint32 i = 0; i < num_slots; i++)
	{
		pg_atomic_init_u32(&seg->slots[i].pid, 0);
	}
}

static Size
ts_stats_refresh_size_fn(void)
{
	return ts_stats_refresh_segment_size(ts_stats_refresh_num_slots());
}

static TsStatsSegmentDesc refresh_desc = {
	.segment_type = TS_STATS_TYPE_REFRESH_SEGMENT,
	.name = "ts_stats_refresh",
	.description = "continuous aggregate refresh statistics",
	.size_fn = ts_stats_refresh_size_fn,
	.init_fn = ts_stats_refresh_init_segment,
	/* Tracking a refresh must not make it fail */
	.dsm_flags = DSM_CREATE_NULL_IF_MAXSEGMENTS,
};

TsStatsRefreshSegment *
ts_get_stats_refresh_segment(bool create)
{
	return ts_stats_segment_get(&refresh_desc, create);
}

/*
 * Claim a slot of the segment for this backend.
 *
 * A slot is free when its pid is 0. A slot whose owner is gone without having
 * released it is taken over as well. Both are a compare-and-swap of the pid,
 * so two backends never end up with the same slot.
 */
TsStatsRefreshSlot *
ts_stats_refresh_slot_claim(TsStatsRefreshSegment *seg, int32 job_id, int32 mat_hypertable_id)
{
	for (uint32 i = 0; i < seg->num_slots; i++)
	{
		TsStatsRefreshSlot *slot = &seg->slots[i];
		uint32 owner = pg_atomic_read_u32(&slot->pid);

		if (owner != 0 && BackendPidGetProc((int) owner) != NULL)
		{
			continue;
		}

		if (!pg_atomic_compare_exchange_u32(&slot->pid, &owner, (uint32) MyProcPid))
		{
			continue;
		}

		slot->job_id = job_id;
		slot->mat_hypertable_id = mat_hypertable_id;
		memset(&slot->stats, 0, sizeof(slot->stats));
		return slot;
	}

	return NULL;
}

void
ts_stats_refresh_slot_release(TsStatsRefreshSlot *slot)
{
	uint32 owner = (uint32) MyProcPid;
	pg_atomic_compare_exchange_u32(&slot->pid, &owner, 0);
}

/* The slot this backend holds, if a refresh is running in it */
static TsStatsRefreshSlot *my_slot = NULL;

static void
ts_stats_refresh_exit_callback(int code, Datum arg)
{
	ts_stats_refresh_end();
}

CaggRefreshStats *
ts_stats_refresh_begin(int32 job_id, int32 mat_hypertable_id)
{
	static bool exit_callback_registered = false;

	/* A refresh that ended without releasing its slot: start over */
	ts_stats_refresh_end();

	/* Only refreshes run by a policy job are tracked */
	if (job_id == 0 || ts_stats_refresh_num_slots() == 0)
	{
		return NULL;
	}

	TsStatsRefreshSegment *seg = ts_get_stats_refresh_segment(true);
	if (seg == NULL)
	{
		return NULL;
	}

	/* A backend that exits in the middle of a refresh does not get to the
	 * regular release */
	if (!exit_callback_registered)
	{
		before_shmem_exit(ts_stats_refresh_exit_callback, (Datum) 0);
		exit_callback_registered = true;
	}

	my_slot = ts_stats_refresh_slot_claim(seg, job_id, mat_hypertable_id);
	return my_slot != NULL ? &my_slot->stats : NULL;
}

void
ts_stats_refresh_end(void)
{
	if (my_slot != NULL)
	{
		ts_stats_refresh_slot_release(my_slot);
		my_slot = NULL;
	}
}
