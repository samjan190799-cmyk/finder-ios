// Проверка ядра без телефона: clang -O2 -IFinder Tests/core_test.c Finder/FinderCore.c -lm -o /tmp/t && /tmp/t
#include "FinderCore.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
enum { W = 400, H = 500, S = 160 };
static uint8_t px[W * H * 4], bar[S * S], disc[S * S], key[S * S];
static float line[2 * FC_MAX_FOUND * FC_MAX_LINE];
static int fails = 0;
static void check(int ok, const char *what) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); fails += !ok; }
static void scene(int objects) { // брусок в (120,150), круг в (280,330)
    srand(1);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        double u = (x - 120) * .8 + (y - 150) * .6, v = -(x - 120) * .6 + (y - 150) * .8;
        int in = objects && ((fabs(u) < 30 && fabs(v) < 5) || hypot(x - 280, y - 330) < 16), n = rand() % 14 - 7;
        uint8_t *p = px + (y * W + x) * 4;
        p[0] = (uint8_t)((in ? 60 : 170) + n); p[1] = (uint8_t)((in ? 64 : 130) + n); p[2] = (uint8_t)((in ? 70 : 90) + n); p[3] = 255;
    }
}
static int part(double u, double v) { return fabs(v) < 5 && u > -42 && u < 8 ? 1 : fabs(v) < 17 && u >= 8 && u < 42 ? 2 : 0; } // бороздка, головка
static void palm(int object) { // ладонь с тенями между пальцами; ключ в (200,250): стальная бороздка, чёрная головка
    srand(2);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        double gap = fabs(sin((x * .35 + y) * .045)), lit = gap < .3 ? .25 + gap * 2.5 : 1;
        int k = object ? part((x - 200) * .9 + (y - 250) * .436, (y - 250) * .9 - (x - 200) * .436) : 0, n = rand() % 10 - 5;
        uint8_t *p = px + (y * W + x) * 4;
        p[0] = (uint8_t)((k == 1 ? 232 : k ? 44 : 195 * lit) + n); p[1] = (uint8_t)((k == 1 ? 222 : k ? 45 : 135 * lit) + n); p[2] = (uint8_t)((k == 1 ? 200 : k ? 47 : 105 * lit) + n); p[3] = 255;
    }
}
int main(void) {
    for (int y = 0; y < S; y++) for (int x = 0; x < S; x++) { bar[y * S + x] = abs(x - 80) < 60 && abs(y - 80) < 10; disc[y * S + x] = hypot(x - 80, y - 80) < 60; key[y * S + x] = part((x - 80) / 1.7, (y - 80) / 1.7) > 0; }
    fc_engine *e = fc_create(); fc_found f[FC_MAX_FOUND]; int n, mw = 0, mh = 0; float rgb[3];
    scene(1);
    fc_add_template(e, bar, S, S);
    n = fc_detect(e, px, W, H, 1, FC_ANY, NULL, f, line);
    check(n > 0 && fabs(f[0].x * W - 120) < 5 && fabs(f[0].y * H - 150) < 5 && f[0].score > .6, "брусок найден");
    fc_clear_templates(e); fc_add_template(e, disc, S, S);
    n = fc_detect(e, px, W, H, 1, FC_ANY, NULL, f, line);
    check(n > 0 && fabs(f[0].x * W - 280) < 5 && fabs(f[0].y * H - 330) < 5 && f[0].score > .6, "круг найден");
    uint8_t *m = fc_pick(px, W, H, 280, 330, &mw, &mh, rgb);
    check(m && abs(mw - 32) < 6 && abs(mh - 32) < 6, "образец по касанию"); fc_free(m);
    check(!fc_pick(px, W, H, 60, 420, &mw, &mh, rgb), "пустое место не образец");
    scene(0);
    check(fc_detect(e, px, W, H, 1, FC_ANY, NULL, f, line) == 0, "на пустом полу тихо");
    fc_clear_templates(e); fc_add_template(e, key, S, S);
    palm(1);
    n = fc_detect(e, px, W, H, 1, FC_ANY, NULL, f, line);
    check(n > 0 && fabs(f[0].x * W - 200) < 8 && fabs(f[0].y * H - 250) < 8 && f[0].score > .6, "двухцветный ключ на ладони найден");
    m = fc_pick(px, W, H, 215, 257, &mw, &mh, rgb);
    check(m && abs(mw - 85) < 10 && abs(mh - 56) < 10, "образец с ладони — ключ, а не ладонь"); fc_free(m);
    palm(0);
    n = fc_detect(e, px, W, H, 1, FC_ANY, NULL, f, line);
    check(!n || f[0].score < .52, "на пустой ладони тихо");
    fc_destroy(e);
    return fails;
}
