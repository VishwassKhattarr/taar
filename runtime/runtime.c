// Linked into every Taar program: printing, arrays, error reports and threads.
#define _GNU_SOURCE
#include <inttypes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

void taar_print_int(int64_t v) { printf("%" PRId64, v); }
void taar_print_float(double v) { printf("%.10g", v); }
void taar_print_bool(bool v) { fputs(v ? "true" : "false", stdout); }
void taar_print_text(const char* s) { fputs(s, stdout); }

// _exit and not exit: other threads may still be running.
static _Noreturn void stop(void) {
    fflush(stdout);
    fflush(stderr);
    _exit(1);
}
_Noreturn void taar_bad_index(int64_t i, int64_t n, int64_t line) {
    fflush(stdout);   // so earlier output appears before the error
    fprintf(stderr, "runtime error on line %" PRId64 ": index %" PRId64 " is outside an array of length %" PRId64 "\n", line, i, n);
    stop();
}
_Noreturn void taar_bad_divide(int64_t line) {
    fflush(stdout);
    fprintf(stderr, "runtime error on line %" PRId64 ": division by zero\n", line);
    stop();
}

static void* allocate(int64_t n, size_t size, int64_t line) {
    void* p = NULL;
    if (n >= 0 && (uint64_t)n <= SIZE_MAX / 2 / size) p = malloc(n ? (size_t)n * size : 1);
    if (!p) {
        fflush(stdout);
        fprintf(stderr, "runtime error on line %" PRId64 ": cannot create an array of length %" PRId64 "\n", line, n);
        stop();
    }
    return p;
}
int64_t* taar_new_int(int64_t n, int64_t v, int64_t line) {
    int64_t* p = allocate(n, sizeof *p, line);
    for (int64_t i = 0; i < n; ++i) p[i] = v;
    return p;
}
double* taar_new_float(int64_t n, double v, int64_t line) {
    double* p = allocate(n, sizeof *p, line);
    for (int64_t i = 0; i < n; ++i) p[i] = v;
    return p;
}
bool* taar_new_bool(int64_t n, bool v, int64_t line) {
    bool* p = allocate(n, sizeof *p, line);
    memset(p, v, (size_t)n);
    return p;
}
void taar_free(void* p) { free(p); }

double taar_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}

// ---- parallel loops ----
//
// The range is cut into at most 128 chunks. Threads take the next chunk from a
// shared counter, so a slow chunk does not hold up the rest. How the range is
// cut depends only on its length, never on the number of threads.

typedef void (*Body)(int64_t from, int64_t to, const void* context, int64_t* results);

typedef struct {
    int64_t lo;
    uint64_t length;
    int64_t chunks;
    size_t words;                // size of one chunk's results
    Body body;
    const void* context;
    int64_t* results;
    atomic_int_fast64_t next;
} Job;

static struct {
    pthread_mutex_t mutex;
    pthread_cond_t start, finished;
    Job* job;
    uint64_t round;              // goes up by one for every job
    int busy;                    // workers that have not finished this round
    int workers;
} pool = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER, NULL, 0, 0, 0};

static pthread_once_t pool_once = PTHREAD_ONCE_INIT;
static _Thread_local bool inside_parallel = false;

int64_t taar_chunks(int64_t lo, int64_t hi) {
    if (lo >= hi) return 0;
    const uint64_t n = (uint64_t)hi - (uint64_t)lo;
    return n < 128 ? (int64_t)n : 128;
}
// Rounded up to 64 bytes, so two threads never write to the same cache line.
static size_t row_words(int64_t reductions) { return ((size_t)reductions + 7) / 8 * 8; }

int64_t* taar_results(int64_t chunks, int64_t reductions) {
    const size_t bytes = (size_t)chunks * row_words(reductions) * sizeof(int64_t);
    int64_t* p = aligned_alloc(64, bytes ? bytes : 64);
    if (!p) {
        fputs("runtime error: out of memory\n", stderr);
        stop();
    }
    return p;
}

static void work(Job* job) {
    const uint64_t size = job->length / (uint64_t)job->chunks;
    const uint64_t extra = job->length % (uint64_t)job->chunks;   // the first chunks get one more
    int64_t k;
    while ((k = atomic_fetch_add(&job->next, 1)) < job->chunks) {
        const uint64_t c = (uint64_t)k;
        const uint64_t from = c * size + (c < extra ? c : extra);
        const uint64_t to = from + size + (c < extra ? 1 : 0);
        job->body((int64_t)((uint64_t)job->lo + from), (int64_t)((uint64_t)job->lo + to), job->context,
                  job->results + c * job->words);
    }
}

static void* worker(void* unused) {
    (void)unused;
    inside_parallel = true;
    uint64_t seen = 0;
    pthread_mutex_lock(&pool.mutex);
    for (;;) {
        while (pool.round == seen) pthread_cond_wait(&pool.start, &pool.mutex);
        seen = pool.round;
        Job* job = pool.job;
        pthread_mutex_unlock(&pool.mutex);
        work(job);
        pthread_mutex_lock(&pool.mutex);
        if (--pool.busy == 0) pthread_cond_signal(&pool.finished);
    }
    return NULL;
}

static void start_pool(void) {
    const char* setting = getenv("TAAR_THREADS");
    long threads = setting ? atol(setting) : sysconf(_SC_NPROCESSORS_ONLN);
    if (threads < 1) threads = 1;
    if (threads > 256) threads = 256;
    for (long i = 1; i < threads; ++i) {   // the main thread works too
        pthread_t t;
        if (pthread_create(&t, NULL, worker, NULL) != 0) break;
        pthread_detach(t);
        ++pool.workers;
    }
}

void taar_parallel(int64_t lo, int64_t hi, Body body, const void* context, int64_t* results, int64_t reductions) {
    Job job = {.lo = lo, .length = (uint64_t)hi - (uint64_t)lo, .chunks = taar_chunks(lo, hi),
               .words = row_words(reductions), .body = body, .context = context, .results = results};
    atomic_init(&job.next, 0);
    if (job.chunks == 0) return;
    // A parallel loop inside another one runs on the current thread.
    if (inside_parallel) {
        work(&job);
        return;
    }
    pthread_once(&pool_once, start_pool);

    pthread_mutex_lock(&pool.mutex);
    pool.job = &job;
    pool.busy = pool.workers;
    ++pool.round;
    pthread_cond_broadcast(&pool.start);
    pthread_mutex_unlock(&pool.mutex);

    inside_parallel = true;
    work(&job);
    inside_parallel = false;

    pthread_mutex_lock(&pool.mutex);
    while (pool.busy > 0) pthread_cond_wait(&pool.finished, &pool.mutex);
    pthread_mutex_unlock(&pool.mutex);
}
