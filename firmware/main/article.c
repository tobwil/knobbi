// The whole article behind a feed entry: the page is loaded and the text of its paragraphs kept.
// Works for the usual news sites (server-rendered <p> text); pages that build themselves with
// JavaScript give nothing, and the reader keeps the feed's text.

#include "article.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "feed.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "proto.h"
#include "ui.h"

static const char *TAG = "article";

#define PAGE_MAX (1536 * 1024)  // bigger pages are cut; the article text comes early anyway
#define MIN_PARAGRAPH 40         // bytes: shorter <p> are bylines, captions, buttons
#define MIN_ARTICLE 300          // less than this is not an article

static SemaphoreHandle_t s_mx;
static char s_url[320];
static int s_gen;
static bool s_running;

static void *big_alloc(size_t n) { return heap_caps_malloc_prefer(n, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT); }

// The page, NUL-terminated, in PSRAM; NULL on errors.
static char *load(const char *url, size_t *len)
{
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 12000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 4096,
        .buffer_size_tx = 2048,
        .user_agent = "Mozilla/5.0 (Knobbi/" FIRMWARE_VERSION ")",  // some sites send bots an empty page
        .max_redirection_count = 5,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        return NULL;
    }
    char *buf = NULL;
    size_t cap = 0, n = 0;
    esp_err_t err = esp_http_client_open(c, 0);
    if (err == ESP_OK) {
        int64_t cl = esp_http_client_fetch_headers(c);
        int status = esp_http_client_get_status_code(c);
        // redirects: the client follows them itself only in perform(); do it here
        for (int hop = 0; hop < 5 && (status == 301 || status == 302 || status == 303 || status == 307 || status == 308);
             hop++) {
            esp_http_client_set_redirection(c);
            esp_http_client_close(c);
            if (esp_http_client_open(c, 0) != ESP_OK) {
                status = -1;
                break;
            }
            cl = esp_http_client_fetch_headers(c);
            status = esp_http_client_get_status_code(c);
        }
        if (status == 200) {
            cap = cl > 0 && cl < PAGE_MAX ? (size_t)cl + 1 : 128 * 1024;
            buf = big_alloc(cap);
            while (buf) {
                if (n + 1 >= cap) {
                    if (cap >= PAGE_MAX) {
                        break;
                    }
                    size_t ncap = cap * 2 > PAGE_MAX ? PAGE_MAX : cap * 2;
                    char *nb = heap_caps_realloc(buf, ncap, MALLOC_CAP_SPIRAM);
                    if (!nb) {
                        break;
                    }
                    buf = nb;
                    cap = ncap;
                }
                int r = esp_http_client_read(c, buf + n, (int)(cap - 1 - n));
                if (r <= 0) {
                    break;
                }
                n += (size_t)r;
            }
        } else {
            ESP_LOGI(TAG, "HTTP %d", status);
        }
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    if (buf) {
        buf[n] = '\0';
        *len = n;
    }
    return buf;
}

static const char *find_ci(const char *s, const char *end, const char *needle)
{
    size_t k = strlen(needle);
    for (const char *p = s; p + k <= end; p++) {
        if (!strncasecmp(p, needle, k)) {
            return p;
        }
    }
    return NULL;
}

static bool tag_at(const char *p, const char *end, const char *name)  // "<name" then space, '>' or '/'
{
    size_t k = strlen(name);
    if (p + 1 + k >= end || p[0] != '<' || strncasecmp(p + 1, name, k)) {
        return false;
    }
    char c = p[1 + k];
    return c == '>' || c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '/';
}

// The text of the paragraphs between from and end, joined by blank lines, into out.
static size_t paragraphs(const char *from, const char *end, char *out, size_t size)
{
    size_t n = 0;
    out[0] = '\0';
    for (const char *p = from; p < end && n + 8 < size;) {
        const char *lt = memchr(p, '<', (size_t)(end - p));
        if (!lt) {
            break;
        }
        if (tag_at(lt, end, "script") || tag_at(lt, end, "style") || tag_at(lt, end, "noscript") ||
            tag_at(lt, end, "figcaption")) {
            char close[16];
            const char *nm = lt + 1;
            size_t k = strcspn(nm, " \t\r\n>/");
            snprintf(close, sizeof close, "</%.*s", (int)(k < 11 ? k : 11), nm);
            const char *e = find_ci(lt, end, close);
            p = e ? e + strlen(close) : end;
            continue;
        }
        if (!tag_at(lt, end, "p")) {
            p = lt + 1;
            continue;
        }
        const char *gt = memchr(lt, '>', (size_t)(end - lt));
        const char *close = gt ? find_ci(gt, end, "</p") : NULL;
        if (!close) {
            break;
        }
        char *text = feed_clean_text(gt + 1, (size_t)(close - gt - 1), 3000);
        if (text) {
            size_t k = strlen(text);
            if (k >= MIN_PARAGRAPH && strchr(text, ' ')) {
                if (n + k + 3 >= size) {  // the last paragraph that fits, cut at a word
                    k = size - n - 6;
                    while (k > 0 && text[k] != ' ') {
                        k--;
                    }
                    if (k < MIN_PARAGRAPH) {
                        free(text);
                        break;
                    }
                    text[k] = '\0';
                    n += (size_t)snprintf(out + n, size - n, "%s%s …", n ? "\n\n" : "", text);
                    free(text);
                    break;
                }
                n += (size_t)snprintf(out + n, size - n, "%s%s", n ? "\n\n" : "", text);
            }
            free(text);
        }
        p = close + 3;
    }
    return n;
}

// The article text of a page: inside <article> or <main> if there is one, else the whole page.
static size_t extract(const char *page, size_t len, char *out, size_t size)
{
    const char *end = page + len;
    static const char *AREAS[] = {"<article", "<main"};
    for (int a = 0; a < 2; a++) {
        const char *s = find_ci(page, end, AREAS[a]);
        if (s) {
            char close[16];
            snprintf(close, sizeof close, "</%s", AREAS[a] + 1);
            const char *e = NULL;  // the last closing tag: articles nest sections
            for (const char *q = s; (q = find_ci(q + 1, end, close));) {
                e = q;
            }
            size_t n = paragraphs(s, e ? e : end, out, size);
            if (n >= MIN_ARTICLE) {
                return n;
            }
        }
    }
    return paragraphs(page, end, out, size);
}

static void task(void *arg)
{
    for (;;) {
        char url[sizeof s_url];
        xSemaphoreTake(s_mx, portMAX_DELAY);
        int gen = s_gen;
        snprintf(url, sizeof url, "%s", s_url);
        xSemaphoreGive(s_mx);

        char *text = big_alloc(ARTICLE_MAX);
        size_t len = 0, n = 0;
        char *page = text ? load(url, &len) : NULL;
        if (page) {
            n = extract(page, len, text, ARTICLE_MAX);
            free(page);
        }
        ESP_LOGI(TAG, "%u Bytes Seite, %u Bytes Text", (unsigned)len, (unsigned)n);
        ui_reader_article(gen, n >= MIN_ARTICLE ? text : NULL);
        free(text);

        xSemaphoreTake(s_mx, portMAX_DELAY);
        bool again = s_gen != gen;  // opened another one meanwhile
        if (!again) {
            s_running = false;
        }
        xSemaphoreGive(s_mx);
        if (!again) {
            vTaskDelete(NULL);
        }
    }
}

void article_load(const char *url, int gen)
{
    if (!s_mx) {
        s_mx = xSemaphoreCreateMutex();
    }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    snprintf(s_url, sizeof s_url, "%s", url);
    s_gen = gen;
    bool start = !s_running;
    s_running = true;
    xSemaphoreGive(s_mx);
    if (start && xTaskCreate(task, "article", 8192, NULL, 3, NULL) != pdPASS) {
        xSemaphoreTake(s_mx, portMAX_DELAY);
        s_running = false;
        xSemaphoreGive(s_mx);
        ui_reader_article(gen, NULL);
    }
}
