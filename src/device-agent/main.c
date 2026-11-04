/* main.c - MF936 Cloud Agent 入口与主循环
 *
 * 职责（审查修复 #1 #2 #3 #12）：
 *  1. 收件链路：poll_inbox（仅明确收件状态）→ 先持久化 pending（带稳定 id）
 *               → 上报本条 → 云端 HTTP+业务 ok 均成功 → 按 id 原子确认
 *               → 身份校验后删除设备短信。上传失败不弹队列头，
 *                 其他记录不受影响；重试不预先移除唯一持久副本。
 *  2. 发送链路：claim（先持久化 CMD_PENDING）→ 执行 → 持久化结果状态
 *               （OK / FAIL / UNKNOWN，超时=UNKNOWN）→ 补报结果与 out 记录。
 *               崩溃恢复：PENDING 继续执行；待回报的补报；UNKNOWN 不自动重发。
 *  3. 启动恢复：pending 残留按 id 逐条重传，成功后确认+身份校验删除。
 *
 * 栈预算（#12）：设备历史栈软限制 128 KiB，大缓冲一律静态/堆分配，
 * 主调用链上的栈帧保持小尺寸（用 -fstack-usage 复核）。
 */
#include "agent.h"
#include <unistd.h>
#include <getopt.h>
#include <signal.h>
#include <sys/stat.h>

volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

/* ---------- util ---------- */
long long now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

void sleep_interruptible(int seconds) {
    for (int i = 0; i < seconds * 10 && !g_stop; i++) {
        struct timespec ts = { 0, 100 * 1000 * 1000 }; /* 100ms */
        nanosleep(&ts, NULL);
    }
}

/* 单轮处理条数上限；大数组静态分配，避免 128KiB 栈限制（#12） */
#define INBOX_BATCH 8
static sms_msg_t g_msgs[INBOX_BATCH];
static int g_dev_idx[INBOX_BATCH];
static cloud_cmd_t g_cmds[32];
static sms_msg_t g_out_msgs[4];
static char g_out_ids[4][64];

/* P1-6 死信：同一 pending id 连续 3 次 4xx 永久失败（如云端拒绝的非法号码）
 * 后移入 dead_letter.json，避免坏记录永久卡死队头、阻断其后所有上报。 */
#define PERMFAIL_DEAD_LIMIT 3
static char g_permfail_id[48];
static int g_permfail_count;

/* 记录一次永久失败；连续达到上限时移入死信。
 * 返回 1=已移入死信（队头前进），0=仍在队列（下轮继续重试）。 */
static int note_permfail(const char *id) {
    if (strcmp(g_permfail_id, id) != 0) {
        snprintf(g_permfail_id, sizeof g_permfail_id, "%s", id);
        g_permfail_count = 0;
    }
    g_permfail_count++;
    if (g_permfail_count < PERMFAIL_DEAD_LIMIT) return 0;
    LOG_E("pending id=%s 连续 %d 次永久失败（4xx），移入死信 dead_letter.json",
          id, g_permfail_count);
    if (store_pending_move_to_dead(id) != 0) {
        LOG_E("死信转移失败 id=%s（记录保留，下轮重试转移）", id);
        return 0; /* 计数不清零：下轮失败立即再次尝试转移 */
    }
    g_permfail_id[0] = 0;
    g_permfail_count = 0;
    return 1;
}

/* upload_and_confirm 的结果分类 */
#define UPLOAD_CONFIRMED 0  /* 云端已确认，队列记录已移除 */
#define UPLOAD_FAILED    1  /* 暂时性失败：队头不动，下轮重试 */
#define UPLOAD_DEAD      2  /* 已移入死信：队头前进 */

/* 上传一条并按 id 确认；删除设备原件前做身份一致性检查 */
static int upload_and_confirm(const sms_msg_t *m, const char *id,
                              int dev_idx, int delete_after) {
    bool dup = false, permfail = false;
    if (cloud_upload_message(m, &dup, &permfail) != 0) {
        if (permfail && note_permfail(id))
            return UPLOAD_DEAD;
        LOG_W("上报失败（number=%s），保留 pending 记录与设备原件，下轮重试",
              m->number);
        return UPLOAD_FAILED;
    }
    /* 上传成功：清除该 id 的连续失败计数（“连续”语义） */
    if (strcmp(g_permfail_id, id) == 0) {
        g_permfail_id[0] = 0;
        g_permfail_count = 0;
    }
    /* 云端 HTTP+业务结果均已成功：按 id 原子确认（只影响本条） */
    if (store_pending_confirm(id) != 0) {
        LOG_E("pending 确认失败 id=%s（记录保留，下轮重传由云端去重）", id);
        return UPLOAD_FAILED;
    }
    if (delete_after && dev_idx >= 0) {
        int rc = sms_delete(dev_idx, m->number, m->content);
        if (rc != 0)
            LOG_W("删除设备短信 idx=%d 失败或身份不匹配（云端已有，不重试误删）", dev_idx);
        else
            LOG_I("已删除设备短信 idx=%d", dev_idx);
    }
    return UPLOAD_CONFIRMED;
}

/* ---------- 收件链路 ---------- */
static void process_inbox(const config_t *cfg) {
    int n = sms_poll_inbox(g_msgs, g_dev_idx, INBOX_BATCH);
    if (n < 0) {
        LOG_W("poll_inbox 失败，跳过本轮");
        return;
    }
    for (int i = 0; i < n && !g_stop; i++) {
        int dev = g_dev_idx[i];
        /* 安全点①：先持久化（稳定 id），再上传 */
        char id[48];
        int rc = store_pending_add(&g_msgs[i], cfg->delete_after_upload ? dev : -1,
                                   cfg->delete_after_upload, id, sizeof id);
        if (rc < 0) {
            LOG_E("pending_add 失败，跳过该条（设备原件保留）");
            continue;
        }
        /* 上传本条并按 id 确认——不弹队列头，不会错删其他记录 */
        upload_and_confirm(&g_msgs[i], id, dev, cfg->delete_after_upload);
    }
    /* 重试 pending 残留（含上轮失败与历史崩溃恢复）：
     * 逐条 peek → 上传 → 成功才按 id 确认；队头入死信后继续下一条，
     * 其余失败立即结束本轮，唯一持久副本在确认前始终保留。 */
    int retry = 0;
    while (!g_stop && retry < 20) {
        int total = store_pending_count();
        if (total <= 0) break;
        sms_msg_t m;
        int dev = -1, del = 0;
        char id[48];
        if (store_pending_get(0, &m, &dev, &del, id, sizeof id) != 0) break;
        int st = upload_and_confirm(&m, id, dev, del);
        if (st == UPLOAD_DEAD) {
            /* P1-6：队头已入死信，前进继续尝试下一条（本轮上限不变） */
            retry++;
            continue;
        }
        if (store_pending_count() >= total) {
            /* 头条未能确认（上传失败或写回失败）：避免空转，结束本轮 */
            LOG_W("pending 重传失败，下轮继续（剩余 %d 条）", store_pending_count());
            break;
        }
        retry++;
    }
}

/* 从本地后台的持久 outbox 上传已发送短信。只有云端确认后才标记完成；
 * 失败或 ack 失败都留在设备队列，下一轮利用云端幂等去重重试。 */
static void process_local_outbox(void) {
    int n=sms_poll_outbox(g_out_msgs,g_out_ids,4);
    if(n<0){LOG_W("本地发送短信 outbox 读取失败");return;}
    for(int i=0;i<n&&!g_stop;i++){
        if(cloud_upload_out(&g_out_msgs[i])!=0){LOG_W("本地发送短信云端上报失败（记录保留）");continue;}
        if(sms_ack_outbox(g_out_ids[i])!=0) LOG_W("本地发送短信 ack 失败（云端已保存，将幂等重试）");
        else LOG_I("本地后台发送短信已同步云端");
    }
}

static void process_cloud_deletes(void) {
    char ids[4][64]; int n=sms_poll_cloud_deletes(ids,4);
    if(n<0){LOG_W("云端短信删除队列读取失败");return;}
    for(int i=0;i<n&&!g_stop;i++){
        if(cloud_delete_message(ids[i])==0){
            if(sms_ack_cloud_delete(ids[i])!=0)LOG_W("云端短信删除 ack 失败，将重试");
            else LOG_I("云端短信删除完成 id=%s",ids[i]);
        }
    }
}

/* ---------- 发送链路 ---------- */
static void execute_cmd(const cmd_rec_t *c) {
    int rc = sms_send(c->number, c->content, c->sim_slot);
    if (rc == SMS_SEND_OK) {
        store_cmd_set_state(c->id, CMD_EXEC_OK, NULL);
        LOG_I("指令 %s 已发送至 %s（待回报）", c->id, c->number);
    } else if (rc == SMS_SEND_UNKNOWN) {
        store_cmd_set_state(c->id, CMD_EXEC_UNKNOWN,
                            "RESULT_UNKNOWN: modem did not confirm in time; "
                            "outcome unknown, not retried automatically");
        LOG_E("指令 %s 发送结果未知（不自动重发，已记录待回报）", c->id);
    } else {
        char err[128];
        snprintf(err, sizeof err, "SEND_ERROR: sms_send rc=%d (definitive failure)", rc);
        store_cmd_set_state(c->id, CMD_EXEC_FAIL, err);
        LOG_E("指令 %s 发送失败（明确拒绝）", c->id);
    }
}

/* 补报：out 记录（仅已确认发出）与指令结果；成功后标记 DONE */
static void report_pass(void) {
    int total = store_cmd_count();
    for (int i = 0; i < total && !g_stop; i++) {
        cmd_rec_t r;
        if (store_cmd_get(i, &r) != 0) continue;
        if (r.state == CMD_DONE || !r.need_report) continue;
        if (r.state == CMD_EXEC_OK && !r.out_uploaded) {
            sms_msg_t out = {0};
            snprintf(out.number, sizeof out.number, "%s", r.number);
            snprintf(out.content, sizeof out.content, "%s", r.content);
            out.timestamp = now_ms();
            out.sim_slot = r.sim_slot;
            if (cloud_upload_out(&out) == 0)
                store_cmd_set_out_uploaded(r.id);
            else
                LOG_W("out 记录上报失败 id=%s（下轮补传）", r.id);
        }
        bool ok = (r.state == CMD_EXEC_OK);
        const char *err = ok ? NULL : (r.error[0] ? r.error : "execution failed");
        if (cloud_report_result(r.id, ok, err) == 0)
            store_cmd_report_done(r.id);
        else
            LOG_W("结果回报失败 id=%s（下轮补报）", r.id);
    }
}

static void process_commands(const config_t *cfg) {
    int limit = cfg->batch_limit;
    if (limit < 1) limit = 1;
    if (limit > 32) limit = 32;
    int n = cloud_fetch_commands(g_cmds, limit);
    if (n < 0) return;
    if (n > 0) LOG_I("认领到 %d 条指令", n);
    for (int i = 0; i < n && !g_stop; i++) {
        cloud_cmd_t *c = &g_cmds[i];
        cmd_rec_t rec;
        int r = store_cmd_claim(c->id, c->number, c->content, c->sim_slot, &rec);
        if (r < 0) {
            LOG_E("store_cmd_claim 失败，跳过 %s（防重复发送）", c->id);
            continue;
        }
        if (r == 1) {
            /* 已有记录：崩溃恢复或任务回退重发 */
            if (rec.state == CMD_PENDING) {
                LOG_I("指令 %s 恢复执行（上次在执行前中断）", c->id);
                execute_cmd(&rec);
            } else {
                /* EXEC_OK/FAIL/UNKNOWN 等待补报（report_pass 处理）；DONE 视为重复认领 */
                if (rec.state == CMD_DONE)
                    cloud_report_result(c->id, false, "DUPLICATE_LOCAL: already executed");
            }
            continue;
        }
        execute_cmd(&rec);
    }
    report_pass();
}

/* ---------- daemon 化 ---------- */
static void daemonize(void) {
    pid_t pid = fork();
    if (pid < 0) exit(1);
    if (pid > 0) exit(0);
    if (setsid() < 0) exit(1);
    pid = fork();
    if (pid < 0) exit(1);
    if (pid > 0) exit(0);
    umask(077); /* 日志与后建文件仅属主可读（含号码/正文） */
    chdir("/");
    /* 关闭标准流（日志走文件） */
    freopen("/dev/null", "r", stdin);
    freopen("/dev/null", "w", stdout);
    freopen("/dev/null", "w", stderr);
}

/* ---------- main ---------- */
static void usage(const char *prog) {
    fprintf(stderr,
        "mf936-cloud-agent v%s\n"
        "用法: %s [-c 配置文件] [-f 前台运行] [-t 单轮测试后退出]\n"
        "默认配置: /etc/mf936-agent.conf\n", AGENT_VERSION, prog);
}

int main(int argc, char **argv) {
    const char *conf_path = "/etc/mf936-agent.conf";
    bool foreground = false, once = false;
    int opt;
    while ((opt = getopt(argc, argv, "c:ft")) != -1) {
        switch (opt) {
        case 'c': conf_path = optarg; break;
        case 'f': foreground = true; break;
        case 't': once = foreground = true; break;
        default: usage(argv[0]); return 1;
        }
    }

    umask(077); /* 前台模式同样收紧新文件权限 */
    config_t cfg;
    if (config_load(&cfg, conf_path) != 0) {
        fprintf(stderr, "配置文件加载失败: %s\n", conf_path);
        return 1;
    }
    if (strlen(cfg.api_token) < 16) {
        fprintf(stderr, "api_token 缺失或不足 16 位\n");
        return 1;
    }

    log_init(cfg.log_file, cfg.log_level, foreground);
    LOG_I("=== mf936-cloud-agent v%s 启动 ===", AGENT_VERSION);
    config_dump(&cfg);

    if (!foreground) daemonize();

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    cloud_init(&cfg);
    if (store_init(cfg.db_path) != 0) {
        LOG_E("持久化目录初始化失败: %s", cfg.db_path);
        return 1;
    }
    if (sms_init(&cfg) != 0) {
        LOG_E("SMS 后端初始化失败，退出");
        return 1;
    }

    while (!g_stop) {
        cloud_refresh_messages_cache();
        process_inbox(&cfg);
        process_local_outbox();
        process_cloud_deletes();
        process_commands(&cfg);
        if (once) break;
        sleep_interruptible(cfg.poll_interval);
    }

    LOG_I("退出");
    sms_close();
    store_close();
    cloud_close();
    log_close();
    return 0;
}
