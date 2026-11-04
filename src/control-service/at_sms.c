/* at_sms.c - MF936 AT 短信引擎（text 模式 + UCS2）
 *
 * 命令面（对应方案 3.1/3.3）：
 *   ATE0 / AT+CMGF=1 / AT+CSCS="UCS2" / AT+CPMS="SM","SM","SM"（失败回退 ME）
 *   AT+CNMI=2,1,0,0,0     （MT 入存储 + 存储满 URC）
 *   AT+CMGL="ALL"         列读；AT+CMGS 发送；AT+CMGD 删除
 *
 * CSCS=UCS2 下：正文以 UCS2 hex 字符串收发；号码字段按设备响应规则解码
 * （UCS2 hex 且解码结果为电话号码字符集时使用解码值，否则保留原样，#7）。
 *
 * 审查修复：
 *  #15 缓存解析后的全量列表，按请求过滤输出，count 与数组长度一致；
 *  #16 CMGL/+CMS ERROR 等显式错误返回失败（-1 + ok:false JSON），不再是空列表成功；
 *  #17 删除前刷新列表并校验槽内消息号码/正文，防索引复用误删；
 *  #12 逐行原地解析替代 4096 项指针数组（曾占 ~32KB 栈）。
 */
#define _POSIX_C_SOURCE 200809L
#include "at_sms.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <sys/file.h>
#include <sys/stat.h>

#define AT_PORT      "/dev/rpm1"  /* 本机 AT 通道（zte_mifi 不占用 rpm1/rpm2） */
#define LIST_TIMEOUT_MS   5000
#define INIT_TIMEOUT_MS   3000
#define PROMPT_TIMEOUT_MS 5000
#define DEL_TIMEOUT_MS    3000
#define RESP_CAP       32768

/* 缓存的消息记录（#15）：text 为解码后的 UTF-8 */
#define SMS_CACHE_MAX 100
#define SMS_TEXT_MAX  1024

typedef struct {
    int  index;
    char stat[32];
    char addr[128];   /* 已按设备规则解码的号码 */
    char addr_raw[128];
    char date[48];
    char text[SMS_TEXT_MAX];
} sms_rec_t;

static int      g_fd = -1;
static int      g_down = 1;          /* 1=需（重）初始化 */
static sms_rec_t g_msgs[SMS_CACHE_MAX];
static int      g_msg_count;
static int      g_unread_count;
static time_t   g_cache_ts = 0;
static int      g_cache_valid;
static char     g_cmgl_buf[RESP_CAP];  /* 最近一次 CMGL 原始响应（解析工作区） */
static char     g_cmgl_hex[8192];      /* 正在解析的消息正文 hex 拼接区 */
static char     g_last_cms_error[64];  /* 最近一次 CMGL 的基带错误码 */
static char     g_last_sms_error[128]; /* 最近一次短信读取配置/命令错误 */

/* 测试可调超时（仅测试注入用；0=默认值） */
static int send_timeout_ms(void) {
    const char *v = getenv("SS_API_SMS_SEND_TIMEOUT_MS");
    int n = v ? atoi(v) : 0;
    return n > 0 ? n : 45000;
}
static int cache_ttl(void) {
    const char *v = getenv("SS_API_SMS_CACHE_TTL");
    if (v && *v) { int n = atoi(v); if (n >= 0) return n; } /* 0=每次刷新（测试） */
    return 10;
}

/* ---------- 小工具 ---------- */
static void at_sms_mark_down(void) {
    if (g_fd >= 0) { close(g_fd); g_fd = -1; }
    g_down = 1;
    g_cache_valid = 0;
    g_cache_ts = 0;
}

static int json_escape_into(const char *s, char *out, size_t cap) {
    static const char hex[] = "0123456789abcdef";
    size_t n = 0;
    if (cap < 3) return -1;
    out[n++] = '"';
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            if (n + 2 >= cap) return -1;
            out[n++] = '\\'; out[n++] = (char)c;
        } else if (c < 32) {
            if (n + 6 >= cap) return -1;
            out[n++] = '\\'; out[n++] = 'u';
            out[n++] = '0'; out[n++] = '0';
            out[n++] = hex[c >> 4]; out[n++] = hex[c & 15];
        } else {
            if (n + 1 >= cap) return -1;
            out[n++] = (char)c;
        }
    }
    if (n + 2 > cap) return -1;
    out[n++] = '"'; out[n] = 0;
    return 0;
}

/* 失败时写入 ok:false JSON 并返回 -1（调用方直接 return 该值，#16） */
static int err_json(char *out, size_t cap, const char *msg) {
    char q[128];
    if (json_escape_into(msg, q, sizeof q)) return -1;
    snprintf(out, cap, "{\"ok\":false,\"error\":%s}", q);
    return -1;
}

static int hex_u16(const char *hex, size_t pos, unsigned *out) {
    unsigned value = 0;
    for (size_t i = 0; i < 4; i++) {
        const char c = hex[pos + i];
        unsigned digit;
        if (c >= '0' && c <= '9') digit = (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') digit = (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') digit = (unsigned)(c - 'A' + 10);
        else return -1;
        value = (value << 4) | digit;
    }
    *out = value;
    return 0;
}

static int utf8_put_cp(char *out, size_t cap, size_t *used, unsigned cp) {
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

/* UTF-16BE/UCS2 hex → UTF-8；合并代理对，孤立代理项显示替换符。 */
static int ucs2hex_to_utf8_checked(const char *hex, char *out, size_t cap) {
    size_t n = 0, hl = strlen(hex);
    if (hl == 0 || hl % 4 != 0 || cap == 0) return -1;
    for (size_t i = 0; i < hl; i += 4) {
        unsigned cp;
        if (hex_u16(hex, i, &cp) != 0) return -1;
        if (cp >= 0xD800 && cp <= 0xDBFF) {
            unsigned low;
            if (i + 8 <= hl && hex_u16(hex, i + 4, &low) == 0 && low >= 0xDC00 && low <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                i += 4;
            } else cp = 0xFFFD;
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) cp = 0xFFFD;
        if (cp == 0) continue;
        if (utf8_put_cp(out, cap, &n, cp) != 0) return -1;
    }
    out[n] = 0;
    return 0;
}

/* 容错版本：非法十六进制正文回退原始内容；正常代理对按 UTF-8 输出。 */
static void ucs2hex_to_utf8(const char *hex, char *out, size_t cap) {
    if (ucs2hex_to_utf8_checked(hex, out, cap) != 0) snprintf(out, cap, "%s", hex);
}

/* UTF-8 → UTF-16BE/UCS2 hex（malloc，调用方 free） */
static char *utf8_to_ucs2hex(const char *utf8) {
    size_t cap = strlen(utf8) * 4 + 8, n = 0;
    char *out = malloc(cap);
    if (!out) return NULL;
    const unsigned char *p = (const unsigned char *)utf8;
    while (*p && n + 5 < cap) {
        unsigned cp; int len = 1;
        if ((*p & 0xE0) == 0xC0) { cp = *p & 0x1F; len = 2; }
        else if ((*p & 0xF0) == 0xE0) { cp = *p & 0x0F; len = 3; }
        else if ((*p & 0xF8) == 0xF0) { cp = *p & 0x07; len = 4; }
        else cp = *p;
        for (int i = 1; i < len && p[i]; i++) cp = (cp << 6) | (p[i] & 0x3F);
        p += len;
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
        if (!cp) cp = 0xFFFD;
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

/* 号码解码（#7）：UCS2 hex 且解码结果为电话号码字符集时使用解码值 */
static void decode_addr(const char *raw, char *out, size_t cap) {
    snprintf(out, cap, "%s", raw);
    char dec[128];
    if (ucs2hex_to_utf8_checked(raw, dec, sizeof dec) == 0) {
        int valid = dec[0] != 0;
        for (const char *p = dec; *p; p++)
            if (!(*p >= '0' && *p <= '9') && *p != '+' && *p != '*' && *p != '#')
                valid = 0;
        if (valid) {
            snprintf(out, cap, "%s", dec);
            return;
        }
    }

    /* Some MF936 responses leave the international '+' literal but UCS2-encode
     * the following digits, e.g. +00380036... for +861... . */
    if (raw[0] == '+' && ucs2hex_to_utf8_checked(raw + 1, dec, sizeof dec) == 0) {
        int valid = dec[0] != 0;
        for (const char *p = dec; *p; p++)
            if (!(*p >= '0' && *p <= '9') && *p != '*' && *p != '#')
                valid = 0;
        size_t decoded_len = strlen(dec);
        if (valid && cap > decoded_len + 1) {
            out[0] = '+';
            memcpy(out + 1, dec, decoded_len + 1);
        }
    }
}

/* ---------- 串口与 AT 事务 ---------- */
static int at_open_port(void) {
    const char *port = getenv("SS_API_AT_PORT");
    if (!port || !*port) port = AT_PORT; /* 默认 /dev/rpm1，可用 SS_API_AT_PORT 覆盖 */
    if (!strncmp(port, "fd:", 3)) {      /* 测试直通：使用继承的 fd */
        return dup(atoi(port + 3));
    }
    int fd = open(port, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) return -1;
    if (flock(fd, LOCK_EX | LOCK_NB) < 0) { close(fd); return -1; } /* EBUSY=被占 */
    struct termios t;
    /* termios 仅对真实 tty 有意义；FIFO（测试）等场景失败不致命 */
    if (tcgetattr(fd, &t) == 0) {
        /* 原始模式：无回显/无信号/无规范处理（不依赖 cfmakeraw） */
        t.c_iflag &= ~(unsigned)(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON);
        t.c_oflag &= ~(unsigned)OPOST;
        t.c_lflag &= ~(unsigned)(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
        t.c_cflag &= ~(unsigned)(CSIZE | PARENB);
        t.c_cflag |= CS8 | CLOCAL | CREAD;
        cfsetispeed(&t, B115200); cfsetospeed(&t, B115200);
        t.c_cc[VMIN] = 0; t.c_cc[VTIME] = 0;
        tcsetattr(fd, TCSANOW, &t);
    }
    tcflush(fd, TCIOFLUSH);
    return fd;
}

/* 单调毫秒（超时按真实流逝时间计算，数据快速到达时不会误判超时） */
static long mono_ms(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) return 0;
    return (long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* 写命令并收集响应直到终态。返回 0=OK 终态, 1=ERROR/+CME/CMS 终态,
 * -1=超时或 IO 错误。resp 收到完整原始响应（可 NULL 不收集）。
 * prompt 参数非 0 时以 '>' 提示符为终态（CMGS 正文阶段）。 */
static int at_transact(const char *cmd, char *resp, size_t cap,
                       int timeout_ms, int prompt) {
    char req[512];
    int n = snprintf(req, sizeof req, "%s\r", cmd);
    if (n <= 0 || (size_t)n >= sizeof req) return -1;
    if (cmd[0] && write(g_fd, req, (size_t)n) != (ssize_t)n) return -1;

    static char buf[RESP_CAP];
    size_t used = 0;
    char line[128];
    size_t ln = 0;
    long start = mono_ms();
    for (;;) {
        long left = timeout_ms - (mono_ms() - start);
        if (left <= 0) return -1; /* 超时 */
        struct pollfd pf = { g_fd, POLLIN, 0 };
        int pr = poll(&pf, 1, left > 100 ? 100 : (int)left);
        if (pr < 0) { if (errno == EINTR) continue; return -1; }
        if (pr == 0) continue; /* 轮询步进，按真实时间判超时 */
        ssize_t k = read(g_fd, buf + used, sizeof buf - 1 - used);
        if (k < 0) { if (errno == EINTR || errno == EAGAIN) continue; return -1; }
        if (k == 0) return -1;
        used += (size_t)k;
        buf[used] = 0;
        if (prompt && strrchr(buf, '>')) {
            if (resp && cap) { size_t m = used < cap - 1 ? used : cap - 1;
                               memcpy(resp, buf, m); resp[m] = 0; }
            return 0;
        }
        /* 行扫描：\r 或 \n 均为行尾（AT 设备可能只用 \r） */
        for (size_t i = used - (size_t)k; i < used; i++) {
            char c = buf[i];
            if (c == '\r' || c == '\n') {
                line[ln] = 0;
                char *t = line; while (*t == ' ' || *t == '\t') t++;
                if (!strcmp(t, "OK") || !strcmp(t, "ERROR") ||
                    !strncmp(t, "+CME ERROR", 10) || !strncmp(t, "+CMS ERROR", 10)) {
                    if (resp && cap) { size_t m = used < cap - 1 ? used : cap - 1;
                                       memcpy(resp, buf, m); resp[m] = 0; }
                    return strcmp(t, "OK") ? 1 : 0;
                }
                ln = 0;
            } else if (c && ln + 1 < sizeof line) {
                line[ln++] = c;
            }
        }
        if (used >= sizeof buf - 1) return -1;
    }
}

static int at_simple(const char *cmd, int timeout_ms) {
    char r[512];
    return at_transact(cmd, r, sizeof r, timeout_ms, 0) == 0 ? 0 : -1;
}

int at_sms_init(void) {
    if (!g_down && g_fd >= 0) return 0;
    at_sms_mark_down();
    g_fd = at_open_port();
    if (g_fd < 0) return -1;
    g_down = 0;
    if (at_simple("ATE0", INIT_TIMEOUT_MS) ||
        at_simple("AT+CMGF=1", INIT_TIMEOUT_MS) ||
        at_simple("AT+CSCS=\"UCS2\"", INIT_TIMEOUT_MS) ||
        at_simple("AT+CSMP=17,167,0,8", INIT_TIMEOUT_MS)) {
        at_sms_mark_down();
        return -1;
    }
    if (at_simple("AT+CPMS=\"SM\",\"SM\",\"SM\"", INIT_TIMEOUT_MS))
        at_simple("AT+CPMS=\"ME\",\"ME\",\"ME\"", INIT_TIMEOUT_MS);
    if (at_simple("AT+CNMI=2,1,0,0,0", INIT_TIMEOUT_MS)) {
        at_sms_mark_down();
        return -1;
    }
    g_cache_valid = 0;
    return 0;
}

/* 每个对外操作前的守门：必要时重初始化 */
static int at_ready(void) {
    if (at_sms_init() == 0) return 0;
    return -1;
}

/* 失败后的统一处理：串口异常大概率要重开 */
static void at_fail(void) { at_sms_mark_down(); }

/* ---------- 逐行迭代（#12：替代 4096 项指针数组） ---------- */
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

/* ---------- 列读：解析全量列表进缓存（#15） ---------- */
/* 返回 0=成功解析；-1=解析缓冲不足等致命错误 */
static int parse_cmgl_into_cache(void) {
    g_msg_count = 0;
    g_unread_count = 0;
    char *cursor = g_cmgl_buf;
    char stat[32] = "", addr[128] = "", date[48] = "";
    int idx = -1;
    char *hex = g_cmgl_hex;
    size_t hex_n = 0;
    hex[0] = 0;

    for (;;) {
        char *l = next_line(&cursor);
        if (l && !*l) continue;
        int is_cmgl = l && !strncmp(l, "+CMGL:", 6);
        int is_end = (l == NULL) || (is_cmgl && idx >= 0);
        if (is_end && idx >= 0) {
            if (g_msg_count < SMS_CACHE_MAX) {
                sms_rec_t *r = &g_msgs[g_msg_count++];
                memset(r, 0, sizeof *r);
                r->index = idx;
                snprintf(r->stat, sizeof r->stat, "%s", stat);
                decode_addr(addr, r->addr, sizeof r->addr);
                snprintf(r->addr_raw, sizeof r->addr_raw, "%s", addr);
                snprintf(r->date, sizeof r->date, "%s", date);
                ucs2hex_to_utf8(hex, r->text, sizeof r->text);
                if (!strcmp(stat, "REC UNREAD")) g_unread_count++;
            }
            idx = -1;
            hex_n = 0; hex[0] = 0;
            stat[0] = addr[0] = date[0] = 0;
        }
        if (!l) break;
        if (is_cmgl) {
            /* +CMGL: <index>,"<stat>","<addr>"[,"<alpha>"[,"<date>"]] */
            int qi = 0; const char *q[8];
            for (const char *s = l; *s && qi < 8; s++) if (*s == '"') q[qi++] = s;
            const char *p = strchr(l, ':');
            idx = p ? atoi(p + 1) : -1;
            stat[0] = addr[0] = date[0] = 0;
            if (qi >= 2) { size_t n = (size_t)(q[1] - q[0] - 1);
                           if (n >= sizeof stat) n = sizeof stat - 1;
                           memcpy(stat, q[0] + 1, n); stat[n] = 0; }
            if (qi >= 4) { size_t n = (size_t)(q[3] - q[2] - 1);
                           if (n >= sizeof addr) n = sizeof addr - 1;
                           memcpy(addr, q[2] + 1, n); addr[n] = 0; }
            if (qi >= 8) { size_t n = (size_t)(q[7] - q[6] - 1);
                           if (n >= sizeof date) n = sizeof date - 1;
                           memcpy(date, q[6] + 1, n); date[n] = 0; }
            else if (qi >= 6) { size_t n = (size_t)(q[5] - q[4] - 1);
                           if (n >= sizeof date) n = sizeof date - 1;
                           memcpy(date, q[4] + 1, n); date[n] = 0; }
        } else if (idx >= 0 && strncmp(l, "OK", 2)) {
            /* 正文行：UCS2 hex（可能多行，直接拼接） */
            size_t cl = strlen(l);
            if (hex_n + cl + 1 < sizeof g_cmgl_hex) {
                memcpy(hex + hex_n, l, cl + 1);
                hex_n += cl;
            }
        }
    }
    return 0;
}

/* 刷新缓存（绕过 TTL，删除身份检查必须用新数据） */
static int refresh_cache(void) {
    static char resp[RESP_CAP];
    g_last_cms_error[0] = 0;
    g_last_sms_error[0] = 0;
    /* SMS mode and charset can be changed by another AT client. Reassert them
     * on the exact port used for listing instead of relying only on startup. */
    if (at_simple("AT+CMGF=1", INIT_TIMEOUT_MS)) {
        snprintf(g_last_sms_error, sizeof g_last_sms_error, "AT+CMGF=1 rejected");
        return 3;
    }
    if (at_simple("AT+CSCS=\"UCS2\"", INIT_TIMEOUT_MS)) {
        snprintf(g_last_sms_error, sizeof g_last_sms_error, "AT+CSCS=UCS2 rejected");
        return 3;
    }
    /* CPMS state is per AT channel and may be changed by another modem client.
     * Always choose the normal SMS store on the actual ss-api port immediately
     * before CMGL; a host-side ttyUSB CPMS change does not affect /dev/rpm1. */
    if (at_simple("AT+CPMS=\"SM\",\"SM\",\"SM\"", INIT_TIMEOUT_MS) &&
        at_simple("AT+CPMS=\"ME\",\"ME\",\"ME\"", INIT_TIMEOUT_MS)) {
        snprintf(g_last_sms_error, sizeof g_last_sms_error, "AT+CPMS SM and ME rejected");
        return 2;
    }
    int rc = at_transact("AT+CMGL=\"ALL\"", resp, sizeof resp, LIST_TIMEOUT_MS, 0);
    if (rc < 0) { at_fail(); return -1; }
    if (rc > 0) {
        /* 显式 +CMS ERROR：不再当作空列表（#16） */
        const char *e = strstr(resp, "+CMS ERROR");
        if (e) {
            e += strlen("+CMS ERROR");
            while (*e == ' ' || *e == '\t' || *e == ':') e++;
            size_t n = strcspn(e, "\r\n");
            if (n >= sizeof g_last_cms_error) n = sizeof g_last_cms_error - 1;
            memcpy(g_last_cms_error, e, n); g_last_cms_error[n] = 0;
        }
        return 1;
    }
    snprintf(g_cmgl_buf, sizeof g_cmgl_buf, "%s", resp);
    parse_cmgl_into_cache();
    g_cache_ts = time(NULL);
    g_cache_valid = 1;
    return 0;
}

/* 把缓存序列化为 JSON；unread_only=1 时只输出 REC UNREAD。
 * count 与输出数组长度一致（#15）。 */
static int emit_json(int unread_only, char *out, size_t cap) {
    size_t bn = 0;
    int emitted = 0;
    size_t cap_left = cap;
    /* 先估算并写入 messages 数组 */
    out[bn++] = '[';
    for (int i = 0; i < g_msg_count; i++) {
        sms_rec_t *r = &g_msgs[i];
        if (unread_only && strcmp(r->stat, "REC UNREAD")) continue;
        char q_stat[80], q_addr[160], q_date[96], q_text[SMS_TEXT_MAX * 6 + 16];
        if (!json_escape_into(r->stat, q_stat, sizeof q_stat) &&
            !json_escape_into(r->addr, q_addr, sizeof q_addr) &&
            !json_escape_into(r->date, q_date, sizeof q_date) &&
            !json_escape_into(r->text, q_text, sizeof q_text)) {
            int n = snprintf(out + bn, cap_left - bn - 2,
                "%s{\"index\":%d,\"stat\":%s,\"addr\":%s,\"date\":%s,\"text\":%s}",
                emitted ? "," : "", r->index, q_stat, q_addr, q_date, q_text);
            if (n > 0 && (size_t)n < cap_left - bn - 2) {
                bn += (size_t)n;
                emitted++;
            }
        }
    }
    out[bn++] = ']';
    out[bn] = 0;
    /* 包一层元数据（把 messages 前移到最终 JSON） */
    char head[128];
    int hn = snprintf(head, sizeof head,
                      "{\"ok\":true,\"count\":%d,\"unread\":%d,\"messages\":",
                      emitted, g_unread_count);
    if (hn <= 0 || (size_t)hn + bn + 2 >= cap) return err_json(out, cap, "response too large");
    if (bn + (size_t)hn + 2 < cap) {
        memmove(out + (size_t)hn, out, bn + 1);
        memcpy(out, head, (size_t)hn);
        out[(size_t)hn + bn] = '}';
        out[(size_t)hn + bn + 1] = 0;
    }
    return 0;
}

static int at_sms_list_inner(int unread_only, char *out, size_t cap) {
    if (at_ready()) return err_json(out, cap, "at unavailable");
    if (!g_cache_valid || time(NULL) - g_cache_ts >= cache_ttl()) {
        int rc = refresh_cache();
        if (rc < 0) return err_json(out, cap, "at unavailable");
        if (rc == 2 || rc == 3) return err_json(out, cap, g_last_sms_error);
        if (rc > 0) {
            char msg[128];
            if (g_last_cms_error[0]) snprintf(msg, sizeof msg, "CMS ERROR on list (%s)", g_last_cms_error);
            else snprintf(msg, sizeof msg, "CMS ERROR on list");
            return err_json(out, cap, msg);
        }
    }
    return emit_json(unread_only, out, cap);
}

int at_sms_list(int unread_only, char *out, size_t cap) {
    return at_sms_list_inner(unread_only, out, cap);
}

int at_sms_unread(char *out, size_t cap) {
    if (at_ready()) return err_json(out, cap, "at unavailable");
    if (!g_cache_valid || time(NULL) - g_cache_ts >= cache_ttl()) {
        int rc = refresh_cache();
        if (rc < 0) return err_json(out, cap, "at unavailable");
        if (rc == 2 || rc == 3) return err_json(out, cap, g_last_sms_error);
        if (rc > 0) {
            char msg[128];
            if (g_last_cms_error[0]) snprintf(msg, sizeof msg, "CMS ERROR on list (%s)", g_last_cms_error);
            else snprintf(msg, sizeof msg, "CMS ERROR on list");
            return err_json(out, cap, msg);
        }
    }
    snprintf(out, cap, "{\"ok\":true,\"count\":%d}", g_unread_count);
    return 0;
}

/* ---------- 发送 ---------- */
int at_sms_send(const char *number, const char *text, char *out, size_t cap) {
    if (at_ready()) return err_json(out, cap, "at unavailable");
    if (!number || !*number || !text || !*text)
        return err_json(out, cap, "number and text required");

    /* CSCS selects TE-side UCS2 hex formatting, but does not select the SMS
     * data coding scheme. Reassert both before CMGS so a shared AT client
     * cannot leave the modem in GSM-7 mode and turn UCS2 into mojibake. */
    if (at_simple("AT+CMGF=1", INIT_TIMEOUT_MS) ||
        at_simple("AT+CSCS=\"UCS2\"", INIT_TIMEOUT_MS) ||
        at_simple("AT+CSMP=17,167,0,8", INIT_TIMEOUT_MS)) {
        at_fail();
        return err_json(out, cap, "cannot configure UCS2 SMS encoding; message not sent");
    }

    char *num_hex = utf8_to_ucs2hex(number);
    char *txt_hex = utf8_to_ucs2hex(text);
    if (!num_hex || !txt_hex) { free(num_hex); free(txt_hex); return err_json(out, cap, "oom"); }

    char cmd[600], r[1024];
    snprintf(cmd, sizeof cmd, "AT+CMGS=\"%s\"", num_hex);
    int rc = at_transact(cmd, r, sizeof r, PROMPT_TIMEOUT_MS, 1);
    if (rc != 0) { free(num_hex); free(txt_hex); at_fail();
                   return err_json(out, cap, "no CMGS prompt"); }

    /* 正文 + Ctrl-Z（UCS2 hex） */
    static char payload[16384];
    int pn = snprintf(payload, sizeof payload, "%s\x1a", txt_hex);
    free(num_hex); free(txt_hex);
    if (pn <= 0 || (size_t)pn >= sizeof payload) return err_json(out, cap, "text too long");
    if (write(g_fd, payload, (size_t)pn) != (ssize_t)pn) { at_fail();
                   return err_json(out, cap, "serial write failed"); }

    static char r2[2048];
    r2[0] = 0;
    rc = at_transact("", r2, sizeof r2, send_timeout_ms(), 0);
    char *mr = rc == 0 ? strstr(r2, "+CMGS:") : NULL;
    g_cache_valid = 0;
    if (rc == 1) {
        const char *em = strstr(r2, "+CMS ERROR") ? "CMS ERROR" : "AT ERROR";
        return err_json(out, cap, em); /* 明确拒绝（#16） */
    }
    if (rc != 0 || !mr) {
        /* 超时：结果未知——响应体明确标注，不能当成功也不能当确定失败 */
        return err_json(out, cap, "send result unknown (timeout)");
    }
    int mrv = atoi(mr + 6);
    snprintf(out, cap, "{\"ok\":true,\"mr\":%d}", mrv);
    return 0;
}

/* ---------- 删除（#17：身份一致性检查） ---------- */
int at_sms_delete(int index, const char *expect_addr, const char *expect_text,
                  char *out, size_t cap) {
    if (at_ready()) return err_json(out, cap, "at unavailable");
    if (index < 1 || index > 255) return err_json(out, cap, "invalid index");
    /* 强制刷新：不能基于旧缓存快照决定删除 */
    int rc = refresh_cache();
    if (rc < 0) return err_json(out, cap, "at unavailable");
    if (rc == 2) return err_json(out, cap, "SMS storage selection failed on device AT port");
    if (rc > 0) {
        char msg[128];
        if (g_last_cms_error[0]) snprintf(msg, sizeof msg, "CMS ERROR on list (%s)", g_last_cms_error);
        else snprintf(msg, sizeof msg, "CMS ERROR on list");
        return err_json(out, cap, msg);
    }
    const sms_rec_t *hit = NULL;
    for (int i = 0; i < g_msg_count; i++) {
        if (g_msgs[i].index == index) { hit = &g_msgs[i]; break; }
    }
    if (!hit) return err_json(out, cap, "index not found (slot may be reused or empty)");
    if (expect_addr && expect_addr[0] && strcmp(hit->addr, expect_addr))
        return err_json(out, cap, "identity mismatch: addr changed");
    if (expect_text && expect_text[0] && strcmp(hit->text, expect_text))
        return err_json(out, cap, "identity mismatch: text changed");
    char cmd[48];
    snprintf(cmd, sizeof cmd, "AT+CMGD=%d", index);
    rc = at_transact(cmd, NULL, 0, DEL_TIMEOUT_MS, 0);
    if (rc < 0) { at_fail(); return err_json(out, cap, "at unavailable"); }
    g_cache_valid = 0;
    if (rc > 0) return err_json(out, cap, "delete rejected");
    snprintf(out, cap, "{\"ok\":true}");
    return 0;
}
