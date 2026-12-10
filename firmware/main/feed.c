#include "feed.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "widget_tpl.h"

#define FEED_ITEMS 15
#define FEED_TITLE 200
#define FEED_SUMMARY 4000  // the reader scrolls; content:encoded often is the whole article

typedef struct {
    const char *s;
    size_t len;
} doc_t;

// First index >= from where needle starts, if it starts at or before max_start; else -1.
static long find(const doc_t *d, size_t from, const char *needle, size_t max_start)
{
    size_t n = strlen(needle);
    for (size_t i = from; i <= max_start && i + n <= d->len; i++) {
        if (d->s[i] == needle[0] && memcmp(d->s + i, needle, n) == 0) {
            return (long)i;
        }
    }
    return -1;
}

static long find_tag(const doc_t *d, const char *name, size_t from, size_t to)
{
    char open[32];
    snprintf(open, sizeof open, "<%s", name);
    size_t i = from;
    while (to > 0) {
        long a = find(d, i, open, to - 1);
        if (a < 0) {
            return -1;
        }
        char c = d->s[a + strlen(open)];
        if (c == '>' || c == '/' || c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            return a;
        }
        i = (size_t)a + 1;
    }
    return -1;
}

typedef struct {
    const char *text;
    size_t text_len;
    const char *attrs;
    size_t attrs_len;
} elem_t;

static bool element(const doc_t *d, const char *name, size_t from, size_t to, elem_t *e)
{
    long a = find_tag(d, name, from, to);
    if (a < 0) {
        return false;
    }
    long gt = to > 0 ? find(d, (size_t)a, ">", to - 1) : -1;
    if (gt < 0) {
        return false;
    }
    e->attrs = d->s + a + 1 + strlen(name);
    e->attrs_len = (size_t)gt - ((size_t)a + 1 + strlen(name));
    if (d->s[gt - 1] == '/') {
        e->text = "";
        e->text_len = 0;
        return true;
    }
    char close[32];
    snprintf(close, sizeof close, "</%s>", name);
    long end = find(d, (size_t)gt, close, to);
    if (end < 0) {
        return false;
    }
    e->text = d->s + gt + 1;
    e->text_len = (size_t)end - (size_t)gt - 1;
    return true;
}

// ---- text cleanup -----------------------------------------------------------------------

static size_t put_utf8(char *o, uint32_t cp)
{
    if (cp < 0x80) {
        o[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        o[0] = (char)(0xC0 | cp >> 6);
        o[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        o[0] = (char)(0xE0 | cp >> 12);
        o[1] = (char)(0x80 | (cp >> 6 & 0x3F));
        o[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    o[0] = (char)(0xF0 | cp >> 18);
    o[1] = (char)(0x80 | (cp >> 12 & 0x3F));
    o[2] = (char)(0x80 | (cp >> 6 & 0x3F));
    o[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

// Decodes &amp; &lt; &gt; &quot; &apos; &nbsp; &#N; &#xH; in place (never grows).
static void decode_entities(char *s)
{
    static const struct {
        const char *name;
        char ch;
    } named[] = {{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", ' '}};
    char *o = s;
    for (char *p = s; *p;) {
        if (*p == '&') {
            char *semi = NULL;
            uint32_t cp = 0;
            bool ok = false;
            if (p[1] == '#' && (p[2] == 'x')) {
                int n = 0;
                char *q = p + 3;
                while (n < 6 && isxdigit((unsigned char)*q)) {
                    cp = cp * 16 + (uint32_t)(isdigit((unsigned char)*q) ? *q - '0' : (tolower((unsigned char)*q) - 'a' + 10));
                    q++, n++;
                }
                if (n >= 1 && *q == ';') {
                    semi = q;
                    ok = cp > 0 && cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF);
                }
            } else if (p[1] == '#') {
                int n = 0;
                char *q = p + 2;
                while (n < 7 && isdigit((unsigned char)*q)) {
                    cp = cp * 10 + (uint32_t)(*q - '0');
                    q++, n++;
                }
                if (n >= 1 && *q == ';') {
                    semi = q;
                    ok = cp > 0 && cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF);
                }
            } else {
                for (size_t k = 0; k < sizeof named / sizeof named[0]; k++) {
                    size_t n = strlen(named[k].name);
                    if (strncmp(p + 1, named[k].name, n) == 0 && p[1 + n] == ';') {
                        *o++ = named[k].ch;
                        p += n + 2;
                        goto next;
                    }
                }
            }
            if (semi && ok) {
                o += put_utf8(o, cp);
                p = semi + 1;
                continue;
            }
            if (semi) {  // well-formed but not a valid character: keep the text as it is
                size_t n = (size_t)(semi + 1 - p);
                memmove(o, p, n);
                o += n;
                p = semi + 1;
                continue;
            }
        }
        *o++ = *p++;
    next:;
    }
    *o = '\0';
}

// Replaces every <...> with a space, in place.
static void strip_tags(char *s)
{
    char *o = s;
    for (char *p = s; *p;) {
        char *gt = *p == '<' ? strchr(p, '>') : NULL;
        if (gt) {
            *o++ = ' ';
            p = gt + 1;
        } else {
            *o++ = *p++;
        }
    }
    *o = '\0';
}

static void remove_all(char *s, const char *needle)
{
    size_t n = strlen(needle);
    char *o = s;
    for (char *p = s; *p;) {
        if (strncmp(p, needle, n) == 0) {
            p += n;
        } else {
            *o++ = *p++;
        }
    }
    *o = '\0';
}

static bool ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

// CDATA markers out, tags out, entities decoded, tags out again, whitespace collapsed,
// at most max characters. Returns a malloc'd string.
char *feed_clean_text(const char *raw, size_t len, size_t max)
{
    char *s = malloc(len + 1);
    if (!s) {
        return NULL;
    }
    memcpy(s, raw, len);
    s[len] = '\0';
    remove_all(s, "<![CDATA[");
    remove_all(s, "]]>");
    strip_tags(s);
    decode_entities(s);
    strip_tags(s);
    char *o = s;
    for (char *p = s; *p;) {
        if (ws(*p)) {
            while (ws(*p)) {
                p++;
            }
            *o++ = ' ';
        } else {
            *o++ = *p++;
        }
    }
    *o = '\0';
    char *start = s[0] == ' ' ? s + 1 : s;
    size_t n = strlen(start);
    if (n && start[n - 1] == ' ') {
        start[--n] = '\0';
    }
    size_t chars = 0, i = 0;
    while (start[i]) {
        if (((unsigned char)start[i] & 0xC0) != 0x80) {
            if (chars == max) {
                start[i] = '\0';
                break;
            }
            chars++;
        }
        i++;
    }
    memmove(s, start, strlen(start) + 1);
    return s;
}

// ---- dates --------------------------------------------------------------------------

static int64_t days_from_civil(int64_t y, int m, int d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static int digits(const char **p, int min, int max)
{
    int v = 0, n = 0;
    while (n < max && isdigit((unsigned char)**p)) {
        v = v * 10 + (**p - '0');
        (*p)++, n++;
    }
    return n >= min ? v : -1;
}

// "Wed, 09 Dec 2026 16:50:02 +0100" (weekday, seconds and zone optional; named zones count as UTC).
static bool rfc822(const char *s, double *out)
{
    static const char *MONTHS = "janfebmaraprmayjunjulaugsepoctnovdec";
    const char *p = s;
    if (isalpha((unsigned char)p[0]) && isalpha((unsigned char)p[1]) && isalpha((unsigned char)p[2]) && p[3] == ',') {
        p += 4;
        while (*p == ' ') {
            p++;
        }
    }
    int day = digits(&p, 1, 2);
    if (day < 0 || *p != ' ') {
        return false;
    }
    while (*p == ' ') {
        p++;
    }
    if (!isalpha((unsigned char)p[0]) || !isalpha((unsigned char)p[1]) || !isalpha((unsigned char)p[2])) {
        return false;
    }
    char mon[4] = {(char)tolower((unsigned char)p[0]), (char)tolower((unsigned char)p[1]),
                   (char)tolower((unsigned char)p[2]), 0};
    const char *hit = strstr(MONTHS, mon);
    if (!hit || (hit - MONTHS) % 3) {
        return false;
    }
    int month = (int)(hit - MONTHS) / 3 + 1;
    p += 3;
    if (*p != ' ') {
        return false;
    }
    while (*p == ' ') {
        p++;
    }
    int year = digits(&p, 4, 4);
    if (year < 0 || isdigit((unsigned char)*p) || *p != ' ') {
        return false;
    }
    while (*p == ' ') {
        p++;
    }
    int h = digits(&p, 2, 2);
    if (h < 0 || isdigit((unsigned char)*p) || *p++ != ':') {
        return false;
    }
    int mi = digits(&p, 2, 2), sec = 0;
    if (mi < 0 || isdigit((unsigned char)*p)) {
        return false;
    }
    if (*p == ':') {
        p++;
        sec = digits(&p, 2, 2);
        if (sec < 0 || isdigit((unsigned char)*p)) {
            return false;
        }
    }
    while (*p == ' ') {
        p++;
    }
    int off = 0;
    if (*p == '+' || *p == '-') {
        int sign = *p == '-' ? -1 : 1;
        const char *q = p + 1;
        int hh = digits(&q, 2, 2), mm = hh >= 0 ? digits(&q, 2, 2) : -1;
        if (mm < 0 || *q) {
            return false;
        }
        off = sign * (hh * 3600 + mm * 60);
        p = q;
    } else if (isalpha((unsigned char)*p)) {
        int n = 0;
        while (isalpha((unsigned char)*p)) {
            p++, n++;
        }
        if (n > 5) {
            return false;
        }
    }
    if (*p) {
        return false;
    }
    *out = (double)(days_from_civil(year, month, day) * 86400 + h * 3600 + mi * 60 + sec - off);
    return true;
}

static cJSON *feed_date(const char *raw, size_t len)
{
    char *s = feed_clean_text(raw, len, 64);
    cJSON *v;
    double e;
    if (!s || !s[0]) {
        v = cJSON_CreateString("");
    } else if (rfc822(s, &e) || tpl_parse_iso(s, &e)) {
        v = cJSON_CreateNumber(e);
    } else {
        v = cJSON_CreateString(s);
    }
    free(s);
    return v;
}

// ---- attributes ---------------------------------------------------------------------

static char *attr(const char *attrs, size_t len, const char *key)
{
    char pat[24];
    snprintf(pat, sizeof pat, "%s=\"", key);
    size_t n = strlen(pat);
    for (size_t i = 0; i + n <= len; i++) {
        if (memcmp(attrs + i, pat, n) != 0 || (i > 0 && !strchr(" \t\n\r", attrs[i - 1]))) {
            continue;
        }
        const char *v = attrs + i + n;
        const char *q = memchr(v, '"', len - i - n);
        if (!q) {
            continue;
        }
        char *out = malloc((size_t)(q - v) + 1);
        if (!out) {
            return NULL;
        }
        memcpy(out, v, (size_t)(q - v));
        out[q - v] = '\0';
        decode_entities(out);
        return out;
    }
    return NULL;
}

static void add_text(cJSON *obj, const char *key, char *s)
{
    cJSON_AddStringToObject(obj, key, s ? s : "");
    free(s);
}

// ---- feed ---------------------------------------------------------------------------

cJSON *feed_parse(const char *text, size_t len)
{
    doc_t d = {text, len};
    long atom = find_tag(&d, "entry", 0, len), rss = find_tag(&d, "item", 0, len);
    const char *tag = rss >= 0 && (atom < 0 || rss < atom) ? "item" : "entry";
    long first = tag[0] == 'i' ? rss : atom;
    cJSON *out = cJSON_CreateObject();
    elem_t e;
    if (element(&d, "title", 0, first < 0 ? len : (size_t)first, &e)) {
        add_text(out, "title", feed_clean_text(e.text, e.text_len, FEED_TITLE));
    } else {
        cJSON_AddStringToObject(out, "title", "");
    }
    cJSON *items = cJSON_AddArrayToObject(out, "items");
    char close[16];
    snprintf(close, sizeof close, "</%s>", tag);
    long pos = first;
    while (pos >= 0 && cJSON_GetArraySize(items) < FEED_ITEMS) {
        long end = find(&d, (size_t)pos, close, len);
        if (end < 0) {
            break;
        }
        size_t a = (size_t)pos, b = (size_t)end;
        cJSON *it = cJSON_CreateObject();
        if (element(&d, "title", a, b, &e)) {
            add_text(it, "title", feed_clean_text(e.text, e.text_len, FEED_TITLE));
        } else {
            cJSON_AddStringToObject(it, "title", "");
        }
        char *link = NULL;
        if (element(&d, "link", a, b, &e)) {
            link = feed_clean_text(e.text, e.text_len, 300);
            if (link && !link[0]) {
                free(link);
                link = attr(e.attrs, e.attrs_len, "href");
            }
        }
        add_text(it, "link", link);
        static const char *DATES[] = {"pubDate", "published", "updated", "dc:date"};
        bool dated = false;
        for (size_t k = 0; k < 4 && !dated; k++) {
            if (element(&d, DATES[k], a, b, &e)) {
                cJSON_AddItemToObject(it, "date", feed_date(e.text, e.text_len));
                dated = true;
            }
        }
        if (!dated) {
            cJSON_AddStringToObject(it, "date", "");
        }
        static const char *TEXTS[] = {"description", "summary", "content:encoded", "content"};
        const char *best = NULL;
        size_t best_len = 0;
        for (size_t k = 0; k < 4; k++) {  // the longest: content:encoded / content often hold the whole article
            if (element(&d, TEXTS[k], a, b, &e) && (!best || e.text_len > best_len)) {
                best = e.text;
                best_len = e.text_len;
            }
        }
        if (best) {
            add_text(it, "summary", feed_clean_text(best, best_len, FEED_SUMMARY));
        } else {
            cJSON_AddStringToObject(it, "summary", "");
        }
        cJSON_AddItemToArray(items, it);
        pos = find_tag(&d, tag, b, len);
    }
    return out;
}
