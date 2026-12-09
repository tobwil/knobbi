// Host test: widget_tpl.c against widgets/tests/vectors.json (the same cases engine.js passes).
//   ./run.sh
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "feed.h"
#include "widget_tpl.h"

static char *slurp(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        exit(2);
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    char *buf = malloc((size_t)n + 1);
    size_t got = fread(buf, 1, (size_t)n, f);
    buf[got] = '\0';
    fclose(f);
    return buf;
}

static int fails;

static void check(const char *tpl, const cJSON *item, const tpl_ctx_t *base, const char *want)
{
    tpl_ctx_t ctx = *base;
    ctx.item = item;
    char out[1024];
    tpl_render(tpl, &ctx, out, sizeof out);
    if (strcmp(out, want) != 0) {
        fails++;
        printf("FAIL %s\n  got  \"%s\"\n  want \"%s\"\n", tpl, out, want);
    }
}

int main(int argc, char **argv)
{
    char *text = slurp(argc > 1 ? argv[1] : "../../widgets/tests/vectors.json");
    cJSON *v = cJSON_Parse(text);
    free(text);
    tpl_ctx_t ctx = {
        .root = cJSON_GetObjectItem(v, "data"),
        .cfg = cJSON_GetObjectItem(v, "cfg"),
        .now = (int64_t)cJSON_GetObjectItem(v, "now")->valuedouble,
    };
    int n = 0;
    const cJSON *c;
    cJSON_ArrayForEach(c, cJSON_GetObjectItem(v, "cases"))
    {
        check(cJSON_GetArrayItem(c, 0)->valuestring, NULL, &ctx, cJSON_GetArrayItem(c, 1)->valuestring);
        n++;
    }
    cJSON_ArrayForEach(c, cJSON_GetObjectItem(v, "item_cases"))
    {
        check(cJSON_GetArrayItem(c, 0)->valuestring, cJSON_GetArrayItem(c, 1), &ctx,
              cJSON_GetArrayItem(c, 2)->valuestring);
        n++;
    }
    cJSON_ArrayForEach(c, cJSON_GetObjectItem(v, "feeds"))
    {
        const char *xml = cJSON_GetArrayItem(c, 0)->valuestring;
        cJSON *got = feed_parse(xml, strlen(xml));
        if (!cJSON_Compare(got, cJSON_GetArrayItem(c, 1), true)) {
            fails++;
            char *g = cJSON_PrintUnformatted(got), *w = cJSON_PrintUnformatted(cJSON_GetArrayItem(c, 1));
            printf("FAIL feed %.40s\n  got  %s\n  want %s\n", xml, g, w);
            free(g);
            free(w);
        }
        cJSON_Delete(got);
        n++;
    }
    // Truncation never splits a UTF-8 character and never overflows.
    char small[6];
    tpl_render("{{umlaut}}", &ctx, small, sizeof small);
    if (strcmp(small, "Grö") != 0) {
        fails++;
        printf("FAIL truncation: \"%s\"\n", small);
    }
    printf("%d cases, %s\n", n + 1, fails ? "FAILED" : "all passed");
    cJSON_Delete(v);
    return fails ? 1 : 0;
}
