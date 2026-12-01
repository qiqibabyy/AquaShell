#include "launchpad_panel.h"

void as_launchpad_compute_grid(int viewport_w_px, int viewport_h_px, UINT dpi,
    int cfg_cols, int cfg_rows, int *out_cols, int *out_rows)
{
    int eff_dpi = (dpi > 0) ? (int)dpi : USER_DEFAULT_SCREEN_DPI;
    int log_w = (viewport_w_px * USER_DEFAULT_SCREEN_DPI) / eff_dpi;
    int log_h = (viewport_h_px * USER_DEFAULT_SCREEN_DPI) / eff_dpi;

    int max_cols = cfg_cols;
    int max_rows = cfg_rows;
    if (max_cols < 3) max_cols = 3;
    if (max_cols > 10) max_cols = 10;
    if (max_rows < 2) max_rows = 2;
    if (max_rows > 6) max_rows = 6;

    int avail_h = log_h - 16;
    if (avail_h < 128) avail_h = 128;
    int rows = avail_h / 128;
    if (rows < 1) rows = 1;
    if (rows > max_rows) rows = max_rows;

    int avail_w = log_w - 160;
    if (avail_w < 336) avail_w = 336;
    int cols = avail_w / 112;
    if (cols < 3) cols = 3;
    if (cols > max_cols) cols = max_cols;

    if (out_cols) *out_cols = cols;
    if (out_rows) *out_rows = rows;
}

int as_launchpad_page_count(int app_count, int cols, int rows)
{
    int per_page = cols * rows;
    if (per_page < 1) per_page = 1;
    if (app_count <= 0) return 1;
    return (app_count + per_page - 1) / per_page;
}
