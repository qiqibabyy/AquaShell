#include "dock_drop.h"
#include "../apps/pin_resolve_shell.h"
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

BOOL as_dock_drop_is_droppable_path(const wchar_t *path)
{
    return as_pin_class_for_path(path, FALSE) != AS_PIN_CLASS_UNSUPPORTED;
}

DWORD as_dock_drop_pick_effect(DWORD allowed)
{
    if (allowed & DROPEFFECT_LINK) return DROPEFFECT_LINK;
    if (allowed & DROPEFFECT_COPY) return DROPEFFECT_COPY;
    return DROPEFFECT_NONE;
}

DWORD as_dock_drop_pick_effect_for_action(AsDockDropAction action, DWORD allowed)
{
    switch (action) {
    case AS_DOCK_DROP_REJECT:
    case AS_DOCK_DROP_FULL:
        return DROPEFFECT_NONE;
    case AS_DOCK_DROP_TRASH:
    case AS_DOCK_DROP_FOLDER_MOVE:
        return (allowed & DROPEFFECT_MOVE) ? DROPEFFECT_MOVE : DROPEFFECT_NONE;
    case AS_DOCK_DROP_FOLDER_COPY:
        return (allowed & DROPEFFECT_COPY) ? DROPEFFECT_COPY : DROPEFFECT_NONE;
    default:
        return as_dock_drop_pick_effect(allowed);
    }
}

static CLIPFORMAT clip_format(const wchar_t *name)
{
    return (CLIPFORMAT)RegisterClipboardFormatW(name);
}

static BOOL read_hglobal_text(IDataObject *data, CLIPFORMAT format, wchar_t *out, size_t cap)
{
    out[0] = 0;
    FORMATETC fmt = { format, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM med = {0};
    if (FAILED(data->lpVtbl->GetData(data, &fmt, &med))) return FALSE;
    if (med.tymed == TYMED_HGLOBAL && med.hGlobal) {
        const wchar_t *text = (const wchar_t *)GlobalLock(med.hGlobal);
        if (text) {
            size_t max_chars = GlobalSize(med.hGlobal) / sizeof(wchar_t);
            size_t n = 0;
            while (n < max_chars && n + 1 < cap && text[n] && text[n] != L'\r' && text[n] != L'\n') {
                out[n] = text[n];
                n++;
            }
            out[n] = 0;
            GlobalUnlock(med.hGlobal);
        }
    }
    ReleaseStgMedium(&med);
    return out[0] != 0;
}

static void read_url_title(IDataObject *data, wchar_t *out, size_t cap)
{
    out[0] = 0;
    FORMATETC fmt = { clip_format(CFSTR_FILEDESCRIPTORW), NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM med = {0};
    if (FAILED(data->lpVtbl->GetData(data, &fmt, &med))) return;
    if (med.tymed == TYMED_HGLOBAL && med.hGlobal && GlobalSize(med.hGlobal) >= sizeof(FILEGROUPDESCRIPTORW)) {
        const FILEGROUPDESCRIPTORW *group = (const FILEGROUPDESCRIPTORW *)GlobalLock(med.hGlobal);
        if (group) {
            if (group->cItems > 0) lstrcpynW(out, group->fgd[0].cFileName, (int)cap);
            GlobalUnlock(med.hGlobal);
        }
    }
    ReleaseStgMedium(&med);
}

static int collect_shell_items(IDataObject *data, AsPinCandidate *out, int cap)
{
    FORMATETC fmt = { clip_format(CFSTR_SHELLIDLIST), NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    if (data->lpVtbl->QueryGetData(data, &fmt) != S_OK) return 0;
    IShellItemArray *items = NULL;
    if (FAILED(SHCreateShellItemArrayFromDataObject(data, &IID_IShellItemArray, (void **)&items)) || !items) return 0;
    int n = 0;
    DWORD count = 0;
    items->lpVtbl->GetCount(items, &count);
    for (DWORD i = 0; i < count && n < cap; i++) {
        IShellItem *item = NULL;
        if (SUCCEEDED(items->lpVtbl->GetItemAt(items, i, &item)) && item) {
            if (as_pin_resolve_item(item, &out[n])) n++;
            item->lpVtbl->Release(item);
        }
    }
    items->lpVtbl->Release(items);
    return n;
}

static int collect_file_paths(IDataObject *data, AsPinCandidate *out, int cap)
{
    FORMATETC fmt = { CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM med = {0};
    if (FAILED(data->lpVtbl->GetData(data, &fmt, &med))) return 0;
    int n = 0;
    if (med.tymed == TYMED_HGLOBAL && med.hGlobal) {
        HDROP drop = (HDROP)GlobalLock(med.hGlobal);
        if (drop) {
            UINT total = DragQueryFileW(drop, 0xFFFFFFFFu, NULL, 0);
            wchar_t path[AS_PATH_CAP];
            for (UINT i = 0; i < total && n < cap; i++) {
                if (DragQueryFileW(drop, i, path, ARRAYSIZE(path)) > 0 &&
                    as_pin_resolve_parsing_name(path, &out[n])) {
                    n++;
                }
            }
            GlobalUnlock(med.hGlobal);
        }
    }
    ReleaseStgMedium(&med);
    return n;
}

int as_dock_drop_collect(void *data_object, AsPinCandidate *out, int cap)
{
    IDataObject *data = (IDataObject *)data_object;
    if (!data || !out || cap <= 0) return 0;
    if (cap > AS_PIN_MAX_DROP_ITEMS) cap = AS_PIN_MAX_DROP_ITEMS;

    int n = collect_shell_items(data, out, cap);
    if (n > 0) return n;
    n = collect_file_paths(data, out, cap);
    if (n > 0) return n;

    wchar_t url[AS_PATH_CAP];
    if (read_hglobal_text(data, clip_format(CFSTR_INETURLW), url, ARRAYSIZE(url))) {
        wchar_t title[MAX_PATH];
        read_url_title(data, title, ARRAYSIZE(title));
        if (as_pin_resolve_url(url, title, &out[0])) return 1;
    }
    return 0;
}

static BOOL set_hglobal_data(IDataObject *data, CLIPFORMAT format, const void *bytes, size_t size)
{
    HGLOBAL h = GlobalAlloc(GHND, size);
    if (!h) return FALSE;
    void *dst = GlobalLock(h);
    if (!dst) {
        GlobalFree(h);
        return FALSE;
    }
    memcpy(dst, bytes, size);
    GlobalUnlock(h);
    FORMATETC fmt = { format, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM med = {0};
    med.tymed = TYMED_HGLOBAL;
    med.hGlobal = h;
    if (FAILED(data->lpVtbl->SetData(data, &fmt, &med, TRUE))) {
        GlobalFree(h);
        return FALSE;
    }
    return TRUE;
}

void *as_dock_drop_make_test_object(int kind, const wchar_t *const *items, int count, const wchar_t *title)
{
    if (!items || count <= 0 || count > AS_PIN_MAX_DROP_ITEMS) return NULL;
    IDataObject *data = NULL;
    if (kind == 0) {
        PIDLIST_ABSOLUTE pidls[AS_PIN_MAX_DROP_ITEMS] = {0};
        int ok = 0;
        for (int i = 0; i < count; i++) {
            if (SUCCEEDED(SHParseDisplayName(items[i], NULL, &pidls[i], 0, NULL)) && pidls[i]) ok++;
        }
        IShellItemArray *array = NULL;
        if (ok == count && SUCCEEDED(SHCreateShellItemArrayFromIDLists((UINT)count,
                (PCIDLIST_ABSOLUTE_ARRAY)pidls, &array)) && array) {
            array->lpVtbl->BindToHandler(array, NULL, &BHID_DataObject, &IID_IDataObject, (void **)&data);
            array->lpVtbl->Release(array);
        }
        for (int i = 0; i < count; i++) CoTaskMemFree(pidls[i]);
        return data;
    }

    if (FAILED(SHCreateDataObject(NULL, 0, NULL, NULL, &IID_IDataObject, (void **)&data)) || !data) return NULL;
    BOOL ok = FALSE;
    if (kind == 1) {
        size_t chars = 1;
        for (int i = 0; i < count; i++) chars += wcslen(items[i]) + 1;
        size_t size = sizeof(DROPFILES) + chars * sizeof(wchar_t);
        unsigned char *buf = (unsigned char *)calloc(1, size);
        if (buf) {
            DROPFILES *df = (DROPFILES *)buf;
            df->pFiles = sizeof(DROPFILES);
            df->fWide = TRUE;
            wchar_t *p = (wchar_t *)(buf + sizeof(DROPFILES));
            for (int i = 0; i < count; i++) {
                size_t n = wcslen(items[i]);
                wmemcpy(p, items[i], n);
                p += n + 1;
            }
            ok = set_hglobal_data(data, CF_HDROP, buf, size);
            free(buf);
        }
    } else if (kind == 2) {
        ok = set_hglobal_data(data, clip_format(CFSTR_INETURLW), items[0], (wcslen(items[0]) + 1) * sizeof(wchar_t));
        if (ok && title && title[0]) {
            FILEGROUPDESCRIPTORW group;
            memset(&group, 0, sizeof(group));
            group.cItems = 1;
            lstrcpynW(group.fgd[0].cFileName, title, ARRAYSIZE(group.fgd[0].cFileName));
            set_hglobal_data(data, clip_format(CFSTR_FILEDESCRIPTORW), &group, sizeof(group));
        }
    }
    if (!ok) {
        data->lpVtbl->Release(data);
        return NULL;
    }
    return data;
}

void as_dock_drop_release_object(void *data_object)
{
    IDataObject *data = (IDataObject *)data_object;
    if (data) data->lpVtbl->Release(data);
}

/* --- IDropTarget --- */

typedef struct {
    IDropTarget iface;
    LONG ref_count;
    HWND hwnd;
    AsDockDropCallback on_drop;
    AsDockDragOverCallback on_drag_over;
    void *ctx;
    IDropTargetHelper *helper;
    IDataObject *data;
    AsPinCandidate *items;
    int item_count;
    DROPIMAGETYPE shown_type;
    wchar_t shown_message[MAX_PATH];
    wchar_t shown_insert[MAX_PATH];
} AsDockDropTarget;

static void set_description(AsDockDropTarget *t, DROPIMAGETYPE type, const wchar_t *message, const wchar_t *insert)
{
    if (!t->data) return;
    if (!message) message = L"";
    if (!insert) insert = L"";
    if (t->shown_type == type && wcscmp(t->shown_message, message) == 0 && wcscmp(t->shown_insert, insert) == 0) return;
    DROPDESCRIPTION desc;
    memset(&desc, 0, sizeof(desc));
    desc.type = type;
    lstrcpynW(desc.szMessage, message, ARRAYSIZE(desc.szMessage));
    lstrcpynW(desc.szInsert, insert, ARRAYSIZE(desc.szInsert));
    if (set_hglobal_data(t->data, clip_format(CFSTR_DROPDESCRIPTION), &desc, sizeof(desc))) {
        t->shown_type = type;
        lstrcpynW(t->shown_message, message, ARRAYSIZE(t->shown_message));
        lstrcpynW(t->shown_insert, insert, ARRAYSIZE(t->shown_insert));
    }
}

static void set_dword_data(IDataObject *data, const wchar_t *format_name, DWORD value)
{
    if (!data || !format_name) return;
    set_hglobal_data(data, clip_format(format_name), &value, sizeof(value));
}

static DWORD update_feedback(AsDockDropTarget *t, POINTL pt, DWORD key_state, DWORD allowed,
    AsDockDropAction *out_action)
{
    AsDockDropFeedback fb;
    memset(&fb, 0, sizeof(fb));
    if (t->item_count > 0 && t->on_drag_over) {
        POINT cpt = { pt.x, pt.y };
        ScreenToClient(t->hwnd, &cpt);
        t->on_drag_over(cpt, t->items, t->item_count, key_state, allowed, &fb, t->ctx);
    }
    if (out_action) *out_action = fb.action;
    DWORD effect = as_dock_drop_pick_effect_for_action(fb.action, allowed);
    if (fb.action == AS_DOCK_DROP_FULL) {
        set_description(t, DROPIMAGE_NONE, L"Dock \x5DF2\x6EE1\xFF08" L"48 \x4E2A\xFF09", NULL);
    } else if (effect == DROPEFFECT_NONE) {
        set_description(t, DROPIMAGE_INVALID, NULL, NULL);
    } else if (fb.action == AS_DOCK_DROP_TRASH) {
        set_description(t, DROPIMAGE_MOVE, L"\x79FB\x81F3 %1", fb.app_name[0] ? fb.app_name : L"\x56DE\x6536\x7AD9");
    } else if (fb.action == AS_DOCK_DROP_FOLDER_MOVE) {
        set_description(t, DROPIMAGE_MOVE, L"\x79FB\x81F3 %1", fb.app_name);
    } else if (fb.action == AS_DOCK_DROP_FOLDER_COPY) {
        set_description(t, DROPIMAGE_COPY, L"\x590D\x5236\x5230 %1", fb.app_name);
    } else {
        DROPIMAGETYPE type = effect == DROPEFFECT_LINK ? DROPIMAGE_LINK : DROPIMAGE_COPY;
        if (fb.action == AS_DOCK_DROP_OPEN_WITH) {
            set_description(t, type, L"\x7528 %1 \x6253\x5F00", fb.app_name);
        } else if (fb.action == AS_DOCK_DROP_DUPLICATE) {
            set_description(t, type, L"\x5DF2\x5728 Dock \x4E2D", NULL);
        } else {
            set_description(t, type, L"\x56FA\x5B9A\x5230 Dock", NULL);
        }
    }
    return effect;
}

static void end_session(AsDockDropTarget *t)
{
    set_description(t, DROPIMAGE_INVALID, NULL, NULL);
    if (t->data) {
        t->data->lpVtbl->Release(t->data);
        t->data = NULL;
    }
    t->item_count = 0;
    t->shown_type = DROPIMAGE_INVALID;
    t->shown_message[0] = 0;
    t->shown_insert[0] = 0;
}

static HRESULT STDMETHODCALLTYPE drop_qi(IDropTarget *self, REFIID riid, void **ppv)
{
    if (!ppv) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDropTarget)) {
        *ppv = self;
        self->lpVtbl->AddRef(self);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE drop_addref(IDropTarget *self)
{
    AsDockDropTarget *t = (AsDockDropTarget *)self;
    return (ULONG)InterlockedIncrement(&t->ref_count);
}

static ULONG STDMETHODCALLTYPE drop_release(IDropTarget *self)
{
    AsDockDropTarget *t = (AsDockDropTarget *)self;
    LONG r = InterlockedDecrement(&t->ref_count);
    if (r == 0) {
        end_session(t);
        if (t->helper) t->helper->lpVtbl->Release(t->helper);
        free(t->items);
        free(t);
    }
    return (ULONG)r;
}

static HRESULT STDMETHODCALLTYPE drop_drag_enter(IDropTarget *self, IDataObject *data,
    DWORD grfKeyState, POINTL pt, DWORD *pdwEffect)
{
    AsDockDropTarget *t = (AsDockDropTarget *)self;
    end_session(t);
    if (data) {
        t->data = data;
        data->lpVtbl->AddRef(data);
        t->item_count = as_dock_drop_collect(data, t->items, AS_PIN_MAX_DROP_ITEMS);
    }
    DWORD allowed = pdwEffect ? *pdwEffect : DROPEFFECT_NONE;
    DWORD effect = update_feedback(t, pt, grfKeyState, allowed, NULL);
    if (pdwEffect) *pdwEffect = effect;
    if (t->helper) {
        POINT spt = { pt.x, pt.y };
        t->helper->lpVtbl->DragEnter(t->helper, t->hwnd, data, &spt, effect);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE drop_drag_over(IDropTarget *self, DWORD grfKeyState,
    POINTL pt, DWORD *pdwEffect)
{
    AsDockDropTarget *t = (AsDockDropTarget *)self;
    DWORD allowed = pdwEffect ? *pdwEffect : DROPEFFECT_NONE;
    DWORD effect = update_feedback(t, pt, grfKeyState, allowed, NULL);
    if (pdwEffect) *pdwEffect = effect;
    if (t->helper) {
        POINT spt = { pt.x, pt.y };
        t->helper->lpVtbl->DragOver(t->helper, &spt, effect);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE drop_drag_leave(IDropTarget *self)
{
    AsDockDropTarget *t = (AsDockDropTarget *)self;
    if (t->helper) t->helper->lpVtbl->DragLeave(t->helper);
    if (t->on_drag_over) {
        AsDockDropFeedback fb;
        memset(&fb, 0, sizeof(fb));
        t->on_drag_over((POINT){ -1, -1 }, NULL, 0, 0, DROPEFFECT_NONE, &fb, t->ctx);
    }
    end_session(t);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE drop_on_drop(IDropTarget *self, IDataObject *data,
    DWORD grfKeyState, POINTL pt, DWORD *pdwEffect)
{
    AsDockDropTarget *t = (AsDockDropTarget *)self;
    DWORD allowed = pdwEffect ? *pdwEffect : DROPEFFECT_NONE;
    if (!t->data && data) {
        t->data = data;
        data->lpVtbl->AddRef(data);
        t->item_count = as_dock_drop_collect(data, t->items, AS_PIN_MAX_DROP_ITEMS);
    }
    AsDockDropAction action = AS_DOCK_DROP_REJECT;
    DWORD effect = update_feedback(t, pt, grfKeyState, allowed, &action);
    if (t->helper) {
        POINT spt = { pt.x, pt.y };
        t->helper->lpVtbl->Drop(t->helper, data, &spt, effect);
    }
    if (effect != DROPEFFECT_NONE && t->on_drop && t->item_count > 0) {
        POINT cpt = { pt.x, pt.y };
        ScreenToClient(t->hwnd, &cpt);
        t->on_drop(t->items, t->item_count, cpt, action, t->ctx);
    }
    /* Windows Shell Optimized Move protocol: we perform the move/recycle via IFileOperation
       asynchronously ourselves, so tell the drag source NOT to delete the source files a second time. */
    DWORD reported_effect = effect;
    if (effect == DROPEFFECT_MOVE && t->data) {
        set_dword_data(t->data, CFSTR_LOGICALPERFORMEDDROPEFFECT, DROPEFFECT_MOVE);
        set_dword_data(t->data, CFSTR_PERFORMEDDROPEFFECT, DROPEFFECT_NONE);
        reported_effect = DROPEFFECT_NONE;
    }
    if (t->on_drag_over) {
        AsDockDropFeedback fb;
        memset(&fb, 0, sizeof(fb));
        t->on_drag_over((POINT){ -1, -1 }, NULL, 0, 0, DROPEFFECT_NONE, &fb, t->ctx);
    }
    end_session(t);
    if (pdwEffect) *pdwEffect = reported_effect;
    return S_OK;
}

static IDropTargetVtbl g_drop_vtbl = {
    drop_qi,
    drop_addref,
    drop_release,
    drop_drag_enter,
    drop_drag_over,
    drop_drag_leave,
    drop_on_drop
};

static AsDockDropTarget *g_registered_target;
static HWND g_registered_hwnd;

BOOL as_dock_drop_register(HWND hwnd, AsDockDropCallback on_drop, AsDockDragOverCallback on_drag_over, void *ctx)
{
    if (!hwnd || !IsWindow(hwnd)) return FALSE;
    as_dock_drop_revoke(hwnd);

    AsDockDropTarget *t = (AsDockDropTarget *)calloc(1, sizeof(AsDockDropTarget));
    if (!t) return FALSE;
    t->items = (AsPinCandidate *)calloc(AS_PIN_MAX_DROP_ITEMS, sizeof(AsPinCandidate));
    if (!t->items) {
        free(t);
        return FALSE;
    }
    t->iface.lpVtbl = &g_drop_vtbl;
    t->ref_count = 1;
    t->hwnd = hwnd;
    t->on_drop = on_drop;
    t->on_drag_over = on_drag_over;
    t->ctx = ctx;
    t->shown_type = DROPIMAGE_INVALID;
    CoCreateInstance(&CLSID_DragDropHelper, NULL, CLSCTX_INPROC_SERVER, &IID_IDropTargetHelper, (void **)&t->helper);

    HRESULT hr = RegisterDragDrop(hwnd, &t->iface);
    if (FAILED(hr)) {
        t->iface.lpVtbl->Release(&t->iface);
        return FALSE;
    }

    g_registered_target = t;
    g_registered_hwnd = hwnd;
    return TRUE;
}

void as_dock_drop_revoke(HWND hwnd)
{
    HWND target_hwnd = hwnd ? hwnd : g_registered_hwnd;
    if (target_hwnd && IsWindow(target_hwnd) && target_hwnd == g_registered_hwnd) {
        RevokeDragDrop(target_hwnd);
    }
    if (g_registered_target) {
        g_registered_target->iface.lpVtbl->Release(&g_registered_target->iface);
        g_registered_target = NULL;
    }
    g_registered_hwnd = NULL;
}

void *as_dock_drop_registered_target(void)
{
    return g_registered_target ? &g_registered_target->iface : NULL;
}
