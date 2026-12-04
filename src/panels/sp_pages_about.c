#include "sp_widgets.h"
#include "../core/paths.h"
#include "../core/updater.h"
#include <shellapi.h>
#include <stdio.h>
#include <wchar.h>

static void format_bytes_short(wchar_t *out, size_t cap, uint64_t bytes)
{
    double v = (double)bytes;
    const wchar_t *u = L"B";
    if (v >= 1024.0 * 1024.0) { v /= (1024.0 * 1024.0); u = L"MB"; }
    else if (v >= 1024.0) { v /= 1024.0; u = L"KB"; }
    swprintf(out, cap, L"%.1f %ls", v, u);
}

static void draw_update_progress(SpState *st, uint64_t done, uint64_t total)
{
    float top = ui_row(st, S(st, 28));
    if (!painting(st)) return;
    float pad = S(st, 16);
    float bx = st->x0 + pad, bw = st->w - pad * 2.0f;
    float bh = S(st, 6);
    float by = top + (S(st, 28) - bh) * 0.5f;
    float r = bh * 0.5f;
    as_canvas_round_rect(st->canvas, bx, by, bw, bh, r, st->pal.track, SP_NONE, 0.0f);
    float ratio = (total > 0) ? (float)((double)done / (double)total) : 0.35f;
    if (ratio < 0.04f) ratio = 0.04f;
    if (ratio > 1.0f) ratio = 1.0f;
    as_canvas_round_rect(st->canvas, bx, by, bw * ratio, bh, r, st->pal.accent, SP_NONE, 0.0f);
}

void page_about(SpState *st)
{
    ui_title(st, L"关于 AquaShell");
    float lsz = S(st, 96), cx = st->x0 + st->w / 2;
    if (painting(st)) {
        if (st->logo) as_canvas_draw_bitmap(st->canvas, st->logo, cx - lsz / 2, st->y, lsz, lsz);
        else as_canvas_round_rect(st->canvas, cx - lsz / 2, st->y, lsz, lsz, S(st, 20), st->pal.accent, SP_NONE, 0);
    }
    AsTextStyle title = sp_style(st, 24, 600, st->pal.text, AS_TEXT_ALIGN_CENTER);
    title.font_family = SP_DISPLAY_FONT;
    draw_text(st, st->x0, st->y + lsz + S(st, 10), st->w, S(st, 32), L"AquaShell", title);
    draw_text(st, st->x0, st->y + lsz + S(st, 44), st->w, S(st, 20), L"版本 " SP_VERSION L" · 原生 Win32",
        sp_style(st, 13, 400, st->pal.sub, AS_TEXT_ALIGN_CENTER));
    st->y += lsz + S(st, 74);

    /* 打开关于页自动静默检查一次更新（自检模式不访问网络） */
    if (!st->selftest && !st->update_auto_checked) {
        st->update_auto_checked = TRUE;
        as_updater_check_async(st->hwnd, k_sp_msg_update_state);
    }

    AsUpdateInfo upd;
    as_updater_get_info(&upd);

    ui_caption(st, L"软件更新");
    ui_group_begin(st);
    wchar_t status_title[128] = L"当前版本 " SP_VERSION;
    wchar_t status_sub[220] = L"点击下方按钮检查 GitHub Releases 最新版本";
    AsColor sub_col = st->pal.sub;

    switch (upd.state) {
    case AS_UPD_CHECKING:
        lstrcpynW(status_title, L"正在检查更新…", ARRAYSIZE(status_title));
        lstrcpynW(status_sub, L"正在连接 GitHub 获取最新发布信息", ARRAYSIZE(status_sub));
        break;
    case AS_UPD_UP_TO_DATE:
        lstrcpynW(status_title, L"AquaShell 已是最新版本", ARRAYSIZE(status_title));
        swprintf(status_sub, ARRAYSIZE(status_sub), L"当前版本 v%ls 已是最新正式版", SP_VERSION);
        sub_col = st->pal.ok;
        break;
    case AS_UPD_AVAILABLE:
        swprintf(status_title, ARRAYSIZE(status_title), L"发现新版本 v%ls", upd.latest_version);
        swprintf(status_sub, ARRAYSIZE(status_sub), L"当前 v%ls → 最新 v%ls，支持应用内一键校验并实时更新",
            SP_VERSION, upd.latest_version);
        sub_col = st->pal.accent;
        break;
    case AS_UPD_DOWNLOADING: {
        int pct = (upd.total_bytes > 0) ? (int)((upd.downloaded_bytes * 100ull) / upd.total_bytes) : 0;
        if (pct > 100) pct = 100;
        swprintf(status_title, ARRAYSIZE(status_title), L"正在下载新版本 v%ls… %d%%", upd.latest_version, pct);
        wchar_t d_str[32], t_str[32];
        format_bytes_short(d_str, ARRAYSIZE(d_str), upd.downloaded_bytes);
        if (upd.total_bytes > 0) {
            format_bytes_short(t_str, ARRAYSIZE(t_str), upd.total_bytes);
            swprintf(status_sub, ARRAYSIZE(status_sub), L"已下载 %ls / %ls", d_str, t_str);
        } else {
            swprintf(status_sub, ARRAYSIZE(status_sub), L"已下载 %ls", d_str);
        }
        sub_col = st->pal.accent;
        break;
    }
    case AS_UPD_VERIFYING:
        lstrcpynW(status_title, L"正在校验 SHA-256 完整性…", ARRAYSIZE(status_title));
        lstrcpynW(status_sub, L"核对安装包哈希摘要，确保更新安全无篡改", ARRAYSIZE(status_sub));
        sub_col = st->pal.accent;
        break;
    case AS_UPD_APPLYING:
        lstrcpynW(status_title, L"正在安装更新，即将自动重启…", ARRAYSIZE(status_title));
        lstrcpynW(status_sub, L"更新程序将平滑退出当前实例并在覆盖完成后自动重启 AquaShell", ARRAYSIZE(status_sub));
        sub_col = st->pal.ok;
        break;
    case AS_UPD_ERROR:
        lstrcpynW(status_title, L"检查或更新未完成", ARRAYSIZE(status_title));
        lstrcpynW(status_sub, upd.error_message[0] ? upd.error_message : L"请检查网络或手动访问发布页", ARRAYSIZE(status_sub));
        sub_col = st->pal.warn;
        break;
    default:
        break;
    }

    float rtop = ui_row(st, row_h(st, status_sub));
    ui_label(st, rtop, row_h(st, status_sub), status_title, status_sub, sub_col, 0.0f);

    if (upd.state == AS_UPD_DOWNLOADING || upd.state == AS_UPD_VERIFYING || upd.state == AS_UPD_APPLYING) {
        uint64_t p_done = upd.state == AS_UPD_DOWNLOADING ? upd.downloaded_bytes : 100;
        uint64_t p_tot = upd.state == AS_UPD_DOWNLOADING ? upd.total_bytes : 100;
        draw_update_progress(st, p_done, p_tot);
    }

    if (upd.has_update && upd.release_notes[0]) {
        wchar_t preview[260];
        lstrcpynW(preview, upd.release_notes, ARRAYSIZE(preview));
        if (wcslen(upd.release_notes) >= ARRAYSIZE(preview)) {
            preview[ARRAYSIZE(preview) - 2] = L'…';
            preview[ARRAYSIZE(preview) - 1] = L'\0';
        }
        ui_info(st, preview, st->pal.sub);
    }
    ui_group_end(st);

    BOOL busy = (upd.state == AS_UPD_CHECKING || upd.state == AS_UPD_DOWNLOADING ||
        upd.state == AS_UPD_VERIFYING || upd.state == AS_UPD_APPLYING);
    if (upd.has_update && upd.download_url[0]) {
        static const wchar_t *const acts[] = { L"立即更新", L"查看发布页", L"重新检查" };
        int act = ui_buttons(st, acts, ARRAYSIZE(acts), 0, busy ? 0x5u : 0u);
        if (act == 0 && !st->selftest) {
            as_updater_download_and_apply_async(st->hwnd, k_sp_msg_update_state);
        } else if (act == 1 && !st->selftest) {
            ShellExecuteW(st->hwnd, L"open", upd.html_url[0] ? upd.html_url : AS_UPDATE_RELEASE_FALLBACK_URL,
                NULL, NULL, SW_SHOWNORMAL);
        } else if (act == 2 && !st->selftest) {
            as_updater_check_async(st->hwnd, k_sp_msg_update_state);
        }
    } else {
        static const wchar_t *const acts[] = { L"检查更新", L"前往 GitHub 发布页" };
        int act = ui_buttons(st, acts, ARRAYSIZE(acts), 0, busy ? 0x1u : 0u);
        if (act == 0 && !st->selftest) {
            as_updater_check_async(st->hwnd, k_sp_msg_update_state);
        } else if (act == 1 && !st->selftest) {
            ShellExecuteW(st->hwnd, L"open", upd.html_url[0] ? upd.html_url : AS_UPDATE_RELEASE_FALLBACK_URL,
                NULL, NULL, SW_SHOWNORMAL);
        }
    }

    static const wchar_t *const links[] = { L"打开日志文件夹", L"打开配置文件夹", L"许可协议" };
    int link = ui_buttons(st, links, ARRAYSIZE(links), 0, 0);
    if (link >= 0 && !st->selftest) {
        wchar_t path[AS_PATH_CAP];
        if ((link == 0 && as_paths_log_dir(path, ARRAYSIZE(path), TRUE)) ||
            (link == 1 && as_paths_roaming_dir(path, ARRAYSIZE(path), TRUE))) sp_open_folder(path);
        if (link == 2 && as_paths_asset_file(L"LICENSE.txt", path, ARRAYSIZE(path)))
            ShellExecuteW(st->hwnd, L"open", path, NULL, NULL, SW_SHOWNORMAL);
    }

    ui_group_begin(st);
    ui_info(st, as_settings_about_notice_text(), st->pal.text);
    ui_group_end(st);

    ui_caption(st, L"使用许可");
    ui_group_begin(st);
    ui_info(st, L"AquaShell 采用 PolyForm Noncommercial License 1.0.0 许可协议（仅限个人与非商业用途，禁止任何商业使用或倒卖）。原生壳层使用 Zig / C17、Win32、Direct2D、DirectWrite、DirectComposition 与 WIC 构建，运行不依赖 .NET。", st->pal.sub);
    ui_info(st, L"拼音数据来自 ToolGood.Words.Pinyin（MIT License）。", st->pal.sub);
    ui_info(st, L"界面字体使用 Windows 自带的 Segoe UI Variable 与微软雅黑 UI，图标字体使用 Windows 自带的 Segoe Fluent Icons，未随应用分发；Logo 与内置图标为本项目自绘。", st->pal.sub);
    ui_group_end(st);
}
