#include "quick_look_host.h"

#include <objbase.h>
#include <propsys.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <stdint.h>
#include <stdlib.h>
#include <wchar.h>

namespace {

constexpr wchar_t kHostClass[] = L"AquaShell.QuickLook.ShellHost";
constexpr wchar_t kPreviewHandlerIidStr[] = L"{8895b1c6-b41f-4c1c-a562-0d564250836f}";
constexpr uint64_t kMaxStreamBytes = 48ull * 1024 * 1024;

const wchar_t *path_ext(const wchar_t *path)
{
    if (!path || !*path) return nullptr;
    const wchar_t *name = wcsrchr(path, L'\\');
    const wchar_t *ext = wcsrchr(name ? name + 1 : path, L'.');
    return (ext && ext[1]) ? ext : nullptr;
}

bool lookup_preview_clsid(const wchar_t *path, CLSID *out_clsid)
{
    const wchar_t *ext = path_ext(path);
    if (!ext || !out_clsid) return false;
    wchar_t clsid_text[64] = {};
    DWORD len = ARRAYSIZE(clsid_text);
    HRESULT hr = AssocQueryStringW(ASSOCF_INIT_DEFAULTTOSTAR, ASSOCSTR_SHELLEXTENSION,
        ext, kPreviewHandlerIidStr, clsid_text, &len);
    if (FAILED(hr) || !clsid_text[0]) return false;
    return SUCCEEDED(CLSIDFromString(clsid_text, out_clsid));
}

IStream *create_readonly_mem_stream(const wchar_t *path)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return nullptr;
    LARGE_INTEGER sz = {};
    if (!GetFileSizeEx(file, &sz) || sz.QuadPart <= 0 || static_cast<uint64_t>(sz.QuadPart) > kMaxStreamBytes) {
        CloseHandle(file);
        return nullptr;
    }
    const DWORD bytes = static_cast<DWORD>(sz.QuadPart);
    BYTE *buf = static_cast<BYTE *>(malloc(bytes));
    if (!buf) {
        CloseHandle(file);
        return nullptr;
    }
    DWORD got = 0;
    const BOOL ok = ReadFile(file, buf, bytes, &got, nullptr) && got == bytes;
    CloseHandle(file);
    IStream *stream = ok ? SHCreateMemStream(buf, got) : nullptr;
    free(buf);
    return stream;
}

LRESULT CALLBACK host_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg == WM_ERASEBKGND) return 1;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

struct AsQlShellHost {
    HWND hwnd;
    IPreviewHandler *handler;
    IStream *stream;
};

extern "C" BOOL as_ql_host_supported(const wchar_t *path)
{
    CLSID clsid = {};
    return lookup_preview_clsid(path, &clsid) ? TRUE : FALSE;
}

extern "C" AsQlShellHost *as_ql_host_create(HWND parent, RECT stage_rc, const wchar_t *path, HWND restore_focus)
{
    if (!parent || !path || !*path) return nullptr;
    CLSID clsid = {};
    if (!lookup_preview_clsid(path, &clsid)) return nullptr;

    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = host_wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kHostClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;

    const int inset = 2;
    const int x = stage_rc.left + inset;
    const int y = stage_rc.top + inset;
    const int w = (stage_rc.right - stage_rc.left) - inset * 2;
    const int h = (stage_rc.bottom - stage_rc.top) - inset * 2;
    if (w < 64 || h < 64) return nullptr;

    HWND child = CreateWindowExW(0, kHostClass, L"",
        WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
        x, y, w, h, parent, nullptr, inst, nullptr);
    if (!child) return nullptr;

    IPreviewHandler *handler = nullptr;
    HRESULT hr = CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&handler));
    if (FAILED(hr) || !handler) {
        DestroyWindow(child);
        return nullptr;
    }

    IStream *stream = nullptr;
    bool initialized = false;

    /* 优先使用只读内存流初始化：彻底避免文件占用锁 */
    IInitializeWithStream *init_stream = nullptr;
    if (SUCCEEDED(handler->QueryInterface(IID_PPV_ARGS(&init_stream))) && init_stream) {
        stream = create_readonly_mem_stream(path);
        if (stream && SUCCEEDED(init_stream->Initialize(stream, STGM_READ))) {
            initialized = true;
        }
        init_stream->Release();
    }

    if (!initialized) {
        if (stream) {
            stream->Release();
            stream = nullptr;
        }
        IInitializeWithFile *init_file = nullptr;
        if (SUCCEEDED(handler->QueryInterface(IID_PPV_ARGS(&init_file))) && init_file) {
            if (SUCCEEDED(init_file->Initialize(path, STGM_READ))) {
                initialized = true;
            }
            init_file->Release();
        }
    }

    if (!initialized) {
        handler->Release();
        DestroyWindow(child);
        return nullptr;
    }

    RECT local = { 0, 0, w, h };
    hr = handler->SetWindow(child, &local);
    if (SUCCEEDED(hr)) {
        hr = handler->SetRect(&local);
    }
    if (SUCCEEDED(hr)) {
        ShowWindow(child, SW_SHOWNOACTIVATE);
        hr = handler->DoPreview();
    }

    if (FAILED(hr)) {
        handler->Unload();
        handler->Release();
        if (stream) stream->Release();
        DestroyWindow(child);
        return nullptr;
    }

    /* 若外部 prevhost 意外抢走前景焦点，尽量保持原 Explorer/桌面焦点不中断方向键 */
    if (restore_focus && IsWindow(restore_focus) && GetForegroundWindow() != restore_focus) {
        SetForegroundWindow(restore_focus);
    }

    auto *host = static_cast<AsQlShellHost *>(calloc(1, sizeof(AsQlShellHost)));
    if (!host) {
        handler->Unload();
        handler->Release();
        if (stream) stream->Release();
        DestroyWindow(child);
        return nullptr;
    }
    host->hwnd = child;
    host->handler = handler;
    host->stream = stream;
    return host;
}

extern "C" void as_ql_host_resize(AsQlShellHost *host, RECT stage_rc)
{
    if (!host || !host->hwnd || !host->handler) return;
    const int inset = 2;
    const int x = stage_rc.left + inset;
    const int y = stage_rc.top + inset;
    const int w = (stage_rc.right - stage_rc.left) - inset * 2;
    const int h = (stage_rc.bottom - stage_rc.top) - inset * 2;
    if (w < 32 || h < 32) return;
    SetWindowPos(host->hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    RECT local = { 0, 0, w, h };
    host->handler->SetRect(&local);
}

extern "C" void as_ql_host_destroy(AsQlShellHost *host)
{
    if (!host) return;
    if (host->hwnd) ShowWindow(host->hwnd, SW_HIDE);
    if (host->handler) {
        host->handler->Unload();
        host->handler->Release();
        host->handler = nullptr;
    }
    if (host->stream) {
        host->stream->Release();
        host->stream = nullptr;
    }
    if (host->hwnd) {
        DestroyWindow(host->hwnd);
        host->hwnd = nullptr;
    }
    free(host);
}
