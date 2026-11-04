/* test_selftest.c - 单元自测：JSON 解析/序列化、HMAC-SHA256、store 往返、配置解析
 *
 * 审查修复：测试改用独立临时目录（mkdtemp），不再删除固定路径
 * /tmp/agent_test_db，避免破坏该路径下的既有数据。
 */
#include "agent.h"
#include <assert.h>
#include <unistd.h>
#include <sys/stat.h>

/* 桩：main.c 的少量工具函数不参与本测试链接 */
volatile sig_atomic_t g_stop = 0;
long long now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}
void sleep_interruptible(int seconds) { (void)seconds; }

static char g_tmpdir[] = "/tmp/mf936-agent-test-XXXXXX";

int main(void) {
    log_init(NULL, LOG_INFO, true);

    /* --- HMAC-SHA256 RFC 4231 用例 2 --- */
    char mac[65];
    hmac_sha256_hex("Jefe", 4,
        (const unsigned char *)"what do ya want for nothing?", 28, mac);
    assert(!strcmp(mac, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"));
    printf("hmac ok: %s\n", mac);

    /* --- JSON 解析（转义与 Unicode） --- */
    const char *doc =
      "{\"ok\":true,\"data\":{\"count\":1,\"items\":[{\"id\":\"cmd_1\","
      "\"number\":\"13800138000\",\"content\":\"你好\\n世界\",\"simSlot\":0}]}}";
    jval_t *j = json_parse(doc, strlen(doc));
    assert(j && json_get_bool(j, "ok", false));
    jval_t *items = json_obj_get(json_obj_get(j, "data"), "items");
    assert(items && items->n_items == 1);
    assert(!strcmp(json_get_str(items->items[0], "id", ""), "cmd_1"));
    assert(!strcmp(json_get_str(items->items[0], "content", ""), "你好\n世界"));
    json_free(j);
    printf("json parse ok\n");

    /* --- JSON 解析：反斜杠与控制字符 ---
     * JSON 文本：{"a":"line\\break\tA\"q,\u4e2d","b":"x\/y"} */
    const char *doc2 = "{\"a\":\"line\\\\break\\tA\\\"q,\\u4e2d\",\"b\":\"x\\/y\"}";
    jval_t *j2 = json_parse(doc2, strlen(doc2));
    assert(j2);
    assert(!strcmp(json_get_str(j2, "a", ""), "line\\break\tA\"q,中"));
    assert(!strcmp(json_get_str(j2, "b", ""), "x/y"));
    json_free(j2);
    printf("json escapes ok\n");

    /* --- 构建器 --- */
    char *body = json_build_upload_msg("13800138000", "", "验证码 123\"456\"", 1790000000000LL, 0);
    assert(body && strstr(body, "验证码 123\\\"456\\\""));
    jval_t *rt = json_parse(body, strlen(body));
    assert(rt && json_get_bool(rt, "ok", true) == true); /* 字段存在性由解析器验证 */
    json_free(rt);
    free(body);
    printf("json build ok\n");

    /* --- store 往返（独立临时目录） --- */
    if (!mkdtemp(g_tmpdir)) { perror("mkdtemp"); return 1; }
    assert(store_init(g_tmpdir) == 0);
    /* 目录与文件权限收紧（#20） */
    struct stat st;
    assert(stat(g_tmpdir, &st) == 0 && (st.st_mode & 0777) == 0700);

    /* cmd 状态机：claim → 先持久化 PENDING；重复 claim 幂等 */
    cmd_rec_t rec;
    assert(store_cmd_claim("cmd_a", "13900139000", "hello", 0, &rec) == 0);
    assert(rec.state == CMD_PENDING);
    assert(store_cmd_claim("cmd_a", "x", "y", 0, &rec) == 1);
    assert(rec.state == CMD_PENDING && !strcmp(rec.number, "13900139000"));
    /* 执行结果状态：UNKNOWN 不等于 FAIL */
    assert(store_cmd_set_state("cmd_a", CMD_EXEC_UNKNOWN, "RESULT_UNKNOWN: t/o") == 0);
    assert(store_cmd_claim("cmd_a", "", "", 0, &rec) == 1);
    assert(rec.state == CMD_EXEC_UNKNOWN && rec.need_report == 1);
    /* 补报完成 → DONE 去重 */
    assert(store_cmd_set_out_uploaded("cmd_a") == 0);
    assert(store_cmd_report_done("cmd_a") == 0);
    assert(store_cmd_claim("cmd_a", "", "", 0, &rec) == 1);
    assert(rec.state == CMD_DONE && rec.need_report == 0);
    assert(store_cmd_claim("cmd_b", "10010", "ok-content", 0, &rec) == 0);
    assert(store_cmd_set_state("cmd_b", CMD_EXEC_OK, NULL) == 0);
    assert(store_cmd_count() == 2);
    /* 旧版 executed_cmds.json 迁移：id 数组导入为 DONE */
    char legacy_path[512], *legacy = "[\"legacy_cmd_1\"]";
    snprintf(legacy_path, sizeof legacy_path, "%s/executed_cmds.json", g_tmpdir);
    FILE *lf = fopen(legacy_path, "w");
    assert(lf); fputs(legacy, lf); fclose(lf);
    assert(store_init(g_tmpdir) == 0);
    assert(store_cmd_claim("legacy_cmd_1", "", "", 0, &rec) == 1);
    assert(rec.state == CMD_DONE);
    printf("store cmd state ok\n");

    /* pending：add → 稳定 id → 按 id 确认（不错删其他记录） */
    sms_msg_t m = {0};
    snprintf(m.number, sizeof m.number, "13900139000");
    snprintf(m.content, sizeof m.content, "测试短信内容");
    m.timestamp = 1790000001000LL;
    m.sim_slot = 0;
    char id1[48], id2[48];
    assert(store_pending_add(&m, 7, 1, id1, sizeof id1) == 0);
    assert(id1[0]);
    /* 内容去重：同内容再次入队返回已有 id */
    assert(store_pending_add(&m, 7, 1, id2, sizeof id2) == 1);
    assert(!strcmp(id1, id2));
    sms_msg_t m2 = {0};
    int dev = -1, del = 0;
    assert(store_pending_get(0, &m2, &dev, &del, id2, sizeof id2) == 0);
    assert(dev == 7 && del == 1 && !strcmp(id2, id1));
    assert(!strcmp(m2.number, "13900139000"));
    assert(!strcmp(m2.content, "测试短信内容"));
    assert(m2.timestamp == 1790000001000LL);
    /* 两条记录：确认第一条只移除第一条（#2 修复） */
    snprintf(m.number, sizeof m.number, "13900139001");
    m.timestamp = 1790000002000LL;
    char id3[48];
    assert(store_pending_add(&m, 8, 1, id3, sizeof id3) == 0);
    assert(store_pending_count() == 2);
    assert(store_pending_confirm(id1) == 0);          /* 确认旧的头条 */
    assert(store_pending_count() == 1);
    assert(store_pending_get(0, &m2, &dev, &del, id2, sizeof id2) == 0);
    assert(!strcmp(id2, id3) && dev == 8);            /* 另一条原样保留 */
    assert(store_pending_confirm(id3) == 0);
    assert(store_pending_count() == 0);
    /* 确认不存在的 id：失败且不影响文件 */
    assert(store_pending_confirm("no-such-id") == -1);
    assert(store_pending_count() == 0);
    printf("store pending ok\n");

    /* P1-6 死信：永久失败的 pending 移入 dead_letter.json，队头前进，
     * 其后记录不受影响（沿用 JSON 数组格式与 0600 权限） */
    snprintf(m.number, sizeof m.number, "12"); /* 云端 normalizePhone 会拒绝的号码 */
    m.timestamp = 1790000003000LL;
    char idd[48];
    assert(store_pending_add(&m, -1, 0, idd, sizeof idd) == 0);
    snprintf(m.number, sizeof m.number, "13900139002");
    m.timestamp = 1790000004000LL;
    char idg[48];
    assert(store_pending_add(&m, -1, 0, idg, sizeof idg) == 0);
    assert(store_pending_count() == 2);
    assert(store_pending_move_to_dead("no-such-id") == -1); /* 不存在的 id：不动 */
    assert(store_pending_count() == 2);
    assert(store_pending_move_to_dead(idd) == 0);
    assert(store_pending_count() == 1);                     /* 队头前进 */
    assert(store_pending_get(0, &m2, &dev, &del, id2, sizeof id2) == 0);
    assert(!strcmp(id2, idg));                              /* 其后记录原样保留 */
    char dead_path[512];
    snprintf(dead_path, sizeof dead_path, "%s/dead_letter.json", g_tmpdir);
    assert(stat(dead_path, &st) == 0 && (st.st_mode & 0777) == 0600);
    FILE *df = fopen(dead_path, "r");
    assert(df);
    char dline[4096];
    size_t dn = fread(dline, 1, sizeof dline - 1, df);
    fclose(df);
    dline[dn] = 0;
    assert(strstr(dline, "\"number\":\"12\"") && strstr(dline, idd));
    assert(store_pending_move_to_dead(idg) == 0);           /* 第二条也可入死信 */
    assert(store_pending_count() == 0);
    printf("store dead letter ok\n");

    /* --- P1-3 SCTS 解析（"yy/MM/dd,hh:mm:ss±zz" → epoch 毫秒） --- */
    /* 26/11/02,15:30:00+32 → +32 个 15 分钟 = UTC+8 → 2026-11-02T07:30:00Z */
    assert(parse_scts_ms("26/11/02,15:30:00+32") == 1793604600000LL);
    assert(parse_scts_ms("26/11/02,15:30:00+0800") == 1793604600000LL); /* 4 位时区 */
    assert(parse_scts_ms("26/11/02,15:30:00-0530") == 1793653200000LL); /* 负时区 */
    assert(parse_scts_ms("26/11/02,15:30:00+08") == 1793626200000LL);   /* 2 位 +08=UTC+2 */
    /* 损坏格式一律 -1，由调用方回退当前时间 */
    assert(parse_scts_ms("") == -1);
    assert(parse_scts_ms(NULL) == -1);
    assert(parse_scts_ms("26/11/02,15:30:00") == -1);        /* 缺时区 */
    assert(parse_scts_ms("26-11-02 15:30:00+32") == -1);     /* 骨架不对 */
    assert(parse_scts_ms("99/99/99,99:99:99+32") == -1);     /* 越界字段 */
    assert(parse_scts_ms("26/11/02,15:30:00+57") == -1);     /* 2 位时区超 56 */
    assert(parse_scts_ms("26/11/02,15:30:00+8") == -1);      /* 1 位时区 */
    printf("scts parse ok\n");

    /* --- 配置解析：行内注释剥离（#13） --- */
    char conf_path[512];
    snprintf(conf_path, sizeof conf_path, "%s/test.conf", g_tmpdir);
    FILE *cf = fopen(conf_path, "w");
    assert(cf);
    fputs("ss_api_token_file = /mnt/userdata/proxy/api.token   # 行内注释\n"
          "poll_interval = 45 # 另一个注释\n"
          "tls_insecure = 0\n"
          "# 整行注释\n"
          "; 分号注释\n", cf);
    fclose(cf);
    config_t cfg;
    assert(config_load(&cfg, conf_path) == 0);
    assert(!strcmp(cfg.ss_api_token_file, "/mnt/userdata/proxy/api.token"));
    assert(cfg.poll_interval == 45);
    assert(cfg.tls_insecure == 0);
    printf("config parse ok\n");

    /* --- 云端判定（#1）：仅 2xx+ok=true 成功 --- */
    const char *ok_doc = "{\"ok\":true}";
    const char *bad_doc = "{\"ok\":false,\"error\":{\"code\":\"X\"}}";
    jval_t *okj = json_parse(ok_doc, strlen(ok_doc));
    jval_t *badj = json_parse(bad_doc, strlen(bad_doc));
    assert(okj && badj);
    assert(cloud_verdict(200, okj) == CLOUD_OK);
    assert(cloud_verdict(201, okj) == CLOUD_OK);
    assert(cloud_verdict(400, badj) == CLOUD_PERMFAIL);   /* 业务拒绝：不得确认 */
    assert(cloud_verdict(200, badj) == CLOUD_PERMFAIL);   /* ok=false：不得确认 */
    assert(cloud_verdict(200, NULL) == CLOUD_PERMFAIL);   /* 解析失败：不得确认 */
    assert(cloud_verdict(0, NULL) == CLOUD_RETRY);        /* 网络失败：可重试 */
    assert(cloud_verdict(500, NULL) == CLOUD_RETRY);
    assert(cloud_verdict(429, NULL) == CLOUD_RETRY);
    assert(cloud_verdict(401, NULL) == CLOUD_AUTH);       /* 令牌问题，单独告警 */
    json_free(okj); json_free(badj);
    printf("cloud verdict ok\n");

    char cmd[600];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_tmpdir);
    assert(system(cmd) == 0);

    printf("=== ALL TESTS PASSED ===\n");
    return 0;
}
