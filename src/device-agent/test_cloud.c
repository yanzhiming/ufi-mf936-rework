/* test_cloud.c - 上报决策与重试语义回归（审查修复 #1 验证）
 *
 * 用桩替换 http_request，模拟云端 4xx/业务失败、网络超时、5xx、429、401，
 * 验证：只有 HTTP 2xx 且业务 ok=true 时 upload/report 才返回成功；
 * 重试不吞掉业务拒绝；重复内容不会重复入队。
 * 编译：make test（与 test_selftest 一起），本文件不访问网络。
 */
#include "agent.h"
#include <assert.h>
#include <unistd.h>

/* ---------- 桩：可编程的 http_request ---------- */
/* 场景表：每次调用按顺序消耗一个元素；元素为 NULL 表示网络失败(status=0) */
struct stub_resp {
    long status;
    const char *body;   /* NULL 且 status=0 → 网络失败 */
};
static struct stub_resp g_responses[16];
static int g_resp_n;
static int g_calls;
static int g_last_max_retry_seen;
/* P0-1 回归：require_sign=1 时请求头必须携带秒级 X-Timestamp 与 X-Signature */
static int g_saw_ts_hdr;
static int g_saw_sig_hdr;

int http_request(const char *method, const char *url,
                 const char *const *headers, const char *body,
                 int timeout_sec, http_resp_t *out) {
    (void)method; (void)url; (void)body; (void)timeout_sec;
    memset(out, 0, sizeof *out);
    g_calls++; /* 每次尝试都计数（含响应耗尽后的网络失败） */
    for (int i = 0; headers && headers[i]; i++) {
        if (!strncmp(headers[i], "X-Timestamp: ", 13)) {
            const char *v = headers[i] + 13;
            if (strlen(v) == 10 && strspn(v, "0123456789") == 10) g_saw_ts_hdr = 1;
        }
        if (!strncmp(headers[i], "X-Signature: ", 13) &&
            strlen(headers[i] + 13) == 64) g_saw_sig_hdr = 1;
    }
    if (g_calls > g_resp_n) return -1; /* 桩响应耗尽：视为网络失败 */
    struct stub_resp *r = &g_responses[g_calls - 1];
    out->status = r->status;
    if (r->body) {
        out->body = strdup(r->body);
        out->body_len = strlen(r->body);
    }
    return r->status > 0 ? 0 : -1;
}

void http_global_init(void) {}
void http_set_tls_config(const config_t *cfg) { (void)cfg; }

/* 桩：sleep 立即返回，g_stop=0 保持重试循环运行 */
volatile sig_atomic_t g_stop = 0;
void sleep_interruptible(int seconds) { (void)seconds; }
long long now_ms(void) { return 1790000000000LL; }

static void reset(void) {
    memset(g_responses, 0, sizeof g_responses);
    g_resp_n = 0;
    g_calls = 0;
}

static void push(long status, const char *body) {
    g_responses[g_resp_n].status = status;
    g_responses[g_resp_n].body = body;
    g_resp_n++;
}

int main(void) {
    log_init(NULL, LOG_INFO, true);

    config_t cfg;
    memset(&cfg, 0, sizeof cfg);
    snprintf(cfg.api_token, sizeof cfg.api_token, "0123456789abcdef0123456789abcdef");
    snprintf(cfg.base_url, sizeof cfg.base_url, "https://cloud.example");
    assert(cloud_init(&cfg) == 0);

    sms_msg_t m = {0};
    snprintf(m.number, sizeof m.number, "10086");
    snprintf(m.content, sizeof m.content, "验证码 9527");
    m.timestamp = 1790000001000LL;
    bool pf = false; /* P1-6：PERMFAIL（4xx 业务拒绝）出参 */

    /* 1. HTTP 400 + ok=false：业务拒绝 → 上报失败，绝不确认；PERMFAIL=true */
    reset();
    push(400, "{\"ok\":false,\"error\":{\"code\":\"BAD\",\"message\":\"no\"}}");
    assert(cloud_upload_message(&m, NULL, &pf) != 0);
    assert(pf == true);
    assert(g_calls == 1); /* 4xx 业务失败不重试 */

    /* 2. HTTP 200 + ok=false：同样不得确认（业务拒绝 → PERMFAIL） */
    reset();
    push(200, "{\"ok\":false}");
    assert(cloud_upload_message(&m, NULL, &pf) != 0);
    assert(pf == true);
    assert(g_calls == 1);

    /* 3. HTTP 200 + 响应不可解析：不得确认（暂时性异常 → PERMFAIL=false） */
    reset();
    push(200, "<html>gateway junk</html>");
    assert(cloud_upload_message(&m, NULL, &pf) != 0);
    assert(pf == false);
    assert(g_calls == 4); /* 1 次解析失败 + 3 次重试，耗尽仍失败 */

    /* 4. 网络失败 → 重试 → 成功：最终成功（恢复路径） */
    reset();
    push(0, NULL);                                     /* 网络超时 */
    push(200, "{\"ok\":true,\"data\":{\"duplicate\":false}}");
    bool dup = true;
    assert(cloud_upload_message(&m, &dup, &pf) == 0);
    assert(pf == false);
    assert(dup == false);
    assert(g_calls == 2);

    /* 5. 5xx/429 → 重试；持续 5xx → 失败（可重试失败，非 PERMFAIL） */
    reset();
    push(500, NULL); push(500, NULL); push(500, NULL); push(500, NULL);
    assert(cloud_upload_message(&m, NULL, &pf) != 0);
    assert(pf == false);
    reset();
    push(429, "{\"ok\":false}"); push(200, "{\"ok\":true}");
    assert(cloud_upload_message(&m, NULL, &pf) == 0);

    /* 6. 401：立即失败不重试（令牌问题需人工处理，不入死信） */
    reset();
    push(401, "{\"ok\":false}");
    assert(cloud_upload_message(&m, NULL, &pf) != 0);
    assert(pf == false);
    assert(g_calls == 1);

    /* 7. 成功 + duplicate 标记透传 */
    reset();
    push(200, "{\"ok\":true,\"data\":{\"duplicate\":true}}");
    dup = false;
    assert(cloud_upload_message(&m, &dup, &pf) == 0);
    assert(dup == true);

    /* 8. 回报结果：同样的成功判定 */
    reset();
    push(400, "{\"ok\":false}");
    assert(cloud_report_result("cmd_x", true, NULL) != 0);
    reset();
    push(200, "{\"ok\":true}");
    assert(cloud_report_result("cmd_x", false, "SEND_ERROR: rc=1") == 0);

    /* 9. 认领指令：业务失败/网络失败 → -1 */
    reset();
    push(500, NULL); push(500, NULL); push(500, NULL); push(500, NULL);
    cloud_cmd_t cmds[4];
    assert(cloud_fetch_commands(cmds, 4) == -1);
    reset();
    push(200, "{\"ok\":true,\"data\":{\"items\":[{\"id\":\"c1\",\"number\":\"10010\","
              "\"content\":\"hi\",\"simSlot\":0}]}}");
    assert(cloud_fetch_commands(cmds, 4) == 1);
    assert(!strcmp(cmds[0].id, "c1") && !strcmp(cmds[0].content, "hi"));

    /* 10. P1-5：content 超过本地容量（1023B）→ 不截断执行，
     *     跳过该条并回报 {"success":false,"error":"CONTENT_TOO_LONG"} */
    {
        char content[1200];
        memset(content, 'A', sizeof content - 1);
        content[sizeof content - 1] = 0; /* 1199 字节 > 1023 */
        char long_resp[2800];
        snprintf(long_resp, sizeof long_resp,
                 "{\"ok\":true,\"data\":{\"items\":[{\"id\":\"c9\",\"number\":\"10010\","
                 "\"content\":\"%s\",\"simSlot\":0}]}}", content);
        reset();
        push(200, long_resp);
        push(200, "{\"ok\":true}"); /* CONTENT_TOO_LONG 回报的响应 */
        assert(cloud_fetch_commands(cmds, 4) == 0); /* 超长条目不进入执行列表 */
        assert(g_calls == 2);                       /* 认领 1 次 + 回报 1 次 */
    }

    /* 11. P0-1 回归：require_sign=1 时请求必须携带秒级 X-Timestamp 与 X-Signature
     *     （审查遗漏的第四根因：此前 add_sign_header 从不发送 X-Timestamp） */
    {
        config_t cfg2;
        memcpy(&cfg2, &cfg, sizeof cfg2);
        cfg2.require_sign = 1;
        assert(cloud_init(&cfg2) == 0);
        reset();
        push(200, "{\"ok\":true,\"data\":{\"duplicate\":false}}");
        assert(cloud_upload_message(&m, NULL, &pf) == 0);
        assert(g_saw_ts_hdr == 1);  /* 秒级 10 位数字 */
        assert(g_saw_sig_hdr == 1); /* 64 位十六进制 */
        assert(cloud_init(&cfg) == 0); /* 恢复非签名配置 */
    }

    (void)g_last_max_retry_seen;
    printf("=== CLOUD VERDICT TESTS PASSED ===\n");
    return 0;
}
