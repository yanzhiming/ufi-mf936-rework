/* openssl_mini.h - 精简 OpenSSL 3.x ABI 声明（免开发头文件）
 * 链接 alpine rootfs 的 libssl.so.3 / libcrypto.so.3（ARM 设备）
 * 或系统 /lib64/libssl.so.3（x86 本机测试）。
 * 仅声明本项目用到的函数与常量，签名与官方 openssl/ssl.h 一致。
 */
#ifndef OPENSSL_MINI_H
#define OPENSSL_MINI_H
#include <stddef.h>

typedef struct ssl_ctx_st SSL_CTX;
typedef struct ssl_st SSL;
typedef struct ssl_method_st SSL_METHOD;
typedef struct bio_st BIO;
typedef struct x509_store_ctx_st X509_STORE_CTX;

#define SSL_VERIFY_NONE 0
#define SSL_VERIFY_PEER 1
#define SSL_ERROR_ZERO_RETURN 6
#define SSL_ERROR_WANT_READ   2
#define SSL_ERROR_WANT_WRITE  3
#define SSL_ERROR_SYSCALL     5
#define SSL_ERROR_SSL         1

/* 证书校验结果（ssl.h 的 X509_V_* 子集） */
#define X509_V_OK 0
#define X509_V_ERR_CERT_HAS_EXPIRED 10
#define X509_V_ERR_CERT_NOT_YET_VALID 9
#define X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT_LOCALLY 20
#define X509_V_ERR_SELF_SIGNED_CERT_IN_CHAIN 19
#define X509_V_ERR_DEPTH_ZERO_SELF_SIGNED_CERT 18
#define X509_V_ERR_CERT_UNTRUSTED 20  /* 与 GET_ISSUER 同值不同名，保留主判定 */

extern const SSL_METHOD *TLS_client_method(void);
extern SSL_CTX *SSL_CTX_new(const SSL_METHOD *meth);
extern void SSL_CTX_free(SSL_CTX *ctx);
extern void SSL_CTX_set_verify(SSL_CTX *ctx, int mode, void *cb);
extern long SSL_CTX_set_options(SSL_CTX *ctx, long op);
extern int SSL_CTX_load_verify_locations(SSL_CTX *ctx, const char *ca_file,
                                         const char *ca_dir);
extern int SSL_CTX_set_default_verify_paths(SSL_CTX *ctx);
#define SSL_OP_NO_SSLv3 0x02000000L

extern SSL *SSL_new(SSL_CTX *ctx);
extern void SSL_free(SSL *ssl);
extern int  SSL_set_fd(SSL *ssl, int fd);
extern int  SSL_connect(SSL *ssl);
extern int  SSL_write(SSL *ssl, const void *buf, int num);
extern int  SSL_read(SSL *ssl, void *buf, int num);
extern int  SSL_shutdown(SSL *ssl);
extern int  SSL_get_error(const SSL *ssl, int ret);
/* 主机名与证书链校验（审查修复 #4） */
extern int  SSL_set1_host(SSL *ssl, const char *host);
extern int  SSL_set_tlsext_host_name(SSL *ssl, const char *name);
extern long SSL_get_verify_result(const SSL *ssl);
/* SSL_ctrl 用于 SNI 宏展开 */
extern long SSL_ctrl(SSL *ssl, int cmd, long larg, void *parg);
#define SSL_CTRL_SET_TLSEXT_HOSTNAME 55
#define TLSEXT_NAMETYPE_host_name 0
#undef SSL_set_tlsext_host_name
#define SSL_set_tlsext_host_name(ssl, name) \
    SSL_ctrl((ssl), SSL_CTRL_SET_TLSEXT_HOSTNAME, TLSEXT_NAMETYPE_host_name, (void *)(name))

#endif /* OPENSSL_MINI_H */
