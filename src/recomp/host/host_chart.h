/*
 * host_chart.h - line chart widget for host overlay pages (issue #52).
 *
 * Every series has its own color, dash pattern and marker, plus a label at the
 * end of its line, so color is never the only cue.  Coordinates are logical px,
 * as in host_widgets.h.  The chart plots exactly the values it is given.
 */
#ifndef LOVELOCK_HOST_CHART_H
#define LOVELOCK_HOST_CHART_H

#include "host_widgets.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HW_CHART_SERIES_MAX 16
#define HW_CHART_STYLES     40      /* distinct color and dash pairs */

typedef struct HwChartSeries {
    const char *label;          /* at the line's end; about 4 columns */
    const uint8_t *y;           /* HwChart.points values */
    int style;                  /* 0 .. HW_CHART_STYLES-1 */
} HwChartSeries;

typedef struct HwChart {
    HwRect rect;                /* everything, including axis text */
    int points;                 /* samples across the x axis, >= 2 */
    int first;                  /* first sample to plot; == points for none */
    int y_max;
    const int *ticks;           /* y values with a label and grid line */
    int tick_n;
    const char *y_title;        /* above the axis */
    const char *x_left, *x_right;   /* below the first and last sample */
    const HwChartSeries *series;
    int series_n;
    int focus;                  /* index of the emphasized series, or -1 */
    int cursor;                 /* sample with the hover line, or -1 */
} HwChart;

/* The area lines are drawn in. */
HwRect hw_chart_plot(const HwChart *c);
int hw_chart_x(const HwChart *c, int point);
int hw_chart_y(const HwChart *c, int value);
/* Nearest plotted sample when x,y is inside the plot, else -1. */
int hw_chart_hit(const HwChart *c, int x, int y);
void hw_chart_draw(HwCtx *ctx, const HwChart *c);

HwColor hw_chart_color(int style);
/* Line sample with its marker, for a legend row. */
void hw_chart_key(HwCtx *ctx, HwRect r, int style);

#ifdef __cplusplus
}
#endif

#endif /* LOVELOCK_HOST_CHART_H */
