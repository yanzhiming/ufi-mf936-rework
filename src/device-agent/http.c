/* http.c - 精简 HTTPS 客户端（mbedTLS 3.6，持久连接）
 *
 * 能力：
 *   - TLS 1.2（ECDHE-RSA + AES-GCM），SNI，校验证书链与主机名
 *   - 同一主机复用 TCP+TLS 连接（keep-alive），空闲超时或服务端关闭后重连
 *   - 自定义请求头/请求体；响应支持 Content-Length 与 chunked
 * 安全：默认校验 CA 链与主机名；CA 路径可配置（ca_file），无可用 CA 时
 *   拒绝连接而不是降级。仅当配置显式 tls_insecure=1 才跳过校验（隔离调试）。
 *   证书有效期按设备系统时间判定（时间已由 NTP 修复）。
 * 内存：响应缓冲与 mbedTLS 收发缓冲均较小，单线程使用；TLS 配置与 CA
 *   只在首次请求时初始化一次，之后复用。
 */
#include "agent.h"
#include "mbedtls/ssl.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/error.h"
#include "mbedtls/net_sockets.h"
#include <sys/socket.h>
#include <netdb.h>
#include <unistd.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <strings.h>

#define RESP_MAX (64 * 1024)
#define DEFAULT_CA_FILE "/etc/ssl/certs/ca-certificates.crt"
#define KEEPALIVE_IDLE_MS (45 * 1000)

/* ---------- 全局 TLS 配置（只初始化一次） ---------- */
static mbedtls_ssl_config g_conf;
static mbedtls_x509_crt g_ca;
static mbedtls_entropy_context g_entropy;
static mbedtls_ctr_drbg_context g_drbg;
static bool g_tls_up;
static bool g_tls_failed;
static char g_ca_file[MAX_PATH_LEN];
static int  g_tls_insecure;

/* ---------- 当前连接（单线程） ---------- */
typedef struct {
    int fd;
    mbedtls_ssl_context ssl;
    bool ssl_up;
    char host[256];
    int  port;
    long long last_used_ms;
} conn_t;
static conn_t g_conn = { .fd = -1 };

typedef struct {
    char  buf[RESP_MAX + 8];
    size_t len;
} rbuf_t;
static rbuf_t g_rbuf;
static char g_chunk[4096];

void http_global_init(void) {} /* 兼容旧接口 */

void http_set_tls_config(const config_t *cfg) {
    const char *ca = cfg ? cfg->ca_file : "";
    int insecure = cfg ? cfg->tls_insecure : 0;
    if (strcmp(ca, g_ca_file) == 0 && insecure == g_tls_insecure) return;
    if (g_conn.ssl_up) {
        (void)mbedtls_ssl_close_notify(&g_conn.ssl);
        mbedtls_ssl_free(&g_conn.ssl);
        g_conn.ssl_up = false;
    }
    if (g_conn.fd >= 0) { close(g_conn.fd); g_conn.fd = -1; }
    if (g_tls_up) {
        mbedtls_ssl_config_free(&g_conf);
        mbedtls_x509_crt_free(&g_ca);
        mbedtls_ctr_drbg_free(&g_drbg);
        mbedtls_entropy_free(&g_entropy);
        g_tls_up = false;
    }
    g_tls_failed = false;
    snprintf(g_ca_file, sizeof g_ca_file, "%s", ca);
    g_tls_insecure = insecure;
}

/* ---------- URL 解析：https://host[:port]/path ---------- */
typedef struct {
    char host[256];
    int  port;
    const char *path; /* 指向 url 内部，勿 free */
} url_parts_t;

static int parse_url(const char *url, url_parts_t *u) {
    memset(u, 0, sizeof *u);
    if (strncmp(url, "https://", 8) != 0) return -1;
    const char *hp = url + 8;
    const char *slash = strchr(hp, '/');
    const char *colon = strchr(hp, ':');
    size_t hl;
    if (colon && (!slash || colon < slash)) {
        hl = colon - hp;
        u->port = atoi(colon + 1);
    } else {
        hl = slash ? (size_t)(slash - hp) : strlen(hp);
        u->port = 443;
    }
    if (hl == 0 || hl >= sizeof u->host) return -1;
    memcpy(u->host, hp, hl);
    u->host[hl] = 0;
    u->path = slash ? slash : "/";
    return 0;
}

/* ---------- 通用 IO 等待（非阻塞 fd + poll 超时） ---------- */
static int wait_io(int fd, short events, long long deadline_ms) {
    while (!g_stop) { /* SIGTERM 后立即放弃等待，避免停止 agent 时卡满超时 */
        long long remain = deadline_ms - now_ms();
        if (remain < 0) remain = 0;
        struct pollfd p = { .fd = fd, .events = events, .revents = 0 };
        int r = poll(&p, 1, (int)remain);
        if (r > 0) return 0;
        if (r == 0) return -1;
        if (errno != EINTR) return -1;
    }
    return -1;
}

/* ---------- TCP 连接（非阻塞 connect + 超时） ---------- */
static int tcp_connect(const char *host, int port, int timeout_sec) {
    struct addrinfo hints, *res = NULL, *rp;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) return -1;

    int fd = -1;
    long long deadline = now_ms() + (long long)timeout_sec * 1000;
    for (rp = res; rp; rp = rp->ai_next) {
        struct sockaddr_in *sin = (struct sockaddr_in *)rp->ai_addr;
        if (rp->ai_family == AF_INET6) {
            struct sockaddr_in6 *s6 = (struct sockaddr_in6 *)rp->ai_addr;
            s6->sin6_port = htons(port);
        } else {
            sin->sin_port = htons(port);
        }
        fd = socket(rp->ai_family, SOCK_STREAM, 0);
        if (fd < 0) continue;
        int flags = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        int rc = connect(fd, rp->ai_addr, rp->ai_addrlen);
        if (rc != 0 && errno != EINPROGRESS) { close(fd); fd = -1; continue; }
        if (rc != 0) {
            if (wait_io(fd, POLLOUT, deadline) != 0) {
                close(fd); fd = -1; continue;
            }
            int err = 0;
            socklen_t elen = sizeof err;
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &elen);
            if (err != 0) { close(fd); fd = -1; continue; }
        }
        break; /* 保持非阻塞，后续读写统一由 poll 控制超时 */
    }
    freeaddrinfo(res);
    if (fd >= 0) {
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    }
    return fd;
}

/* ---------- mbedTLS BIO ---------- */
static int net_send(void *ctx, const unsigned char *buf, size_t len) {
    int fd = *(int *)ctx;
    ssize_t n = send(fd, buf, len, MSG_NOSIGNAL);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            return MBEDTLS_ERR_SSL_WANT_WRITE;
        return MBEDTLS_ERR_NET_SEND_FAILED;
    }
    return (int)n;
}

static int net_recv(void *ctx, unsigned char *buf, size_t len) {
    int fd = *(int *)ctx;
    ssize_t n = recv(fd, buf, len, 0);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            return MBEDTLS_ERR_SSL_WANT_READ;
        return MBEDTLS_ERR_NET_RECV_FAILED;
    }
    return (int)n; /* 0 = 对端关闭 */
}

static const char *tls_err(int ret) {
    switch (ret) {
    case MBEDTLS_ERR_NET_SEND_FAILED: return "net send failed";
    case MBEDTLS_ERR_NET_RECV_FAILED: return "net recv failed";
    case MBEDTLS_ERR_NET_CONN_RESET:  return "connection reset by peer";
    default: break;
    }
    static char buf[128];
    mbedtls_strerror(ret, buf, sizeof buf);
    return buf;
}

/* ---------- TLS 配置初始化 ---------- */
static int tls_setup(void) {
    mbedtls_ssl_config_init(&g_conf);
    mbedtls_x509_crt_init(&g_ca);
    mbedtls_entropy_init(&g_entropy);
    mbedtls_ctr_drbg_init(&g_drbg);
    g_tls_up = true; /* 四个上下文均已初始化，后续可安全 free */

    static const char pers[] = "mf936-agent";
    int ret = mbedtls_ctr_drbg_seed(&g_drbg, mbedtls_entropy_func, &g_entropy,
                                    (const unsigned char *)pers, sizeof pers - 1);
    if (ret != 0) {
        LOG_E("mbedTLS DRBG 初始化失败: %s", tls_err(ret));
        return -1;
    }
    ret = mbedtls_ssl_config_defaults(&g_conf, MBEDTLS_SSL_IS_CLIENT,
                                      MBEDTLS_SSL_TRANSPORT_STREAM,
                                      MBEDTLS_SSL_PRESET_DEFAULT);
    if (ret != 0) {
        LOG_E("mbedTLS 配置初始化失败: %s", tls_err(ret));
        return -1;
    }
    mbedtls_ssl_conf_rng(&g_conf, mbedtls_ctr_drbg_random, &g_drbg);
    mbedtls_ssl_conf_min_tls_version(&g_conf, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(&g_conf, MBEDTLS_SSL_VERSION_TLS1_2);
    if (g_tls_insecure) {
        LOG_W("tls_insecure=1：跳过证书与主机名校验（仅限隔离调试，禁止用于生产）");
        mbedtls_ssl_conf_authmode(&g_conf, MBEDTLS_SSL_VERIFY_NONE);
    } else {
        const char *ca = g_ca_file[0] ? g_ca_file : DEFAULT_CA_FILE;
        mbedtls_ssl_conf_authmode(&g_conf, MBEDTLS_SSL_VERIFY_REQUIRED);
        ret = mbedtls_x509_crt_parse_file(&g_ca, ca);
        if (ret < 0) {
            LOG_E("无法加载 CA 证书 %s: %s（拒绝在未验证时连接）", ca, tls_err(ret));
            return -1;
        }
        mbedtls_ssl_conf_ca_chain(&g_conf, &g_ca, NULL);
    }
    return 0;
}

/* ---------- 连接生命周期 ---------- */
static void conn_close(void) {
    if (g_conn.ssl_up) {
        (void)mbedtls_ssl_close_notify(&g_conn.ssl);
        mbedtls_ssl_free(&g_conn.ssl);
        g_conn.ssl_up = false;
    }
    if (g_conn.fd >= 0) {
        close(g_conn.fd);
        g_conn.fd = -1;
    }
    g_conn.host[0] = 0;
}

static int ssl_handshake(long long deadline) {
    for (;;) {
        int ret = mbedtls_ssl_handshake(&g_conn.ssl);
        if (ret == 0) return 0;
        if (ret == MBEDTLS_ERR_SSL_WANT_READ) {
            if (wait_io(g_conn.fd, POLLIN, deadline) != 0) {
                LOG_E("TLS 握手超时");
                return -1;
            }
            continue;
        }
        if (ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if (wait_io(g_conn.fd, POLLOUT, deadline) != 0) {
                LOG_E("TLS 握手超时");
                return -1;
            }
            continue;
        }
        LOG_E("TLS 握手失败: %s", tls_err(ret));
        return -1;
    }
}

static int conn_open(const char *host, int port, int timeout_sec) {
    conn_close();
    if (g_tls_failed) return -1;
    if (!g_tls_up && tls_setup() != 0) {
        g_tls_failed = true;
        return -1;
    }

    int fd = tcp_connect(host, port, timeout_sec);
    if (fd < 0) {
        LOG_E("TLS TCP 连接失败（host=%s port=%d）", host, port);
        return -1;
    }
    mbedtls_ssl_init(&g_conn.ssl);
    g_conn.ssl_up = true;
    g_conn.fd = fd;

    int ret = mbedtls_ssl_setup(&g_conn.ssl, &g_conf);
    if (ret == 0) ret = mbedtls_ssl_set_hostname(&g_conn.ssl, host);
    if (ret != 0) {
        LOG_E("TLS 会话初始化失败: %s", tls_err(ret));
        conn_close();
        return -1;
    }
    mbedtls_ssl_set_bio(&g_conn.ssl, &g_conn.fd, net_send, net_recv, NULL);
    if (ssl_handshake(now_ms() + (long long)timeout_sec * 1000) != 0) {
        conn_close();
        return -1;
    }
    if (!g_tls_insecure) {
        uint32_t vr = mbedtls_ssl_get_verify_result(&g_conn.ssl);
        if (vr != 0) {
            char info[256] = "";
            mbedtls_x509_crt_verify_info(info, sizeof info, "", vr);
            LOG_E("证书校验失败 %s: %s（检查设备时间/CA 配置）", host, info);
            conn_close();
            return -1;
        }
    }
    snprintf(g_conn.host, sizeof g_conn.host, "%s", host);
    g_conn.port = port;
    g_conn.last_used_ms = now_ms();
    LOG_D("TLS 已连接 %s:%d %s %s", host, port,
          mbedtls_ssl_get_version(&g_conn.ssl),
          mbedtls_ssl_get_ciphersuite(&g_conn.ssl));
    return 0;
}

/* ---------- 收发 ---------- */
static int ssl_write_all(const char *buf, size_t len, long long deadline) {
    size_t off = 0;
    while (off < len) {
        int ret = mbedtls_ssl_write(&g_conn.ssl,
                                    (const unsigned char *)buf + off, len - off);
        if (ret > 0) { off += (size_t)ret; continue; }
        if (ret == MBEDTLS_ERR_SSL_WANT_READ) {
            if (wait_io(g_conn.fd, POLLIN, deadline) != 0) return -1;
            continue;
        }
        if (ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if (wait_io(g_conn.fd, POLLOUT, deadline) != 0) return -1;
            continue;
        }
        LOG_E("HTTPS 发送失败: %s", tls_err(ret));
        return -1;
    }
    return 0;
}

/* >0=读取字节数，0=对端关闭，-1=失败/超时。
 * quiet=true 用于复用连接的首包：服务端空闲超时关闭属正常现象，降级为 DEBUG。 */
static int ssl_read_some(char *buf, size_t cap, long long deadline, bool quiet) {
    for (;;) {
        int ret = mbedtls_ssl_read(&g_conn.ssl, (unsigned char *)buf, cap);
        if (ret > 0) return ret;
        if (ret == 0 || ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return 0;
        if (ret == MBEDTLS_ERR_SSL_WANT_READ) {
            if (wait_io(g_conn.fd, POLLIN, deadline) != 0) {
                LOG_W("HTTPS 读取超时");
                return -1;
            }
            continue;
        }
        if (ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if (wait_io(g_conn.fd, POLLOUT, deadline) != 0) {
                LOG_W("HTTPS 读取超时");
                return -1;
            }
            continue;
        }
        if (quiet) LOG_D("复用连接已被服务端关闭: %s", tls_err(ret));
        else LOG_E("HTTPS 读取失败: %s", tls_err(ret));
        return -1;
    }
}

/* ---------- 响应解析 ---------- */
static ssize_t find_header_end(const char *buf, size_t len) {
    for (size_t i = 0; i + 3 < len; i++)
        if (buf[i] == '\r' && buf[i+1] == '\n' && buf[i+2] == '\r' && buf[i+3] == '\n')
            return (ssize_t)(i + 4);
    return -1;
}

static long parse_status(const char *hdr, size_t hl) {
    (void)hl;
    const char *p = strchr(hdr, ' ');
    return p ? atol(p + 1) : 0;
}

static bool hdr_has(const char *hdr, size_t hl, const char *needle) {
    size_t nl = strlen(needle);
    for (size_t i = 0; i + nl <= hl; i++)
        if (strncasecmp(hdr + i, needle, nl) == 0) return true;
    return false;
}

static long parse_content_length(const char *hdr, size_t hl) {
    static const char key[] = "content-length:";
    for (size_t i = 0; i + sizeof key - 1 <= hl; i++)
        if (strncasecmp(hdr + i, key, sizeof key - 1) == 0)
            return atol(hdr + i + sizeof key - 1);
    return -1;
}

/* chunked 完整性扫描：1=完成(0/1)，0=数据不足，-1=格式错误 */
static int chunked_scan(const char *p, size_t len, size_t *decoded) {
    size_t i = 0, total = 0;
    for (;;) {
        const char *crlf = memmem(p + i, len - i, "\r\n", 2);
        if (!crlf) return 0;
        char *end = NULL;
        unsigned long sz = strtoul(p + i, &end, 16);
        if (end == p + i || end > crlf || sz > RESP_MAX) return -1;
        i = (size_t)(crlf - p) + 2;
        if (sz == 0) {
            for (;;) { /* trailer：直到空行 */
                const char *t = memmem(p + i, len - i, "\r\n", 2);
                if (!t) return 0;
                size_t line = (size_t)(t - (p + i));
                i = (size_t)(t - p) + 2;
                if (line == 0) { *decoded = total; return 1; }
            }
        }
        if (len - i < (size_t)sz + 2) return 0;
        if (p[i + sz] != '\r' || p[i + sz + 1] != '\n') return -1;
        i += (size_t)sz + 2;
        total += (size_t)sz;
        if (total > RESP_MAX) return -1;
    }
}

static size_t chunked_decode(const char *p, size_t len, char *out) {
    size_t i = 0, w = 0;
    for (;;) {
        const char *crlf = memmem(p + i, len - i, "\r\n", 2); /* 调用前已扫描通过 */
        if (!crlf) break;
        unsigned long sz = strtoul(p + i, NULL, 16);
        i = (size_t)(crlf - p) + 2;
        if (sz == 0) break;
        memcpy(out + w, p + i, (size_t)sz);
        w += (size_t)sz;
        i += (size_t)sz + 2;
    }
    return w;
}

static int rbuf_append(rbuf_t *b, const char *data, size_t n) {
    if (b->len >= RESP_MAX) return -1;
    if (n > RESP_MAX - b->len) n = RESP_MAX - b->len;
    memcpy(b->buf + b->len, data, n);
    b->len += n;
    b->buf[b->len] = 0;
    return 0;
}

/* 返回 0=成功，-1=失败，-2=复用连接上未收到任何响应字节（可安全重连重试） */
static int read_response(const char *method, http_resp_t *out, int timeout_sec,
                         bool *close_after, bool quiet) {
    rbuf_t *rb = &g_rbuf;
    rb->len = 0;
    rb->buf[0] = 0;

    bool hdr_done = false, complete = false, bad = false;
    long status = 0, clen = -1;
    bool chunked = false;
    size_t body_start = 0, decoded = 0;
    long long deadline = now_ms() + (long long)timeout_sec * 1000;

    for (;;) {
        if (rb->len >= RESP_MAX) { bad = true; break; }
        int r = ssl_read_some(g_chunk, sizeof g_chunk, deadline, quiet);
        if (r > 0) {
            if (rbuf_append(rb, g_chunk, (size_t)r) != 0) { bad = true; break; }
            if (!hdr_done) {
                ssize_t he = find_header_end(rb->buf, rb->len);
                if (he > 0) {
                    hdr_done = true;
                    body_start = (size_t)he;
                    status = parse_status(rb->buf, body_start);
                    clen = parse_content_length(rb->buf, body_start);
                    chunked = hdr_has(rb->buf, body_start, "transfer-encoding: chunked");
                }
            }
            if (hdr_done) {
                size_t blen = rb->len - body_start;
                if (status == 204 || status == 304) { /* 无响应体 */
                    decoded = 0;
                    complete = true;
                    break;
                }
                if (chunked) {
                    int c = chunked_scan(rb->buf + body_start, blen, &decoded);
                    if (c == 1) { complete = true; break; }
                    if (c < 0) { bad = true; break; }
                } else if (clen >= 0) {
                    if (blen >= (size_t)clen) { decoded = (size_t)clen; complete = true; break; }
                }
                /* clen < 0 且非 chunked：close-delimited，读到 EOF 为止 */
            }
            continue;
        }

        /* r == 0（对端关闭）或 -1（失败/超时） */
        if (!hdr_done && rb->len == 0) return -2;
        if (r < 0) { bad = true; break; }
        if (hdr_done && !chunked && clen < 0) {
            decoded = rb->len - body_start;
            complete = true;
        }
        break;
    }

    if (!complete || status <= 0) {
        LOG_E("HTTPS 响应不完整或无效（status=%ld len=%zu chunked=%d%s）",
              status, rb->len, (int)chunked, bad ? " 解析错误" : "");
        return -1;
    }

    char *clean = malloc(decoded + 1);
    if (!clean) return -1;
    if (chunked) {
        decoded = chunked_decode(rb->buf + body_start, rb->len - body_start, clean);
    } else {
        memcpy(clean, rb->buf + body_start, decoded);
    }
    clean[decoded] = 0;
    out->status = status;
    out->body = clean;
    out->body_len = decoded;

    *close_after = false;
    if (strncmp(rb->buf, "HTTP/1.0", 8) == 0)
        *close_after = true;
    if (hdr_has(rb->buf, body_start, "connection: close"))
        *close_after = true;
    LOG_D("http %s -> %ld body_bytes=%zu", method, status, decoded);
    return 0;
}

/* ---------- 主入口 ---------- */
int http_request(const char *method, const char *url,
                 const char *const *headers,
                 const char *body, int timeout_sec, http_resp_t *out) {
    memset(out, 0, sizeof *out);
    url_parts_t u;
    if (parse_url(url, &u) != 0) {
        LOG_E("请求地址必须使用 HTTPS");
        return -1;
    }

    bool reused = g_conn.ssl_up && g_conn.port == u.port &&
                  strcmp(g_conn.host, u.host) == 0 &&
                  now_ms() - g_conn.last_used_ms < KEEPALIVE_IDLE_MS;
    if (!reused && conn_open(u.host, u.port, timeout_sec) != 0) return -1;

    char req[4096];
    int n = snprintf(req, sizeof req, "%s %s HTTP/1.1\r\nHost: %s\r\n"
                     "Connection: keep-alive\r\nContent-Type: application/json\r\n"
                     "Content-Length: %zu\r\n",
                     method, u.path, u.host,
                     body ? strlen(body) : 0);
    if (headers)
        for (int i = 0; headers[i] && n < (int)sizeof req - 256; i++)
            n += snprintf(req + n, sizeof req - n, "%s\r\n", headers[i]);
    n += snprintf(req + n, sizeof req - n, "\r\n");

    int attempts = reused ? 2 : 1;
    for (int attempt = 0; attempt < attempts; attempt++) {
        if (attempt > 0) {
            LOG_D("复用连接已失效，重连后重试 %s %s", method, u.path);
            if (conn_open(u.host, u.port, timeout_sec) != 0) return -1;
        }
        long long deadline = now_ms() + (long long)timeout_sec * 1000;
        if (ssl_write_all(req, (size_t)n, deadline) != 0 ||
            (body && *body && ssl_write_all(body, strlen(body), deadline) != 0)) {
            conn_close();
            if (attempt + 1 < attempts) continue;
            return -1;
        }
        bool close_after = true;
        int rc = read_response(method, out, timeout_sec, &close_after,
                               attempt == 0 && reused);
        if (rc == -2 && attempt + 1 < attempts) {
            conn_close();
            continue;
        }
        if (rc != 0) {
            conn_close();
            return -1;
        }
        if (close_after) conn_close();
        else g_conn.last_used_ms = now_ms();
        return 0;
    }
    conn_close();
    return -1;
}
