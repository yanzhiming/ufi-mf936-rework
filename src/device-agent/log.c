/* log.c - 分级日志 */
#include "agent.h"
#include <stdarg.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#define LOG_ROTATE_BYTES (256U * 1024U)
#define LOG_ROTATE_FILES 3

static FILE *g_log_fp = NULL;
static log_level_t g_level = LOG_INFO;
static bool g_stderr = false;
static char g_log_path[512];
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;

static const char *lv_name(log_level_t lv) {
    switch (lv) {
    case LOG_DEBUG: return "DEBUG";
    case LOG_INFO:  return "INFO ";
    case LOG_WARN:  return "WARN ";
    default:        return "ERROR";
    }
}

static void log_open_locked(void) {
    if (!g_log_path[0]) { g_log_fp = stderr; return; }
    g_log_fp = fopen(g_log_path, "a");
    if (g_log_fp) (void)fchmod(fileno(g_log_fp), 0600);
    else g_log_fp = stderr;
}

static void log_rotate_locked(void) {
    struct stat st;
    char from[560], to[560];
    if (!g_log_fp || g_log_fp == stderr || !g_log_path[0] || fstat(fileno(g_log_fp), &st) ||
        st.st_size < (off_t)LOG_ROTATE_BYTES) return;
    fclose(g_log_fp); g_log_fp = NULL;
    for (int i = LOG_ROTATE_FILES - 1; i >= 1; --i) {
        if (snprintf(from, sizeof from, "%s.%d", g_log_path, i) >= (int)sizeof from ||
            snprintf(to, sizeof to, "%s.%d", g_log_path, i + 1) >= (int)sizeof to) continue;
        (void)rename(from, to);
    }
    if (snprintf(to, sizeof to, "%s.1", g_log_path) < (int)sizeof to)
        (void)rename(g_log_path, to);
    log_open_locked();
}

/* musl 不读厂商的 /etc/TZ；TZ 未显式设置时会按 UTC 输出日志 */
static void tz_from_etc_tz(void) {
    char tz[64];
    FILE *f;
    if (getenv("TZ") || !(f = fopen("/etc/TZ", "r"))) return;
    if (fgets(tz, sizeof tz, f)) {
        tz[strcspn(tz, "\r\n")] = 0;
        if (tz[0]) setenv("TZ", tz, 1);
    }
    fclose(f);
}

void log_init(const char *file, log_level_t level, bool to_stderr) {
    g_level = level;
    g_stderr = to_stderr;
    tz_from_etc_tz();
    if (g_log_fp && g_log_fp != stderr) fclose(g_log_fp);
    g_log_fp = NULL;
    g_log_path[0] = 0;
    if (file && file[0] && strlen(file) < sizeof g_log_path) {
        strcpy(g_log_path, file);
        log_open_locked();
    } else g_log_fp = stderr;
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
    if (fp != stderr) log_rotate_locked();
    if (g_stderr && fp != stderr) {
        pthread_mutex_unlock(&g_mu);
        return;
    }
    pthread_mutex_unlock(&g_mu);
}
