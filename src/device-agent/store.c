/* store.c - 本地持久化（JSON 文件 + flock，权限 0700/0600）
 *
 * 两条数据：
 *   cmd_state.json     : 指令状态机。先持久化 CMD_PENDING 再执行；
 *                        EXEC_OK/FAIL/UNKNOWN 待回报；DONE 仅用于去重。
 *                        进程在任意点中断，重启后都能从持久状态恢复，
 *                        不会把"已记录"误当成"已执行"，也不会盲目重发。
 *   pending_upload.json: 上报暂存队列。每条记录有稳定 id；上传前不移除，
 *                        只有云端 HTTP+业务结果都成功后按 id 原子确认。
 *                        队列头与其他记录互不影响，不再错删。
 *
 * 旧版兼容：executed_cmds.json（已执行 id 表）存在时导入为 DONE 记录，
 * 文件保留不删除；缺少 id 的旧 pending 记录在首次加载时补 id 迁移。
 */
#include "agent.h"
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>

#define CMD_FILE_MAX 500      /* 记录上限，超出时丢弃最旧的 DONE 记录 */
#define PENDING_FILE_MAX 200  /* 上报暂存上限 */
#define DEAD_FILE_MAX 500     /* 死信上限，超出时丢弃最旧的死信 */

static char g_dir[MAX_PATH_LEN];
static char g_cmd_file[MAX_PATH_LEN];
static char g_pending_file[MAX_PATH_LEN];
static char g_dead_file[MAX_PATH_LEN];
static char g_legacy_cmd_file[MAX_PATH_LEN];

/* 读整个文件（共享锁），空文件返回 "[]"；增长式读取，避开 fstat */
static char *read_locked(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    flock(fd, LOCK_SH);
    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    if (!buf) { flock(fd, LOCK_UN); close(fd); return NULL; }
    for (;;) {
        if (len + 4096 + 1 > cap) {
            cap *= 2;
            char *nb = realloc(buf, cap);
            if (!nb) { free(buf); flock(fd, LOCK_UN); close(fd); return NULL; }
            buf = nb;
        }
        ssize_t n = read(fd, buf + len, 4096);
        if (n < 0) { free(buf); flock(fd, LOCK_UN); close(fd); return NULL; }
        if (n == 0) break;
        len += n;
    }
    buf[len] = 0;
    flock(fd, LOCK_UN);
    close(fd);
    if (len == 0) {
        free(buf);
        return strdup("[]");
    }
    return buf;
}

/* 原子写：tmp(0600) + rename，独占锁 */
static int write_locked(const char *path, const char *data) {
    char tmp[MAX_PATH_LEN];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    flock(fd, LOCK_EX);
    size_t len = strlen(data);
    ssize_t w = write(fd, data, len);
    fsync(fd);
    flock(fd, LOCK_UN);
    close(fd);
    if ((size_t)w != len) { unlink(tmp); return -1; }
    return rename(tmp, path);
}

/* 把 JSON 树重新序列化为紧凑字符串（本项目的树都较简单） */
static char *serialize(const jval_t *v);

static char *serialize_str(const char *s) { return json_escape(s); }

static char *serialize(const jval_t *v) {
    if (!v) return strdup("null");
    switch (v->type) {
    case J_NULL: return strdup("null");
    case J_BOOL: return strdup(v->b ? "true" : "false");
    case J_NUM: {
        char buf[64];
        if (v->num == (long long)v->num)
            snprintf(buf, sizeof buf, "%lld", (long long)v->num);
        else
            snprintf(buf, sizeof buf, "%g", v->num);
        return strdup(buf);
    }
    case J_STR: return serialize_str(v->str);
    case J_ARR: {
        size_t cap = 32; char *out = malloc(cap);
        if (!out) return NULL;
        size_t n = 0;
        out[n++] = '[';
        for (int i = 0; i < v->n_items; i++) {
            char *s = serialize(v->items[i]);
            if (!s) continue;
            size_t sl = strlen(s);
            while (n + sl + 8 > cap) { cap *= 2; char *nb = realloc(out, cap); if (!nb) { free(s); free(out); return NULL; } out = nb; }
            if (i) out[n++] = ',';
            memcpy(out + n, s, sl); n += sl;
            free(s);
        }
        out[n++] = ']'; out[n] = 0;
        return out;
    }
    case J_OBJ: {
        size_t cap = 64; char *out = malloc(cap);
        if (!out) return NULL;
        size_t n = 0;
        out[n++] = '{';
        for (int i = 0; i < v->n_items; i++) {
            char *k = serialize_str(v->keys[i]);
            char *s = serialize(v->items[i]);
            if (!k || !s) { free(k); free(s); continue; }
            size_t kl = strlen(k), sl = strlen(s);
            while (n + kl + sl + 8 > cap) { cap *= 2; char *nb = realloc(out, cap); if (!nb) { free(k); free(s); free(out); return NULL; } out = nb; }
            if (i) out[n++] = ',';
            memcpy(out + n, k, kl); n += kl;
            out[n++] = ':';
            memcpy(out + n, s, sl); n += sl;
            free(k); free(s);
        }
        out[n++] = '}'; out[n] = 0;
        return out;
    }
    }
    return strdup("null");
}

/* ---------- 小工具 ---------- */
static jval_t *obj_new(int n_fields) {
    jval_t *v = calloc(1, sizeof *v);
    if (!v) return NULL;
    v->type = J_OBJ;
    v->keys = calloc(n_fields, sizeof *v->keys);
    v->items = calloc(n_fields, sizeof *v->items);
    if (!v->keys || !v->items) { json_free(v); return NULL; }
    v->n_items = n_fields;
    return v;
}

static void obj_set(jval_t *obj, int i, const char *key, jtype_t t,
                    const char *sval, double dval) {
    obj->keys[i] = strdup(key);
    jval_t *v = calloc(1, sizeof *v);
    obj->items[i] = v;
    if (!obj->keys[i] || !v) return;
    v->type = t;
    if (t == J_STR) v->str = strdup(sval ? sval : "");
    else v->num = dval;
}

static void gen_id(char *out, size_t cap) {
    static unsigned seq = 0;
    snprintf(out, cap, "%lld-%x-%u", now_ms(), (unsigned)(getpid() & 0xffff),
             ++seq);
}

/* 目录与文件权限：队列含号码与正文，其他本地用户不可读 */
int store_init(const char *dir) {
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    snprintf(g_cmd_file, sizeof g_cmd_file, "%s/cmd_state.json", dir);
    snprintf(g_pending_file, sizeof g_pending_file, "%s/pending_upload.json", dir);
    snprintf(g_dead_file, sizeof g_dead_file, "%s/dead_letter.json", dir);
    snprintf(g_legacy_cmd_file, sizeof g_legacy_cmd_file, "%s/executed_cmds.json", dir);
    if (mkdir(dir, 0700) != 0 && errno != EEXIST) return -1;
    chmod(dir, 0700); /* 收紧历史目录权限 */
    FILE *fp = fopen(g_cmd_file, "a");
    if (fp) { fclose(fp); chmod(g_cmd_file, 0600); }
    fp = fopen(g_pending_file, "a");
    if (fp) { fclose(fp); chmod(g_pending_file, 0600); }
    fp = fopen(g_dead_file, "a");
    if (fp) { fclose(fp); chmod(g_dead_file, 0600); }

    /* 迁移：旧 executed_cmds.json 的 id 导入为 DONE（防任务回退重发） */
    char *legacy = read_locked(g_legacy_cmd_file);
    if (legacy) {
        jval_t *arr = json_parse(legacy, strlen(legacy));
        if (arr && arr->type == J_ARR) {
            for (int i = 0; i < arr->n_items; i++) {
                jval_t *it = arr->items[i];
                if (it->type == J_STR && it->str[0]) {
                    cmd_rec_t rec;
                    if (store_cmd_claim(it->str, "", "", 0, &rec) == 0)
                        store_cmd_set_state(it->str, CMD_DONE, NULL);
                }
            }
        }
        json_free(arr);
        free(legacy);
    }

    /* 迁移：给缺 id 的旧 pending 记录补 id（保持唯一持久副本可确认） */
    char *raw = read_locked(g_pending_file);
    if (raw) {
        jval_t *arr = json_parse(raw, strlen(raw));
        if (arr && arr->type == J_ARR) {
            bool need = false;
            for (int i = 0; i < arr->n_items; i++) {
                jval_t *it = arr->items[i];
                if (it->type == J_OBJ) {
                    jval_t *idv = json_obj_get(it, "id");
                    if (!idv || idv->type != J_STR || !idv->str[0]) need = true;
                }
            }
            if (need) {
                for (int i = 0; i < arr->n_items && arr->items[i]; i++) {
                    jval_t *it = arr->items[i];
                    if (it->type != J_OBJ || json_obj_get(it, "id")) continue;
                    char id[48];
                    gen_id(id, sizeof id);
                    jval_t *idv = calloc(1, sizeof *idv);
                    if (!idv) break;
                    idv->type = J_STR;
                    idv->str = strdup(id);
                    jval_t **ni = realloc(it->items, (it->n_items + 1) * sizeof *ni);
                    char **nk = realloc(it->keys, (it->n_items + 1) * sizeof *nk);
                    if (!ni || !nk) { free(idv->str); free(idv); break; }
                    it->items = ni; it->keys = nk;
                    it->keys[it->n_items] = strdup("id");
                    it->items[it->n_items] = idv;
                    it->n_items++;
                }
                char *out = serialize(arr);
                if (out) { write_locked(g_pending_file, out); free(out); }
            }
        }
        json_free(arr);
        free(raw);
    }
    return 0;
}

void store_close(void) {}

/* ---------- 指令状态机 ---------- */
static void rec_from_json(const jval_t *o, cmd_rec_t *r) {
    memset(r, 0, sizeof *r);
    snprintf(r->id, sizeof r->id, "%s", json_get_str(o, "id", ""));
    snprintf(r->number, sizeof r->number, "%s", json_get_str(o, "number", ""));
    snprintf(r->content, sizeof r->content, "%s", json_get_str(o, "content", ""));
    r->sim_slot = (int)json_get_num(o, "simSlot", 0);
    r->state = (int)json_get_num(o, "state", CMD_PENDING);
    snprintf(r->error, sizeof r->error, "%s", json_get_str(o, "error", ""));
    r->out_uploaded = (int)json_get_num(o, "outUploaded", 0);
    r->need_report = (int)json_get_num(o, "needReport", 0);
}

static jval_t *rec_to_json(const cmd_rec_t *r) {
    jval_t *o = obj_new(8);
    if (!o) return NULL;
    obj_set(o, 0, "id", J_STR, r->id, 0);
    obj_set(o, 1, "number", J_STR, r->number, 0);
    obj_set(o, 2, "content", J_STR, r->content, 0);
    obj_set(o, 3, "simSlot", J_NUM, NULL, r->sim_slot);
    obj_set(o, 4, "state", J_NUM, NULL, r->state);
    obj_set(o, 5, "error", J_STR, r->error, 0);
    obj_set(o, 6, "outUploaded", J_NUM, NULL, r->out_uploaded);
    obj_set(o, 7, "needReport", J_NUM, NULL, r->need_report);
    return o;
}

/* 找到 id 记录并按 mutator 修改后原子写回；mutator 为 NULL 时只读取 */
typedef void (*rec_mutator)(cmd_rec_t *r, void *ud);

static int cmd_update_locked(const char *id, rec_mutator mut, void *ud, cmd_rec_t *out) {
    char *raw = read_locked(g_cmd_file);
    if (!raw) return -1;
    jval_t *arr = json_parse(raw, strlen(raw));
    if (!arr || arr->type != J_ARR) { free(raw); json_free(arr); return -1; }
    int found = -1;
    for (int i = 0; i < arr->n_items; i++) {
        jval_t *it = arr->items[i];
        if (it->type == J_OBJ && !strcmp(json_get_str(it, "id", ""), id)) { found = i; break; }
    }
    if (found < 0) { json_free(arr); free(raw); return -1; }
    cmd_rec_t r;
    rec_from_json(arr->items[found], &r);
    if (mut) {
        mut(&r, ud);
        jval_t *no = rec_to_json(&r);
        if (!no) { json_free(arr); free(raw); return -1; }
        json_free(arr->items[found]);
        arr->items[found] = no;
        char *s = serialize(arr);
        int rc = s ? write_locked(g_cmd_file, s) : -1;
        free(s);
        if (rc != 0) { json_free(arr); free(raw); return -1; }
    }
    if (out) *out = r;
    json_free(arr);
    free(raw);
    return 0;
}

/* 申领：不存在则写入 CMD_PENDING（崩溃安全），存在则填回原记录 */
int store_cmd_claim(const char *id, const char *number, const char *content,
                    int sim_slot, cmd_rec_t *out) {
    if (!id || !id[0]) return -1;
    char *raw = read_locked(g_cmd_file);
    if (raw) {
        jval_t *arr = json_parse(raw, strlen(raw));
        free(raw);
        if (arr && arr->type == J_ARR) {
            for (int i = 0; i < arr->n_items; i++) {
                jval_t *it = arr->items[i];
                if (it->type == J_OBJ && !strcmp(json_get_str(it, "id", ""), id)) {
                    cmd_rec_t r;
                    rec_from_json(it, &r);
                    if (out) *out = r;
                    json_free(arr);
                    return 1;
                }
            }
        }
        json_free(arr);
    }
    /* 新记录：先持久化 CMD_PENDING，再执行 */
    cmd_rec_t r = {0};
    snprintf(r.id, sizeof r.id, "%s", id);
    snprintf(r.number, sizeof r.number, "%s", number ? number : "");
    snprintf(r.content, sizeof r.content, "%s", content ? content : "");
    r.sim_slot = sim_slot;
    r.state = CMD_PENDING;
    r.need_report = 0;
    char *raw2 = read_locked(g_cmd_file);
    if (!raw2) return -1;
    jval_t *arr = json_parse(raw2, strlen(raw2));
    free(raw2);
    if (!arr || arr->type != J_ARR) { json_free(arr); return -1; }
    /* 上限：丢弃最旧的 DONE 记录 */
    while (arr->n_items >= CMD_FILE_MAX) {
        int drop = -1;
        for (int i = 0; i < arr->n_items; i++) {
            if ((int)json_get_num(arr->items[i], "state", CMD_PENDING) == CMD_DONE) { drop = i; break; }
        }
        if (drop < 0) break; /* 全是未完成记录则不丢 */
        json_free(arr->items[drop]);
        for (int i = drop + 1; i < arr->n_items; i++) arr->items[i-1] = arr->items[i];
        arr->n_items--;
    }
    int n = arr->n_items;
    jval_t **ni = realloc(arr->items, (n + 1) * sizeof *ni);
    if (!ni) { json_free(arr); return -1; }
    arr->items = ni;
    jval_t *rec = rec_to_json(&r);
    if (!rec) { json_free(arr); return -1; }
    arr->items[n] = rec;
    arr->n_items = n + 1;
    char *s = serialize(arr);
    json_free(arr);
    if (!s) return -1;
    int rc = write_locked(g_cmd_file, s);
    free(s);
    if (rc != 0) return -1;
    if (out) *out = r;
    return 0;
}

static void mut_set_state(cmd_rec_t *r, void *ud) {
    cmd_rec_t *in = ud;
    r->state = in->state;
    snprintf(r->error, sizeof r->error, "%s", in->error);
    r->need_report = (r->state != CMD_DONE) ? 1 : r->need_report;
}

int store_cmd_set_state(const char *id, cmd_state_t st, const char *error) {
    cmd_rec_t in = {0};
    in.state = st;
    snprintf(in.error, sizeof in.error, "%s", error ? error : "");
    return cmd_update_locked(id, mut_set_state, &in, NULL);
}

static void mut_out_uploaded(cmd_rec_t *r, void *ud) { (void)ud; r->out_uploaded = 1; }

int store_cmd_set_out_uploaded(const char *id) {
    return cmd_update_locked(id, mut_out_uploaded, NULL, NULL);
}

static void mut_report_done(cmd_rec_t *r, void *ud) {
    (void)ud;
    r->state = CMD_DONE;
    r->need_report = 0;
    r->error[0] = 0;
}

int store_cmd_report_done(const char *id) {
    return cmd_update_locked(id, mut_report_done, NULL, NULL);
}

int store_cmd_count(void) {
    char *raw = read_locked(g_cmd_file);
    if (!raw) return 0;
    jval_t *arr = json_parse(raw, strlen(raw));
    int n = (arr && arr->type == J_ARR) ? arr->n_items : 0;
    json_free(arr);
    free(raw);
    return n;
}

int store_cmd_get(int nth, cmd_rec_t *out) {
    if (nth < 0 || !out) return -1;
    char *raw = read_locked(g_cmd_file);
    if (!raw) return -1;
    jval_t *arr = json_parse(raw, strlen(raw));
    free(raw);
    if (!arr || arr->type != J_ARR || nth >= arr->n_items) { json_free(arr); return -1; }
    rec_from_json(arr->items[nth], out);
    json_free(arr);
    return 0;
}

/* ---------- pending_upload 暂存 ---------- */
int store_pending_add(const sms_msg_t *m, int device_index, int delete_after,
                      char *id_out, size_t id_cap) {
    if (!m || !id_out || id_cap == 0) return -1;
    char *raw = read_locked(g_pending_file);
    if (!raw) return -1;
    jval_t *arr = json_parse(raw, strlen(raw));
    free(raw);
    if (!arr || arr->type != J_ARR) { json_free(arr); return -1; }

    /* 内容去重：同一 (number,timestamp,content) 已在队列时复用其 id，
     * 避免设备原件未删除时每轮重复入队 */
    for (int i = 0; i < arr->n_items; i++) {
        jval_t *it = arr->items[i];
        if (it->type != J_OBJ) continue;
        const char *num = json_get_str(it, "number", "");
        const char *con = json_get_str(it, "content", "");
        double ts = json_get_num(it, "timestamp", -1);
        if (!strcmp(num, m->number) && !strcmp(con, m->content) &&
            ts == (double)m->timestamp) {
            const char *eid = json_get_str(it, "id", "");
            snprintf(id_out, id_cap, "%s", eid);
            json_free(arr);
            return 1;
        }
    }

    /* 上限：不再新增（保持可恢复；正常情况下确认后立即收缩） */
    if (arr->n_items >= PENDING_FILE_MAX) { json_free(arr); return -1; }

    char id[48];
    gen_id(id, sizeof id);
    jval_t *rec = obj_new(8);
    if (!rec) { json_free(arr); return -1; }
    obj_set(rec, 0, "id", J_STR, id, 0);
    obj_set(rec, 1, "number", J_STR, m->number, 0);
    obj_set(rec, 2, "numberRaw", J_STR, m->number_raw[0] ? m->number_raw : m->number, 0);
    obj_set(rec, 3, "content", J_STR, m->content, 0);
    obj_set(rec, 4, "timestamp", J_NUM, NULL, (double)m->timestamp);
    obj_set(rec, 5, "simSlot", J_NUM, NULL, m->sim_slot);
    obj_set(rec, 6, "deviceIndex", J_NUM, NULL, device_index);
    obj_set(rec, 7, "deleteAfter", J_NUM, NULL, delete_after);

    int n = arr->n_items;
    jval_t **ni = realloc(arr->items, (n + 1) * sizeof *ni);
    if (!ni) { json_free(rec); json_free(arr); return -1; }
    arr->items = ni;
    arr->items[n] = rec;
    arr->n_items = n + 1;

    char *out = serialize(arr);
    json_free(arr);
    if (!out) return -1;
    int rc = write_locked(g_pending_file, out);
    free(out);
    if (rc != 0) return -1;
    snprintf(id_out, id_cap, "%s", id);
    return 0;
}

int store_pending_count(void) {
    char *raw = read_locked(g_pending_file);
    if (!raw) return 0;
    jval_t *arr = json_parse(raw, strlen(raw));
    int n = (arr && arr->type == J_ARR) ? arr->n_items : 0;
    json_free(arr);
    free(raw);
    return n;
}

int store_pending_get(int nth, sms_msg_t *m, int *device_index,
                      int *delete_after, char *id, size_t id_cap) {
    if (nth < 0) return -1;
    char *raw = read_locked(g_pending_file);
    if (!raw) return -1;
    jval_t *arr = json_parse(raw, strlen(raw));
    free(raw);
    if (!arr || arr->type != J_ARR || nth >= arr->n_items) { json_free(arr); return -1; }
    jval_t *it = arr->items[nth];
    memset(m, 0, sizeof *m);
    snprintf(m->number, sizeof m->number, "%s", json_get_str(it, "number", ""));
    snprintf(m->number_raw, sizeof m->number_raw, "%s", json_get_str(it, "numberRaw", ""));
    snprintf(m->content, sizeof m->content, "%s", json_get_str(it, "content", ""));
    m->timestamp = (long long)json_get_num(it, "timestamp", 0);
    m->sim_slot = (int)json_get_num(it, "simSlot", 0);
    if (device_index) *device_index = (int)json_get_num(it, "deviceIndex", -1);
    if (delete_after) *delete_after = (int)json_get_num(it, "deleteAfter", 0);
    if (id && id_cap) snprintf(id, id_cap, "%s", json_get_str(it, "id", ""));
    json_free(arr);
    return 0;
}

/* 仅移除指定 id：上传成功后的原子确认，不影响其他记录 */
int store_pending_confirm(const char *id) {
    if (!id || !id[0]) return -1;
    char *raw = read_locked(g_pending_file);
    if (!raw) return -1;
    jval_t *arr = json_parse(raw, strlen(raw));
    free(raw);
    if (!arr || arr->type != J_ARR) { json_free(arr); return -1; }
    int found = -1;
    for (int i = 0; i < arr->n_items; i++) {
        jval_t *it = arr->items[i];
        if (it->type == J_OBJ && !strcmp(json_get_str(it, "id", ""), id)) { found = i; break; }
    }
    if (found < 0) { json_free(arr); return -1; }
    json_free(arr->items[found]);
    for (int i = found + 1; i < arr->n_items; i++) arr->items[i-1] = arr->items[i];
    arr->n_items--;
    if (arr->n_items == 0) {
        json_free(arr);
        return write_locked(g_pending_file, "[]");
    }
    char *out = serialize(arr);
    json_free(arr);
    if (!out) return -1;
    int rc = write_locked(g_pending_file, out);
    free(out);
    return rc;
}

/* P1-6 死信：把指定 id 的 pending 记录移入 <db_path>/dead_letter.json
 * （沿用 pending_upload.json 的 JSON 数组格式与 0600 权限）。
 * 写入顺序保证不丢数据：先写死信文件，成功后才收缩 pending——
 * 两步之间任何失败，记录要么仍在 pending，要么在 pending 与死信各一份，
 * 由云端去重兜底，绝不凭空消失。
 * 返回 0=成功（队头前进），-1=失败（记录保留在 pending，可重试转移）。 */
int store_pending_move_to_dead(const char *id) {
    if (!id || !id[0]) return -1;
    char *raw = read_locked(g_pending_file);
    if (!raw) return -1;
    jval_t *arr = json_parse(raw, strlen(raw));
    free(raw);
    if (!arr || arr->type != J_ARR) { json_free(arr); return -1; }
    int found = -1;
    for (int i = 0; i < arr->n_items; i++) {
        jval_t *it = arr->items[i];
        if (it->type == J_OBJ && !strcmp(json_get_str(it, "id", ""), id)) { found = i; break; }
    }
    if (found < 0) { json_free(arr); return -1; }
    jval_t *rec = arr->items[found]; /* 记录所有权从 pending 数组摘出 */
    for (int i = found + 1; i < arr->n_items; i++) arr->items[i-1] = arr->items[i];
    arr->n_items--;
    if (arr->n_items > 0) arr->items[arr->n_items] = NULL;
    char *pout = serialize(arr);
    json_free(arr);
    if (!pout) { json_free(rec); return -1; }

    /* 1) 追加到死信文件（超上限丢最旧的死信，pending 记录不受影响） */
    char *draw = read_locked(g_dead_file);
    jval_t *darr = draw ? json_parse(draw, strlen(draw)) : NULL;
    free(draw);
    if (!darr || darr->type != J_ARR) { json_free(darr); darr = json_parse("[]", 2); }
    int rc = -1;
    char *dout = NULL;
    if (darr && darr->type == J_ARR) {
        while (darr->n_items >= DEAD_FILE_MAX) {
            json_free(darr->items[0]);
            for (int i = 1; i < darr->n_items; i++) darr->items[i-1] = darr->items[i];
            darr->n_items--;
        }
        int n = darr->n_items;
        jval_t **ni = realloc(darr->items, (n + 1) * sizeof *ni);
        if (ni) {
            darr->items = ni;
            darr->items[n] = rec;
            darr->n_items = n + 1;
            dout = serialize(darr);
            darr->items[n] = NULL; /* rec 已序列化完成，交还给下方统一释放 */
            darr->n_items = n;
        }
    }
    if (dout) rc = write_locked(g_dead_file, dout);
    free(dout);
    json_free(darr);
    json_free(rec);
    if (rc != 0) { free(pout); return -1; } /* 死信写入失败：pending 原样保留 */

    /* 2) 死信已落盘，收缩 pending 队列 */
    int rc2 = write_locked(g_pending_file, pout);
    free(pout);
    return rc2;
}
