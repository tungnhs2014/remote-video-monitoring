#define _POSIX_C_SOURCE 200809L

#ifdef CAMSTREAM_TEST_CLOCK_FAILURE
#undef clock_gettime
#endif

#define CAMSTREAM_LOG_MODULE "test"
#include <camstream/common/log.h>

#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum
{
    WORKER_COUNT = 8,
    RECORDS_PER_WORKER = 100
};

typedef struct log_capture
{
    FILE* file;
    int saved_stderr;
} log_capture;

typedef struct worker_state
{
    unsigned int index;
    bool errno_preserved;
} worker_state;

#ifdef CAMSTREAM_TEST_CLOCK_FAILURE
int camstream_test_clock_gettime(clockid_t clock_id, struct timespec* result)
{
    (void)clock_id;
    (void)result;
    errno = EIO;
    return -1;
}
#endif

static bool begin_capture(log_capture* capture)
{
    capture->file = tmpfile();
    capture->saved_stderr = -1;
    if (capture->file == NULL || fflush(stderr) != 0)
    {
        return false;
    }

    capture->saved_stderr = dup(STDERR_FILENO);
    if (capture->saved_stderr < 0 || dup2(fileno(capture->file), STDERR_FILENO) < 0)
    {
        return false;
    }
    return true;
}

static bool end_capture(log_capture* capture)
{
    const bool flushed = fflush(stderr) == 0;
    const bool restored =
            capture->saved_stderr >= 0 && dup2(capture->saved_stderr, STDERR_FILENO) >= 0;
    if (capture->saved_stderr >= 0)
    {
        (void)close(capture->saved_stderr);
        capture->saved_stderr = -1;
    }
    if (capture->file != NULL)
    {
        rewind(capture->file);
    }
    return flushed && restored;
}

#ifndef CAMSTREAM_TEST_CLOCK_FAILURE
static void* write_records(void* argument)
{
    worker_state* worker = argument;
    worker->errno_preserved = true;
    for (unsigned int id = 0U; id < RECORDS_PER_WORKER; ++id)
    {
        errno = E2BIG;
        CAM_LOGI("worker=%u id=%u", worker->index, id);
        if (errno != E2BIG)
        {
            worker->errno_preserved = false;
        }
    }
    return NULL;
}

static bool check_records(FILE* file)
{
    bool seen[WORKER_COUNT][RECORDS_PER_WORKER] = {{false}};
    bool seen_error = false;
    bool seen_warn = false;
    bool seen_info = false;
    bool seen_other = false;
    bool seen_direct_debug = false;
    bool seen_macro_debug = false;
    unsigned int worker_records = 0U;
    unsigned int total_records = 0U;
    char line[256];

    while (fgets(line, sizeof(line), file) != NULL)
    {
        char module[16] = {0};
        char level[16] = {0};
        char message[128] = {0};
        uint64_t timestamp = 0U;
        int consumed = 0;
        if (sscanf(line, "camstream-%15[a-z] %15[A-Z]: mono_ms=%" SCNu64 " %127[^\n]%n", module,
                    level, &timestamp, message, &consumed) != 4 ||
                consumed <= 0 || line[consumed] != '\n' || line[consumed + 1] != '\0')
        {
            return false;
        }
        (void)timestamp;
        ++total_records;

        if (strcmp(module, "test") == 0 && strcmp(level, "ERROR") == 0 &&
                strcmp(message, "severity=error") == 0)
        {
            if (seen_error)
            {
                return false;
            }
            seen_error = true;
        }
        else if (strcmp(module, "test") == 0 && strcmp(level, "WARN") == 0 &&
                 strcmp(message, "severity=warn") == 0)
        {
            if (seen_warn)
            {
                return false;
            }
            seen_warn = true;
        }
        else if (strcmp(module, "test") == 0 && strcmp(level, "INFO") == 0 &&
                 strcmp(message, "severity=info") == 0)
        {
            if (seen_info)
            {
                return false;
            }
            seen_info = true;
        }
        else if (strcmp(module, "other") == 0 && strcmp(level, "WARN") == 0 &&
                 strcmp(message, "other=module") == 0)
        {
            if (seen_other)
            {
                return false;
            }
            seen_other = true;
        }
        else if (strcmp(module, "test") == 0 && strcmp(level, "DEBUG") == 0 &&
                 strcmp(message, "debug=direct") == 0)
        {
            if (seen_direct_debug)
            {
                return false;
            }
            seen_direct_debug = true;
        }
        else if (strcmp(module, "test") == 0 && strcmp(level, "DEBUG") == 0 &&
                 strcmp(message, "debug=macro") == 0)
        {
            if (seen_macro_debug)
            {
                return false;
            }
            seen_macro_debug = true;
        }
        else if (strcmp(module, "test") == 0 && strcmp(level, "INFO") == 0)
        {
            unsigned int worker = 0U;
            unsigned int id = 0U;
            int message_end = 0;
            if (sscanf(message, "worker=%u id=%u%n", &worker, &id, &message_end) != 2 ||
                    message[message_end] != '\0' || worker >= WORKER_COUNT ||
                    id >= RECORDS_PER_WORKER || seen[worker][id])
            {
                return false;
            }
            seen[worker][id] = true;
            ++worker_records;
        }
        else
        {
            return false;
        }
    }

#ifdef CAMSTREAM_ENABLE_DEBUG_LOG
    const bool expected_macro_debug = true;
#else
    const bool expected_macro_debug = false;
#endif
    return !ferror(file) && seen_error && seen_warn && seen_info && seen_other &&
           seen_direct_debug && seen_macro_debug == expected_macro_debug &&
           worker_records == WORKER_COUNT * RECORDS_PER_WORKER &&
           total_records ==
                   WORKER_COUNT * RECORDS_PER_WORKER + 5U + (unsigned int)expected_macro_debug;
}
#endif

int main(void)
{
    log_capture capture = {0};
    if (!begin_capture(&capture))
    {
        (void)end_capture(&capture);
        if (capture.file != NULL)
        {
            (void)fclose(capture.file);
        }
        return 1;
    }

    errno = E2BIG;
#ifdef CAMSTREAM_TEST_CLOCK_FAILURE
    CAM_LOGW("clock=failure");
    const bool caller_errno_preserved = errno == E2BIG;
#else
    CAM_LOGE("severity=error");
    CAM_LOGW("severity=warn");
    CAM_LOGI("severity=info");
    camstream_log_write("other", CAMSTREAM_LOG_WARN, "other=module");
    camstream_log_write("test", CAMSTREAM_LOG_DEBUG, "debug=direct");
    CAM_LOGD("debug=macro");
    bool caller_errno_preserved = errno == E2BIG;

    pthread_t threads[WORKER_COUNT];
    worker_state workers[WORKER_COUNT] = {{0}};
    unsigned int created = 0U;
    for (; created < WORKER_COUNT; ++created)
    {
        workers[created].index = created;
        if (pthread_create(&threads[created], NULL, write_records, &workers[created]) != 0)
        {
            break;
        }
    }
    for (unsigned int index = 0U; index < created; ++index)
    {
        if (pthread_join(threads[index], NULL) != 0 || !workers[index].errno_preserved)
        {
            caller_errno_preserved = false;
        }
    }
#endif

    const bool restored = end_capture(&capture);
#ifdef CAMSTREAM_TEST_CLOCK_FAILURE
    char line[128] = {0};
    const bool records_valid =
            fgets(line, sizeof(line), capture.file) != NULL &&
            strcmp(line, "camstream-test WARN: mono_ms=unavailable clock=failure\n") == 0 &&
            fgetc(capture.file) == EOF;
#else
    const bool records_valid = created == WORKER_COUNT && check_records(capture.file);
#endif
    const bool closed = fclose(capture.file) == 0;
    if (!caller_errno_preserved || !restored || !records_valid || !closed)
    {
        (void)fprintf(stderr, "common log regression failed\n");
        return 1;
    }
    return 0;
}
