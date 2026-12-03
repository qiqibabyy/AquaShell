#ifndef AQUASHELL_UI_DOCK_METRICS_H
#define AQUASHELL_UI_DOCK_METRICS_H

typedef enum {
    AS_DOCK_PADDING_COMPACT = 0,
    AS_DOCK_PADDING_STANDARD,
    AS_DOCK_PADDING_ROOMY
} AsDockPadding;

typedef enum {
    AS_DOCK_POS_BOTTOM = 0,
    AS_DOCK_POS_LEFT = 1,
    AS_DOCK_POS_RIGHT = 2
} AsDockPosition;

enum {
    AS_DOCK_ICON_MIN = 32,
    AS_DOCK_ICON_MAX = 96
};

#define AS_DOCK_MAG_MIN 1.0
#define AS_DOCK_MAG_MAX 2.5

/* All values in dp; the plate sits bottom_gap above the screen edge. */
typedef struct {
    int pad;          /* vertical padding inside the plate: 6 / 10 / 14 */
    int inset;        /* horizontal padding before the first and after the last icon */
    int plate_h;      /* icon + 2 * pad */
    int icon_floor;   /* plate bottom to icon bottom */
    int bottom_gap;   /* screen bottom to plate bottom */
    int reserve;      /* AppBar height reserved at the bottom of the work area */
    int window_h;     /* Dock HWND height: magnified + bouncing icon and the tooltip above it */
} AsDockMetrics;

int as_dock_icon_size_normalize(int icon_size);          /* 32..96, even */
double as_dock_mag_scale_normalize(double scale);        /* 1.0..2.5; NaN -> 1.8 */
AsDockPadding as_dock_padding_from_name(const char *name); /* unknown -> standard */
const char *as_dock_padding_name(AsDockPadding padding);
AsDockPosition as_dock_position_from_name(const char *name); /* "left"/"right"; unknown -> bottom */
const char *as_dock_position_name(AsDockPosition position);
static inline int as_dock_position_is_vertical(AsDockPosition position)
{
    return position == AS_DOCK_POS_LEFT || position == AS_DOCK_POS_RIGHT;
}
void as_dock_metrics(int icon_size, AsDockPadding padding, double mag_scale, AsDockMetrics *out);
int as_dock_window_depth(int icon_size, AsDockPadding padding, double mag_scale, AsDockPosition position);

#endif
