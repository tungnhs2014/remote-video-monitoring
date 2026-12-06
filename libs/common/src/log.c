#define _POSIX_C_SOURCE 200809L

#define CAMSTREAM_LOG_MODULE "common"
#include <camstream/common/log.h>

#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <time.h>

static bool monotonic_milliseconds(uint64_t* milliseconds)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
    {
        return false;
    }
    if (now.tv_sec < (time_t)0 || now.tv_nsec < 0L || now.tv_nsec >= 1000000000L)
    {
        return false;
    }

    const uint64_t seconds = (uint64_t)now.tv_sec;
    const uint64_t remaining_milliseconds = (uint64_t)now.tv_nsec / UINT64_C(1000000);
    if (seconds > (UINT64_MAX - remaining_milliseconds) / UINT64_C(1000))
    {
        return false;
    }

    *milliseconds = seconds * UINT64_C(1000) + remaining_milliseconds;
    return true;
}

void camstream_log_write(const char* module, camstream_log_level level, const char* format, ...)
{
    const int caller_errno = errno;
    static const char* const names[] = {"ERROR", "WARN", "INFO", "DEBUG"};
    const char* name =
            (unsigned)level < sizeof(names) / sizeof(names[0]) ? names[level] : "UNKNOWN";
    uint64_t timestamp_ms = 0U;
    const bool timestamp_available = monotonic_milliseconds(&timestamp_ms);

    va_list arguments;
    va_start(arguments, format);

    /* Keep one record intact for cooperating stdio writers; no callbacks run under this lock. */
    flockfile(stderr);
    (void)fprintf(stderr, "camstream-%s %s: ", module, name);
    if (timestamp_available)
    {
        (void)fprintf(stderr, "mono_ms=%" PRIu64 " ", timestamp_ms);
    }
    else
    {
        (void)fputs("mono_ms=unavailable ", stderr);
    }
    /* Preserve the caller's errno for printf extensions such as %m and on return. */
    errno = caller_errno;
    (void)vfprintf(stderr, format, arguments);
    (void)fputc('\n', stderr);
    funlockfile(stderr);

    va_end(arguments);
    errno = caller_errno;
}
