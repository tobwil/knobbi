#include "widget_tpl.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define VAL_TEXT 512

typedef enum { V_NONE, V_NUM, V_STR, V_BOOL, V_JSON } vkind_t;

typedef struct {
    vkind_t kind;
    double n;
    bool b;
    const cJSON *j;  // array or object
    char s[VAL_TEXT];
} val_t;

// ---- values -----------------------------------------------------------------------

static void fmt_num(double n, char *out, size_t size)
{
    if (!isfinite(n)) {
        out[0] = '\0';
        return;
    }
    snprintf(out, size, "%.15g", n);
    if (strcmp(out, "-0") == 0) {
        snprintf(out, size, "0");
    }
}

static void set_str(val_t *v, const char *s, size_t len)
{
    v->kind = V_STR;
    if (len >= VAL_TEXT) {
        len = VAL_TEXT - 1;
        while (len > 0 && ((unsigned char)s[len] & 0xC0) == 0x80) {
            len--;  // do not cut a UTF-8 character
        }
    }
    memcpy(v->s, s, len);
    v->s[len] = '\0';
}

static void set_num(val_t *v, double n)
{
    v->kind = V_NUM;
    v->n = n;
}

static void set_bool(val_t *v, bool b)
{
    v->kind = V_BOOL;
    v->b = b;
}

// Text of a value as the template shows it.
static const char *str(val_t *v)
{
    switch (v->kind) {
    case V_NUM: fmt_num(v->n, v->s, sizeof v->s); break;
    case V_BOOL: snprintf(v->s, sizeof v->s, "%s", v->b ? "true" : "false"); break;
    case V_STR: break;
    default: v->s[0] = '\0'; break;
    }
    v->kind = v->kind == V_JSON ? V_NONE : v->kind;
    return v->s;
}

bool tpl_parse_num(const char *s, double *out)
{
    while (isspace((unsigned char)*s)) {
        s++;
    }
    const char *p = s;
    if (*p == '+' || *p == '-') {
        p++;
    }
    int digits = 0;
    while (isdigit((unsigned char)*p)) {
        p++, digits++;
    }
    if (*p == '.') {
        p++;
        while (isdigit((unsigned char)*p)) {
            p++, digits++;
        }
    }
    if (!digits) {
        return false;
    }
    if (*p == 'e' || *p == 'E') {
        const char *q = p + 1;
        if (*q == '+' || *q == '-') {
            q++;
        }
        if (!isdigit((unsigned char)*q)) {
            return false;
        }
        while (isdigit((unsigned char)*q)) {
            q++;
        }
        p = q;
    }
    const char *end = p;
    while (isspace((unsigned char)*p)) {
        p++;
    }
    if (*p) {
        return false;
    }
    char buf[64];
    size_t len = (size_t)(end - s);
    if (len >= sizeof buf) {
        return false;
    }
    memcpy(buf, s, len);
    buf[len] = '\0';
    *out = strtod(buf, NULL);
    return isfinite(*out);
}

static bool num(val_t *v, double *out)
{
    switch (v->kind) {
    case V_NUM: *out = v->n; return isfinite(v->n);
    case V_BOOL: *out = v->b ? 1 : 0; return true;
    case V_STR: return tpl_parse_num(v->s, out);
    default: return false;
    }
}

static void from_json(val_t *v, const cJSON *j)
{
    if (cJSON_IsNumber(j)) {
        set_num(v, j->valuedouble);
    } else if (cJSON_IsString(j)) {
        set_str(v, j->valuestring, strlen(j->valuestring));
    } else if (cJSON_IsBool(j)) {
        set_bool(v, cJSON_IsTrue(j));
    } else if (cJSON_IsArray(j) || cJSON_IsObject(j)) {
        v->kind = V_JSON;
        v->j = j;
        v->s[0] = '\0';
    } else {
        v->kind = V_NONE;
        v->s[0] = '\0';
    }
}

static size_t utf8_len(const char *s)
{
    size_t n = 0;
    for (; *s; s++) {
        n += ((unsigned char)*s & 0xC0) != 0x80;
    }
    return n;
}

// ---- time ---------------------------------------------------------------------------

static int64_t days_from_civil(int64_t y, int m, int d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static int digits_at(const char *s, int n)
{
    int v = 0;
    for (int i = 0; i < n; i++) {
        if (!isdigit((unsigned char)s[i])) {
            return -1;
        }
        v = v * 10 + (s[i] - '0');
    }
    return v;
}

static bool parse_iso(const char *s, double *out)
{
    while (isspace((unsigned char)*s)) {
        s++;
    }
    int y = digits_at(s, 4), mo, d, h = 0, mi = 0, sec = 0;
    if (y < 0 || s[4] != '-' || (mo = digits_at(s + 5, 2)) < 0 || s[7] != '-' || (d = digits_at(s + 8, 2)) < 0) {
        return false;
    }
    const char *p = s + 10;
    if (*p == 'T' || *p == ' ') {
        if ((h = digits_at(p + 1, 2)) < 0 || p[3] != ':' || (mi = digits_at(p + 4, 2)) < 0) {
            return false;
        }
        p += 6;
        if (*p == ':') {
            if ((sec = digits_at(p + 1, 2)) < 0) {
                return false;
            }
            p += 3;
            if (*p == '.') {
                p++;
                if (!isdigit((unsigned char)*p)) {
                    return false;
                }
                while (isdigit((unsigned char)*p)) {
                    p++;
                }
            }
        }
    }
    while (isspace((unsigned char)*p)) {
        p++;
    }
    if (!*p) {  // no zone: local time
        struct tm tm = {.tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d, .tm_hour = h, .tm_min = mi,
                        .tm_sec = sec, .tm_isdst = -1};
        *out = (double)mktime(&tm);
        return true;
    }
    int off = 0;
    if (*p == 'Z') {
        p++;
    } else if (*p == '+' || *p == '-') {
        int sign = *p == '-' ? -1 : 1;
        int oh = digits_at(p + 1, 2), om;
        const char *q = p + 3;
        if (oh < 0) {
            return false;
        }
        if (*q == ':') {
            q++;
        }
        if ((om = digits_at(q, 2)) < 0) {
            return false;
        }
        off = sign * (oh * 3600 + om * 60);
        p = q + 2;
    } else {
        return false;
    }
    while (isspace((unsigned char)*p)) {
        p++;
    }
    if (*p) {
        return false;
    }
    *out = (double)(days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + sec - off);
    return true;
}

bool tpl_parse_iso(const char *s, double *out) { return parse_iso(s, out); }

bool tpl_to_epoch(const char *s, double *out)
{
    double n;
    if (tpl_parse_num(s, &n)) {
        *out = n > 1e11 ? n / 1000 : n;
        return true;
    }
    return parse_iso(s, out);
}

static bool val_epoch(val_t *v, double *out)
{
    double n;
    if (num(v, &n)) {
        *out = n > 1e11 ? n / 1000 : n;
        return true;
    }
    return v->kind == V_STR && parse_iso(v->s, out);
}

// ---- paths --------------------------------------------------------------------------

static const cJSON *walk(const cJSON *cur, const char *path, size_t len)
{
    const char *p = path, *end = path + len;
    while (cur && p <= end) {
        const char *dot = memchr(p, '.', (size_t)(end - p));
        size_t seg = dot ? (size_t)(dot - p) : (size_t)(end - p);
        char key[64];
        if (seg >= sizeof key) {
            return NULL;
        }
        memcpy(key, p, seg);
        key[seg] = '\0';
        if (cJSON_IsArray(cur)) {
            const char *k = key + (key[0] == '-');
            if (!*k) {
                return NULL;
            }
            for (const char *c = k; *c; c++) {
                if (!isdigit((unsigned char)*c)) {
                    return NULL;
                }
            }
            int i = atoi(key);
            if (i < 0) {
                i += cJSON_GetArraySize(cur);
            }
            cur = i < 0 ? NULL : cJSON_GetArrayItem(cur, i);
        } else if (cJSON_IsObject(cur)) {
            cur = cJSON_GetObjectItemCaseSensitive(cur, key);
        } else {
            return NULL;
        }
        if (!dot) {
            break;
        }
        p = dot + 1;
    }
    return cur;
}

static const cJSON *lookup_n(const char *path, size_t len, const tpl_ctx_t *ctx)
{
    if (len == 1 && path[0] == '$') {
        return ctx->root;
    }
    if (len >= 2 && path[0] == '$' && path[1] == '.') {
        return walk(ctx->root, path + 2, len - 2);
    }
    const cJSON *base = ctx->item ? ctx->item : ctx->root;
    return len == 0 ? base : walk(base, path, len);
}

const cJSON *tpl_lookup_json(const char *path, const tpl_ctx_t *ctx) { return lookup_n(path, strlen(path), ctx); }

static void lookup(const char *path, size_t len, const tpl_ctx_t *ctx, val_t *v)
{
    if (len == 3 && memcmp(path, "now", 3) == 0) {
        set_num(v, (double)ctx->now);
        return;
    }
    if (len >= 4 && memcmp(path, "cfg.", 4) == 0) {
        char key[32];
        size_t k = len - 4 < sizeof key - 1 ? len - 4 : sizeof key - 1;
        memcpy(key, path + 4, k);
        key[k] = '\0';
        const cJSON *c = ctx->cfg ? cJSON_GetObjectItemCaseSensitive(ctx->cfg, key) : NULL;
        if (cJSON_IsString(c)) {
            set_str(v, c->valuestring, strlen(c->valuestring));
        } else {
            v->kind = V_NONE;
        }
        return;
    }
    from_json(v, lookup_n(path, len, ctx));
}

// ---- filters ------------------------------------------------------------------------

static bool streq(const char *a, size_t alen, const char *b) { return strlen(b) == alen && memcmp(a, b, alen) == 0; }

static void trim_span(const char **s, size_t *len)
{
    while (*len && isspace((unsigned char)**s)) {
        (*s)++, (*len)--;
    }
    while (*len && isspace((unsigned char)(*s)[*len - 1])) {
        (*len)--;
    }
}

static void round_to(double x, int digits, char *out, size_t size)
{
    double p = pow(10, digits);
    double r = (x < 0 ? -1 : 1) * round(fabs(x) * p) / p;
    snprintf(out, size, "%.*f", digits, r);
    if (out[0] == '-') {  // "-0" / "-0.00" → without sign
        bool zero = true;
        for (const char *c = out + 1; *c; c++) {
            zero &= *c == '0' || *c == '.';
        }
        if (zero) {
            memmove(out, out + 1, strlen(out));
        }
    }
}

static void apply(val_t *v, const char *name, size_t nlen, const char *arg, size_t alen, bool has_arg,
                  const tpl_ctx_t *ctx)
{
    char a[VAL_TEXT];
    size_t al = alen < sizeof a - 1 ? alen : sizeof a - 1;
    memcpy(a, arg, al);
    a[al] = '\0';
    double n, x;

    if (streq(name, nlen, "round")) {
        int d = has_arg && a[0] ? atoi(a) : 0;
        d = d < 0 ? 0 : d > 6 ? 6 : d;
        if (num(v, &n)) {
            char buf[64];
            round_to(n, d, buf, sizeof buf);
            set_str(v, buf, strlen(buf));
        } else {
            set_str(v, "", 0);
        }
    } else if (streq(name, nlen, "comma")) {
        str(v);
        char *dot = strchr(v->s, '.');
        if (dot) {
            *dot = ',';
        }
        v->kind = V_STR;
    } else if (streq(name, nlen, "add") || streq(name, nlen, "mul") || streq(name, nlen, "div")) {
        if (!num(v, &n) || !has_arg || !tpl_parse_num(a, &x) || (name[0] == 'd' && x == 0)) {
            set_str(v, "", 0);
        } else {
            set_num(v, name[0] == 'a' ? n + x : name[0] == 'm' ? n * x : n / x);
        }
    } else if (streq(name, nlen, "gt") || streq(name, nlen, "lt")) {
        if (!num(v, &n) || !has_arg || !tpl_parse_num(a, &x)) {
            set_str(v, "", 0);
        } else {
            set_bool(v, name[0] == 'g' ? n > x : n < x);
        }
    } else if (streq(name, nlen, "default")) {
        val_t tmp = *v;
        if (!str(&tmp)[0]) {
            set_str(v, a, strlen(a));
        }
    } else if (streq(name, nlen, "map")) {
        val_t tmp = *v;
        const char *s = str(&tmp);
        const char *fallback = NULL;
        size_t flen = 0;
        const char *p = a;
        while (*p) {
            const char *comma = strchr(p, ',');
            size_t plen = comma ? (size_t)(comma - p) : strlen(p);
            const char *eq = memchr(p, '=', plen);
            if (eq) {
                const char *k = p, *o = eq + 1;
                size_t kl = (size_t)(eq - p), ol = plen - kl - 1;
                trim_span(&k, &kl);
                trim_span(&o, &ol);
                if (kl == 1 && k[0] == '*') {
                    fallback = o, flen = ol;
                } else if (streq(k, kl, s)) {
                    set_str(v, o, ol);
                    return;
                }
            }
            if (!comma) {
                break;
            }
            p = comma + 1;
        }
        if (fallback) {
            set_str(v, fallback, flen);
        }
    } else if (streq(name, nlen, "upper") || streq(name, nlen, "lower")) {
        str(v);
        for (char *c = v->s; *c; c++) {
            if (name[0] == 'u' && *c >= 'a' && *c <= 'z') {
                *c -= 32;
            } else if (name[0] == 'l' && *c >= 'A' && *c <= 'Z') {
                *c += 32;
            }
        }
        v->kind = V_STR;
    } else if (streq(name, nlen, "trim")) {
        int max = has_arg ? atoi(a) : 0;
        str(v);
        v->kind = V_STR;
        if (max > 0 && utf8_len(v->s) > (size_t)max) {
            size_t keep = 0, chars = 0;
            while (v->s[keep] && chars < (size_t)(max - 1)) {
                keep++;
                while (((unsigned char)v->s[keep] & 0xC0) == 0x80) {
                    keep++;
                }
                chars++;
            }
            if (keep + 4 > VAL_TEXT) {
                keep = VAL_TEXT - 4;
            }
            memcpy(v->s + keep, "\xE2\x80\xA6", 4);  // …
        }
    } else if (streq(name, nlen, "len")) {
        if (v->kind == V_JSON) {
            set_num(v, cJSON_GetArraySize(v->j));  // also counts object members
        } else if (v->kind == V_STR) {
            set_num(v, (double)utf8_len(v->s));
        } else {
            set_str(v, "", 0);
        }
    } else if (streq(name, nlen, "weekday")) {  // "2026-12-11" or an epoch -> "Fr" (local time)
        double e;
        if (!val_epoch(v, &e)) {
            set_str(v, "", 0);
            return;
        }
        static const char *const DAYS[] = {"So", "Mo", "Di", "Mi", "Do", "Fr", "Sa"};
        time_t t = (time_t)floor(e);
        struct tm tm;
        localtime_r(&t, &tm);
        set_str(v, DAYS[tm.tm_wday], 2);
    } else if (streq(name, nlen, "time") || streq(name, nlen, "ago")) {
        double e;
        if (!val_epoch(v, &e)) {
            set_str(v, "", 0);
            return;
        }
        char buf[32];
        if (name[0] == 't') {
            time_t t = (time_t)floor(e);
            struct tm tm;
            localtime_r(&t, &tm);
            snprintf(buf, sizeof buf, "%02d:%02d", tm.tm_hour, tm.tm_min);
        } else {
            double delta = (double)ctx->now - e, abs_d = fabs(delta);
            if (abs_d < 60) {
                snprintf(buf, sizeof buf, "jetzt");
            } else {
                long k;
                const char *u;
                if (abs_d < 3600) {
                    k = (long)floor(abs_d / 60), u = "min";
                } else if (abs_d < 86400) {
                    k = (long)floor(abs_d / 3600), u = "h";
                } else {
                    k = (long)floor(abs_d / 86400), u = "T";
                }
                snprintf(buf, sizeof buf, "%s%ld %s", delta >= 0 ? "vor " : "in ", k, u);
            }
        }
        set_str(v, buf, strlen(buf));
    }
    // unknown filters leave the value as it is
}

static void eval_expr(const char *expr, size_t len, const tpl_ctx_t *ctx, val_t *v)
{
    const char *p = expr, *end = expr + len;
    bool first = true;
    while (p <= end) {
        const char *bar = memchr(p, '|', (size_t)(end - p));
        const char *pe = bar ? bar : end;
        const char *part = p;
        size_t plen = (size_t)(pe - p);
        trim_span(&part, &plen);
        if (first) {
            lookup(part, plen, ctx, v);
            first = false;
        } else {
            const char *colon = memchr(part, ':', plen);
            const char *name = part;
            size_t nlen = colon ? (size_t)(colon - part) : plen;
            trim_span(&name, &nlen);
            if (colon) {
                apply(v, name, nlen, colon + 1, plen - (size_t)(colon + 1 - part), true, ctx);
            } else {
                apply(v, name, nlen, "", 0, false, ctx);
            }
        }
        if (!bar) {
            break;
        }
        p = bar + 1;
    }
}

// ---- render -------------------------------------------------------------------------

static size_t append(char *out, size_t size, size_t at, const char *s, size_t len)
{
    if (at >= size) {
        return at;
    }
    size_t room = size - 1 - at;
    if (len > room) {
        len = room;
        while (len > 0 && ((unsigned char)s[len] & 0xC0) == 0x80) {
            len--;
        }
    }
    memcpy(out + at, s, len);
    out[at + len] = '\0';
    return at + len;
}

size_t tpl_render(const char *tpl, const tpl_ctx_t *ctx, char *out, size_t size)
{
    if (!size) {
        return 0;
    }
    out[0] = '\0';
    if (!tpl) {
        return 0;
    }
    size_t at = 0;
    static val_t v;  // large; templates are rendered from one task at a time (under the UI lock)
    const char *p = tpl;
    while (*p) {
        const char *a = strstr(p, "{{");
        const char *b = a ? strstr(a + 2, "}}") : NULL;
        if (!a || !b) {
            at = append(out, size, at, p, strlen(p));
            break;
        }
        at = append(out, size, at, p, (size_t)(a - p));
        eval_expr(a + 2, (size_t)(b - a - 2), ctx, &v);
        const char *s = str(&v);
        at = append(out, size, at, s, strlen(s));
        p = b + 2;
    }
    return at;
}

size_t tpl_render_json(const cJSON *field, const tpl_ctx_t *ctx, char *out, size_t size)
{
    if (cJSON_IsString(field)) {
        return tpl_render(field->valuestring, ctx, out, size);
    }
    if (size) {
        out[0] = '\0';
        if (cJSON_IsNumber(field)) {
            fmt_num(field->valuedouble, out, size);
        }
    }
    return size ? strlen(out) : 0;
}
