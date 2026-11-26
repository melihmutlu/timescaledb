-- This file and its contents are licensed under the Timescale License.
-- Please see the included NOTICE for copyright information and
-- LICENSE-TIMESCALE for a copy of the license.

-- The statistics of running continuous aggregate refresh policies are kept in
-- shared memory only while they run. Here a refresh reports its own statistics
-- from a trigger while it runs, and we check that a policy leaves nothing
-- behind when it ends. Reading the statistics from a second session is covered
-- by the cagg_refresh_statistics isolation test.

-- The policy is only run with run_job()
\c :TEST_DBNAME :ROLE_SUPERUSER
SELECT _timescaledb_functions.stop_background_workers();
\c :TEST_DBNAME :ROLE_DEFAULT_PERM_USER

CREATE TABLE conditions(time int NOT NULL, value int);
SELECT table_name FROM create_hypertable('conditions', 'time', chunk_time_interval => 50);
CREATE FUNCTION conditions_now() RETURNS int LANGUAGE SQL IMMUTABLE AS 'SELECT 100';
SELECT set_integer_now_func('conditions', 'conditions_now');
INSERT INTO conditions SELECT t, t FROM generate_series(0, 99) t;

CREATE MATERIALIZED VIEW conditions_10
WITH (timescaledb.continuous) AS
SELECT time_bucket(10, time) AS bucket, sum(value)
FROM conditions
GROUP BY 1
WITH NO DATA;

SELECT add_continuous_aggregate_policy('conditions_10',
    start_offset => 100,
    end_offset => 0,
    schedule_interval => INTERVAL '1 h',
    buckets_per_batch => 2) AS job_id \gset

-- Report what the view shows whenever a refresh writes to the materialization
-- hypertable, which happens once in every batch
SELECT format('%I.%I', materialization_hypertable_schema, materialization_hypertable_name) AS mat_ht
FROM timescaledb_information.continuous_aggregates
WHERE view_name = 'conditions_10' \gset

CREATE FUNCTION report_refresh_statistics() RETURNS trigger LANGUAGE plpgsql AS
$$
DECLARE
    s record;
BEGIN
    FOR s IN SELECT * FROM timescaledb_information.stat_refresh_activity
    LOOP
        RAISE NOTICE '% (own pid: %, own job: %): window [%, %), batch [%, %), % of % batches processed, % rows materialized, % rows deleted',
            s.view_name, s.pid = pg_backend_pid(), s.job_id = TG_ARGV[0]::int,
            s.window_start, s.window_end, s.batch_start, s.batch_end,
            s.batches_processed, s.total_batches, s.rows_materialized, s.rows_deleted;
    END LOOP;
    IF NOT FOUND THEN
        RAISE NOTICE 'the refresh is not tracked';
    END IF;
    RETURN NULL;
END
$$;

CREATE TRIGGER report_refresh_statistics AFTER INSERT ON :mat_ht
FOR EACH STATEMENT EXECUTE FUNCTION report_refresh_statistics(:job_id);

-- No refresh ran in this database yet
SELECT * FROM _timescaledb_functions.continuous_aggregate_refresh_statistics();

-- A policy that failed. The session is still there afterwards, so the
-- statistics would stay visible if the refresh did not clean up after itself.
SELECT debug_waitpoint_enable('cagg_refresh_fail_in_txn1');
\set ON_ERROR_STOP 0
CALL run_job(:job_id);
\set ON_ERROR_STOP 1
SELECT debug_waitpoint_release('cagg_refresh_fail_in_txn1');
SELECT * FROM _timescaledb_functions.continuous_aggregate_refresh_statistics();

-- A policy that succeeded. Each batch sees the batches before it as processed
-- and their rows as materialized.
CALL run_job(:job_id);
SELECT * FROM _timescaledb_functions.continuous_aggregate_refresh_statistics();
SELECT count(*) FROM conditions_10;

-- A policy that found nothing to do
CALL run_job(:job_id);
SELECT * FROM _timescaledb_functions.continuous_aggregate_refresh_statistics();

-- A manual refresh is not tracked, neither while it runs nor afterwards
INSERT INTO conditions SELECT t, t FROM generate_series(0, 49) t;
CALL refresh_continuous_aggregate('conditions_10', 0, 50);
SELECT * FROM _timescaledb_functions.continuous_aggregate_refresh_statistics();

-- A policy that replaces rows it materialized before, in the first and in the
-- last bucket
INSERT INTO conditions VALUES (5, 1000), (95, 1000);
CALL run_job(:job_id);
SELECT * FROM _timescaledb_functions.continuous_aggregate_refresh_statistics();

-- Everyone can read the statistics
\c :TEST_DBNAME :ROLE_DEFAULT_PERM_USER_2
SELECT * FROM _timescaledb_functions.continuous_aggregate_refresh_statistics();
SELECT * FROM timescaledb_information.stat_refresh_activity;
\c :TEST_DBNAME :ROLE_DEFAULT_PERM_USER

DROP TABLE conditions CASCADE;
