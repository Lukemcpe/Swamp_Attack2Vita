#ifndef SF_LOG_H
#define SF_LOG_H

#include <stdarg.h>

void sf_log_init(void);
void sf_log_shutdown(void);
void sf_log_write(const char *level, const char *file, int line, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
void sf_log_flush(void);

#if SF_RELEASE
#define LOGI(...) ((void)0)
#define LOGW(...) ((void)0)
#define LOGE(...) ((void)0)
#define LOGV(...) ((void)0)
#else
#define LOGI(...) sf_log_write("I", __FILE__, __LINE__, __VA_ARGS__)
#define LOGW(...) sf_log_write("W", __FILE__, __LINE__, __VA_ARGS__)
#define LOGE(...) sf_log_write("E", __FILE__, __LINE__, __VA_ARGS__)
#if SF_VERBOSE_LOG
#define LOGV(...) sf_log_write("V", __FILE__, __LINE__, __VA_ARGS__)
#else
#define LOGV(...) ((void)0)
#endif
#endif

#endif
