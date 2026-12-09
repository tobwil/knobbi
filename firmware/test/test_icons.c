// Prints every shape of every icon at a few times; widgets/tests/icons.js compares the output
// with widgets/icons.js.
#include <stdio.h>

#include "icons.h"

static void circle(void *c, double cx, double cy, double r, uint32_t col, double opa)
{
    printf("circle %.4f %.4f %.4f %u %.4f\n", cx, cy, r, (unsigned)col, opa);
}
static void line(void *c, double x1, double y1, double x2, double y2, double w, uint32_t col, double opa)
{
    printf("line %.4f %.4f %.4f %.4f %.4f %u %.4f\n", x1, y1, x2, y2, w, (unsigned)col, opa);
}
static void box(void *c, double x1, double y1, double x2, double y2, double r, uint32_t col, double opa)
{
    printf("box %.4f %.4f %.4f %.4f %.4f %u %.4f\n", x1, y1, x2, y2, r, (unsigned)col, opa);
}
static void frame(void *c, double x1, double y1, double x2, double y2, double r, double w, uint32_t col, double opa)
{
    printf("frame %.4f %.4f %.4f %.4f %.4f %.4f %u %.4f\n", x1, y1, x2, y2, r, w, (unsigned)col, opa);
}

int main(void)
{
    const icon_ops_t ops = {circle, line, box, frame};
    const char *names[] = {"sonne", "mond", "heiter", "heiter-nacht", "wolke", "nebel", "niesel", "regen", "schnee",
                           "gewitter", "sonnenaufgang", "sonnenuntergang", "pv", "laden", "akku-voll", "auto", "blitz",
                           " Sonne-Nacht ", "heiter-nacht", "regen-nacht", "xyz", ""};
    const double times[] = {0, 0.05, 0.37, 1.234, 2.65, 7.9, 1234.567};
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        const char *r = icon_resolve(names[i]);
        printf("icon [%s] -> %s\n", names[i], r ? r : "");
        for (size_t k = 0; k < sizeof times / sizeof times[0]; k++) {
            printf("t %.3f\n", times[k]);
            icon_draw(names[i], times[k], &ops, NULL);
        }
    }
    return 0;
}
