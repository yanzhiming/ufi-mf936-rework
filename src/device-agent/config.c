/* config.c - 简易 key = value 配置解析
 *
 * 审查修复 #13：值后的行内注释（" #..." 或制表符+#）会被剥离；
 * 之前会被并入值内容（如令牌路径带注释导致 agent 找不到文件）。
 * 值本身不含 " #" 序列即可；含空格+# 的值请写到独立行或不带注释。
 */
#include "agent.h"

static char *strip(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n-1] == ' ' || s[n-1] == '\t' ||
                     s[n-1] == '\r' || s[n-1] == '\n')) s[--n] = 0;
    return s;
}

void config_defaults(config_t *cfg) {
    memset(cfg, 0, sizeof *cfg);
    snprintf(cfg->base_url, MAX_URL_LEN, "https://mf936-cloud-oovjpbhn.edgeone.cool");
    cfg->poll_interval = 30;
    cfg->batch_limit = 5;
    cfg->sync_page_size = 100;
    cfg->require_sign = 0;
    cfg->delete_after_upload = 1;
    snprintf(cfg->db_path, MAX_PATH_LEN, "/var/lib/mf936-agent");
    snprintf(cfg->log_file, MAX_PATH_LEN, "/var/log/mf936-agent.log");
    cfg->log_level = LOG_INFO;
    cfg->ca_file[0] = 0;   /* 空=使用发行版默认 CA 路径 */
    cfg->tls_insecure = 0; /* 默认强制证书校验 */
}

int config_load(config_t *cfg, const char *path) {
    config_defaults(cfg);
    FILE *fp = fopen(path, "r");
    if (!fp) return -1;
    char line[1024];
    while (fgets(line, sizeof line, fp)) {
        char *s = strip(line);
        if (!*s || *s == '#' || *s == ';') continue;
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        char *v = strip(eq + 1);
        /* 行内注释：仅当 # 前有空白时剥离，避免误伤含 # 的值 */
        for (char *p = v; *p; p++) {
            if (*p == '#' && p > v && (p[-1] == ' ' || p[-1] == '\t')) {
                *p = 0;
                break;
            }
        }
        v = strip(v);
        char *k = strip(s);
        if (!strcmp(k, "base_url")) snprintf(cfg->base_url, MAX_URL_LEN, "%s", v);
        else if (!strcmp(k, "api_token")) snprintf(cfg->api_token, sizeof cfg->api_token, "%s", v);
        else if (!strcmp(k, "poll_interval")) cfg->poll_interval = atoi(v);
        else if (!strcmp(k, "batch_limit")) cfg->batch_limit = atoi(v);
        else if (!strcmp(k, "require_sign")) cfg->require_sign = atoi(v);
        else if (!strcmp(k, "sms_at_port")) snprintf(cfg->sms_at_port, MAX_PATH_LEN, "%s", v);
        else if (!strcmp(k, "ss_api_url")) snprintf(cfg->ss_api_url, MAX_URL_LEN, "%s", v);
        else if (!strcmp(k, "ss_api_token_file")) snprintf(cfg->ss_api_token_file, MAX_PATH_LEN, "%s", v);
        else if (!strcmp(k, "delete_after_upload")) cfg->delete_after_upload = atoi(v);
        else if (!strcmp(k, "db_path")) snprintf(cfg->db_path, MAX_PATH_LEN, "%s", v);
        else if (!strcmp(k, "log_file")) snprintf(cfg->log_file, MAX_PATH_LEN, "%s", v);
        else if (!strcmp(k, "log_level")) cfg->log_level = atoi(v);
        else if (!strcmp(k, "sms_charset_ucs2")) cfg->sms_charset_ucs2 = atoi(v);
        else if (!strcmp(k, "ca_file")) snprintf(cfg->ca_file, MAX_PATH_LEN, "%s", v);
        else if (!strcmp(k, "tls_insecure")) cfg->tls_insecure = atoi(v);
    }
    fclose(fp);
    return 0;
}

void config_dump(const config_t *cfg) {
    LOG_I("config: base_url=%s token=%s...%s interval=%ds batch=%d sign=%d delete=%d port=%s tls=%s%s",
          cfg->base_url,
          cfg->api_token[0] ? "****" : "(empty)",
          strlen(cfg->api_token) > 4 ? cfg->api_token + strlen(cfg->api_token) - 4 : "",
          cfg->poll_interval, cfg->batch_limit,
          cfg->require_sign, cfg->delete_after_upload,
          cfg->sms_at_port[0] ? cfg->sms_at_port : "(mock)",
          cfg->tls_insecure ? "insecure" : "verify",
          cfg->ca_file[0] ? cfg->ca_file : "");
}
