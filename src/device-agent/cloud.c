/* cloud.c - MF936 Cloud API 封装（含签名、重试）
 *
 * 成功判定（审查修复 #1）：只有 HTTP 2xx 且业务 ok=true 才返回成功；
 * 4xx/ok=false/解析失败为"永久失败"（不重试也不删除本地记录）；
 * 网络错误、超时、5xx、429 为"可重试失败"。401 单独区分以便告警换令牌。
 */
#include "agent.h"
#include <ctype.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

static config_t g_cfg;
static char g_token_hdr[192];
static bool g_inited = false;
static long long g_next_messages_sync_ms;

int cloud_init(const config_t *cfg) {
    http_global_init();
    http_set_tls_config(cfg);
    g_cfg = *cfg;
    snprintf(g_token_hdr, sizeof g_token_hdr, "X-Api-Token: %s", cfg->api_token);
    g_inited = true;
    return 0;
}

void cloud_close(void) {}

/* ---- 签名（可选） ---- */
static void add_sign_header(const char *method, const char *path_query,
                            const char *body, const char *const **hdrs,
                            char *sig_buf, size_t sig_cap) {
    /* METHOD\nPATH+QUERY\nTIMESTAMP\nBODY
     * P0-1：时间戳用秒级（与云端 ±300s 窗口比较一致）；密钥 = 设备令牌。
     * 修复：X-Timestamp 必须随请求头发送（此前只发 X-Signature，
     * 云端读不到时间戳必返 403，REQUIRE_SIGN=1 下设备完全不可用）。 */
    long long ts = now_ms() / 1000;
    char *raw = NULL;
    char body_empty[1] = "";
    if (asprintf(&raw, "%s\n%s\n%lld\n%s", method, path_query, ts,
                 body ? body : body_empty) < 0) return;
    char mac[65];
    hmac_sha256_hex(g_cfg.api_token, strlen(g_cfg.api_token),
                    (const unsigned char *)raw, strlen(raw), mac);
    free(raw);
    static char ts_hdr[48];
    snprintf(ts_hdr, sizeof ts_hdr, "X-Timestamp: %lld", ts);
    snprintf(sig_buf, sig_cap, "X-Signature: %s", mac);
    /* 通过静态扩展数组传递：调用方最多 4 个头 */
    static const char *ext[6] = {0};
    int n = 0;
    for (int i = 0; hdrs && (*hdrs)[i] && n < 3; i++) ext[n++] = (*hdrs)[i];
    ext[n++] = ts_hdr;
    ext[n++] = sig_buf;
    ext[n] = NULL;
    *hdrs = ext;
}

/* ---- 请求结果分类 ---- */
#define CLOUD_OK       0  /* HTTP 2xx 且 ok=true */
#define CLOUD_PERMFAIL 1  /* 4xx / ok=false / 响应不可解析：不重试、不确认 */
#define CLOUD_RETRY    2  /* 网络错误、超时、5xx、429：可重试 */
#define CLOUD_AUTH     3  /* 401：令牌无效，需人工处理 */

/* 对一次响应做业务判定；j 为已解析响应（可为 NULL）。纯函数，便于回归测试 */
int cloud_verdict(long status, const jval_t *j) {
    if (status == 401) return CLOUD_AUTH;
    if (status == 429 || status >= 500 || status == 0) return CLOUD_RETRY;
    if (status < 200 || status >= 300) return CLOUD_PERMFAIL;
    if (!j) return CLOUD_PERMFAIL; /* 2xx 但无 JSON：不能确认成功 */
    if (!json_get_bool(j, "ok", false)) return CLOUD_PERMFAIL;
    return CLOUD_OK;
}

/* ---- 统一请求 + 指数退避重试 ----
 * out_class（可空）：返回失败时带出最终判定（CLOUD_PERMFAIL=4xx/业务拒绝，
 * CLOUD_RETRY=网络/5xx/429/重试耗尽，CLOUD_AUTH=401），供调用方区分死信条件。 */
static int request_retry(const char *method, const char *path_query,
                         const char *body, int max_retry,
                         jval_t **out_json, long *out_status, int *out_class) {
    if (out_class) *out_class = CLOUD_RETRY;
    if (!g_inited) return -1;
    char url[MAX_URL_LEN + 128];
    snprintf(url, sizeof url, "%s%s", g_cfg.base_url, path_query);

    const char *base_hdrs[4] = { "Content-Type: application/json", g_token_hdr, NULL, NULL };
    const char *const *hdrs = base_hdrs;
    char sig_buf[128];
    if (g_cfg.require_sign)
        add_sign_header(method, path_query, body, &hdrs, sig_buf, sizeof sig_buf);

    int wait = 5;
    for (int attempt = 0; attempt <= max_retry; attempt++) {
        http_resp_t resp;
        memset(&resp, 0, sizeof resp);
        if (attempt > 0) {
            LOG_W("retry #%d %s%s in %ds", attempt, g_cfg.base_url, path_query, wait);
            sleep_interruptible(wait);
            if (g_stop) return -1;
            wait = (wait == 5) ? 15 : 60;
        }
        if (http_request(method, url, hdrs, body, 30, &resp) != 0) {
            free(resp.body);
            if (out_status) *out_status = 0;
            continue; /* 网络失败 → 重试 */
        }
        if (out_status) *out_status = resp.status;
        jval_t *j = json_parse(resp.body ? resp.body : "", resp.body_len);
        free(resp.body);
        if (!j && resp.status >= 200 && resp.status < 300 && resp.body_len > 0) {
            LOG_E("响应 JSON 解析失败 %s（不得确认成功）", path_query);
            continue; /* 视为暂时性异常重试；重试耗尽即失败，绝不确认 */
        }
        int v = cloud_verdict(resp.status, j);
        switch (v) {
        case CLOUD_OK:
            if (out_class) *out_class = CLOUD_OK;
            if (out_json) *out_json = j; else json_free(j);
            return 0;
        case CLOUD_RETRY:
            json_free(j);
            continue;
        case CLOUD_AUTH:
            LOG_E("UNAUTHORIZED：令牌无效/过期，暂停轮询，请更新 api_token");
            if (out_class) *out_class = CLOUD_AUTH;
            json_free(j);
            return -1;
        default: {
            jval_t *err = j ? json_obj_get(j, "error") : NULL;
            LOG_E("API 业务拒绝 %s: status=%ld code=%s msg=%s（本地记录保留）",
                  path_query, resp.status,
                  err ? json_get_str(err, "code", "?") : "?",
                  err ? json_get_str(err, "message", "?") : "?");
            if (out_class) *out_class = CLOUD_PERMFAIL;
            json_free(j);
            return -1;
        }
        }
    }
    return -1;
}

/* ---- 通用上报（direction 可指定） ---- */
static int upload_internal(const sms_msg_t *m, const char *direction,
                           bool *duplicate, bool *permfail) {
    if (duplicate) *duplicate = false;
    if (permfail) *permfail = false;
    char *n = json_escape(m->number);
    char *nr = json_escape(m->number_raw[0] ? m->number_raw : m->number);
    char *c = json_escape(m->content);
    if (!n || !nr || !c) { free(n); free(nr); free(c); return -1; }
    char *body = NULL;
    if (asprintf(&body,
        "{\"number\":%s,\"numberRaw\":%s,\"content\":%s,"
        "\"direction\":\"%s\",\"timestamp\":%lld,\"simSlot\":%d,\"read\":true}",
        n, nr, c, direction, m->timestamp, m->sim_slot) < 0) {
        free(n); free(nr); free(c);
        return -1;
    }
    free(n); free(nr); free(c);
    jval_t *j = NULL;
    int cls = CLOUD_RETRY;
    int rc = request_retry("POST", "/api/messages", body, 3, &j, NULL, &cls);
    free(body);
    if (rc != 0 || !j) {
        /* P1-6：PERMFAIL（4xx 业务拒绝，如 normalizePhone 拒绝的非法号码）
         * 带出给调用方做死信判定；网络/5xx/401 不算。 */
        if (permfail) *permfail = (cls == CLOUD_PERMFAIL);
        return -1; /* 任何非 2xx+ok=true 的结果都不算上报成功 */
    }
    jval_t *data = json_obj_get(j, "data");
    if (duplicate && data)
        *duplicate = json_get_bool(data, "duplicate", false);
    json_free(j);
    return 0;
}

/* ---- 上报短信（收件 direction=in） ---- */
int cloud_upload_message(const sms_msg_t *m, bool *duplicate, bool *permfail) {
    int rc = upload_internal(m, "in", duplicate, permfail);
    if (rc == 0)
        LOG_I("上报短信成功 number=%s ts=%lld", m->number, m->timestamp);
    return rc;
}

/* ---- 上报发出的短信（direction=out，指令执行后调用） ---- */
int cloud_upload_out(const sms_msg_t *m) {
    return upload_internal(m, "out", NULL, NULL);
}

int cloud_delete_message(const char *id) {
    if (!id || !*id || strlen(id) >= 64) return -1;
    for (const char *p=id; *p; ++p) if (!(isalnum((unsigned char)*p) || *p=='_' || *p=='-')) return -1;
    char path[160];
    if (snprintf(path, sizeof path, "/api/messages/%s", id) >= (int)sizeof path) return -1;
    long status = 0;
    int cls = CLOUD_RETRY;
    int rc = request_retry("DELETE", path, NULL, 1, NULL, &status, &cls);
    if (rc == 0 || status == 404) return 0; /* idempotent retry after cloud delete */
    return -1;
}

/* 给设备本地后台提供同一设备令牌可见的云端短信快照。令牌只留在 agent
 * 进程和配置文件中，不下发到浏览器；缓存通过 ss-api 的本地受认证接口读取。 */
int cloud_refresh_messages_cache(void) {
    if (!g_inited) return -1;
    long long now = now_ms();
    if (g_next_messages_sync_ms && now < g_next_messages_sync_ms) return 0;
    g_next_messages_sync_ms = now + 60000;

    const char *path = "/api/messages?page=1&pageSize=100";
    char url[MAX_URL_LEN + 128], sig_buf[128];
    const char *base_hdrs[4] = { "Accept: application/json", g_token_hdr, NULL, NULL };
    const char *const *hdrs = base_hdrs;
    if (g_cfg.require_sign) add_sign_header("GET", path, NULL, &hdrs, sig_buf, sizeof sig_buf);
    if (snprintf(url, sizeof url, "%s%s", g_cfg.base_url, path) >= (int)sizeof url)
        return -1;

    http_resp_t resp;
    memset(&resp, 0, sizeof resp);
    if (http_request("GET", url, hdrs, NULL, 30, &resp) != 0) {
        free(resp.body);
        LOG_W("云端短信快照拉取失败（网络错误），保留旧快照");
        return -1;
    }
    jval_t *j = json_parse(resp.body ? resp.body : "", resp.body_len);
    jval_t *data = j ? json_obj_get(j, "data") : NULL;
    jval_t *items = data ? json_obj_get(data, "items") : NULL;
    if (cloud_verdict(resp.status, j) != CLOUD_OK || !items || items->type != J_ARR ||
        !resp.body || resp.body_len == 0 || resp.body_len > MAX_BODY_LEN) {
        LOG_W("云端短信快照返回异常（HTTP %ld），保留旧快照", resp.status);
        json_free(j);
        free(resp.body);
        return -1;
    }

    char cache[MAX_PATH_LEN], temp[MAX_PATH_LEN];
    if (snprintf(cache, sizeof cache, "%s/cloud_messages.json", g_cfg.db_path) >= (int)sizeof cache ||
        snprintf(temp, sizeof temp, "%s.tmp", cache) >= (int)sizeof temp) {
        json_free(j); free(resp.body); return -1;
    }
    int fd = open(temp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) {
        LOG_W("无法创建云端短信缓存（errno=%d）", errno);
        json_free(j); free(resp.body); return -1;
    }
    size_t off = 0;
    int failed = 0;
    while (off < resp.body_len) {
        ssize_t n = write(fd, resp.body + off, resp.body_len - off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { failed = 1; break; }
        off += (size_t)n;
    }
    if (fsync(fd) || fchmod(fd, 0600)) failed = 1;
    if (close(fd)) failed = 1;
    if (failed || rename(temp, cache)) {
        unlink(temp);
        LOG_W("写入云端短信快照失败（errno=%d），保留旧快照", errno);
        json_free(j); free(resp.body); return -1;
    }
    LOG_I("已刷新云端短信快照（%d 条）", items->n_items);
    json_free(j);
    free(resp.body);
    return 0;
}

/* ---- 认领指令 ---- */
int cloud_fetch_commands(cloud_cmd_t *out, int max) {
    char path[128];
    snprintf(path, sizeof path, "/api/commands/pending?limit=%d", max);
    jval_t *j = NULL;
    if (request_retry("GET", path, NULL, 3, &j, NULL, NULL) != 0 || !j) return -1;
    jval_t *data = json_obj_get(j, "data");
    jval_t *items = data ? json_obj_get(data, "items") : NULL;
    int count = 0;
    if (items && items->type == J_ARR) {
        for (int i = 0; i < items->n_items && count < max; i++) {
            jval_t *it = items->items[i];
            cloud_cmd_t *c = &out[count];
            memset(c, 0, sizeof *c);
            snprintf(c->id, sizeof c->id, "%s", json_get_str(it, "id", ""));
            snprintf(c->number, sizeof c->number, "%s", json_get_str(it, "number", ""));
            const char *content = json_get_str(it, "content", "");
            /* P1-5：content 超过本地缓冲容量时不截断执行——直接回报失败并跳过，
             * 截断发送会改变短信语义且无法撤回。 */
            if (strlen(content) > sizeof(c->content) - 1) {
                LOG_E("指令 %s content 超长（>%zu 字节），跳过执行并回报 CONTENT_TOO_LONG",
                      c->id, sizeof(c->content) - 1);
                cloud_report_result(c->id, false, "CONTENT_TOO_LONG");
                continue;
            }
            snprintf(c->content, sizeof c->content, "%s", content);
            c->sim_slot = (int)json_get_num(it, "simSlot", 0);
            if (c->id[0] && c->number[0]) count++;
        }
    }
    json_free(j);
    return count;
}

/* ---- 回报结果 ---- */
int cloud_report_result(const char *cmd_id, bool success, const char *error) {
    char path[160];
    snprintf(path, sizeof path, "/api/commands/%s/result", cmd_id);
    char *body = json_build_result(success, error);
    if (!body) return -1;
    jval_t *j = NULL;
    int rc = request_retry("POST", path, body, 3, &j, NULL, NULL);
    free(body);
    if (j) json_free(j);
    if (rc == 0) LOG_I("回报指令 %s success=%d", cmd_id, success);
    return rc;
}
