/* host_chart.c - line chart widget.  See host_chart.h. */
#include "host_chart.h"
#include <stdio.h>
#include <stdlib.h>

#define MARKER_EVERY 5

/* One bit per logical px along the line, repeating. */
static const uint16_t g_dash[5] = { 0xFFFF, 0xF0F0, 0xCCCC, 0xFF18, 0xFFF0 };

HwColor hw_chart_color(int style)
{
    return (HwColor)(HW_COL_SERIES_1 + (style < 0 ? 0 : style) % 8);
}

static int at_least_1(int v) { return v > 1 ? v : 1; }

HwRect hw_chart_plot(const HwChart *c)
{
    /* Room for 3-digit tick labels, end labels, the title and the x labels. */
    HwRect r = c->rect;
    r.x += 30;
    r.w = at_least_1(r.w - 30 - 38);
    r.y += 14;
    r.h = at_least_1(r.h - 14 - 14);
    return r;
}

int hw_chart_x(const HwChart *c, int point)
{
    HwRect p = hw_chart_plot(c);
    return c->points < 2 ? p.x : p.x + point * (p.w - 1) / (c->points - 1);
}

int hw_chart_y(const HwChart *c, int value)
{
    HwRect p = hw_chart_plot(c);
    if (value > c->y_max) value = c->y_max;
    if (value < 0) value = 0;
    return p.y + p.h - 1 - (c->y_max > 0 ? value * (p.h - 1) / c->y_max : 0);
}

int hw_chart_hit(const HwChart *c, int x, int y)
{
    HwRect p = hw_chart_plot(c);
    if (!hw_rect_contains(&p, x, y) || c->first >= c->points) return -1;
    int best = c->first;
    for (int i = c->first + 1; i < c->points; i++)
        if (abs(hw_chart_x(c, i) - x) < abs(hw_chart_x(c, best) - x)) best = i;
    return best;
}

static void dot(HwCtx *ctx, int x, int y, int w, int h, uint32_t col)
{
    HwRect r = { x, y, w, h };
    hw_fill(ctx, r, col);
}

/* Bresenham; *phase carries the dash pattern from one segment to the next. */
static void line(HwCtx *ctx, int x0, int y0, int x1, int y1, int thick,
                 uint16_t dash, unsigned *phase, uint32_t col)
{
    int dx = abs(x1 - x0), dy = -abs(y1 - y0);
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (;;) {
        if (dash >> (15 - (*phase)++ % 16) & 1)
            dot(ctx, x0, y0, thick, thick, col);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}

static void marker(HwCtx *ctx, int x, int y, int style, uint32_t col)
{
    static const uint8_t shape[4][5] = {
        { 0x1F, 0x1F, 0x1F, 0x1F, 0x1F },   /* square */
        { 0x04, 0x0E, 0x1F, 0x0E, 0x04 },   /* diamond */
        { 0x11, 0x0A, 0x04, 0x0A, 0x11 },   /* cross */
        { 0x04, 0x04, 0x0E, 0x0E, 0x1F },   /* triangle */
    };
    const uint8_t *s = shape[style % 4];
    for (int j = 0; j < 5; j++)
        for (int i = 0; i < 5; i++)
            if (s[j] >> (4 - i) & 1) dot(ctx, x - 2 + i, y - 2 + j, 1, 1, col);
}

void hw_chart_key(HwCtx *ctx, HwRect r, int style)
{
    unsigned phase = 0;
    int y = r.y + r.h / 2;
    uint32_t col = hw_color(ctx, hw_chart_color(style));
    if (r.w < 1) return;
    line(ctx, r.x, y, r.x + r.w - 1, y, 1, g_dash[style % 5], &phase, col);
    marker(ctx, r.x + r.w / 2, y, style, col);
}

static void draw_series(HwCtx *ctx, const HwChart *c, int s)
{
    const HwChartSeries *in = &c->series[s];
    uint32_t col = hw_color(ctx, hw_chart_color(in->style));
    unsigned phase = 0;
    int last = c->points - 1;
    for (int i = c->first; i < c->points; i++) {
        int x = hw_chart_x(c, i), y = hw_chart_y(c, in->y[i]);
        if (i < last)
            line(ctx, x, y, hw_chart_x(c, i + 1), hw_chart_y(c, in->y[i + 1]),
                 s == c->focus ? 2 : 1, g_dash[in->style % 5], &phase, col);
        if (i == last || i == c->cursor ||
            i % MARKER_EVERY == in->style % MARKER_EVERY)
            marker(ctx, x, y, in->style, col);
    }
}

/* Labels sit beside the newest sample, moved apart where lines end close
 * together. */
static void draw_end_labels(HwCtx *ctx, const HwChart *c, HwRect plot)
{
    int order[HW_CHART_SERIES_MAX], y[HW_CHART_SERIES_MAX], n = 0;
    for (int s = 0; s < c->series_n && n < HW_CHART_SERIES_MAX; s++) {
        int at = hw_chart_y(c, c->series[s].y[c->points - 1]) - 4, k = n++;
        for (; k > 0 && y[k - 1] > at; k--) {
            y[k] = y[k - 1];
            order[k] = order[k - 1];
        }
        y[k] = at;
        order[k] = s;
    }
    for (int k = 1; k < n; k++)
        if (y[k] < y[k - 1] + 8) y[k] = y[k - 1] + 8;
    for (int k = n - 1; k >= 0; k--) {
        int limit = k == n - 1 ? plot.y + plot.h - 8 : y[k + 1] - 8;
        if (y[k] > limit) y[k] = limit;
    }
    for (int k = 0; k < n; k++) {
        const HwChartSeries *s = &c->series[order[k]];
        hw_text(ctx, plot.x + plot.w + 5, y[k], HW_FONT_8, s->label, 4,
                hw_color(ctx, order[k] == c->focus ? HW_COL_TITLE
                                                   : hw_chart_color(s->style)));
    }
}

void hw_chart_draw(HwCtx *ctx, const HwChart *c)
{
    /* Its axis numbers mean nothing when read out; the list beside it does. */
    const HwSay *say = ctx->say;
    ctx->say = NULL;
    HwRect p = hw_chart_plot(c);
    uint32_t muted = hw_color(ctx, HW_COL_TEXT_MUTED);
    hw_clip_push(ctx, c->rect);
    hw_text(ctx, c->rect.x, c->rect.y, HW_FONT_8, c->y_title,
            c->rect.w / HW_FONT_W, muted);
    for (int i = 0; i < c->tick_n; i++) {
        char num[12];
        int y = hw_chart_y(c, c->ticks[i]);
        int len = snprintf(num, sizeof num, "%d", c->ticks[i]);
        dot(ctx, p.x, y, p.w, 1, hw_color(ctx, HW_COL_CHART_GRID));
        hw_text(ctx, p.x - 4 - len * HW_FONT_W, y - 4, HW_FONT_8, num, -1, muted);
    }
    dot(ctx, p.x - 1, p.y, 1, p.h, muted);
    dot(ctx, p.x - 1, p.y + p.h, p.w + 1, 1, muted);
    int right = hw_text_cols(c->x_right);
    int left_cols = p.w / HW_FONT_W - right - 1;
    if (left_cols > 0)
        hw_text(ctx, p.x, p.y + p.h + 4, HW_FONT_8, c->x_left, left_cols, muted);
    hw_text(ctx, p.x + p.w - right * HW_FONT_W, p.y + p.h + 4, HW_FONT_8,
            c->x_right, -1, muted);
    if (c->first < c->points) {
        if (c->cursor >= c->first && c->cursor < c->points)
            dot(ctx, hw_chart_x(c, c->cursor), p.y, 1, p.h,
                hw_color(ctx, HW_COL_TEXT));
        for (int s = 0; s < c->series_n; s++)
            if (s != c->focus) draw_series(ctx, c, s);
        if (c->focus >= 0 && c->focus < c->series_n)
            draw_series(ctx, c, c->focus);
        draw_end_labels(ctx, c, p);
    }
    hw_clip_pop(ctx);
    ctx->say = say;
}
