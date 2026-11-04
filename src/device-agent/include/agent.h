/* agent.h - MF936 Cloud Agent 公共类型与各模块接口 */
#ifndef MF936_AGENT_H
#define MF936_AGENT_H

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include <errno.h>
#include <signal.h>
#include <sys/time.h>

#define AGENT_VERSION "1.1.0"
#define MAX_PATH_LEN 512
#define MAX_URL_LEN  1024
#define MAX_BODY_LEN (256 * 1024)

/* sms_send 结果分类：不能把超时当成确定失败 */
#define SMS_SEND_OK      0  /* 模块已确认（+CMGS） */
#define SMS_SEND_FAIL    1  /* 确定失败（明确拒绝，未进入网络发送） */
#define SMS_SEND_UNKNOWN 2  /* 结果未知（超时/中断），禁止自动重发 */

/* ---------- log.c ---------- */
typedef enum { LOG_DEBUG = 0, LOG_INFO, LOG_WARN, LOG_ERROR } log_level_t;
void log_init(const char *file, log_level_t level, bool to_stderr);
void log_close(void);
void log_write(log_level_t lv, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));
#define LOG_D(...) log_write(LOG_DEBUG, __VA_ARGS__)
#define LOG_I(...) log_write(LOG_INFO,  __VA_ARGS__)
#define LOG_W(...) log_write(LOG_WARN,  __VA_ARGS__)
#define LOG_E(...) log_write(LOG_ERROR, __VA_ARGS__)

/* ---------- config.c ---------- */
typedef struct {
    char base_url[MAX_URL_LEN];
    char api_token[128];
    int  poll_interval;      /* 秒，默认 30 */
    int  batch_limit;        /* 指令单次认领条数，默认 5 */
    int  sync_page_size;     /* 保留字段，当前不使用 */
    int  require_sign;       /* 0/1 */
    char sms_at_port[MAX_PATH_LEN];
    int  delete_after_upload;/* 0/1，默认 1 */
    char ss_api_url[MAX_URL_LEN];      /* 非空=走 ss-api HTTP 短信后端（推荐） */
    char ss_api_token_file[MAX_PATH_LEN]; /* ss-api 控制令牌文件（64hex，0600） */
    char db_path[MAX_PATH_LEN];
    char log_file[MAX_PATH_LEN];
    int  log_level;
    int  sms_charset_ucs2;   /* AT 口字符集：0=UTF-8/GSM, 1=UCS2(中文常见) */
    char ca_file[MAX_PATH_LEN]; /* TLS CA 证书链 PEM；空=使用默认系统路径 */
    int  tls_insecure;       /* 0/1：1=跳过证书与主机名校验（仅限隔离调试，会告警） */
} config_t;

int  config_load(config_t *cfg, const char *path);
void config_dump(const config_t *cfg);

/* ---------- json.c（精简 JSON：解析 + 构建） ---------- */
typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } jtype_t;
typedef struct jval jval_t;
struct jval {
    jtype_t type;
    bool b;
    double num;
    char *str;
    /* 数组/对象成员 */
    jval_t **items;      int n_items;
    char  **keys;        /* 仅 J_OBJ */
};
jval_t *json_parse(const char *s, size_t len);
void    json_free(jval_t *v);
jval_t *json_obj_get(const jval_t *obj, const char *key);
const char *json_get_str(const jval_t *obj, const char *key, const char *dflt);
double  json_get_num(const jval_t *obj, const char *key, double dflt);
bool    json_get_bool(const jval_t *obj, const char *key, bool dflt);

/* 构建器：返回 malloc 的 JSON 字符串，调用方 free */
char *json_escape(const char *s);
char *json_build_upload_msg(const char *number, const char *number_raw,
                            const char *content, long long ts_ms,
                            int sim_slot);
char *json_build_result(bool success, const char *error);

/* ---------- sign.c ---------- */
void hmac_sha256_hex(const char *key, size_t key_len,
                     const unsigned char *data, size_t data_len,
                     char out_hex[65]);

/* ---------- http.c ---------- */
typedef struct {
    long   status;          /* HTTP 状态码，0=网络失败 */
    char  *body;            /* malloc，调用方 free */
    size_t body_len;
} http_resp_t;
void http_global_init(void);
/* 返回 0 成功拿到响应（含 4xx/5xx），-1 网络级失败 */
int  http_request(const char *method, const char *url,
                  const char *const *headers, /* 以 NULL 结尾的 "K: V" 数组 */
                  const char *body, int timeout_sec, http_resp_t *out);
/* 注入 TLS 配置（CA 路径、tls_insecure）；cloud_init 内部调用 */
void http_set_tls_config(const config_t *cfg);

/* ---------- cloud.c ---------- */
typedef struct {
    char id[64];
    char number[64];
    char content[1024];
    int  sim_slot;
} cloud_cmd_t;

typedef struct {
    char   number[64];
    char   number_raw[64];
    char   content[4096];
    long long timestamp;    /* ms */
    int    sim_slot;
} sms_msg_t;

int cloud_init(const config_t *cfg);
void cloud_close(void);
/* 请求结果判定（纯函数，供回归测试）：CLOUD_OK 仅当 HTTP 2xx 且 ok=true */
#define CLOUD_OK       0
#define CLOUD_PERMFAIL 1
#define CLOUD_RETRY    2
#define CLOUD_AUTH     3
int cloud_verdict(long status, const jval_t *j);
/* 上报短信：0=HTTP 成功且业务 ok=true（含 duplicate），非 0=失败（记录必须保留）。
 * permfail（可空）带出失败类型：true=4xx/业务拒绝（永久失败，P1-6 死信判定用），
 * false=网络/5xx/429/401 等可重试或人工处理失败。 */
int cloud_upload_message(const sms_msg_t *m, bool *duplicate, bool *permfail);
/* 上报发出的短信（direction=out）：0=成功 */
int cloud_upload_out(const sms_msg_t *m);
int cloud_delete_message(const char *id);
/* 拉取该设备令牌可见的云端短信列表并原子缓存到 db_path/cloud_messages.json。
 * 0=本轮无需更新或成功；-1=同步失败（保留上次快照）。 */
int cloud_refresh_messages_cache(void);
/* 认领指令：返回条数（>=0），-1=错误 */
int cloud_fetch_commands(cloud_cmd_t *out, int max);
/* 回报结果：0=HTTP 成功且业务 ok=true，非 0=失败（需持久补报） */
int cloud_report_result(const char *cmd_id, bool success, const char *error);

/* ---------- store.c（JSON 文件 + flock，权限 0600/0700） ---------- */
/* 指令状态机：记录先于执行持久化；状态在重启后可恢复 */
typedef enum {
    CMD_PENDING = 0,   /* 已认领、待执行（崩溃恢复后应继续执行） */
    CMD_EXEC_OK,       /* 设备确认发出（+CMGS），待回报 */
    CMD_EXEC_FAIL,     /* 明确失败，待回报 */
    CMD_EXEC_UNKNOWN,  /* 结果未知（超时/中断），待回报，禁止自动重发 */
    CMD_DONE           /* 结果已回报成功，仅保留用于去重 */
} cmd_state_t;

typedef struct {
    char id[64];
    char number[64];
    char content[1024];
    int  sim_slot;
    int  state;              /* cmd_state_t */
    char error[192];
    int  out_uploaded;       /* direction=out 记录是否已上报成功 */
    int  need_report;        /* 1=结果尚未回报成功 */
} cmd_rec_t;

int  store_init(const char *dir);
void store_close(void);
/* 认领指令：0=新记录（state=CMD_PENDING），1=已存在（out 填回原记录）。
 * 新记录在返回前已持久化，执行可随时中断恢复。 */
int  store_cmd_claim(const char *id, const char *number, const char *content,
                     int sim_slot, cmd_rec_t *out);
int  store_cmd_set_state(const char *id, cmd_state_t st, const char *error);
int  store_cmd_set_out_uploaded(const char *id);
/* 结果已回报成功：state→DONE、need_report=0，id 保留用于去重 */
int  store_cmd_report_done(const char *id);
/* 记录数与按序遍历（用于补报扫描） */
int  store_cmd_count(void);
int  store_cmd_get(int nth, cmd_rec_t *out);

/* pending_upload 暂存（防崩溃丢短信）：先持久化，上传成功后按 id 确认 */
int  store_pending_add(const sms_msg_t *m, int device_index, int delete_after,
                       char *id_out, size_t id_cap);
/* 0=新增，1=已存在同内容记录（id_out 填回已有 id），-1=错误 */
int  store_pending_count(void);
/* 第 nth 条预览（不移除）；返回 0 成功，-1 越界或错误 */
int  store_pending_get(int nth, sms_msg_t *m, int *device_index,
                       int *delete_after, char *id, size_t id_cap);
/* 仅移除指定 id 的记录：上传成功后的原子确认 */
int  store_pending_confirm(const char *id);
/* P1-6 死信：把指定 id 的 pending 记录移入 <db_path>/dead_letter.json
 * （连续 4xx 永久失败后调用，防止卡死队头）。0=成功，-1=失败（记录保留） */
int  store_pending_move_to_dead(const char *id);

/* ---------- sms_backend（双后端调度，见 sms_backend_http.c） ----------
 * ss_api_url 非空 → HTTP 后端（ss-api 是唯一 AT owner）；
 * 否则回退 AT 串口直连（旧模式）/ MOCK。对 main.c 接口不变。 */
int sms_init(const config_t *cfg);
void sms_close(void);
/* 取设备上的收件短信（仅 REC UNREAD/REC READ；草稿与已发不作为收件）。
   out 数组元素 device_index 为设备侧索引。返回条数，-1=错误 */
int sms_poll_inbox(sms_msg_t *out, int *device_index, int max);
int sms_poll_outbox(sms_msg_t *out, char ids[][64], int max);
int sms_ack_outbox(const char *id);
int sms_poll_cloud_deletes(char ids[][64], int max);
int sms_ack_cloud_delete(const char *id);
/* 发送短信：返回 SMS_SEND_OK/FAIL/UNKNOWN，绝不把超时当成确定失败 */
int sms_send(const char *number, const char *content, int sim_slot);
/* 删除设备短信。number/text 非空时后端先做身份一致性检查，
 * 防止存储槽被新短信复用后误删：0=成功，-1=失败或身份不匹配 */
int sms_delete(int device_index, const char *number, const char *text);

/* AT 直连实作（sms_backend.c，调度器内部使用） */
int sms_at_init(const config_t *cfg);
void sms_at_close(void);
int sms_at_poll_inbox(sms_msg_t *out, int *device_index, int max);
int sms_at_send(const char *number, const char *content, int sim_slot);
int sms_at_delete(int device_index, const char *number, const char *text);

/* ---------- scts.c ---------- */
/* 解析 SCTS 时间串 "yy/MM/dd,hh:mm:ss±zz"（时区 2 位=15 分钟单位，4 位=hhmm）
 * 为 epoch 毫秒（P1-3：短信 timestamp 用真实到达时间）。
 * 返回 0=成功；解析失败返回 -1（调用方回退当前时间并告警）。AT 与 HTTP 后端共用 */
long long parse_scts_ms(const char *s);

/* ---------- util ---------- */
long long now_ms(void);
void sleep_interruptible(int seconds); /* 收到退出信号提前返回 */
extern volatile sig_atomic_t g_stop;

#endif /* MF936_AGENT_H */
