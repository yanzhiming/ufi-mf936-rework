/* log.c - 分级日志 */
#include "agent.h"
#include <stdarg.h>
#include <pthread.h>

static FILE *g_log_fp = NULL;
static log_level_t g_level = LOG_INFO;
static bool g_stderr = false;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;

static const char *lv_name(log_level_t lv) {
    switch (lv) {
    case LOG_DEBUG: return "DEBUG";
    case LOG_INFO:  return "INFO ";
    case LOG_WARN:  return "WARN ";
    default:        return "ERROR";
    }
}

void log_init(const char *file, log_level_t level, bool to_stderr) {
    g_level = level;
    g_stderr = to_stderr;
    if (file && file[0]) {
        g_log_fp = fopen(file, "a");
        if (!g_log_fp) g_log_fp = stderr;
    } else {
        g_log_fp = stderr;
    }
}

void log_close(void) {
    pthread_mutex_lock(&g_mu);
    if (g_log_fp && g_log_fp != stderr) fclose(g_log_fp);
    g_log_fp = NULL;
    pthread_mutex_unlock(&g_mu);
}

void log_write(log_level_t lv, const char *fmt, ...) {
    if (lv < g_level) return;
    char ts[32];
    time_t t = time(NULL);
    struct tm tm_buf;
    localtime_r(&t, &tm_buf);
    strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", &tm_buf);

    pthread_mutex_lock(&g_mu);
    FILE *fp = g_log_fp ? g_log_fp : stderr;
    fprintf(fp, "%s [%s] ", ts, lv_name(lv));
    va_list ap;
    va_start(ap, fmt);
    vfprintf(fp, fmt, ap);
    va_end(ap);
    fputc('\n', fp);
    fflush(fp);
    if (g_stderr && fp != stderr) {
        pthread_mutex_unlock(&g_mu);
        return;
    }
    pthread_mutex_unlock(&g_mu);
}
