#include "hotkeys.h"
#include "../core/log.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef MOD_NOREPEAT
#define MOD_NOREPEAT 0x4000
#endif

static BOOL g_spotlight_registered = FALSE;
static BOOL g_launchpad_registered = FALSE;
static BOOL g_notes_registered = FALSE;

static int ascii_icmp(const char *a, const char *b)
{
    if (!a || !b) return (a == b) ? 0 : (a ? 1 : -1);
    while (*a && *b) {
        int ca = tolower((unsigned char)*a++);
        int cb = tolower((unsigned char)*b++);
        if (ca != cb) return ca - cb;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static UINT parse_key_token(const char *tok)
{
    if (!tok || !tok[0]) return 0;
    size_t len = strlen(tok);

    if (len == 1) {
        unsigned char c = (unsigned char)tok[0];
        if (c >= 'a' && c <= 'z') return (UINT)('A' + (c - 'a'));
        if (c >= 'A' && c <= 'Z') return (UINT)c;
        if (c >= '0' && c <= '9') return (UINT)c;
        if (c == '`' || c == '~') return VK_OEM_3;
        if (c == '-') return VK_OEM_MINUS;
        if (c == '=') return VK_OEM_PLUS;
        if (c == '[') return VK_OEM_4;
        if (c == ']') return VK_OEM_6;
        if (c == '\\') return VK_OEM_5;
        if (c == ';') return VK_OEM_1;
        if (c == '\'') return VK_OEM_7;
        if (c == ',') return VK_OEM_COMMA;
        if (c == '.') return VK_OEM_PERIOD;
        if (c == '/') return VK_OEM_2;
        return 0;
    }

    if ((tok[0] == 'D' || tok[0] == 'd') && len == 2 && tok[1] >= '0' && tok[1] <= '9') {
        return (UINT)tok[1];
    }

    if ((tok[0] == 'F' || tok[0] == 'f') && len >= 2 && len <= 3) {
        char *endp = NULL;
        long fnum = strtol(tok + 1, &endp, 10);
        if (endp && *endp == 0 && fnum >= 1 && fnum <= 24) {
            return (UINT)(VK_F1 + (fnum - 1));
        }
    }

    if (ascii_icmp(tok, "space") == 0 || ascii_icmp(tok, "spacebar") == 0) return VK_SPACE;
    if (ascii_icmp(tok, "tab") == 0) return VK_TAB;
    if (ascii_icmp(tok, "enter") == 0 || ascii_icmp(tok, "return") == 0) return VK_RETURN;
    if (ascii_icmp(tok, "esc") == 0 || ascii_icmp(tok, "escape") == 0) return VK_ESCAPE;
    if (ascii_icmp(tok, "back") == 0 || ascii_icmp(tok, "backspace") == 0) return VK_BACK;
    if (ascii_icmp(tok, "del") == 0 || ascii_icmp(tok, "delete") == 0) return VK_DELETE;
    if (ascii_icmp(tok, "ins") == 0 || ascii_icmp(tok, "insert") == 0) return VK_INSERT;
    if (ascii_icmp(tok, "home") == 0) return VK_HOME;
    if (ascii_icmp(tok, "end") == 0) return VK_END;
    if (ascii_icmp(tok, "pageup") == 0 || ascii_icmp(tok, "prior") == 0) return VK_PRIOR;
    if (ascii_icmp(tok, "pagedown") == 0 || ascii_icmp(tok, "next") == 0) return VK_NEXT;
    if (ascii_icmp(tok, "up") == 0) return VK_UP;
    if (ascii_icmp(tok, "down") == 0) return VK_DOWN;
    if (ascii_icmp(tok, "left") == 0) return VK_LEFT;
    if (ascii_icmp(tok, "right") == 0) return VK_RIGHT;
    if (ascii_icmp(tok, "oem3") == 0 || ascii_icmp(tok, "oemtilde") == 0) return VK_OEM_3;
    if (ascii_icmp(tok, "oemminus") == 0) return VK_OEM_MINUS;
    if (ascii_icmp(tok, "oemplus") == 0) return VK_OEM_PLUS;
    if (ascii_icmp(tok, "oemcomma") == 0) return VK_OEM_COMMA;
    if (ascii_icmp(tok, "oemperiod") == 0) return VK_OEM_PERIOD;
    return 0;
}

BOOL as_hotkey_parse(const char *combo, UINT *out_mods, UINT *out_vk)
{
    if (out_mods) *out_mods = 0;
    if (out_vk) *out_vk = 0;
    if (!combo || !combo[0]) return FALSE;

    UINT mods = 0;
    UINT vk = 0;

    const char *p = combo;
    while (*p) {
        while (*p && (isspace((unsigned char)*p) || *p == '+')) p++;
        if (!*p) break;

        char tok[32];
        size_t w = 0;
        while (*p && *p != '+') {
            if (w + 1 < sizeof(tok)) tok[w++] = *p;
            p++;
        }
        while (w > 0 && isspace((unsigned char)tok[w - 1])) w--;
        tok[w] = 0;
        if (w == 0) continue;

        if (ascii_icmp(tok, "ctrl") == 0 || ascii_icmp(tok, "control") == 0) {
            mods |= MOD_CONTROL;
        } else if (ascii_icmp(tok, "alt") == 0) {
            mods |= MOD_ALT;
        } else if (ascii_icmp(tok, "shift") == 0) {
            mods |= MOD_SHIFT;
        } else if (ascii_icmp(tok, "win") == 0 || ascii_icmp(tok, "windows") == 0) {
            mods |= MOD_WIN;
        } else {
            if (vk != 0) return FALSE; /* more than one primary key */
            vk = parse_key_token(tok);
            if (vk == 0) return FALSE;
        }
    }

    if (mods == 0 || vk == 0) return FALSE;
    if (out_mods) *out_mods = mods;
    if (out_vk) *out_vk = vk;
    return TRUE;
}

BOOL as_hotkey_format_vk(UINT mods, UINT vk, char *out_buf, size_t cap)
{
    if (!out_buf || cap < 8) return FALSE;
    out_buf[0] = 0;

    if (mods == 0 || vk == 0) return FALSE;
    if (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
        vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
        vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
        vk == VK_LWIN || vk == VK_RWIN) {
        return FALSE;
    }

    char key_name[24] = {0};
    if (vk >= 'A' && vk <= 'Z') {
        key_name[0] = (char)vk;
        key_name[1] = 0;
    } else if (vk >= '0' && vk <= '9') {
        key_name[0] = (char)vk;
        key_name[1] = 0;
    } else if (vk >= VK_F1 && vk <= VK_F24) {
        snprintf(key_name, sizeof(key_name), "F%u", (unsigned)(vk - VK_F1 + 1));
    } else {
        switch (vk) {
        case VK_SPACE:      strcpy(key_name, "Space"); break;
        case VK_TAB:        strcpy(key_name, "Tab"); break;
        case VK_RETURN:     strcpy(key_name, "Enter"); break;
        case VK_BACK:       strcpy(key_name, "Backspace"); break;
        case VK_DELETE:     strcpy(key_name, "Delete"); break;
        case VK_INSERT:     strcpy(key_name, "Insert"); break;
        case VK_HOME:       strcpy(key_name, "Home"); break;
        case VK_END:        strcpy(key_name, "End"); break;
        case VK_PRIOR:      strcpy(key_name, "PageUp"); break;
        case VK_NEXT:       strcpy(key_name, "PageDown"); break;
        case VK_UP:         strcpy(key_name, "Up"); break;
        case VK_DOWN:       strcpy(key_name, "Down"); break;
        case VK_LEFT:       strcpy(key_name, "Left"); break;
        case VK_RIGHT:      strcpy(key_name, "Right"); break;
        case VK_OEM_3:      strcpy(key_name, "`"); break;
        case VK_OEM_MINUS:  strcpy(key_name, "-"); break;
        case VK_OEM_PLUS:   strcpy(key_name, "="); break;
        case VK_OEM_4:      strcpy(key_name, "["); break;
        case VK_OEM_6:      strcpy(key_name, "]"); break;
        case VK_OEM_5:      strcpy(key_name, "\\"); break;
        case VK_OEM_1:      strcpy(key_name, ";"); break;
        case VK_OEM_7:      strcpy(key_name, "'"); break;
        case VK_OEM_COMMA:  strcpy(key_name, ","); break;
        case VK_OEM_PERIOD: strcpy(key_name, "."); break;
        case VK_OEM_2:      strcpy(key_name, "/"); break;
        default:            return FALSE;
        }
    }

    char buf[64] = {0};
    if (mods & MOD_CONTROL) strcat(buf, "Ctrl+");
    if (mods & MOD_ALT)     strcat(buf, "Alt+");
    if (mods & MOD_SHIFT)   strcat(buf, "Shift+");
    if (mods & MOD_WIN)     strcat(buf, "Win+");
    strcat(buf, key_name);

    if (strlen(buf) >= cap) return FALSE;
    strcpy(out_buf, buf);
    return TRUE;
}

static BOOL register_one(HWND hwnd, int id, const char *combo)
{
    UINT mods = 0, vk = 0;
    if (!as_hotkey_parse(combo, &mods, &vk)) {
        as_log_warn("Hotkey '%s' is invalid", combo ? combo : "");
        return FALSE;
    }
    if (!RegisterHotKey(hwnd, id, mods | MOD_NOREPEAT, vk)) {
        as_log_warn("RegisterHotKey failed for '%s' (err=%lu)", combo, (unsigned long)GetLastError());
        return FALSE;
    }
    return TRUE;
}

BOOL as_hotkeys_register_spotlight(HWND hwnd, const char *preferred, char *out_active, size_t active_cap)
{
    if (out_active && active_cap > 0) out_active[0] = 0;
    if (!hwnd || !IsWindow(hwnd)) return FALSE;

    if (g_spotlight_registered) {
        UnregisterHotKey(hwnd, AS_HOTKEY_ID_SPOTLIGHT);
        g_spotlight_registered = FALSE;
    }

    const char *candidates[3] = {
        (preferred && preferred[0]) ? preferred : "Alt+Space",
        "Ctrl+Space",
        "Alt+Q"
    };

    for (int i = 0; i < 3; i++) {
        if (i > 0 && ascii_icmp(candidates[i], candidates[0]) == 0) continue;
        if (register_one(hwnd, AS_HOTKEY_ID_SPOTLIGHT, candidates[i])) {
            g_spotlight_registered = TRUE;
            if (out_active && active_cap > 0) {
                strncpy(out_active, candidates[i], active_cap - 1);
                out_active[active_cap - 1] = 0;
            }
            as_log_info("Registered Spotlight hotkey: %s", candidates[i]);
            return TRUE;
        }
    }

    as_log_warn("All Spotlight hotkey candidates failed (preferred=%s)", candidates[0]);
    return FALSE;
}

static BOOL register_exact_hotkey(HWND hwnd, int id, BOOL *registered,
    const char *combo, char *out_active, size_t active_cap)
{
    if (out_active && active_cap > 0) out_active[0] = 0;
    if (!hwnd || !IsWindow(hwnd)) return FALSE;

    if (*registered) {
        UnregisterHotKey(hwnd, id);
        *registered = FALSE;
    }
    if (!combo || !combo[0]) return FALSE;

    if (register_one(hwnd, id, combo)) {
        *registered = TRUE;
        if (out_active && active_cap > 0) {
            strncpy(out_active, combo, active_cap - 1);
            out_active[active_cap - 1] = 0;
        }
        as_log_info("Registered hotkey id=0x%X: %s", id, combo);
        return TRUE;
    }
    return FALSE;
}

BOOL as_hotkeys_register_launchpad(HWND hwnd, const char *combo, char *out_active, size_t active_cap)
{
    return register_exact_hotkey(hwnd, AS_HOTKEY_ID_LAUNCHPAD, &g_launchpad_registered, combo, out_active, active_cap);
}

BOOL as_hotkeys_register_notes(HWND hwnd, const char *combo, char *out_active, size_t active_cap)
{
    return register_exact_hotkey(hwnd, AS_HOTKEY_ID_NOTES, &g_notes_registered, combo, out_active, active_cap);
}

BOOL as_hotkeys_rebind_exact(HWND hwnd, int id, const char *new_combo,
    const char *fallback_old, char *out_active, size_t active_cap)
{
    if (!hwnd || !IsWindow(hwnd) || !new_combo || !new_combo[0]) return FALSE;
    UINT mods = 0, vk = 0;
    if (!as_hotkey_parse(new_combo, &mods, &vk)) return FALSE;

    BOOL *flag;
    switch (id) {
    case AS_HOTKEY_ID_SPOTLIGHT: flag = &g_spotlight_registered; break;
    case AS_HOTKEY_ID_LAUNCHPAD: flag = &g_launchpad_registered; break;
    case AS_HOTKEY_ID_NOTES: flag = &g_notes_registered; break;
    default: return FALSE;
    }
    if (*flag) {
        UnregisterHotKey(hwnd, id);
        *flag = FALSE;
    }

    if (register_one(hwnd, id, new_combo)) {
        *flag = TRUE;
        if (out_active && active_cap > 0) {
            strncpy(out_active, new_combo, active_cap - 1);
            out_active[active_cap - 1] = 0;
        }
        as_log_info("Rebound hotkey id=0x%X to %s", id, new_combo);
        return TRUE;
    }

    /* Restore previous active hotkey if new combo was occupied */
    if (fallback_old && fallback_old[0] && register_one(hwnd, id, fallback_old)) {
        *flag = TRUE;
        if (out_active && active_cap > 0) {
            strncpy(out_active, fallback_old, active_cap - 1);
            out_active[active_cap - 1] = 0;
        }
    }
    return FALSE;
}

void as_hotkeys_unregister_all(HWND hwnd)
{
    if (hwnd && IsWindow(hwnd)) {
        if (g_spotlight_registered) {
            UnregisterHotKey(hwnd, AS_HOTKEY_ID_SPOTLIGHT);
        }
        if (g_launchpad_registered) {
            UnregisterHotKey(hwnd, AS_HOTKEY_ID_LAUNCHPAD);
        }
        if (g_notes_registered) {
            UnregisterHotKey(hwnd, AS_HOTKEY_ID_NOTES);
        }
    }
    g_spotlight_registered = FALSE;
    g_launchpad_registered = FALSE;
    g_notes_registered = FALSE;
}
