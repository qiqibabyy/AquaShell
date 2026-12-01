#ifndef AQUASHELL_PANELS_SP_COLOR_PICKER_H
#define AQUASHELL_PANELS_SP_COLOR_PICKER_H

/* Colour popover: saturation/value square, hue bar, #RRGGBB field and the 8 most recent colours.
   Esc cancels (restores the colour it opened with); clicking outside confirms. */

#include "sp_internal.h"

enum { SP_PICK_NONE = 0, SP_PICK_LIVE = 1, SP_PICK_CONFIRM = 2, SP_PICK_CANCEL = 3 };

void sp_picker_open(SpState *st, int owner, int prev_sel, AsColor initial, float anchor_x, float anchor_y);
void sp_picker_close(SpState *st, BOOL confirm);
/* Hands a pending result to its owner once; returns SP_PICK_* */
int  sp_picker_take(SpState *st, int owner, AsColor *out_color, int *out_prev_sel);
void sp_picker_paint(SpState *st);
/* Mouse/keyboard routing while open; all return TRUE when the event was consumed */
BOOL sp_picker_mouse_down(SpState *st, POINT pt);
void sp_picker_mouse_move(SpState *st, POINT pt);
void sp_picker_mouse_up(SpState *st);
BOOL sp_picker_key(SpState *st, UINT vk);
BOOL sp_picker_char(SpState *st, wchar_t ch);
/* Sets the colour as if typed into the field and confirmed with Enter; FALSE (with the error shown) when invalid */
BOOL sp_picker_submit_hex(SpState *st, const wchar_t *text);

#endif
