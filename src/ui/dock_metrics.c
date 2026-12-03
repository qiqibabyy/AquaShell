#include "dock_metrics.h"
#include <ctype.h>
#include <math.h>
#include <stddef.h>

static const char *const k_padding_names[] = { "compact", "standard", "roomy" };
static const char *const k_position_names[] = { "bottom", "left", "right" };

static int name_icmp(const char *a, const char *b)
{
    while (*a && *b) {
        int d = tolower((unsigned char)*a) - tolower((unsigned char)*b);
        if (d) return d;
        a++;
        b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

int as_dock_icon_size_normalize(int icon_size)
{
    if (icon_size < AS_DOCK_ICON_MIN) return AS_DOCK_ICON_MIN;
    if (icon_size > AS_DOCK_ICON_MAX) return AS_DOCK_ICON_MAX;
    return icon_size + (icon_size & 1);
}

double as_dock_mag_scale_normalize(double scale)
{
    if (!isfinite(scale)) return 1.8;
    if (scale < AS_DOCK_MAG_MIN) return AS_DOCK_MAG_MIN;
    if (scale > AS_DOCK_MAG_MAX) return AS_DOCK_MAG_MAX;
    return scale;
}

AsDockPadding as_dock_padding_from_name(const char *name)
{
    if (name) {
        for (int i = 0; i < 3; i++) {
            if (name_icmp(name, k_padding_names[i]) == 0) return (AsDockPadding)i;
        }
    }
    return AS_DOCK_PADDING_STANDARD;
}

const char *as_dock_padding_name(AsDockPadding padding)
{
    return (unsigned)padding <= AS_DOCK_PADDING_ROOMY ? k_padding_names[padding] : k_padding_names[1];
}

AsDockPosition as_dock_position_from_name(const char *name)
{
    if (name) {
        if (name_icmp(name, "left") == 0) return AS_DOCK_POS_LEFT;
        if (name_icmp(name, "right") == 0) return AS_DOCK_POS_RIGHT;
    }
    return AS_DOCK_POS_BOTTOM;
}

const char *as_dock_position_name(AsDockPosition position)
{
    if (position == AS_DOCK_POS_LEFT) return k_position_names[1];
    if (position == AS_DOCK_POS_RIGHT) return k_position_names[2];
    return k_position_names[0];
}

void as_dock_metrics(int icon_size, AsDockPadding padding, double mag_scale, AsDockMetrics *out)
{
    if (!out) return;
    int icon = as_dock_icon_size_normalize(icon_size);
    double mag = as_dock_mag_scale_normalize(mag_scale);
    if ((unsigned)padding > AS_DOCK_PADDING_ROOMY) padding = AS_DOCK_PADDING_STANDARD;

    out->pad = 6 + 4 * (int)padding;
    out->inset = out->pad - 2;
    out->plate_h = icon + 2 * out->pad;
    out->icon_floor = out->pad + 2;
    out->bottom_gap = 4;
    out->reserve = out->plate_h + out->bottom_gap;

    /* Peak icon = magnified size plus the 40% launch bounce; 40 dp holds the tooltip pill. */
    double peak = (double)icon * (mag + 0.4);
    int needed = out->bottom_gap + out->icon_floor + (int)ceil(peak) + 40;
    int legacy = icon >= 64 ? 216 : 168;
    out->window_h = needed > legacy ? needed : legacy;
}

int as_dock_window_depth(int icon_size, AsDockPadding padding, double mag_scale, AsDockPosition position)
{
    AsDockMetrics m;
    as_dock_metrics(icon_size, padding, mag_scale, &m);
    if (!as_dock_position_is_vertical(position)) return m.window_h;
    int icon = as_dock_icon_size_normalize(icon_size);
    double mag = as_dock_mag_scale_normalize(mag_scale);
    double peak = (double)icon * (mag + 0.4);
    /* Vertical Dock tooltips sit horizontally beside the magnified icon. */
    int needed = m.bottom_gap + m.icon_floor + (int)ceil(peak) + 260;
    return needed > m.window_h ? needed : m.window_h;
}
