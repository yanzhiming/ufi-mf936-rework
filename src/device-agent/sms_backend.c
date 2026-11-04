/* sms_backend.c - 短信后端：AT 串口实作（text 模式）+ mock 模式
 *
 * AT 流程（审查修复 #5 #7 #11 #12）：
 *   收件：AT+CMGL="ALL" → 仅接受 stat 为 REC UNREAD/REC READ 的条目；
 *         STO SENT/STO UNSENT（已发/草稿）绝不作为收件上报或删除。
 *   发送：AT+CMGS → '>' 提示符（显式支持，见 at_command prompt 参数）
 *         → 正文+Ctrl+Z → +CMGS 确认=OK；+CMS ERROR=FAIL；超时=UNKNOWN。
 *   删除：身份一致性检查（号码+正文与列表比对），防止槽位被新短信
 *         复用后误删；CMGD 仅在匹配时发出。
 * 字符集：sms_charset_ucs2=1 时模块以 UCS2 返回/发送（中文模块常见），
 *         收件正文与号码做 UCS2 hex → UTF-8 转换，发送做反向转换。
 */
#include "agent.h"
#include <fcntl.h>
#include <unistd.h>
#include <termios.h>
#include <sys/select.h>
#include <sys/time.h>

/* 双后端调度：本文件实作以 sms_at_* 命名，对外接口由 sms_backend_http.c
 * 的调度器提供（ss_api_url 非空走 HTTP，否则回退到本文件的 AT 直连）。 */
#define sms_init        sms_at_init
#define sms_close       sms_at_close
#define sms_poll_inbox  sms_at_poll_inbox
#define sms_send        sms_at_send
#define sms_delete      sms_at_delete

static int g_fd = -1;
static bool g_mock = false;
static bool g_ucs2 = false;

/* ---------- 串口基础 ---------- */
static int at_open(const char *port) {
    int fd = open(port, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) return -1;
    struct termios tio;
    if (tcgetattr(fd, &tio) < 0) { close(fd); return -1; }
    cfmakeraw(&tio);
    cfsetispeed(&tio, B115200);
    cfsetospeed(&tio, B115200);
    tio.c_cflag |= CLOCAL | CREAD;
    tio.c_cflag &= ~CSTOPB;
    tio.c_cflag &= ~PARENB;
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 1; /* 0.1s 单位 */
    tcsetattr(fd, TCSANOW, &tio);
    return fd;
}

/* 发送 AT 命令并按行收集响应直到终态或超时（#11 修复）：
 *   - 终态按完整行匹配 "OK"/"ERROR"/"+CME ERROR"/"+CMS ERROR"，
 *     不再使用 strstr("OK")——正文含 OK 字样的短信不会提前截断。
 *   - prompt 非 0 时（AT+CMGS 正文阶段）以 '>' 提示符为终态。
 * 返回 0=OK/提示符，1=ERROR 终态，2=超时，-1=IO 错误。 */
static int at_command(const char *cmd, char *resp, size_t resp_cap, int timeout_ms,
                      int prompt) {
    if (g_mock) {
        if (resp && resp_cap) snprintf(resp, resp_cap, "OK");
        return 0;
    }
    if (g_fd < 0) return -1;
    tcflush(g_fd, TCIOFLUSH);
    char buf[512];
    int n = snprintf(buf, sizeof buf, "%s\r", cmd);
    if (write(g_fd, buf, (size_t)n) != n) return -1;

    size_t len = 0;
    if (resp && resp_cap) resp[0] = 0;
    char line[256];
    size_t ln = 0;
    struct timeval start, now;
    gettimeofday(&start, NULL);
    for (;;) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(g_fd, &rfds);
        struct timeval tv = { 0, 100 * 1000 }; /* 100ms 轮询 */
        if (select(g_fd + 1, &rfds, NULL, NULL, &tv) > 0) {
            char chunk[1024];
            ssize_t r = read(g_fd, chunk, sizeof chunk - 1);
            if (r > 0) {
                chunk[r] = 0;
                if (resp && len + (size_t)r < resp_cap) {
                    memcpy(resp + len, chunk, (size_t)r);
                    len += (size_t)r;
                    resp[len] = 0;
                }
                /* 行扫描（\r 或 \n 均为行尾），终态按行判断 */
                for (ssize_t i = 0; i < r; i++) {
                    char c = chunk[i];
                    if (c == '\r' || c == '\n') {
                        line[ln] = 0;
                        char *t = line;
                        while (*t == ' ' || *t == '\t') t++;
                        if (prompt && *t == '>') {
                            if (resp && len < resp_cap) { resp[len] = 0; }
                            return 0;
                        }
                        if (!strcmp(t, "OK")) return 0;
                        if (!strcmp(t, "ERROR") || !strncmp(t, "+CMS ERROR", 10) ||
                            !strncmp(t, "+CME ERROR", 10)) return 1;
                        ln = 0;
                    } else if (c && ln + 1 < sizeof line) {
                        line[ln++] = c;
                    }
                }
            }
        }
        gettimeofday(&now, NULL);
        long elapsed = (now.tv_sec - start.tv_sec) * 1000 +
                       (now.tv_usec - start.tv_usec) / 1000;
        if (elapsed > timeout_ms) return 2;                /* 超时 */
    }
}

/* ---------- 编码转换 ---------- */
static int sms_hex_u16(const char *hex, size_t pos, unsigned *out) {
    unsigned value = 0;
    for (size_t i = 0; i < 4; i++) {
        char h = hex[pos + i];
        value <<= 4;
        if (h >= '0' && h <= '9') value |= (unsigned)(h - '0');
        else if (h >= 'a' && h <= 'f') value |= (unsigned)(h - 'a' + 10);
        else if (h >= 'A' && h <= 'F') value |= (unsigned)(h - 'A' + 10);
        else return -1;
    }
    *out = value;
    return 0;
}

static int sms_utf8_put(char *out, size_t cap, size_t *used, unsigned cp) {
    unsigned char bytes[4];
    size_t count;
    if (cp <= 0x7F) { bytes[0] = (unsigned char)cp; count = 1; }
    else if (cp <= 0x7FF) {
        bytes[0] = (unsigned char)(0xC0 | (cp >> 6));
        bytes[1] = (unsigned char)(0x80 | (cp & 0x3F)); count = 2;
    } else if (cp <= 0xFFFF) {
        bytes[0] = (unsigned char)(0xE0 | (cp >> 12));
        bytes[1] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
        bytes[2] = (unsigned char)(0x80 | (cp & 0x3F)); count = 3;
    } else {
        bytes[0] = (unsigned char)(0xF0 | (cp >> 18));
        bytes[1] = (unsigned char)(0x80 | ((cp >> 12) & 0x3F));
        bytes[2] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
        bytes[3] = (unsigned char)(0x80 | (cp & 0x3F)); count = 4;
    }
    if (*used + count >= cap) return -1;
    memcpy(out + *used, bytes, count);
    *used += count;
    return 0;
}

/* UTF-16BE/UCS2 hex → UTF-8；emoji 代理对组合成四字节 UTF-8。 */
static int ucs2hex_to_utf8(const char *hex, char *out, size_t out_cap) {
    size_t n = 0, hl = strlen(hex);
    if (hl % 4 != 0 || hl == 0 || out_cap == 0) return -1;
    for (size_t i = 0; i < hl; i += 4) {
        unsigned cp;
        if (sms_hex_u16(hex, i, &cp) != 0) return -1;
        if (cp >= 0xD800 && cp <= 0xDBFF) {
            unsigned low;
            if (i + 8 <= hl && sms_hex_u16(hex, i + 4, &low) == 0 && low >= 0xDC00 && low <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                i += 4;
            } else cp = 0xFFFD;
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) cp = 0xFFFD;
        if (cp == 0) continue;
        if (sms_utf8_put(out, out_cap, &n, cp) != 0) return -1;
    }
    out[n] = 0;
    return 0;
}

/* UTF-8 → UTF-16BE/UCS2 hex 字符串（调用方 free） */
static char *utf8_to_ucs2hex(const char *utf8) {
    size_t cap = strlen(utf8) * 4 + 8;
    char *out = malloc(cap);
    if (!out) return NULL;
    size_t n = 0;
    const unsigned char *p = (const unsigned char *)utf8;
    while (*p && n + 4 < cap) {
        unsigned cp = 0;
        int len = 1;
        if ((*p & 0xE0) == 0xC0) { cp = *p & 0x1F; len = 2; }
        else if ((*p & 0xF0) == 0xE0) { cp = *p & 0x0F; len = 3; }
        else if ((*p & 0xF8) == 0xF0) { cp = *p & 0x07; len = 4; }
        else cp = *p;
        for (int i = 1; i < len && p[i]; i++)
            cp = (cp << 6) | (p[i] & 0x3F);
        p += len;
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
        if (cp > 0xFFFF) {
            unsigned value = cp - 0x10000;
            unsigned high = 0xD800 + (value >> 10);
            unsigned low = 0xDC00 + (value & 0x3FF);
            n += (size_t)snprintf(out + n, cap - n, "%04X%04X", high, low);
        } else n += (size_t)snprintf(out + n, cap - n, "%04X", cp);
    }
    out[n] = 0;
    return out;
}

/* 号码按设备响应规则解码（#7）：CSCS=UCS2 时 <oa> 可能以 UCS2 hex 返回。
 * 解码失败或结果不是电话号码字符集（数字、加号、星号、井号）时保留原始串。 */
static void decode_addr(const char *raw, char *out, size_t cap) {
    snprintf(out, cap, "%s", raw);
    if (!g_ucs2 || !raw[0]) return;
    size_t l = strlen(raw);
    if (l % 4 != 0) return;
    for (size_t i = 0; i < l; i++)
        if (!strchr("0123456789abcdefABCDEF", raw[i])) return;
    char dec[128];
    if (ucs2hex_to_utf8(raw, dec, sizeof dec) != 0) return;
    for (const char *p = dec; *p; p++)
        if (!(*p >= '0' && *p <= '9') && *p != '+' && *p != '*' && *p != '#')
            return; /* 解码出非号码内容：视为不是 UCS2 号码 */
    snprintf(out, cap, "%s", dec);
}

/* ---------- 初始化 ---------- */
int sms_init(const config_t *cfg) {
    g_ucs2 = cfg->sms_charset_ucs2 != 0;
    if (!cfg->sms_at_port[0]) {
        g_mock = true;
        LOG_W("sms_backend: 未配置 sms_at_port，启用 MOCK 模式（仅用于调试）");
        return 0;
    }
    g_fd = at_open(cfg->sms_at_port);
    if (g_fd < 0) {
        LOG_E("打开 AT 口失败: %s (%s)", cfg->sms_at_port, strerror(errno));
        return -1;
    }
    /* 关回显，切 text 模式 */
    at_command("ATE0", NULL, 0, 2000, 0);
    int rc = at_command("AT+CMGF=1", NULL, 0, 3000, 0);
    if (rc != 0) LOG_W("AT+CMGF=1 失败（模块可能不支持 text 模式）");
    if (g_ucs2)
        at_command("AT+CSCS=\"UCS2\"", NULL, 0, 2000, 0);
    else
        at_command("AT+CSCS=\"IRA\"", NULL, 0, 2000, 0);
    LOG_I("sms_backend: AT 口就绪 %s (ucs2=%d)", cfg->sms_at_port, g_ucs2);
    return 0;
}

void sms_close(void) {
    if (g_fd >= 0) close(g_fd);
    g_fd = -1;
}

/* ---------- 收件 ---------- */
/* 解析 +CMGL 行：
 * +CMGL: <index>,"<stat>","<oa>"[,"<alpha>"[,"<scts>"]] */
static int parse_cmgl_entry(const char *line, int *index, char *stat, size_t stat_cap,
                            char *number, size_t num_cap, char *ts, size_t ts_cap) {
    /* index */
    const char *p = strchr(line, ':');
    if (!p) return -1;
    *index = atoi(p + 1);
    /* 引号字段：q[0..1]=stat, q[2..3]=number, q[4..5]=alpha, q[6..7]=date */
    const char *q[8];
    int nq = 0;
    for (const char *s = line; *s && nq < 8; s++) {
        if (*s == '"') {
            if (nq < 8) q[nq] = s;
            nq++;
        }
    }
    if (nq < 4) return -1; /* 至少 stat 和 number 两对引号 */
    size_t sl = (size_t)(q[1] - q[0] - 1);
    if (sl >= stat_cap) sl = stat_cap - 1;
    memcpy(stat, q[0] + 1, sl);
    stat[sl] = 0;
    size_t nl = (size_t)(q[3] - q[2] - 1);
    if (nl >= num_cap) nl = num_cap - 1;
    memcpy(number, q[2] + 1, nl);
    number[nl] = 0;
    /* 时间戳：若存在第 4 对引号 */
    ts[0] = 0;
    if (nq >= 8) {
        size_t tl = (size_t)(q[7] - q[6] - 1);
        if (tl >= ts_cap) tl = ts_cap - 1;
        memcpy(ts, q[6] + 1, tl);
        ts[tl] = 0;
    }
    return 0;
}

/* 仅明确的收件状态可作为收件处理（#5） */
static bool stat_is_inbox(const char *stat) {
    return !strcmp(stat, "REC UNREAD") || !strcmp(stat, "REC READ");
}

/* 逐行迭代（原地替换行尾为 0），替代 2048 项指针数组——
 * 指针数组曾使栈帧超过 16KB，叠加云请求调用链可能突破 128KiB 栈限制（#12）。 */
static char *next_line(char **p) {
    char *s = *p;
    if (!s || !*s) return NULL;
    char *nl = strpbrk(s, "\r\n");
    if (nl) {
        *nl = 0;
        *p = nl + 1;
    } else {
        *p = s + strlen(s);
    }
    return s;
}

int sms_poll_inbox(sms_msg_t *out, int *device_index, int max) {
    static char resp[16384]; /* 静态缓冲：避免与 http_request 累加超栈（#12） */
    int rc = at_command("AT+CMGL=\"ALL\"", resp, sizeof resp, 10000, 0);
    if (rc != 0) {
        LOG_W("AT+CMGL 失败 rc=%d", rc);
        return g_mock ? 0 : -1;
    }
    int count = 0;
    char pending_stat[32] = {0}, pending_number[64] = {0}, pending_ts[64] = {0};
    int pending_index = -1;
    bool pending_inbox = false;
    static char content_acc[4096];

    /* 逐行扫描，遇到下一个 +CMGL 或结尾时结算上一条 */
    char *cursor = resp;
    for (;;) {
        char *l = next_line(&cursor);
        /* 跳过空行（strtok 语义） */
        if (l && !*l) continue;
        bool is_cmgl = l && !strncmp(l, "+CMGL:", 6);
        bool is_end = (l == NULL) || (is_cmgl && pending_index >= 0);
        if (is_end && pending_index >= 0) {
            /* 结算上一条 */
            if (pending_inbox && count < max && pending_number[0] && content_acc[0]) {
                sms_msg_t *m = &out[count];
                memset(m, 0, sizeof *m);
                decode_addr(pending_number, m->number, sizeof m->number);
                snprintf(m->number_raw, sizeof m->number_raw, "%s", pending_number);
                if (g_ucs2)
                    ucs2hex_to_utf8(content_acc, m->content, sizeof m->content);
                else
                    snprintf(m->content, sizeof m->content, "%s", content_acc);
                /* P1-3：时间戳用 SCTS（+CMGL 第 5 引号字段，真实到达时间）；
                 * 设备未提供或解析失败时回退当前时间并告警 */
                m->timestamp = parse_scts_ms(pending_ts);
                if (m->timestamp < 0) {
                    if (pending_ts[0])
                        LOG_W("SCTS 解析失败（%.40s），回退当前时间", pending_ts);
                    m->timestamp = now_ms();
                }
                m->sim_slot = 0;
                device_index[count] = pending_index;
                count++;
            }
            content_acc[0] = 0;
            pending_index = -1;
            pending_number[0] = 0;
            pending_stat[0] = 0;
        }
        if (!l) break;
        if (is_cmgl) {
            parse_cmgl_entry(l, &pending_index, pending_stat, sizeof pending_stat,
                             pending_number, sizeof pending_number,
                             pending_ts, sizeof pending_ts);
            pending_inbox = stat_is_inbox(pending_stat);
        } else if (pending_index >= 0 && strncmp(l, "OK", 2)) {
            /* 内容行（可能多行） */
            size_t cl = strlen(content_acc);
            snprintf(content_acc + cl, sizeof content_acc - cl, "%s%s",
                     cl ? "\n" : "", l);
        }
    }
    return count;
}

/* ---------- 发送 ---------- */
int sms_send(const char *number, const char *content, int sim_slot) {
    (void)sim_slot; /* 单模设备暂不切换卡槽 */
    if (g_mock) {
        LOG_I("[MOCK] send_sms to=%s: %.40s", number, content);
        return SMS_SEND_OK;
    }
    if (g_fd < 0) return SMS_SEND_FAIL;
    static char cmd[600]; /* UCS2 号码最长约 4×32 字节 */
    static char resp[1024];
    if (g_ucs2) {
        /* 号码也需转 UCS2 */
        char *num_ucs2 = utf8_to_ucs2hex(number);
        if (!num_ucs2) return SMS_SEND_FAIL;
        snprintf(cmd, sizeof cmd, "AT+CMGS=\"%s\"", num_ucs2);
        free(num_ucs2);
    } else {
        snprintf(cmd, sizeof cmd, "AT+CMGS=\"%s\"", number);
    }
    /* '>' 提示符阶段：显式以提示符为终态（#11）；未进入正文即可判失败 */
    int rc = at_command(cmd, resp, sizeof resp, 5000, 1);
    if (rc != 0) {
        LOG_E("AT+CMGS 未得到 > 提示符 rc=%d", rc);
        return SMS_SEND_FAIL; /* 未提交正文，确定失败 */
    }
    /* 内容 + Ctrl+Z */
    static char payload[8192];
    size_t n = 0;
    if (g_ucs2) {
        char *body = utf8_to_ucs2hex(content);
        if (!body) return SMS_SEND_UNKNOWN;
        n = (size_t)snprintf(payload, sizeof payload, "%s\x1a", body);
        free(body);
    } else {
        n = (size_t)snprintf(payload, sizeof payload, "%s\x1a", content);
    }
    if ((size_t)n >= sizeof payload || write(g_fd, payload, n) != (ssize_t)n)
        return SMS_SEND_UNKNOWN; /* 正文可能已部分提交：结果未知 */
    /* 等待 +CMGS / ERROR */
    static char r2[2048];
    r2[0] = 0;
    rc = at_command("", r2, sizeof r2, 30000, 0);
    if (rc == 0 && strstr(r2, "+CMGS")) return SMS_SEND_OK;
    if (rc == 1) {
        LOG_E("发送被拒绝 resp=%.100s", r2);
        return SMS_SEND_FAIL; /* +CMS/CME ERROR：模块明确拒绝 */
    }
    LOG_E("发送结果未知 rc=%d resp=%.100s（不自动重发）", rc, r2);
    return SMS_SEND_UNKNOWN; /* 超时/IO 异常：结果未知 */
}

/* ---------- 收件列表（删除前的身份一致性检查用） ---------- */
/* 在 CMGL 全量响应中查找 index 条目并比对号码与正文（低内存：逐条比对，
 * 不构建数组）。0=匹配，-1=不匹配/不存在（槽可能已被复用或已删除）。 */
static int verify_slot_identity(int device_index, const char *number,
                                const char *text) {
    static char resp[16384];
    int rc = at_command("AT+CMGL=\"ALL\"", resp, sizeof resp, 10000, 0);
    if (rc != 0) return -1;
    char stat[32], addr[64], ts[64];
    int idx = -1;
    static char acc[4096];
    acc[0] = 0;
    char *cursor = resp;
    for (;;) {
        char *l = next_line(&cursor);
        if (l && !*l) continue;
        bool is_cmgl = l && !strncmp(l, "+CMGL:", 6);
        bool is_end = (l == NULL) || (is_cmgl && idx >= 0);
        if (is_end && idx >= 0) {
            if (idx == device_index) {
                if (acc[0]) {
                    char decoded[4096];
                    if (g_ucs2) ucs2hex_to_utf8(acc, decoded, sizeof decoded);
                    else snprintf(decoded, sizeof decoded, "%s", acc);
                    char dec_addr[128];
                    decode_addr(addr, dec_addr, sizeof dec_addr);
                    if (number && number[0] && strcmp(dec_addr, number)) return -1;
                    if (text && text[0] && strcmp(decoded, text)) return -1;
                    return 0;
                }
                return -1; /* 空正文无法确认身份 */
            }
            idx = -1;
            acc[0] = 0;
        }
        if (!l) break;
        if (is_cmgl) {
            parse_cmgl_entry(l, &idx, stat, sizeof stat, addr, sizeof addr,
                             ts, sizeof ts);
        } else if (idx >= 0 && strncmp(l, "OK", 2)) {
            size_t cl = strlen(acc);
            snprintf(acc + cl, sizeof acc - cl, "%s%s", cl ? "\n" : "", l);
        }
    }
    return -1; /* 列表里没有该索引：槽可能已被复用或已空 */
}

/* ---------- 删除 ---------- */
int sms_delete(int device_index, const char *number, const char *text) {
    if (device_index < 0) return 0;
    if (g_mock) return 0;
    /* 身份一致性检查：防止槽位被新短信复用后误删（#17） */
    if (verify_slot_identity(device_index, number, text) != 0) {
        LOG_W("删除拒绝：idx=%d 与记录的号码/正文不匹配或已不存在", device_index);
        return -1;
    }
    static char cmd[48];
    snprintf(cmd, sizeof cmd, "AT+CMGD=%d", device_index);
    int rc = at_command(cmd, NULL, 0, 5000, 0);
    if (rc != 0) {
        LOG_W("AT+CMGD=%d 失败 rc=%d", device_index, rc);
        return -1;
    }
    return 0;
}
