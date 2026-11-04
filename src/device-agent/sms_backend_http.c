/* sms_backend_http.c - ss-api HTTP 短信后端 + 双后端调度
 *
 * 架构（docs/device.md）：
 *   ss-api（:8080）是 AT 口（本固件为 /dev/rpm1，无 ttyAT0）唯一 owner；agent 通过
 *   GET  /api/sms/list?stat=all   列读（仅 stat 为 REC* 的条目按收件处理，#5）
 *   POST /api/sms/send            发送（超时=结果未知，#10）
 *   POST /api/sms/delete          删除（携带号码+正文供服务端身份校验，#17）
 *   认证：Authorization: Bearer <64hex 控制令牌>，令牌从
 *   ss_api_token_file 读取（与 ss-api 的 api.token 同一文件）。
 *
 * 安全点设计：删除仍由 agent 在云端 HTTP+业务 ok 均成功之后调用——
 * 只是把 AT+CMGD 换成了 HTTP 调用，且必须通过服务端身份一致性检查。
 *
 * 超时（#10）：ss-api 的发送阶段最长约 50s（提示符 5s + 模块确认 45s），
 * 本后端发送请求的总预算 70s；接收超时按剩余预算计算，不再用固定 10s
 * ——基带 10s 后确认时 agent 不会误报失败，也就不会重复发送。
 *
 * 调度：cfg->ss_api_url 非空 → HTTP 后端；否则回退 AT 直连（sms_at_*）。
 */
#include "agent.h"
#include <ctype.h>
#include <unistd.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>

static bool g_http = false;
static char g_base[MAX_URL_LEN];   /* http://192.168.0.1:8080 */
static char g_tok[80];     /* 64hex 控制令牌 */

/* 各操作总预算（毫秒）。发送必须覆盖 ss-api 端到端时限并留余量（#10） */
#define HTTP_TIMEOUT_LIST_MS   (20 * 1000)
#define HTTP_TIMEOUT_DELETE_MS (20 * 1000)
#define HTTP_TIMEOUT_SEND_MS   (70 * 1000)

/* ---------- 极简 HTTP/1.1 客户端（仅本机明文，带总预算） ---------- */
static int http_call(const char *method, const char *path,
                     const char *body, char *resp, size_t resp_cap,
                     int timeout_ms) {
    /* 解析 http://host:port（仅支持本机 IP 直连） */
    char host[128] = "192.168.0.1";
    int port = 8080;
    const char *p = g_base;
    if (!strncmp(p, "http://", 7)) p += 7;
    if (*p == '[') { /* 不支持 IPv6 字面量，本机场景足够 */
        return -1;
    }
    const char *colon = strchr(p, ':');
    if (colon) {
        size_t hl = (size_t)(colon - p);
        if (hl >= sizeof host) return -1;
        memcpy(host, p, hl); host[hl] = 0;
        port = atoi(colon + 1);
    } else {
        const char *slash = strchr(p, '/');
        size_t hl = slash ? (size_t)(slash - p) : strlen(p);
        if (hl && hl < sizeof host) { memcpy(host, p, hl); host[hl] = 0; }
    }

    long long start_ms = now_ms();
    long budget = timeout_ms;

    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    if (inet_pton(AF_INET, host, &a.sin_addr) != 1) { close(s); return -1; }
    /* 非阻塞 connect + 剩余预算轮询 */
    int flags = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, flags | O_NONBLOCK);
    int rc = connect(s, (struct sockaddr *)&a, sizeof a);
    if (rc != 0 && errno == EINPROGRESS) {
        struct pollfd pf = { s, POLLOUT, 0 };
        rc = poll(&pf, 1, (int)budget);
        if (rc <= 0) { close(s); return -2; } /* 连接超时 */
        int err = 0; socklen_t el = sizeof err;
        getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &el);
        if (err != 0) { close(s); return -2; }
    } else if (rc != 0) {
        close(s);
        return -2; /* 立即拒绝：服务未启动，消息未提交 */
    }
    fcntl(s, F_SETFL, flags);
    long elapsed = (long)(now_ms() - start_ms);
    budget -= elapsed > 0 ? elapsed : 0;
    if (budget <= 0) { close(s); return -1; }
    struct timeval t = { budget / 1000, (budget % 1000) * 1000 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t);

    char req[1024];
    int n = snprintf(req, sizeof req,
        "%s %s HTTP/1.1\r\nHost: %s:%d\r\nAuthorization: Bearer %s\r\n"
        "Content-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
        method, path, host, port, g_tok, body ? strlen(body) : 0);
    if (n <= 0 || (size_t)n >= sizeof req ||
        write(s, req, (size_t)n) != (ssize_t)n ||
        (body && *body && write(s, body, strlen(body)) != (ssize_t)strlen(body))) {
        close(s);
        return -1;
    }

    /* 读完整响应（受剩余预算约束；超时退出而非无限重试） */
    static char raw[32768];
    size_t used = 0;
    for (;;) {
        long left = budget - (long)(now_ms() - start_ms);
        if (left <= 0 || used >= sizeof raw - 1) break;
        ssize_t k = read(s, raw + used, sizeof raw - 1 - used);
        if (k < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                long left2 = budget - (long)(now_ms() - start_ms);
                if (left2 > 0) continue; /* 预算未耗尽时继续等 */
            }
            break;
        }
        if (k == 0) break;
        used += (size_t)k;
    }
    close(s);
    raw[used] = 0;
    /* 取 body */
    char *b = strstr(raw, "\r\n\r\n");
    if (!b) return -1;
    b += 4;
    snprintf(resp, resp_cap, "%s", b);
    /* 状态码：2xx=0；4xx/5xx=1（HTTP 层拒绝）；其余=-1 */
    if (strncmp(raw, "HTTP/1.", 7)) return -1;
    int code = atoi(raw + 9);
    if (code >= 200 && code < 300) return 0;
    return 1;
}

/* ---------- 调度器 ---------- */
int sms_init(const config_t *cfg) {
    g_tok[0] = 0;
    if (cfg->ss_api_url[0]) {
        /* 读控制令牌文件（0600，与 ss-api 共用） */
        const char *tf = cfg->ss_api_token_file[0]
            ? cfg->ss_api_token_file : "/mnt/userdata/proxy/api.token";
        FILE *f = fopen(tf, "r");
        if (!f) {
            LOG_E("sms_backend: 无法读取 ss-api 令牌 %s", tf);
            return -1;
        }
        char line[128];
        if (!fgets(line, sizeof line, f)) { fclose(f); return -1; }
        fclose(f);
        line[strcspn(line, "\r\n")] = 0;
        if (strlen(line) != 64) {
            LOG_E("sms_backend: ss-api 令牌长度异常 (%zu)", strlen(line));
            return -1;
        }
        snprintf(g_tok, sizeof g_tok, "%s", line);
        snprintf(g_base, sizeof g_base, "%s", cfg->ss_api_url);
        g_http = true;
        LOG_I("sms_backend: HTTP 模式 → %s", g_base);
        return 0;
    }
    g_http = false;
    return sms_at_init(cfg);
}

void sms_close(void) {
    if (g_http) { g_http = false; return; }
    sms_at_close();
}

/* 仅明确的收件状态可作为收件上报/删除（#5）；STO*（已发/草稿）一律跳过 */
static bool inbox_stat(const char *stat) {
    return !strcmp(stat, "REC UNREAD") || !strcmp(stat, "REC READ");
}

int sms_poll_inbox(sms_msg_t *out, int *device_index, int max) {
    if (!g_http) return sms_at_poll_inbox(out, device_index, max);
    static char resp[32768];
    int http_rc = http_call("GET", "/api/sms/list?stat=all", NULL, resp, sizeof resp,
                            HTTP_TIMEOUT_LIST_MS);
    if (http_rc != 0) {
        /* The local ss-api returns a useful JSON error for AT/CMS failures.
         * Preserve that reason in the agent log instead of hiding it as a
         * generic transport failure. Log only the error field, never SMS data. */
        jval_t *errj = json_parse(resp, strlen(resp));
        const char *reason = json_get_str(errj, "error", "HTTP request failed");
        LOG_W("sms_backend: /api/sms/list 失败 (rc=%d): %.96s", http_rc, reason);
        json_free(errj);
        return -1;
    }
    jval_t *j = json_parse(resp, strlen(resp));
    if (!j || !json_get_bool(j, "ok", false)) {
        LOG_W("sms_backend: list 返回异常 %.80s", resp);
        json_free(j);
        return -1;
    }
    jval_t *msgs = json_obj_get(j, "messages");
    int count = 0;
    if (msgs && msgs->type == J_ARR) {
        for (int i = 0; i < msgs->n_items && count < max; i++) {
            jval_t *m = msgs->items[i];
            const char *stat = json_get_str(m, "stat", "");
            if (!inbox_stat(stat)) {
                LOG_D("sms_backend: 跳过非收件条目 index=%d stat=%s",
                      (int)json_get_num(m, "index", -1), stat);
                continue; /* 已发/草稿等绝不作为收件（#5） */
            }
            sms_msg_t *o = &out[count];
            memset(o, 0, sizeof *o);
            const char *addr = json_get_str(m, "addr", "");
            const char *text = json_get_str(m, "text", "");
            const char *date = json_get_str(m, "date", "");
            if (!addr[0] || !text[0]) continue; /* 空内容跳过（与 AT 版语义一致） */
            snprintf(o->number, sizeof o->number, "%s", addr);
            snprintf(o->number_raw, sizeof o->number_raw, "%s", addr);
            snprintf(o->content, sizeof o->content, "%s", text);
            /* P1-3：timestamp 用 SCTS（真实到达时间），不再用本机 now_ms() */
            o->timestamp = parse_scts_ms(date);
            if (o->timestamp < 0) {
                LOG_W("sms_backend: SCTS 解析失败（%.40s），回退当前时间", date);
                o->timestamp = now_ms();
            }
            o->sim_slot = 0;
            device_index[count] = (int)json_get_num(m, "index", -1);
            count++;
        }
    }
    json_free(j);
    return count;
}

/* 本地后台发送的短信保存在 ss-api outbox。只上传尚未确认的记录；云端按
 * number/direction/timestamp/content 去重，因此上传成功但 ack 丢失可安全重试。 */
int sms_poll_outbox(sms_msg_t *out, char ids[][64], int max) {
    if (!g_http || max <= 0) return 0;
    static char resp[32768];
    if (http_call("GET", "/api/sms/outbox?pending=1", NULL, resp, sizeof resp,
                  HTTP_TIMEOUT_LIST_MS) != 0) return -1;
    jval_t *j = json_parse(resp, strlen(resp));
    if (!j || !json_get_bool(j, "ok", false)) { json_free(j); return -1; }
    jval_t *msgs = json_obj_get(j, "messages");
    int count = 0;
    if (msgs && msgs->type == J_ARR) for (int i=0; i<msgs->n_items && count<max; i++) {
        jval_t *m=msgs->items[i];
        const char *id=json_get_str(m,"id","");
        const char *number=json_get_str(m,"number","");
        const char *content=json_get_str(m,"text","");
        if (!id[0] || !number[0] || !content[0] || strlen(id)>=64 ||
            strlen(number)>=sizeof out[count].number ||
            strlen(content)>=sizeof out[count].content) continue;
        memset(&out[count],0,sizeof out[count]);
        snprintf(ids[count],64,"%s",id);
        snprintf(out[count].number,sizeof out[count].number,"%s",number);
        snprintf(out[count].number_raw,sizeof out[count].number_raw,"%s",number);
        snprintf(out[count].content,sizeof out[count].content,"%s",content);
        out[count].timestamp=(long long)json_get_num(m,"timestamp",0);
        out[count].sim_slot=(int)json_get_num(m,"simSlot",0);
        count++;
    }
    json_free(j);
    return count;
}

int sms_ack_outbox(const char *id) {
    if (!g_http || !id || !*id || strlen(id)>=64) return -1;
    char body[96],resp[1024];
    if (snprintf(body,sizeof body,"{\"id\":\"%s\"}",id)>=(int)sizeof body) return -1;
    if (http_call("POST","/api/sms/outbox",body,resp,sizeof resp,HTTP_TIMEOUT_DELETE_MS)!=0) return -1;
    jval_t *j=json_parse(resp,strlen(resp));
    int ok=json_get_bool(j,"ok",false);
    json_free(j);
    return ok?0:-1;
}

int sms_poll_cloud_deletes(char ids[][64], int max) {
    if (!g_http || max <= 0) return 0;
    static char resp[8192];
    if (http_call("GET", "/api/cloud-deletes", NULL, resp, sizeof resp, HTTP_TIMEOUT_LIST_MS) != 0) return -1;
    jval_t *j=json_parse(resp,strlen(resp));
    if (!j || !json_get_bool(j,"ok",false)) { json_free(j); return -1; }
    jval_t *arr=json_obj_get(j,"ids"); int count=0;
    if (arr && arr->type==J_ARR) for(int i=0;i<arr->n_items&&count<max;i++) {
        if (arr->items[i]->type!=J_STR) continue;
        const char *id=arr->items[i]->str;
        if (!id[0] || strlen(id)>=64) continue;
        int valid=1;for(const char *p=id;*p;p++)if(!(isalnum((unsigned char)*p)||*p=='_'||*p=='-')){valid=0;break;}
        if(valid)snprintf(ids[count++],64,"%s",id);
    }
    json_free(j);return count;
}

int sms_ack_cloud_delete(const char *id) {
    if (!g_http || !id || !*id || strlen(id)>=64) return -1;
    for(const char *p=id;*p;p++)if(!(isalnum((unsigned char)*p)||*p=='_'||*p=='-'))return -1;
    char body[96],resp[1024];
    if(snprintf(body,sizeof body,"{\"id\":\"%s\"}",id)>=(int)sizeof body)return -1;
    if(http_call("POST","/api/cloud-deletes",body,resp,sizeof resp,HTTP_TIMEOUT_DELETE_MS)!=0)return -1;
    jval_t *j=json_parse(resp,strlen(resp));int ok=json_get_bool(j,"ok",false);json_free(j);return ok?0:-1;
}

int sms_send(const char *number, const char *content, int sim_slot) {
    if (!g_http) return sms_at_send(number, content, sim_slot);
    (void)sim_slot;
    char *jn = json_escape(number);
    char *jt = json_escape(content);
    if (!jn || !jt) { free(jn); free(jt); return SMS_SEND_FAIL; }
    static char body[8192];
    static char resp[2048];
    snprintf(body, sizeof body, "{\"number\":%s,\"text\":%s}", jn, jt);
    free(jn); free(jt);
    int rc = http_call("POST", "/api/sms/send", body, resp, sizeof resp,
                       HTTP_TIMEOUT_SEND_MS);
    bool ok = false;
    if (rc == 0) {
        jval_t *j = json_parse(resp, strlen(resp));
        ok = json_get_bool(j, "ok", false); /* 业务 ok 与 HTTP 状态都成功才算（#16） */
        json_free(j);
    }
    if (ok) return SMS_SEND_OK;
    /* 网络级失败（-1）可能发生在提交之后：结果未知；
     * 连接被拒（-2）说明 ss-api 不可达：消息从未提交，确定失败。 */
    if (rc == -2) {
        LOG_E("sms_backend: 发送失败（服务不可达）%.80s", resp);
        return SMS_SEND_FAIL;
    }
    if (rc == 1) {
        LOG_E("sms_backend: 发送被拒绝 %.80s", resp);
        return SMS_SEND_FAIL;
    }
    LOG_E("sms_backend: 发送结果未知（超时/IO），不自动重发 %.80s", resp);
    return SMS_SEND_UNKNOWN;
}

int sms_delete(int device_index, const char *number, const char *text) {
    if (!g_http) return sms_at_delete(device_index, number, text);
    if (device_index < 0) return -1;
    static char body[8192];
    static char resp[1024];
    char *jn = json_escape(number ? number : "");
    char *jt = json_escape(text ? text : "");
    if (!jn || !jt) { free(jn); free(jt); return -1; }
    snprintf(body, sizeof body,
             "{\"index\":%d,\"addr\":%s,\"text\":%s}", device_index, jn, jt);
    free(jn); free(jt);
    int rc = http_call("POST", "/api/sms/delete", body, resp, sizeof resp,
                       HTTP_TIMEOUT_DELETE_MS);
    bool ok = false;
    if (rc == 0) {
        jval_t *j = json_parse(resp, strlen(resp));
        ok = json_get_bool(j, "ok", false); /* 删除失败不再被当成成功（#16） */
        json_free(j);
    }
    if (!ok) {
        LOG_W("sms_backend: 删除 idx=%d 失败或身份不匹配 %.60s", device_index, resp);
        return -1;
    }
    return 0;
}
