#include "FinderCore.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { G = 36, GG = G * G, CELL = 16, MAX_BLOBS = 400 };
static const double EXT = 2.3; // полуразмер сетки силуэта в среднеквадратичных радиусах
static const double PI = 3.14159265358979323846;

typedef struct { double n, cx, cy, a, b, c; } Moments;
typedef struct { double ang, e, rms; } Axes;
typedef struct { bool align; float e; float g[GG]; } Variant;
typedef struct { Variant *v; int n; float holes; } Template;
struct fc_engine { Template *t; int n; };

typedef struct {
    int *pts, n, x0, y0, bw, bh;
    float s, score, holes, rgb[3];
    float edge, step; // доля контура, где видна граница, и средний перепад цвета на нём
    uint8_t *mask, *sil;
    Moments m; Axes ax;
} Blob;
typedef struct { Blob *b; int n, cap; float *P[3]; } Blobs; // P: яркость и два цветовых канала

static double clamp01(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static int mini(int a, int b) { return a < b ? a : b; }
static int maxi(int a, int b) { return a > b ? a : b; }

// MARK: форма

static Moments moments(const uint8_t *m, int w, int h) {
    double n = 0, sx = 0, sy = 0, xx = 0, yy = 0, xy = 0;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) if (m[y * w + x]) {
        n++; sx += x; sy += y; xx += (double)x * x; yy += (double)y * y; xy += (double)x * y;
    }
    Moments r = { n, 0, 0, 0, 0, 0 };
    if (n > 0) {
        r.cx = sx / n; r.cy = sy / n;
        r.a = xx / n - r.cx * r.cx + 1.0 / 12; r.c = yy / n - r.cy * r.cy + 1.0 / 12; r.b = xy / n - r.cx * r.cy;
    }
    return r;
}
static Axes axes(double a, double b, double c) {
    double d = sqrt((a - c) * (a - c) / 4 + b * b), t = (a + c) / 2, lo = t - d;
    Axes r = { 0.5 * atan2(2 * b, a - c), sqrt((t + d) / (lo > 1e-6 ? lo : 1e-6)), sqrt(a + c) };
    return r;
}
// Силуэт с закрашенными отверстиями; holes — их доля
static uint8_t *fillHoles(const uint8_t *m, int w, int h, float *holes) {
    int N = w * h, top = 0;
    uint8_t *out = calloc(N, 1);
    int *st = malloc(sizeof(int) * N);
#define PUSH(i) do { int k_ = (i); if (!m[k_] && !out[k_]) { out[k_] = 1; st[top++] = k_; } } while (0)
    for (int x = 0; x < w; x++) { PUSH(x); PUSH((h - 1) * w + x); }
    for (int y = 0; y < h; y++) { PUSH(y * w); PUSH(y * w + w - 1); }
    while (top) {
        int i = st[--top], x = i % w;
        if (x) PUSH(i - 1);
        if (x < w - 1) PUSH(i + 1);
        if (i >= w) PUSH(i - w);
        if (i < w * (h - 1)) PUSH(i + w);
    }
#undef PUSH
    double a = 0, f = 0;
    for (int i = 0; i < N; i++) { out[i] = !out[i]; f += out[i]; a += m[i] ? 1 : 0; }
    *holes = f > 0 ? (float)(1 - a / f) : 0;
    free(st);
    return out;
}
// Снимает силуэт на сетку G×G; матрица i** переводит точку сетки в пиксели маски
static void sampleGrid(const uint8_t *m, int w, int h, double cx, double cy, double i00, double i01, double i10, double i11, float *o) {
    float g[GG];
    double s = 2 * EXT / G;
    for (int y = 0, k = 0; y < G; y++) for (int x = 0; x < G; x++, k++) {
        float v = 0;
        for (int j = 0; j < 4; j++) {
            double px = -EXT + (x + (j & 1 ? .75 : .25)) * s, py = -EXT + (y + (j & 2 ? .75 : .25)) * s;
            int u = (int)floor(cx + i00 * px + i01 * py + .5), t = (int)floor(cy + i10 * px + i11 * py + .5);
            if (u >= 0 && t >= 0 && u < w && t < h && m[t * w + u]) v += .25f;
        }
        g[k] = v;
    }
    memset(o, 0, sizeof(float) * GG);
    for (int y = 1; y < G - 1; y++) for (int x = 1; x < G - 1; x++) {
        int k = y * G + x;
        o[k] = g[k] * .4f + (g[k - 1] + g[k + 1] + g[k - G] + g[k + G]) * .15f;
    }
}
static double iou(const float *a, const float *b) {
    float lo = 0, hi = 0;
    for (int i = 0; i < GG; i++) { float p = a[i], q = b[i]; lo += p < q ? p : q; hi += p < q ? q : p; }
    return hi > 0 ? lo / hi : 0;
}

// MARK: шаблоны

fc_engine *fc_create(void) { return calloc(1, sizeof(fc_engine)); }
void fc_clear_templates(fc_engine *e) {
    for (int i = 0; i < e->n; i++) free(e->t[i].v);
    free(e->t); e->t = NULL; e->n = 0;
}
void fc_destroy(fc_engine *e) { if (e) { fc_clear_templates(e); free(e); } }

static void addVariants(Template *t, const uint8_t *sil, int w, int h, Moments M, double m00, double m01, double m10, double m11, bool align) {
    double a = m00 * m00 * M.a + 2 * m00 * m01 * M.b + m01 * m01 * M.c, c = m10 * m10 * M.a + 2 * m10 * m11 * M.b + m11 * m11 * M.c;
    double b = m00 * m10 * M.a + (m00 * m11 + m01 * m10) * M.b + m01 * m11 * M.c;
    Axes A = axes(a, b, c);
    double r = A.rms / (m00 * m11 - m01 * m10);
    for (int k = 0; k < (align ? 2 : 1); k++) {
        double th = align ? A.ang + k * PI : 0, C = cos(th), S = sin(th);
        Variant *v = &t->v[t->n++];
        v->align = align; v->e = (float)A.e;
        sampleGrid(sil, w, h, M.cx, M.cy, (m11 * C - m01 * S) * r, (-m11 * S - m01 * C) * r, (-m10 * C + m00 * S) * r, (m10 * S + m00 * C) * r, v->g);
    }
}
bool fc_add_template(fc_engine *e, const uint8_t *mask, int w, int h) {
    Template t = { NULL, 0, 0 };
    uint8_t *sil = fillHoles(mask, w, h, &t.holes);
    Moments M = moments(sil, w, h);
    if (M.n < 12) { free(sil); return false; }
    t.v = malloc(sizeof(Variant) * 2 * (2 + 12 + 24));
    bool compact = axes(M.a, M.b, M.c).e < 1.4;
    for (int mir = 1; mir >= -1; mir -= 2) {
        addVariants(&t, sil, w, h, M, mir, 0, 0, 1, true);
        for (int d = 0; d < 6; d++) { // взгляд под углом сжимает форму в 0.72
            double q = d * PI / 6, C = cos(q), S = sin(q), k = .72;
            addVariants(&t, sil, w, h, M, (C * C + k * S * S) * mir, (1 - k) * C * S, (1 - k) * C * S * mir, S * S + k * C * C, true);
        }
        if (compact) for (int d = 0; d < 24; d++) {
            double q = d * PI / 12, C = cos(q), S = sin(q);
            addVariants(&t, sil, w, h, M, C * mir, -S, S * mir, C, false);
        }
    }
    free(sil);
    e->t = realloc(e->t, sizeof(Template) * (e->n + 1));
    e->t[e->n++] = t;
    return true;
}

// MARK: фон

static float median(float *a, int n) { // k-я порядковая, n >> 1
    int k = n >> 1, lo = 0, hi = n - 1;
    while (lo < hi) {
        float p = a[(lo + hi) >> 1]; int i = lo, j = hi;
        while (i <= j) {
            while (a[i] < p) i++;
            while (a[j] > p) j--;
            if (i <= j) { float t = a[i]; a[i] = a[j]; a[j] = t; i++; j--; }
        }
        if (k <= j) hi = j; else if (k >= i) lo = i; else break;
    }
    return a[k];
}
static float *cellMedian(const float *p, int w, int h, int gw, int gh) {
    float *o = malloc(sizeof(float) * gw * gh), buf[256];
    for (int gy = 0; gy < gh; gy++) for (int gx = 0; gx < gw; gx++) {
        int n = 0, x1 = mini(w, gx * CELL + CELL), y1 = mini(h, gy * CELL + CELL);
        for (int y = gy * CELL; y < y1; y += 2) for (int x = gx * CELL + ((y >> 1) & 1); x < x1; x += 2) buf[n++] = p[y * w + x];
        o[gy * gw + gx] = n ? median(buf, n) : 0;
    }
    return o;
}
static float *spreadCells(const float *c, int gw, int gh, int r, int step) {
    float *o = malloc(sizeof(float) * gw * gh), buf[256];
    for (int y = 0; y < gh; y++) for (int x = 0; x < gw; x++) {
        int n = 0;
        for (int j = -r; j <= r; j += step) for (int i = -r; i <= r; i += step) {
            int u = x + i, v = y + j;
            if (u >= 0 && v >= 0 && u < gw && v < gh) buf[n++] = c[v * gw + u];
        }
        o[y * gw + x] = median(buf, n);
    }
    return o;
}
static float *lift(const float *c, int w, int h, int gw, int gh) { // билинейно до размера кадра
    float *o = malloc(sizeof(float) * w * h);
    for (int y = 0, i = 0; y < h; y++) {
        float fy = fminf(gh - 1, fmaxf(0, (y + .5f) / CELL - .5f)); int y0 = (int)fy, y1 = mini(gh - 1, y0 + 1); float ty = fy - y0;
        for (int x = 0; x < w; x++, i++) {
            float fx = fminf(gw - 1, fmaxf(0, (x + .5f) / CELL - .5f)); int x0 = (int)fx, x1 = mini(gw - 1, x0 + 1); float tx = fx - x0;
            float a = c[y0 * gw + x0], b = c[y0 * gw + x1], d = c[y1 * gw + x0], e = c[y1 * gw + x1];
            o[i] = (a + (b - a) * tx) * (1 - ty) + (d + (e - d) * tx) * ty;
        }
    }
    return o;
}
static float *spreadLift(const float *cells, int w, int h, int gw, int gh, int r, int step) {
    float *s = spreadCells(cells, gw, gh, r, step), *o = lift(s, w, h, gw, gh);
    free(s);
    return o;
}
static float *blurPlane(float *p, int w, int h) { // забирает p
    float *o = malloc(sizeof(float) * w * h);
    memcpy(o, p, sizeof(float) * w * h);
    for (int y = 1; y < h - 1; y++) for (int x = 1; x < w - 1; x++) {
        int i = y * w + x;
        o[i] = p[i] * .28f + (p[i - 1] + p[i + 1] + p[i - w] + p[i + w]) * .12f + (p[i - w - 1] + p[i - w + 1] + p[i + w - 1] + p[i + w + 1]) * .06f;
    }
    free(p);
    return o;
}
static uint8_t *closeR(uint8_t *m, int w, int h, int r) { // расширить r раз, сжать r раз; забирает m
    uint8_t *d = m;
    for (int p = 0; p < 2 * r; p++) {
        uint8_t *o = calloc(w * h, 1);
        bool diag = (p % r) & 1;
        for (int y = 1; y < h - 1; y++) for (int x = 1, i = y * w + 1; x < w - 1; x++, i++) {
            if (p < r) {
                o[i] = d[i] | d[i - 1] | d[i + 1] | d[i - w] | d[i + w];
                if (diag) o[i] |= d[i - w - 1] | d[i - w + 1] | d[i + w - 1] | d[i + w + 1];
            } else {
                uint8_t v = d[i] & d[i - 1] & d[i + 1] & d[i - w] & d[i + w];
                if (diag) v &= d[i - w - 1] & d[i - w + 1] & d[i + w - 1] & d[i + w + 1];
                o[i] = m[i] | v;
            }
        }
        if (d != m) free(d);
        d = o;
    }
    free(m);
    return d;
}

// MARK: пятна

static void freeBlob(Blob *b) { free(b->pts); free(b->mask); free(b->sil); }

static void addBlob(Blobs *out, const int *pts, int n, int w, int h, float s) {
    int x0 = w, x1 = 0, y0 = h, y1 = 0;
    for (int k = 0; k < n; k++) {
        int x = pts[k] % w, y = pts[k] / w;
        x0 = mini(x0, x); x1 = maxi(x1, x); y0 = mini(y0, y); y1 = maxi(y1, y);
    }
    if (n < 28 || n > w * h * .2 || x0 < 3 || y0 < 3 || x1 > w - 4 || y1 > h - 4) return;
    if (out->n == out->cap) { out->cap = out->cap ? out->cap * 2 : 128; out->b = realloc(out->b, sizeof(Blob) * out->cap); }
    Blob b; memset(&b, 0, sizeof b);
    b.pts = malloc(sizeof(int) * n); memcpy(b.pts, pts, sizeof(int) * n);
    b.n = n; b.x0 = x0; b.y0 = y0; b.bw = x1 - x0 + 1; b.bh = y1 - y0 + 1; b.s = s;
    out->b[out->n++] = b;
}
static int rootOf(int *up, int i) { while (up[i] != i) { up[i] = up[up[i]]; i = up[i]; } return i; }
// Области темнее (или светлее) окружения, площадь которых почти не меняется при сдвиге порога.
// Находит предмет там, где фон пёстрый и сравнивать с его медианой бесполезно: на ладони, на ткани.
// p — канал 0…255 вдвое меньше кадра W×H.
static void levelBlobs(Blobs *out, const uint8_t *p, int W, int H) {
    enum { STEP = 6, LEAST = 10 };
    int w = W / 2, h = H / 2, N = w * h, *order = malloc(sizeof(int) * N), *up = malloc(sizeof(int) * N), *area = malloc(sizeof(int) * N);
    int *last = malloc(sizeof(int) * N), *done = malloc(sizeof(int) * N), *live = malloc(sizeof(int) * N);
    int *st = malloc(sizeof(int) * N), *pts = malloc(sizeof(int) * N * 4);
    uint8_t *v = malloc(N), *seen = calloc(N, 1);
    const int nb[4] = { -1, 1, -w, w };
    for (int light = 0; light < 2; light++) {
        int start[257] = { 0 }, at[256], lives = 0;
        for (int i = 0; i < N; i++) { v[i] = light ? 255 - p[i] : p[i]; start[v[i] + 1]++; up[i] = -1; }
        for (int g = 0; g < 256; g++) start[g + 1] += start[g];
        memcpy(at, start, sizeof at);
        for (int i = 0; i < N; i++) order[at[v[i]]++] = i;
        for (int t = STEP - 1, k = 0; t < 256; t += STEP) { // порог растёт, области растут и сливаются
            for (int to = start[t + 1]; k < to; k++) {
                int i = order[k], x = i % w, r = i;
                up[i] = i; area[i] = 1; last[i] = done[i] = 0;
                for (int j = 0; j < 4; j++) {
                    int q = i + nb[j];
                    if (q < 0 || q >= N || (j == 0 && !x) || (j == 1 && x == w - 1) || up[q] < 0) continue;
                    q = rootOf(up, q);
                    if (q == r) continue;
                    if (area[q] > area[r]) { int c = q; q = r; r = c; }
                    up[q] = r;
                    if (area[r] < LEAST && area[r] + area[q] >= LEAST) live[lives++] = r;
                    area[r] += area[q];
                }
            }
            int kept = 0;
            for (int l = 0; l < lives; l++) {
                int r = live[l], a = area[r];
                if (up[r] != r) continue;
                live[kept++] = r;
                if (a < N * .1 && last[r] && a < last[r] * 1.25 && a > done[r] * 1.25) {
                    int n = 0, top = 0;
                    done[r] = a; st[top++] = r; seen[r] = 1;
                    while (top) {
                        int i = st[--top], x = i % w, f = i / w * 2 * W + x * 2;
                        pts[n++] = f; pts[n++] = f + 1; pts[n++] = f + W; pts[n++] = f + W + 1;
                        for (int j = 0; j < 4; j++) {
                            int q = i + nb[j];
                            if (q < 0 || q >= N || (j == 0 && !x) || (j == 1 && x == w - 1) || seen[q] || v[q] > t) continue;
                            seen[q] = 1; st[top++] = q;
                        }
                    }
                    for (int i = 0; i < n; i += 4) seen[pts[i] / W / 2 * w + pts[i] % W / 2] = 0;
                    addBlob(out, pts, n, W, H, 0);
                }
                last[r] = a;
            }
            lives = kept;
        }
    }
    free(order); free(up); free(area); free(last); free(done); free(live); free(st); free(pts); free(v); free(seen);
}
static uint8_t *halfBytes(const float *p, int w, int h, float k) { // канал вдвое меньше, ноль — 128
    int sw = w / 2, sh = h / 2; uint8_t *o = malloc(sw * sh);
    for (int y = 0; y < sh; y++) for (int x = 0; x < sw; x++) {
        const float *q = p + 2 * y * w + 2 * x;
        float v = (q[0] + q[1] + q[w] + q[w + 1]) / 4 * k + 128;
        o[y * sw + x] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
    return o;
}

static Blobs findBlobs(const uint8_t *px, int w, int h, float sens) {
    int N = w * h, gw = (w + CELL - 1) / CELL, gh = (h + CELL - 1) / CELL;
    float *P[3], *cells[3];
    for (int k = 0; k < 3; k++) P[k] = malloc(sizeof(float) * N);
    for (int i = 0; i < N; i++) {
        float r = px[i * 4], g = px[i * 4 + 1], b = px[i * 4 + 2];
        P[0][i] = (r + 2 * g + b) / 4; P[1][i] = r - g; P[2][i] = (r + g) / 2 - b;
    }
    for (int k = 0; k < 3; k++) { P[k] = blurPlane(P[k], w, h); cells[k] = cellMedian(P[k], w, h, gw, gh); }
    Blobs out = { NULL, 0, 0, { P[0], P[1], P[2] } };
    float *D = malloc(sizeof(float) * N);
    int *st = malloc(sizeof(int) * N), *pts = malloc(sizeof(int) * N);
    // {порог, радиус}: > 0 склеивает части, разрезанные бликом; < 0 отрезает тонкие линии (швы плитки)
    static const float PASS[5][2] = { { 1, 1 }, { 1.7f, 1 }, { 2.9f, 1 }, { 1.3f, 4 }, { 1.2f, -3 } };
    for (int scale = 0; scale < 2; scale++) {
        int r = scale ? 6 : 2, step = scale ? 2 : 1;
        float *bg[3];
        for (int k = 0; k < 3; k++) bg[k] = spreadLift(cells[k], w, h, gw, gh, r, step);
        for (int i = 0; i < N; i++) {
            float x = P[0][i] - bg[0][i], y = P[1][i] - bg[1][i], z = P[2][i] - bg[2][i];
            D[i] = sqrtf(x * x + 1.5f * (y * y + z * z));
        }
        float *dc = cellMedian(D, w, h, gw, gh), *noise = spreadLift(dc, w, h, gw, gh, 3, 1);
        for (int i = 0; i < N; i++) D[i] /= (7 + 2.4f * noise[i]) * sens;
        free(dc); free(noise);
        for (int k = 0; k < 3; k++) free(bg[k]);
        for (int pass = 0; pass < (scale ? 5 : 3); pass++) {
            float t = PASS[pass][0]; int cr = (int)PASS[pass][1];
            uint8_t *m = malloc(N);
            for (int i = 0; i < N; i++) m[i] = D[i] > t;
            m = closeR(m, w, h, cr > 0 ? cr : 1);
            if (cr < 0) {
                for (int i = 0; i < N; i++) m[i] ^= 1;
                m = closeR(m, w, h, -cr);
                for (int i = 0; i < N; i++) m[i] ^= 1;
            }
            const int nb[8] = { -1, 1, -w, w, -w - 1, -w + 1, w - 1, w + 1 };
            for (int s = 0; s < N; s++) if (m[s] == 1) {
                int n = 0, top = 0; double sum = 0;
                m[s] = 2; st[top++] = s;
                while (top) {
                    int i = st[--top], x = i % w, y = i / w;
                    pts[n++] = i; sum += D[i];
                    if (x > 0 && x < w - 1 && y > 0 && y < h - 1) for (int k = 0; k < 8; k++) if (m[i + nb[k]] == 1) { m[i + nb[k]] = 2; st[top++] = i + nb[k]; }
                }
                addBlob(&out, pts, n, w, h, (float)(sum / n));
            }
            free(m);
        }
    }
    for (int k = 0; k < 3; k++) free(cells[k]);
    // Цвет сам по себе и делённый на яркость: во втором тень на ладони не сливается с чёрным предметом
    for (int k = 1; k < 3; k++) for (int even = 0; even < 2; even++) {
        if (even) for (int i = 0; i < N; i++) D[i] = P[k][i] / (P[0][i] + 40);
        uint8_t *half = halfBytes(even ? D : P[k], w, h, even ? 180 : 2);
        levelBlobs(&out, half, w, h);
        free(half);
    }
    free(D); free(st); free(pts);
    return out;
}
static void freeBlobs(Blobs *a) {
    for (int i = 0; i < a->n; i++) freeBlob(&a->b[i]);
    free(a->b);
    for (int k = 0; k < 3; k++) free(a->P[k]);
}
// Сравнивает цвет по обе стороны контура: у предмета граница видна почти везде, у случайного пятна — местами
static void measureEdge(Blob *b, float *const *P, int w, int h, float sens) {
    enum { SEEN = 11 };
    const uint8_t *s = b->sil; int bw = b->bw, bh = b->bh, all = 0, good = 0; double sum = 0;
    for (int y = 0, i = 0; y < bh; y++) for (int x = 0; x < bw; x++, i++) {
        if (!s[i] || (x && y && x < bw - 1 && y < bh - 1 && s[i - 1] && s[i + 1] && s[i - bw] && s[i + bw])) continue;
        float nx = 0, ny = 0; // наружу
        for (int j = -2; j <= 2; j++) for (int k = -2; k <= 2; k++) {
            int u = x + k, v = y + j;
            if (u < 0 || v < 0 || u >= bw || v >= bh || !s[v * bw + u]) { nx += k; ny += j; }
        }
        float l = sqrtf(nx * nx + ny * ny), k = l > 0 ? 2.5f / l : 0; nx *= k; ny *= k;
        int ax = b->x0 + x, ay = b->y0 + y;
        int ix = maxi(0, mini(w - 1, (int)floorf(ax - nx * .6f + .5f))), iy = maxi(0, mini(h - 1, (int)floorf(ay - ny * .6f + .5f)));
        int ox = maxi(0, mini(w - 1, (int)floorf(ax + nx + .5f))), oy = maxi(0, mini(h - 1, (int)floorf(ay + ny + .5f)));
        float d[3];
        for (int j = 0; j < 3; j++) d[j] = P[j][iy * w + ix] - P[j][oy * w + ox];
        float e = sqrtf(d[0] * d[0] + 1.5f * (d[1] * d[1] + d[2] * d[2]));
        all++; good += e > SEEN; sum += e;
    }
    b->edge = all ? (float)good / all : 0; b->step = all ? (float)(sum / all) : 0;
    if (b->s <= 0) b->s = b->step / (SEEN * sens);
}
static void describe(Blob *b, const uint8_t *px, int w) {
    double c[3] = { 0, 0, 0 };
    b->mask = calloc(b->bw * b->bh, 1);
    for (int k = 0; k < b->n; k++) {
        int i = b->pts[k];
        b->mask[(i / w - b->y0) * b->bw + i % w - b->x0] = 1;
        for (int j = 0; j < 3; j++) c[j] += px[i * 4 + j];
    }
    for (int j = 0; j < 3; j++) b->rgb[j] = (float)(c[j] / b->n);
    b->sil = fillHoles(b->mask, b->bw, b->bh, &b->holes);
    b->m = moments(b->sil, b->bw, b->bh);
    b->ax = axes(b->m.a, b->m.b, b->m.c);
}

// MARK: сходство

static double hueFit(double H, double s, double target, double tol) {
    double d = fabs(H - target); if (360 - d < d) d = 360 - d;
    return clamp01(1.6 - d / tol) * clamp01(s * 4);
}
static double colourFit(const float *c, fc_colour want, const float *ref) {
    if (want == FC_ANY) return 1;
    if (want == FC_SAMPLE) {
        if (!ref) return 1;
        double l = (c[0] + c[1] + c[2] - ref[0] - ref[1] - ref[2]) / 3, p = c[0] - c[1] - ref[0] + ref[1], q = c[1] - c[2] - ref[1] + ref[2];
        return clamp01(1.25 - sqrt(l * l * .36 + p * p + q * q) / 70);
    }
    double mx = fmax(c[0], fmax(c[1], c[2])), mn = fmin(c[0], fmin(c[1], c[2])), v = mx / 255, s = mx > 0 ? (mx - mn) / mx : 0, d = mx > mn ? mx - mn : 1;
    double H = mx == c[0] ? fmod((c[1] - c[2]) / d + 6, 6) : mx == c[1] ? (c[2] - c[0]) / d + 2 : (c[0] - c[1]) / d + 4;
    H *= 60;
    switch (want) {
        case FC_STEEL: return clamp01(1.7 - s * 3.2) * clamp01(v * 3.5);
        case FC_BLACK: return clamp01(2.2 - v * 4);
        case FC_WHITE: return clamp01((v - .45) * 3) * clamp01(1.6 - s * 3.5);
        case FC_GOLD: return hueFit(H, s, 42, 20);
        case FC_COPPER: return hueFit(H, s, 18, 14);
        case FC_RED: return hueFit(H, s, 355, 18);
        case FC_GREEN: return hueFit(H, s, 125, 40);
        case FC_BLUE: return hueFit(H, s, 220, 30);
        default: return 1;
    }
}
static float scoreBlob(const Blob *b, const fc_engine *e, fc_colour colour, const float *ref) {
    double rim = clamp01((b->edge - .4) / .4);
    if (rim <= 0) return 0;
    double r = b->ax.rms, C = cos(b->ax.ang) * r, S = sin(b->ax.ang) * r, best = 0;
    float ga[GG], gr[GG]; bool ha = false, hr = false;
    for (int i = 0; i < e->n; i++) {
        const Template *t = &e->t[i];
        double hf = t->holes > .04 ? .72 + .28 * clamp01(b->holes / t->holes * 1.4) : 1 - .35 * clamp01((b->holes - .05) * 7);
        for (int k = 0; k < t->n; k++) {
            const Variant *v = &t->v[k];
            if (fabs(log(v->e / b->ax.e)) > .5) continue;
            if (v->align && !ha) { sampleGrid(b->sil, b->bw, b->bh, b->m.cx, b->m.cy, C, -S, S, C, ga); ha = true; }
            if (!v->align && !hr) { sampleGrid(b->sil, b->bw, b->bh, b->m.cx, b->m.cy, r, 0, 0, r, gr); hr = true; }
            double q = pow(clamp01((iou(v->align ? ga : gr, v->g) - .45) / .5), 1.6) * hf;
            if (q > best) best = q;
        }
    }
    return (float)(best * (.7 + .3 * clamp01((b->s - 1) / 2.2)) * (.35 + .65 * colourFit(b->rgb, colour, ref)) * rim);
}
static int byContrast(const void *p, const void *q) {
    const Blob *a = p, *b = q; double x = a->s * sqrt(a->n) * a->edge, y = b->s * sqrt(b->n) * b->edge;
    return x > y ? -1 : x < y;
}
static int byScore(const void *p, const void *q) {
    float x = ((const Blob *)p)->score, y = ((const Blob *)q)->score;
    return x > y ? -1 : x < y;
}

int fc_detect(fc_engine *e, const uint8_t *rgba, int w, int h, float sens, fc_colour colour, const float *ref, fc_found *found, float *line) {
    if (!e || !e->n || w < 32 || h < 32) return 0;
    Blobs all = findBlobs(rgba, w, h, sens);
    for (int i = 0; i < all.n; i++) { describe(&all.b[i], rgba, w); measureEdge(&all.b[i], all.P, w, h, sens); }
    if (all.n) qsort(all.b, all.n, sizeof(Blob), byContrast);
    int n = mini(all.n, MAX_BLOBS), kept = 0, lines = 0, keep[FC_MAX_FOUND];
    for (int i = 0; i < n; i++) all.b[i].score = scoreBlob(&all.b[i], e, colour, ref);
    if (n) qsort(all.b, n, sizeof(Blob), byScore);
    for (int i = 0; i < n && kept < FC_MAX_FOUND; i++) {
        const Blob *b = &all.b[i];
        if (b->score < .25f) break;
        double cx = b->x0 + b->bw / 2.0, cy = b->y0 + b->bh / 2.0;
        bool dup = false;
        for (int k = 0; k < kept && !dup; k++) {
            const Blob *o = &all.b[keep[k]];
            dup = fabs(cx - o->x0 - o->bw / 2.0) < (o->bw + b->bw) * .3 && fabs(cy - o->y0 - o->bh / 2.0) < (o->bh + b->bh) * .3;
        }
        if (dup) continue;
        fc_found *f = &found[kept];
        f->x = (float)(cx / w); f->y = (float)(cy / h); f->w = (float)b->bw / w; f->h = (float)b->bh / h; f->score = b->score;
        f->lineStart = lines; f->lineCount = 0;
        for (int y = 0; y < b->bh; y++) for (int x = 0; x < b->bw && f->lineCount < FC_MAX_LINE; x++) {
            int k = y * b->bw + x; const uint8_t *s = b->sil;
            if (s[k] && (!x || !y || x == b->bw - 1 || y == b->bh - 1 || !s[k - 1] || !s[k + 1] || !s[k - b->bw] || !s[k + b->bw])) {
                line[lines * 2] = (b->x0 + x + .5f) / w; line[lines * 2 + 1] = (b->y0 + y + .5f) / h;
                lines++; f->lineCount++;
            }
        }
        keep[kept++] = i;
    }
    freeBlobs(&all);
    return kept;
}

uint8_t *fc_pick(const uint8_t *rgba, int w, int h, float x, float y, int *maskW, int *maskH, float *rgb) {
    if (w < 32 || h < 32) return NULL;
    Blobs all = findBlobs(rgba, w, h, 1);
    int best = -1; double bv = 0;
    for (int i = 0; i < all.n; i++) {
        Blob *b = &all.b[i];
        double dx = fmax(fmax(b->x0 - x, 0), x - b->x0 - b->bw), dy = fmax(fmax(b->y0 - y, 0), y - b->y0 - b->bh), d = sqrt(dx * dx + dy * dy);
        if (d > 14) continue;
        describe(b, rgba, w); measureEdge(b, all.P, w, h, 1);
        int tx = (int)x - b->x0, ty = (int)y - b->y0;
        bool on = tx >= 0 && ty >= 0 && tx < b->bw && ty < b->bh && b->sil[ty * b->bw + tx];
        // Чёткая граница важнее размера: иначе вместо предмета на ладони выигрывает вся ладонь
        double v = fmin(b->step, 80) * pow(b->edge, 3) * pow(b->n, .3) * (on ? 1 : .35) / (1 + d / 5);
        if (v > bv) { bv = v; best = i; }
    }
    uint8_t *out = NULL;
    if (best >= 0) {
        Blob *b = &all.b[best];
        out = b->mask; b->mask = NULL;
        *maskW = b->bw; *maskH = b->bh; memcpy(rgb, b->rgb, sizeof(float) * 3);
    }
    freeBlobs(&all);
    return out;
}
void fc_free(void *p) { free(p); }

// MARK: растр

void fc_crop_bgra(const uint8_t *src, int stride, int sx, int sy, int sw, int sh, uint8_t *dst, int dw, int dh) {
    for (int y = 0; y < dh; y++) {
        int y0 = sy + (int)((int64_t)y * sh / dh), y1 = maxi(y0 + 1, sy + (int)((int64_t)(y + 1) * sh / dh));
        for (int x = 0; x < dw; x++) {
            int x0 = sx + (int)((int64_t)x * sw / dw), x1 = maxi(x0 + 1, sx + (int)((int64_t)(x + 1) * sw / dw));
            unsigned r = 0, g = 0, b = 0, n = (unsigned)((x1 - x0) * (y1 - y0));
            for (int v = y0; v < y1; v++) for (int u = x0; u < x1; u++) { const uint8_t *p = src + (size_t)v * stride + u * 4; b += p[0]; g += p[1]; r += p[2]; }
            uint8_t *o = dst + ((size_t)y * dw + x) * 4;
            o[0] = (uint8_t)(r / n); o[1] = (uint8_t)(g / n); o[2] = (uint8_t)(b / n); o[3] = 255;
        }
    }
}
void fc_fill_polygons(const float *pts, const int *counts, int polygons, uint8_t *mask, int n) {
    memset(mask, 0, n * n);
    for (int y = 0; y < n; y++) {
        float cy = y + .5f; const float *p = pts;
        for (int k = 0; k < polygons; p += counts[k] * 2, k++) for (int i = 0, j = counts[k] - 1; i < counts[k]; j = i++) {
            float ax = p[j * 2], ay = p[j * 2 + 1], bx = p[i * 2], by = p[i * 2 + 1];
            if ((ay > cy) == (by > cy)) continue;
            int x = maxi(0, (int)ceilf(ax + (cy - ay) * (bx - ax) / (by - ay) - .5f));
            for (; x < n; x++) mask[y * n + x] ^= 1; // всё правее пересечения меняет чётность
        }
    }
}
static void stamp(uint8_t *m, int n, float ax, float ay, float bx, float by, float r) {
    float dx = bx - ax, dy = by - ay, l = dx * dx + dy * dy;
    int x0 = maxi(0, (int)(fminf(ax, bx) - r - 1)), x1 = mini(n - 1, (int)(fmaxf(ax, bx) + r + 1));
    int y0 = maxi(0, (int)(fminf(ay, by) - r - 1)), y1 = mini(n - 1, (int)(fmaxf(ay, by) + r + 1));
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
        float px = x + .5f - ax, py = y + .5f - ay, t = l > 0 ? (float)clamp01((px * dx + py * dy) / l) : 0;
        float ex = px - t * dx, ey = py - t * dy;
        if (ex * ex + ey * ey <= r * r) m[y * n + x] = 1;
    }
}
void fc_drawn_mask(const float *pts, const int *counts, int strokes, uint8_t *mask, int n) {
    int N = n * n;
    float r = n * .0175f;
    memset(mask, 0, N);
    for (int k = 0; k < strokes; k++) {
        int c = counts[k]; float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
        if (c < 1) continue;
        for (int i = 0; i < c; i++) {
            float x = pts[i * 2], y = pts[i * 2 + 1];
            x0 = fminf(x0, x); x1 = fmaxf(x1, x); y0 = fminf(y0, y); y1 = fmaxf(y1, y);
            int p = i ? i - 1 : 0;
            stamp(mask, n, pts[p * 2] * n, pts[p * 2 + 1] * n, x * n, y * n, r);
        }
        const float *a = pts, *b = pts + (c - 1) * 2;
        if (c >= 8 && hypotf(a[0] - b[0], a[1] - b[1]) < .25f * hypotf(x1 - x0, y1 - y0)) stamp(mask, n, a[0] * n, a[1] * n, b[0] * n, b[1] * n, r);
        pts += c * 2;
    }
    // Уровень области — через сколько линий до неё идти снаружи: 0 фон, 1 линия, 2 внутри, 3 линия, 4 отверстие…
    int *lev = malloc(sizeof(int) * N), *cur = malloc(sizeof(int) * N), *next = malloc(sizeof(int) * N), nc = 1, L = 0;
    for (int i = 0; i < N; i++) lev[i] = -1;
    cur[0] = 0; lev[0] = 0;
    while (nc) {
        int nn = 0, ink = L & 1;
        while (nc) {
            int i = cur[--nc], x = i % n, nb[4] = { x ? i - 1 : -1, x < n - 1 ? i + 1 : -1, i - n, i + n };
            for (int k = 0; k < 4; k++) {
                int j = nb[k];
                if (j < 0 || j >= N || lev[j] >= 0) continue;
                if (mask[j] == ink) { lev[j] = L; cur[nc++] = j; } else { lev[j] = L + 1; next[nn++] = j; }
            }
        }
        int *t = cur; cur = next; next = t; nc = nn; L++;
    }
    for (int i = 0; i < N; i++) mask[i] = lev[i] % 4 != 0;
    free(lev); free(cur); free(next);
}
