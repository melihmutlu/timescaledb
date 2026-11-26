/*
 * This file and its contents are licensed under the Apache License 2.0.
 * Please see the included NOTICE for copyright information and
 * LICENSE-APACHE for a copy of the license.
 */
#pragma once

#include "ts_stats_defs.h"

/*
 * Descriptor of one kind of per-database statistics segment, for example the
 * chunk statistics.
 *
 * Creating a segment and finding the segment of the current database works
 * the same way for every kind. The descriptor holds the parts that differ:
 * the type number, the names used in log messages, the size of a new segment
 * and how to initialize it.
 *
 * Each kind defines one static descriptor and sets the fields up to
 * dsm_flags, which is optional. The last two fields are managed by
 * ts_stats_segment_get(), which uses them
 * to remember, for this backend, the segment it found or that there is none
 * to use. Leave them zero.
 *
 * init_fn must set the first four bytes of the segment to
 * TS_STATS_SHMEM_MAGIC, so the segment's struct must start with a uint32
 * magic field. A backend that attaches to an existing segment checks it.
 */
typedef struct TsStatsSegmentDesc
{
	int segment_type;			/* TS_STATS_TYPE_* from loader/ts_stats_handles.h */
	const char *name;			/* for log messages */
	const char *description;	/* what is disabled without the segment, for log messages */
	Size (*size_fn)(void);		/* size of a new segment */
	void (*init_fn)(void *seg); /* one-time init of a freshly created segment */
	/* Flags for dsm_create(). With DSM_CREATE_NULL_IF_MAXSEGMENTS, not being
	 * able to create a segment is not an error. */
	int dsm_flags;
	void *cached;			 /* per-backend: the mapped segment */
	bool rendezvous_checked; /* per-backend: looked for the segment, don't do it again */
} TsStatsSegmentDesc;

/*
 * Returns the segment described by desc for the current database. With create
 * set, the segment is created lazily if it does not exist yet; otherwise only
 * an existing segment is attached. Returns NULL if the loader's handle table
 * is not available or is full, if the segment cannot be created, if there is
 * no segment and create is false, or if a published segment is found with an
 * unexpected magic.
 *
 * The returned pointer is cached per-backend in desc. A NULL result is
 * remembered as well, so the lookup is not repeated in this backend, except
 * when there was no segment to attach to and create is false.
 */
void *ts_stats_segment_get(TsStatsSegmentDesc *desc, bool create);
