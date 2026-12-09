#include "benchmark.h"
#include "helpers.h"
#include <pthread.h>
#include <stdlib.h>
#include <time.h>
#include <stdio.h>

static long g_shared_counter;
static const sync_strategy_t *g_strategy;
static benchmark_config_t g_cfg;
static pthread_barrier_t g_start_barrier;
static long long g_fairness_deadline_ns;

static inline void worker_iteration(void *ctx)
{
    g_strategy->lock(ctx);
    g_shared_counter++;
    busy_wait_ns(g_cfg.critical_section_ns);
    g_strategy->unlock(ctx);

    busy_wait_ns(g_cfg.non_critical_ns);
}

static void *worker(void *arg)
{
    long *operation_counter = (long*)arg;
    void *ctx = g_strategy->thread_ctx_create();

    long local_counter = 0;
    long i = 0;

    pthread_barrier_wait(&g_start_barrier);
    const long long deadline = g_fairness_deadline_ns;

    for (; i < g_cfg.iters_per_thread; i++) 
    {
        worker_iteration(ctx);
        if (now_ns() > deadline) { i++; break; }
        local_counter++;
    }

    for (; i < g_cfg.iters_per_thread; i++)
        worker_iteration(ctx);

    *operation_counter = local_counter;

    g_strategy->thread_ctx_destroy(ctx);
    return NULL;
}

benchmark_result_t run_benchmark(const sync_strategy_t *strategy,
                                  const benchmark_config_t *cfg)
{
    g_strategy = strategy;
    g_cfg = *cfg;
    g_shared_counter = 0;
    int n = cfg->num_threads;

    strategy->global_init();
    pthread_barrier_init(&g_start_barrier, NULL, cfg->num_threads + 1);

    pthread_t *threads = malloc(sizeof(pthread_t) * cfg->num_threads);
    long *thread_operation_counter = calloc(n, sizeof(*thread_operation_counter));

    struct timespec t_start, t_end;

    for (int i = 0; i < n; i++)
    {
        pthread_create(&threads[i], NULL, worker, &thread_operation_counter[i]);
    }

    g_fairness_deadline_ns = now_ns() + (long long)(FAIRNESS_MEASUREMENT_MS * 1e6);
    pthread_barrier_wait(&g_start_barrier);
    clock_gettime(CLOCK_MONOTONIC, &t_start);

    struct timespec timeout;
    clock_gettime(CLOCK_MONOTONIC, &timeout);
    timeout.tv_sec += TIMEOUT_S; 
    
    for (int i = 0; i < n; i++)
    {
        pthread_clockjoin_np(threads[i], NULL, CLOCK_MONOTONIC, &timeout);
    }
    clock_gettime(CLOCK_MONOTONIC, &t_end);

    long expected = (long)cfg->num_threads * cfg->iters_per_thread;
    double elapsed = (t_end.tv_sec - t_start.tv_sec)
                    + (t_end.tv_nsec - t_start.tv_nsec) / 1e9;

    int correctness = g_shared_counter == expected;
    double throughput = correctness ? g_shared_counter / elapsed : 0.0;
    double fairness = correctness ? calculate_fairness(thread_operation_counter, n) : 0.0;

    strategy->global_destroy();
    pthread_barrier_destroy(&g_start_barrier);
    free(threads);
    free(thread_operation_counter);

    return (benchmark_result_t){
        .elapsed_sec = elapsed,
        .ops_per_sec = throughput,
        .fairness = fairness,
        .final_counter = g_shared_counter,
        .expected_counter = expected,
        .correctness_ok = correctness,
    };
}