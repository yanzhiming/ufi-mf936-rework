/* scts.c - SCTS（Service Centre Time Stamp）解析（P1-3）
 *
 * text 模式下 AT+CMGL 第 5 引号字段与 ss-api /api/sms/list 的 "date" 字段
 * 形如 "yy/MM/dd,hh:mm:ss±zz"：时区 ±zz 为 2 位（15 分钟单位，TS 23.040
 * SCTS，+32=UTC+8）或 4 位（hhmm）数字。
 * 此前两端后端直接用 now_ms() 充当短信时间，与真实到达时间可差数小时；
 * 现统一解析 SCTS，失败由调用方回退当前时间并告警。AT 与 HTTP 后端共用。
 */
#include "agent.h"

static int two_digits(const char *p) {
    if (p[0] < '0' || p[0] > '9' || p[1] < '0' || p[1] > '9') return -1;
    return (p[0] - '0') * 10 + (p[1] - '0');
}

long long parse_scts_ms(const char *s) {
    if (!s) return -1;
    /* 固定骨架：NN/NN/NN,NN:NN:NN（19 字符），其后为时区 */
    static const char mask[] = "NN/NN/NN,NN:NN:NN";
    if (strlen(s) < sizeof mask - 1) return -1;
    for (size_t i = 0; i < sizeof mask - 1; i++) {
        if (mask[i] == 'N') {
            if (s[i] < '0' || s[i] > '9') return -1;
        } else if (s[i] != mask[i]) {
            return -1;
        }
    }
    int yy = two_digits(s), mo = two_digits(s + 3), dd = two_digits(s + 6);
    int hh = two_digits(s + 9), mi = two_digits(s + 12), ss = two_digits(s + 15);
    if (yy < 0 || mo < 1 || mo > 12 || dd < 1 || dd > 31 ||
        hh < 0 || hh > 23 || mi < 0 || mi > 59 || ss < 0 || ss > 59) return -1;

    /* 时区：±zz（15 分钟为单位，TS 23.040 SCTS，如 +32=UTC+8）
     * 或 ±zzzz（hhmm），缺省视为格式损坏 */
    char sign = s[sizeof mask - 1];
    if (sign != '+' && sign != '-') return -1;
    const char *tz = s + sizeof mask;
    size_t tl = strlen(tz);
    int tzh, tzm = 0;
    if (tl == 2) {
        int q = two_digits(tz);
        if (q < 0 || q > 56) return -1;
        tzh = q / 4;
        tzm = (q % 4) * 15;
    } else if (tl == 4) {
        tzh = two_digits(tz);
        tzm = two_digits(tz + 2);
        if (tzh < 0 || tzh > 23 || tzm < 0 || tzm > 59) return -1;
    } else {
        return -1;
    }
    if (tzh < 0 || tzm < 0) return -1;

    /* 两位年份：70-99 → 19xx，否则 20xx（SCTS 记录过去到达时间） */
    int year = (yy >= 70) ? 1900 + yy : 2000 + yy;
    struct tm tmv;
    memset(&tmv, 0, sizeof tmv);
    tmv.tm_year = year - 1900;
    tmv.tm_mon = mo - 1;
    tmv.tm_mday = dd;
    tmv.tm_hour = hh;
    tmv.tm_min = mi;
    tmv.tm_sec = ss;
    time_t epoch = timegm(&tmv); /* 先按 UTC 计算，再扣除时区偏移 */
    if (epoch == (time_t)-1) return -1;
    long long off = (long long)tzh * 3600 + (long long)tzm * 60;
    if (sign == '-') off = -off;
    return ((long long)epoch - off) * 1000; /* epoch 毫秒 */
}
