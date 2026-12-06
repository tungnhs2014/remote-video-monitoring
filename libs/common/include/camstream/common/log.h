#ifndef CAMSTREAM_COMMON_LOG_H
#define CAMSTREAM_COMMON_LOG_H

#ifndef CAMSTREAM_LOG_MODULE
#error "Define CAMSTREAM_LOG_MODULE before including camstream/common/log.h"
#endif

/* Clang-format 14 mis-indents declarations when C++ linkage braces are conditional. */
#ifdef __cplusplus
extern "C"
{
#endif
    // clang-format off

typedef enum camstream_log_level
{
    CAMSTREAM_LOG_ERROR,
    CAMSTREAM_LOG_WARN,
    CAMSTREAM_LOG_INFO,
    CAMSTREAM_LOG_DEBUG
} camstream_log_level;

#if defined(__GNUC__) || defined(__clang__)
#define CAMSTREAM_LOG_PRINTF_CHECK __attribute__((format(printf, 3, 4)))
#else
#define CAMSTREAM_LOG_PRINTF_CHECK
#endif

/** @brief Writes a module-tagged printf-style diagnostic to standard error.
 * module and format must be valid strings. Each record begins with
 * "camstream-<module> <LEVEL>: mono_ms=<milliseconds|unavailable> ".
 * The clock is monotonic, not wall time. Cooperating stdio writers cannot
 * interleave within a record, and the caller's errno is preserved.
 * @param[in] module Short, non-NULL module tag used in the record prefix.
 * @param[in] level Severity rendered as ERROR, WARN, INFO or DEBUG.
 * @param[in] format Non-NULL printf-compatible format followed by matching arguments.
 */
void camstream_log_write(const char* module, camstream_log_level level, const char* format, ...)
        CAMSTREAM_LOG_PRINTF_CHECK;

#undef CAMSTREAM_LOG_PRINTF_CHECK

// clang-format on
#ifdef __cplusplus
}
#endif

#define CAM_LOGE(...) camstream_log_write(CAMSTREAM_LOG_MODULE, CAMSTREAM_LOG_ERROR, __VA_ARGS__)
#define CAM_LOGW(...) camstream_log_write(CAMSTREAM_LOG_MODULE, CAMSTREAM_LOG_WARN, __VA_ARGS__)
#define CAM_LOGI(...) camstream_log_write(CAMSTREAM_LOG_MODULE, CAMSTREAM_LOG_INFO, __VA_ARGS__)
#ifdef CAMSTREAM_ENABLE_DEBUG_LOG
#define CAM_LOGD(...) camstream_log_write(CAMSTREAM_LOG_MODULE, CAMSTREAM_LOG_DEBUG, __VA_ARGS__)
#else
#define CAM_LOGD(...) ((void)0)
#endif

#endif
