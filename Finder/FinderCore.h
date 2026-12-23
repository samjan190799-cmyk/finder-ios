// Ядро поиска: находит пятна, выбивающиеся из фона, и сравнивает их силуэты с искомой формой.
#ifndef FINDER_CORE_H
#define FINDER_CORE_H
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

#define FC_MAX_FOUND 8
#define FC_MAX_LINE 1500

typedef enum { FC_ANY = 0, FC_STEEL, FC_BLACK, FC_WHITE, FC_GOLD, FC_COPPER, FC_RED, FC_GREEN, FC_BLUE, FC_SAMPLE } fc_colour;

typedef struct {
    float x, y, w, h;   // центр и размер в долях кадра
    float score;        // сходство 0…1
    int32_t lineStart, lineCount; // точки контура в общем массиве (x, y в долях кадра)
} fc_found;

typedef struct fc_engine fc_engine;

fc_engine *fc_create(void);
void fc_destroy(fc_engine *e);

void fc_clear_templates(fc_engine *e);
// Маска: 1 — предмет, 0 — фон. false, если форма слишком мала.
bool fc_add_template(fc_engine *e, const uint8_t *mask, int w, int h);

// Кадр RGBA без отступов. line вмещает 2 * FC_MAX_FOUND * FC_MAX_LINE чисел. Возвращает число находок.
int fc_detect(fc_engine *e, const uint8_t *rgba, int w, int h, float sens,
              fc_colour colour, const float *sampleRGB, fc_found *found, float *line);

// Предмет в точке (x, y — пиксели). Маску размера maskW × maskH освобождает fc_free. NULL — ничего нет.
uint8_t *fc_pick(const uint8_t *rgba, int w, int h, float x, float y, int *maskW, int *maskH, float *rgb);
void fc_free(void *p);

// Вырезает прямоугольник из BGRA-кадра и уменьшает его до dw × dh RGBA с усреднением.
void fc_crop_bgra(const uint8_t *src, int stride, int sx, int sy, int sw, int sh, uint8_t *dst, int dw, int dh);

// Многоугольники (правило чёт-нечет): pts — пары x, y; counts — число точек в каждом.
void fc_fill_polygons(const float *pts, const int *counts, int polygons, uint8_t *mask, int n);

// Рисунок пальцем (координаты 0…1): замкнутые контуры закрашиваются, вложенные становятся отверстиями.
void fc_drawn_mask(const float *pts, const int *counts, int strokes, uint8_t *mask, int n);

#ifdef __cplusplus
}
#endif
#endif
