# This file and its contents are licensed under the Timescale License.
# Please see the included NOTICE for copyright information and
# LICENSE-TIMESCALE for a copy of the license.

#
# The statistics of running continuous aggregate refresh policies can be read
# from shared memory by another session, change as the refreshes advance and
# are gone once they ended. A manual refresh is not tracked.
#
# There are two continuous aggregates on two hypertables, so that two
# refreshes can run at the same time without waiting for each other.
#

setup
{
    SELECT _timescaledb_functions.stop_background_workers();

    CREATE TABLE conditions(time int, device_id int, temperature float);
    SELECT create_hypertable('conditions', 'time', chunk_time_interval => 10);

    CREATE OR REPLACE FUNCTION cond_now()
    RETURNS int LANGUAGE SQL STABLE AS
    $$
        SELECT coalesce(max(time), 0)
        FROM conditions
    $$;

    SELECT set_integer_now_func('conditions', 'cond_now');

    INSERT INTO conditions
    SELECT t, d, 10
    FROM generate_series(1, 60, 1) AS t,
         generate_series(1, 3) AS d;

    CREATE MATERIALIZED VIEW cond_10
    WITH (timescaledb.continuous, timescaledb.materialized_only=true) AS
    SELECT time_bucket(10, time) AS bucket, device_id, count(*)
    FROM conditions
    GROUP BY 1, 2
    WITH NO DATA;

    CREATE TABLE measurements(time int, device_id int, temperature float);
    SELECT create_hypertable('measurements', 'time', chunk_time_interval => 10);

    CREATE OR REPLACE FUNCTION meas_now()
    RETURNS int LANGUAGE SQL STABLE AS
    $$
        SELECT coalesce(max(time), 0)
        FROM measurements
    $$;

    SELECT set_integer_now_func('measurements', 'meas_now');

    INSERT INTO measurements
    SELECT t, d, 10
    FROM generate_series(1, 40, 1) AS t,
         generate_series(1, 2) AS d;

    CREATE MATERIALIZED VIEW meas_10
    WITH (timescaledb.continuous, timescaledb.materialized_only=true) AS
    SELECT time_bucket(10, time) AS bucket, device_id, count(*)
    FROM measurements
    GROUP BY 1, 2
    WITH NO DATA;
}

setup
{
    CALL refresh_continuous_aggregate('cond_10', 1, 60);
}

setup
{
    SELECT add_continuous_aggregate_policy('cond_10',
        start_offset => NULL,
        end_offset => NULL,
        schedule_interval => INTERVAL '1 h',
        buckets_per_batch => 1);

    SELECT add_continuous_aggregate_policy('meas_10',
        start_offset => NULL,
        end_offset => NULL,
        schedule_interval => INTERVAL '1 h',
        buckets_per_batch => 1);

    INSERT INTO conditions
    SELECT t, d, 20
    FROM generate_series(1, 60, 1) AS t,
         generate_series(1, 3) AS d;
}

teardown
{
    DROP TABLE conditions CASCADE;
    DROP TABLE measurements CASCADE;
}

# The waitpoints are advisory locks, so isolationtester sees the wait in
# pg_locks and reports "<waiting ...>" on its own.
session "WP"
step "wp_batch2_enable"
{
    SELECT debug_waitpoint_enable('cagg_policy_batch_2_after_txn_1_wait');
}
step "wp_batch2_release"
{
    SELECT debug_waitpoint_release('cagg_policy_batch_2_after_txn_1_wait');
}
step "wp_batch3_enable"
{
    SELECT debug_waitpoint_enable('cagg_policy_batch_3_after_txn_1_wait');
}
step "wp_batch3_release"
{
    SELECT debug_waitpoint_release('cagg_policy_batch_3_after_txn_1_wait');
}
step "wp_mat_enable"
{
    SELECT debug_waitpoint_enable('after_process_cagg_materializations');
}
step "wp_mat_release"
{
    SELECT debug_waitpoint_release('after_process_cagg_materializations');
}

session "R1"
step "r1_policy"
{
    DO $$
    DECLARE
        jid int;
    BEGIN
        SELECT job_id INTO jid FROM timescaledb_information.jobs
        WHERE hypertable_name = 'cond_10'
        AND proc_name = 'policy_refresh_continuous_aggregate';
        CALL run_job(jid);
    END;
    $$;
}

session "R2"
step "r2_policy"
{
    DO $$
    DECLARE
        jid int;
    BEGIN
        SELECT job_id INTO jid FROM timescaledb_information.jobs
        WHERE hypertable_name = 'meas_10'
        AND proc_name = 'policy_refresh_continuous_aggregate';
        CALL run_job(jid);
    END;
    $$;
}
step "r2_manual"
{
    CALL refresh_continuous_aggregate('meas_10', 0, 50);
}

session "S1"
step "s1_statistics"
{
    SELECT a.application_name = 'isolation/cagg_refresh_statistics/R1' AS by_r1,
           p.job_id = j.job_id AS job_matches,
           c.user_view_name AS cagg,
           p.total_batches, p.batches_processed,
           p.window_start, p.window_end, p.batch_start, p.batch_end,
           p.rows_materialized, p.rows_deleted, p.granular_refresh
    FROM _timescaledb_functions.continuous_aggregate_refresh_statistics() p
    JOIN pg_stat_activity a ON a.pid = p.pid
    JOIN _timescaledb_catalog.continuous_agg c ON c.mat_hypertable_id = p.mat_hypertable_id
    JOIN timescaledb_information.jobs j ON j.hypertable_name = c.user_view_name
     AND j.proc_name = 'policy_refresh_continuous_aggregate';
}
step "s1_activity"
{
    SELECT view_schema, view_name, total_batches, batches_processed,
           window_start, window_end, batch_start, batch_end,
           rows_materialized, rows_deleted, granular_refresh
    FROM timescaledb_information.stat_refresh_activity
    ORDER BY view_name;
}
step "s1_count"
{
    SELECT count(*) FROM _timescaledb_functions.continuous_aggregate_refresh_statistics();
}

# A policy that refreshes one bucket per batch is parked after its second
# batch started and again after its third: the row follows the refresh
permutation "s1_count" "wp_batch2_enable" "wp_batch3_enable" "r1_policy" "s1_statistics" "s1_activity" "wp_batch2_release" "s1_activity" "wp_batch3_release" "s1_count"

# Two policies running at the same time have a row each
permutation "wp_batch2_enable" "r1_policy" "r2_policy"("r1_policy") "s1_activity" "wp_batch2_release" "s1_count"

# A manual refresh running next to a policy is not tracked
permutation "wp_batch2_enable" "r1_policy" "wp_mat_enable" "r2_manual" "s1_activity" "wp_mat_release" "wp_batch2_release" "s1_count"
