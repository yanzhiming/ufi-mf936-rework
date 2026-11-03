/* at_sms.h - ss-api 内置 AT 短信引擎（唯一 AT 口 owner：本固件为 /dev/rpm1）
 *
 * 设计要点：
 *  - 惰性初始化：首次调用时打开串口并下发初始化命令；失败置 DOWN，
 *    后续请求自动重试（服务不重启也能恢复）。
 *  - flock 独占：LOCK_EX|LOCK_NB，其他进程（如旧版 agent）打开会 EBUSY，
 *    作为"ss-api 持有串口"的握手信号。
 *  - 串行模型：ss-api 单线程 accept 循环，同一时刻只有一个 AT 事务，
 *    无需互斥；每个事务带超时，超时后关串口置 DOWN，下轮重开。
 *  - 缓存（审查修复 #15）：缓存解析后的全量列表（含收件/已发/草稿），
 *    10s TTL；unread 与 list 复用同一份全量数据，按请求分别过滤输出，
 *    count/unread 与返回数组保持一致。send/delete 后立即失效。
 *
 * 返回值约定（审查修复 #16）：0=成功且 out 已写入 ok:true JSON；
 * -1=失败且 out 已写入 ok:false JSON（调用方以 503 回应）。
 * CMGL 的 +CMS ERROR 等显式错误不再是"空列表成功"。
 */
#ifndef AT_SMS_H
#define AT_SMS_H

#include <stddef.h>

/* 初始化（幂等，失败返回 -1 且引擎保持 DOWN，可重试） */
int  at_sms_init(void);

/* 以下函数向 out 写入完整 JSON 响应体（含 {"ok":true/false,...}）。
 * 返回 0=成功，-1=失败（out 填入错误体，含 "at unavailable"）。 */

/* unread_only: 0=全部, 1=仅未读（对应 stat=all|unread） */
int  at_sms_list(int unread_only, char *out, size_t cap);
int  at_sms_unread(char *out, size_t cap);
int  at_sms_send(const char *number, const char *text, char *out, size_t cap);
/* index：设备存储槽号；expect_addr/expect_text 非空时先做身份一致性检查
 * （槽内消息的号码/正文与期望不符或槽已不存在时拒绝删除，防索引复用误删） */
int  at_sms_delete(int index, const char *expect_addr, const char *expect_text,
                   char *out, size_t cap);

#endif /* AT_SMS_H */
