/* http.c - 精简 HTTPS 客户端（自研，替代 libcurl）
 *
 * 仅实现本项目需要的能力：
 *   - HTTPS（TLS）GET/POST，HTTP/1.1，SNI
 *   - 自定义请求头、请求体
 *   - 响应：状态码 + body（支持 Content-Length 与 chunked）
 * 安全（审查修复 #4）：默认校验 CA 证书链与主机名（SSL_set1_host）；
 *   CA 路径可配置（ca_file），无可用 CA 时失败而不是降级为不校验；
 *   仅当配置显式 tls_insecure=1 才跳过（用于隔离调试，会打印告警）。
 *   证书有效期由握手按设备系统时间判定：设备时钟错误会以明确错误暴露。
 * 内存：响应缓冲与分块缓冲为静态分配，控制 ARM 调用链栈占用（#12）。
 */
#include "agent.h"
#include "../vendor/openssl_mini.h"
#include <sys/socket.h>
#include <sys/time.h>
#include <netdb.h>
#include <unistd.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <strings.h>

#define RESP_MAX (64 * 1024)
#define DEFAULT_CA_FILE "/etc/ssl/certs/ca-certificates.crt"

static char g_ca_file[MAX_PATH_LEN];
static int  g_tls_insecure = 0;

/* cloud_init 调用：注入 TLS 配置 */
void http_set_tls_config(const config_t *cfg) {
    snprintf(g_ca_file, sizeof g_ca_file, "%s", cfg ? cfg->ca_file : "");
    g_tls_insecure = cfg ? cfg->tls_insecure : 0;
}

void http_global_init(void) {} /* 兼容旧接口 */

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

/* ---------- TCP 连接（带超时） ---------- */
static int tcp_connect(const char *host, int port, int timeout_sec) {
    struct addrinfo hints, *res = NULL, *rp;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) return -1;

    int fd = -1;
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
        /* 非阻塞 connect + select 超时 */
        int flags = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        int rc = connect(fd, rp->ai_addr, rp->ai_addrlen);
        if (rc != 0 && errno != EINPROGRESS) { close(fd); fd = -1; continue; }
        if (rc != 0) {
            fd_set wfds;
            FD_ZERO(&wfds);
            FD_SET(fd, &wfds);
            struct timeval tv = { timeout_sec, 0 };
            if (select(fd + 1, NULL, &wfds, NULL, &tv) <= 0) {
                close(fd); fd = -1; continue;
            }
            int err = 0;
            socklen_t elen = sizeof err;
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &elen);
            if (err != 0) { close(fd); fd = -1; continue; }
        }
        fcntl(fd, F_SETFL, flags); /* 恢复阻塞 */
        break;
    }
    freeaddrinfo(res);
    if (fd >= 0) {
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        struct timeval tv = { 30, 0 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    }
    return fd;
}

/* ---------- 响应缓冲（静态：避开 128KiB 栈限制，单线程使用） ---------- */
typedef struct {
    char  buf[RESP_MAX + 8];
    size_t len;
} rbuf_t;
static rbuf_t g_rbuf;
static char g_chunk[4096];

static int rbuf_append(rbuf_t *b, const char *data, size_t n) {
    if (b->len + n > RESP_MAX) n = RESP_MAX - b->len; /* 超限截断 */
    memcpy(b->buf + b->len, data, n);
    b->len += n;
    b->buf[b->len] = 0;
    return 0;
}

/* 从响应头提取 Content-Length；返回 header 结束位置（含 \r\n\r\n） */
static ssize_t find_header_end(const char *buf, size_t len) {
    for (size_t i = 0; i + 3 < len; i++)
        if (buf[i] == '\r' && buf[i+1] == '\n' && buf[i+2] == '\r' && buf[i+3] == '\n')
            return (ssize_t)(i + 4);
    return -1;
}

static long parse_status(const char *hdr, size_t hl) {
    /* HTTP/1.1 200 OK */
    (void)hl;
    const char *p = strchr(hdr, ' ');
    return p ? atol(p + 1) : 0;
}

static long parse_content_length(const char *hdr) {
    const char *p = strcasestr(hdr, "content-length:");
    return p ? atol(p + 15) : -1;
}

/* 把校验失败映射为可操作的提示（含设备时间问题的线索） */
static const char *verify_hint(long err) {
    switch (err) {
    case X509_V_OK: return "ok";
    case X509_V_ERR_CERT_HAS_EXPIRED:
    case X509_V_ERR_CERT_NOT_YET_VALID:
        return "certificate validity check failed: check device system time (NTP)";
    case X509_V_ERR_SELF_SIGNED_CERT_IN_CHAIN:
    case X509_V_ERR_DEPTH_ZERO_SELF_SIGNED_CERT:
        return "self-signed certificate: CA chain does not cover the endpoint";
    default:
        return "certificate chain not trusted; check ca_file configuration";
    }
}

/* ---------- 主入口 ---------- */
int http_request(const char *method, const char *url,
                 const char *const *headers,
                 const char *body, int timeout_sec, http_resp_t *out) {
    memset(out, 0, sizeof *out);
    url_parts_t u;
    if (parse_url(url, &u) != 0) {
        LOG_E("仅支持 https:// URL: %s", url);
        return -1;
    }

    int fd = tcp_connect(u.host, u.port, timeout_sec);
    if (fd < 0) {
        LOG_E("TCP 连接失败 %s:%d", u.host, u.port);
        return -1;
    }

    /* TLS 握手：校验证书链与主机名（#4） */
    const SSL_METHOD *meth = TLS_client_method();
    SSL_CTX *ctx = SSL_CTX_new(meth);
    if (!ctx) { close(fd); return -1; }
    bool insecure = g_tls_insecure != 0;
    if (insecure)
        LOG_W("tls_insecure=1：跳过证书与主机名校验（仅限隔离调试，禁止用于生产）");
    SSL_CTX_set_verify(ctx, insecure ? SSL_VERIFY_NONE : SSL_VERIFY_PEER, NULL);
    SSL_CTX_set_options(ctx, SSL_OP_NO_SSLv3);
    if (!insecure) {
        const char *ca = g_ca_file[0] ? g_ca_file : DEFAULT_CA_FILE;
        if (SSL_CTX_load_verify_locations(ctx, ca, NULL) != 1) {
            /* 尝试系统默认路径，仍失败则拒绝连接而不是降级 */
            if (SSL_CTX_set_default_verify_paths(ctx) != 1) {
                LOG_E("无法加载 CA 证书 %s： refusing to connect without verification", ca);
                SSL_CTX_free(ctx);
                close(fd);
                return -1;
            }
        }
    }
    SSL *ssl = SSL_new(ctx);
    if (!ssl ||
        (!insecure && SSL_set1_host(ssl, u.host) != 1) ||
        SSL_set_tlsext_host_name(ssl, u.host) != 1 ||
        SSL_set_fd(ssl, fd) != 1 || SSL_connect(ssl) != 1) {
        LOG_E("TLS 握手失败 %s（证书链/主机名/时间或网络问题）", u.host);
        if (ssl) SSL_free(ssl);
        SSL_CTX_free(ctx);
        close(fd);
        return -1;
    }
    if (!insecure) {
        long vr = SSL_get_verify_result(ssl);
        if (vr != X509_V_OK) {
            LOG_E("证书校验失败 %s: %ld (%s)", u.host, vr, verify_hint(vr));
            SSL_free(ssl);
            SSL_CTX_free(ctx);
            close(fd);
            return -1;
        }
    }

    /* 构造请求 */
    char req[4096];
    int n = snprintf(req, sizeof req, "%s %s HTTP/1.1\r\nHost: %s\r\n"
                     "Connection: close\r\nContent-Type: application/json\r\n"
                     "Content-Length: %zu\r\n",
                     method, u.path, u.host,
                     body ? strlen(body) : 0);
    if (headers)
        for (int i = 0; headers[i] && n < (int)sizeof req - 256; i++)
            n += snprintf(req + n, sizeof req - n, "%s\r\n", headers[i]);
    n += snprintf(req + n, sizeof req - n, "\r\n");
    if (SSL_write(ssl, req, n) != n ||
        (body && *body && SSL_write(ssl, body, strlen(body)) < 0)) {
        LOG_E("请求发送失败");
        goto fail;
    }

    /* 读响应 */
    {
        rbuf_t *rb = &g_rbuf;
        rb->len = 0;
        int r;
        bool hdr_done = false;
        long status = 0;
        long clen = -1;
        bool chunked = false;
        size_t body_start = 0;

        while ((r = SSL_read(ssl, g_chunk, sizeof g_chunk)) > 0) {
            rbuf_append(rb, g_chunk, (size_t)r);
            if (!hdr_done) {
                ssize_t he = find_header_end(rb->buf, rb->len);
                if (he < 0) {
                    if (rb->len >= RESP_MAX) break; /* 头异常超大 */
                    continue;
                }
                hdr_done = true;
                status = parse_status(rb->buf, (size_t)he);
                clen = parse_content_length(rb->buf);
                chunked = strcasestr(rb->buf, "transfer-encoding: chunked") != NULL;
                body_start = (size_t)he;
            }
            /* body 完整即停（Connection: close 也可等到 EOF，这里提前收） */
            if (hdr_done) {
                size_t blen = rb->len - body_start;
                if (clen >= 0 && blen >= (size_t)clen) break;
                if (chunked) {
                    const char *b = rb->buf + body_start;
                    if (b && strstr(b, "\r\n0\r\n")) break; /* 终止块 */
                }
            }
        }

        out->status = status;
        if (hdr_done && status > 0) {
            /* 剥离 chunked 编码 */
            const char *bp = rb->buf + body_start;
            size_t blen = rb->len - body_start;
            char *clean = malloc(blen + 1);
            if (!clean) goto fail;
            if (chunked) {
                size_t w = 0;
                const char *p = bp, *end = bp + blen;
                while (p < end) {
                    const char *crlf = strstr(p, "\r\n");
                    if (!crlf || crlf > end) break;
                    long sz = strtol(p, NULL, 16);
                    if (sz <= 0) break;
                    p = crlf + 2;
                    if (p + sz > end) sz = end - p;
                    memcpy(clean + w, p, (size_t)sz);
                    w += (size_t)sz;
                    p += sz + 2;
                }
                out->body = clean;
                out->body_len = w;
            } else {
                memcpy(clean, bp, blen);
                out->body = clean;
                out->body_len = blen;
            }
            out->body[out->body_len] = 0;
            LOG_D("http %s %s -> %ld body=%.200s", method, url, status, out->body);
        } else {
            LOG_E("响应无有效 HTTP 头 %s", url);
        }
    }

    SSL_shutdown(ssl);
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    close(fd);
    return out->status > 0 ? 0 : -1;

fail:
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    close(fd);
    return -1;
}
