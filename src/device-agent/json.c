/* json.c - 精简 JSON 解析与构建（满足本项目需求） */
#include "agent.h"
#include <ctype.h>
#include <stdarg.h>

/* ================= 解析 ================= */
typedef struct { const char *s; size_t len, pos; } jp_t;

static jval_t *jp_value(jp_t *p);
static void jp_ws(jp_t *p) {
    while (p->pos < p->len &&
           (p->s[p->pos] == ' ' || p->s[p->pos] == '\t' ||
            p->s[p->pos] == '\n' || p->s[p->pos] == '\r')) p->pos++;
}

static jval_t *jnew(jtype_t t) {
    jval_t *v = calloc(1, sizeof *v);
    if (v) v->type = t;
    return v;
}

void json_free(jval_t *v) {
    if (!v) return;
    free(v->str);
    for (int i = 0; i < v->n_items; i++) {
        json_free(v->items[i]);
        if (v->keys) free(v->keys[i]);
    }
    free(v->items);
    free(v->keys);
    free(v);
}

static jval_t *jp_string(jp_t *p) {
    if (p->s[p->pos] != '"') return NULL;
    p->pos++;
    size_t cap = 64, n = 0;
    char *buf = malloc(cap);
    if (!buf) return NULL;
    while (p->pos < p->len && p->s[p->pos] != '"') {
        char c = p->s[p->pos++];
        char out[4] = {0};
        int olen = 1;
        if (c == '\\' && p->pos < p->len) {
            char e = p->s[p->pos++];
            switch (e) {
            case 'n': out[0] = '\n'; break;
            case 't': out[0] = '\t'; break;
            case 'r': out[0] = '\r'; break;
            case 'b': out[0] = '\b'; break;
            case 'f': out[0] = '\f'; break;
            case '/': out[0] = '/'; break;
            case '\\': out[0] = '\\'; break;
            case '"': out[0] = '"'; break;
            case 'u': {
                if (p->pos + 4 > p->len) { free(buf); return NULL; }
                unsigned cp = 0;
                for (int i = 0; i < 4; i++) {
                    char h = p->s[p->pos++];
                    cp <<= 4;
                    if (h >= '0' && h <= '9') cp |= h - '0';
                    else if (h >= 'a' && h <= 'f') cp |= h - 'a' + 10;
                    else if (h >= 'A' && h <= 'F') cp |= h - 'A' + 10;
                    else { free(buf); return NULL; }
                }
                /* 代理对 → UTF-8（简化：只处理 BMP；代理对转义为替代符） */
                if (cp >= 0xD800 && cp <= 0xDBFF &&
                    p->pos + 6 <= p->len && p->s[p->pos] == '\\' && p->s[p->pos+1] == 'u') {
                    unsigned lo = 0;
                    p->pos += 2;
                    for (int i = 0; i < 4; i++) {
                        char h = p->s[p->pos++];
                        lo <<= 4;
                        if (h >= '0' && h <= '9') lo |= h - '0';
                        else if (h >= 'a' && h <= 'f') lo |= h - 'a' + 10;
                        else if (h >= 'A' && h <= 'F') lo |= h - 'A' + 10;
                    }
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                } else if (cp >= 0xD800 && cp <= 0xDFFF) {
                    cp = 0xFFFD;
                }
                if (cp < 0x80) { out[0] = cp; }
                else if (cp < 0x800) { out[0] = 0xC0|(cp>>6); out[1] = 0x80|(cp&0x3F); olen=2; }
                else if (cp < 0x10000) { out[0]=0xE0|(cp>>12); out[1]=0x80|((cp>>6)&0x3F); out[2]=0x80|(cp&0x3F); olen=3; }
                else { out[0]=0xF0|(cp>>18); out[1]=0x80|((cp>>12)&0x3F); out[2]=0x80|((cp>>6)&0x3F); out[3]=0x80|(cp&0x3F); olen=4; }
                break;
            }
            default: free(buf); return NULL;
            }
        } else {
            out[0] = c;
        }
        if (n + olen + 1 > cap) { cap *= 2; buf = realloc(buf, cap); if (!buf) return NULL; }
        memcpy(buf + n, out, olen);
        n += olen;
    }
    if (p->pos >= p->len) { free(buf); return NULL; }
    p->pos++; /* 跳过结束引号 */
    buf[n] = 0;
    jval_t *v = jnew(J_STR);
    if (!v) { free(buf); return NULL; }
    v->str = buf;
    return v;
}

static jval_t *jp_value(jp_t *p) {
    jp_ws(p);
    if (p->pos >= p->len) return NULL;
    char c = p->s[p->pos];
    if (c == '{') {
        p->pos++;
        jval_t *v = jnew(J_OBJ);
        if (!v) return NULL;
        jp_ws(p);
        if (p->pos < p->len && p->s[p->pos] == '}') { p->pos++; return v; }
        for (;;) {
            jp_ws(p);
            jval_t *k = jp_string(p);
            if (!k) { json_free(v); return NULL; }
            jp_ws(p);
            if (p->pos >= p->len || p->s[p->pos] != ':') { json_free(k); json_free(v); return NULL; }
            p->pos++;
            jval_t *val = jp_value(p);
            if (!val) { json_free(k); json_free(v); return NULL; }
            int n = v->n_items;
            jval_t **ni = realloc(v->items, (n+1) * sizeof *ni);
            char **nk = realloc(v->keys, (n+1) * sizeof *nk);
            if (!ni || !nk) { json_free(k); json_free(val); json_free(v); return NULL; }
            v->items = ni; v->keys = nk;
            v->items[n] = val; v->keys[n] = k->str;
            v->n_items = n + 1;
            free(k); /* 只释放壳，字符串所有权转移 */
            jp_ws(p);
            if (p->pos < p->len && p->s[p->pos] == ',') { p->pos++; continue; }
            if (p->pos < p->len && p->s[p->pos] == '}') { p->pos++; return v; }
            json_free(v); return NULL;
        }
    }
    if (c == '[') {
        p->pos++;
        jval_t *v = jnew(J_ARR);
        if (!v) return NULL;
        jp_ws(p);
        if (p->pos < p->len && p->s[p->pos] == ']') { p->pos++; return v; }
        for (;;) {
            jval_t *val = jp_value(p);
            if (!val) { json_free(v); return NULL; }
            int n = v->n_items;
            jval_t **ni = realloc(v->items, (n+1) * sizeof *ni);
            if (!ni) { json_free(val); json_free(v); return NULL; }
            v->items = ni;
            v->items[n] = val;
            v->n_items = n + 1;
            jp_ws(p);
            if (p->pos < p->len && p->s[p->pos] == ',') { p->pos++; continue; }
            if (p->pos < p->len && p->s[p->pos] == ']') { p->pos++; return v; }
            json_free(v); return NULL;
        }
    }
    if (c == '"') return jp_string(p);
    if (!strncmp(p->s + p->pos, "true", 4) && p->pos + 4 <= p->len) {
        p->pos += 4;
        jval_t *v = jnew(J_BOOL); if (v) v->b = true; return v;
    }
    if (!strncmp(p->s + p->pos, "false", 5) && p->pos + 5 <= p->len) {
        p->pos += 5;
        jval_t *v = jnew(J_BOOL); if (v) v->b = false; return v;
    }
    if (!strncmp(p->s + p->pos, "null", 4) && p->pos + 4 <= p->len) {
        p->pos += 4;
        return jnew(J_NULL);
    }
    /* 数字 */
    {
        char *end = NULL;
        double d = strtod(p->s + p->pos, &end);
        if (end == p->s + p->pos) return NULL;
        p->pos = end - p->s;
        jval_t *v = jnew(J_NUM); if (v) v->num = d;
        return v;
    }
}

jval_t *json_parse(const char *s, size_t len) {
    jp_t p = { s, len, 0 };
    jval_t *v = jp_value(&p);
    return v;
}

jval_t *json_obj_get(const jval_t *obj, const char *key) {
    if (!obj || obj->type != J_OBJ) return NULL;
    for (int i = 0; i < obj->n_items; i++)
        if (!strcmp(obj->keys[i], key)) return obj->items[i];
    return NULL;
}

const char *json_get_str(const jval_t *obj, const char *key, const char *dflt) {
    jval_t *v = json_obj_get(obj, key);
    return (v && v->type == J_STR) ? v->str : dflt;
}
double json_get_num(const jval_t *obj, const char *key, double dflt) {
    jval_t *v = json_obj_get(obj, key);
    return (v && v->type == J_NUM) ? v->num : dflt;
}
bool json_get_bool(const jval_t *obj, const char *key, bool dflt) {
    jval_t *v = json_obj_get(obj, key);
    if (!v) return dflt;
    if (v->type == J_BOOL) return v->b;
    if (v->type == J_NUM) return v->num != 0;
    return dflt;
}

/* ================= 构建 ================= */
char *json_escape(const char *s) {
    if (!s) s = "";
    size_t cap = strlen(s) * 6 + 16, n = 0;
    char *buf = malloc(cap);
    if (!buf) return NULL;
    buf[n++] = '"';
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned char c = *p;
        if (n + 8 > cap) { cap *= 2; buf = realloc(buf, cap); if (!buf) return NULL; }
        switch (c) {
        case '"':  buf[n++]='\\'; buf[n++]='"'; break;
        case '\\': buf[n++]='\\'; buf[n++]='\\'; break;
        case '\n': buf[n++]='\\'; buf[n++]='n'; break;
        case '\r': buf[n++]='\\'; buf[n++]='r'; break;
        case '\t': buf[n++]='\\'; buf[n++]='t'; break;
        default:
            if (c < 0x20) n += snprintf(buf+n, 8, "\\u%04x", c);
            else buf[n++] = c;
        }
    }
    buf[n++] = '"';
    buf[n] = 0;
    return buf;
}

char *json_build_upload_msg(const char *number, const char *number_raw,
                            const char *content, long long ts_ms, int sim_slot) {
    char *n = json_escape(number);
    char *nr = json_escape(number_raw && number_raw[0] ? number_raw : number);
    char *c = json_escape(content);
    if (!n || !nr || !c) { free(n); free(nr); free(c); return NULL; }
    char *out = NULL;
    if (asprintf(&out,
        "{\"number\":%s,\"numberRaw\":%s,\"content\":%s,"
        "\"direction\":\"in\",\"timestamp\":%lld,\"simSlot\":%d,\"read\":true}",
        n, nr, c, ts_ms, sim_slot) < 0) out = NULL;
    free(n); free(nr); free(c);
    return out;
}

char *json_build_result(bool success, const char *error) {
    char *out = NULL;
    if (success) {
        out = strdup("{\"success\":true}");
    } else {
        char *e = json_escape(error ? error : "unknown error");
        if (e) {
            if (asprintf(&out, "{\"success\":false,\"error\":%s}", e) < 0) out = NULL;
            free(e);
        }
    }
    return out;
}
