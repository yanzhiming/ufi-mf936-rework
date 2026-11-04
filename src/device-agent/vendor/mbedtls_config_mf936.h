/*
 * mbedTLS 3.6 配置：MF936 云端 agent 专用（TLS 1.2 客户端，ECDHE-RSA + AES-GCM）
 *
 * 目标：只保留 ufi-sms.atour.life 所需能力，缩小 flash 与握手/常驻 RAM。
 * 构建时由 scripts/deploy/build-mbedtls.sh 复制为 mbedtls_config.h，
 * 因此库与 agent 必须使用同一份配置（结构体大小与配置相关）。
 */
#ifndef MBEDTLS_CONFIG_MF936_H
#define MBEDTLS_CONFIG_MF936_H

/* ---------- 系统 ---------- */
#define MBEDTLS_HAVE_ASM
#define MBEDTLS_HAVE_TIME
#define MBEDTLS_HAVE_TIME_DATE      /* 证书有效期校验依赖设备时钟（已修复 NTP） */

/* ---------- TLS 特性 ---------- */
#define MBEDTLS_KEY_EXCHANGE_ECDHE_RSA_ENABLED
#define MBEDTLS_SSL_PROTO_TLS1_2
#define MBEDTLS_SSL_SERVER_NAME_INDICATION
#define MBEDTLS_SSL_EXTENDED_MASTER_SECRET
/* 不保留对端证书：验证在握手内完成，仅需 verify_result，可省一份证书链 RAM */
/* #define MBEDTLS_SSL_KEEP_PEER_CERTIFICATE */

/* ---------- 模块 ---------- */
#define MBEDTLS_AES_C
#define MBEDTLS_ASN1_PARSE_C
#define MBEDTLS_BASE64_C
#define MBEDTLS_BIGNUM_C
#define MBEDTLS_CIPHER_C
#define MBEDTLS_CTR_DRBG_C
#define MBEDTLS_ECDH_C
#define MBEDTLS_ECP_C
#define MBEDTLS_ENTROPY_C
#define MBEDTLS_ERROR_C
#define MBEDTLS_FS_IO
#define MBEDTLS_GCM_C
#define MBEDTLS_MD_C
#define MBEDTLS_OID_C
#define MBEDTLS_PEM_PARSE_C
#define MBEDTLS_PK_C
#define MBEDTLS_PK_PARSE_C
#define MBEDTLS_PKCS1_V15
#define MBEDTLS_PKCS1_V21
#define MBEDTLS_RSA_C
#define MBEDTLS_SHA256_C
#define MBEDTLS_SHA512_C             /* SHA-384：AES-256-GCM-SHA384 的 PRF */
#define MBEDTLS_SSL_CLI_C
#define MBEDTLS_SSL_TLS_C
#define MBEDTLS_X509_CRT_PARSE_C
#define MBEDTLS_X509_RSASSA_PSS_SUPPORT
#define MBEDTLS_X509_USE_C

/* ---------- 曲线 ---------- */
#define MBEDTLS_ECP_DP_SECP256R1_ENABLED
#define MBEDTLS_ECP_NIST_OPTIM

/* ---------- 缓冲区 ---------- */
/* 入站保持 16 KiB（服务端 TLS 记录上限）；出站请求体很小，4 KiB 足够 */
#define MBEDTLS_SSL_OUT_CONTENT_LEN 4096

#endif /* MBEDTLS_CONFIG_MF936_H */
