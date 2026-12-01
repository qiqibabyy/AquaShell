#include "dock_drop.h"
#include "../apps/window_scan.h"
#include <ole2.h>
#include <shellapi.h>
#include <stdlib.h>
#include <wchar.h>

enum { AS_MAX_DROP_FILES = 16 };

BOOL as_dock_drop_is_droppable_path(const wchar_t *path)
{
    return as_apps_pin_file_kind(path) != NULL;
}

typedef struct {
    IDropTarget iface;
    LONG ref_count;
    HWND hwnd;
    BOOL valid_drop;
    AsDockFilesDropCallback on_drop;
    AsDockDragOverCallback on_drag_over;
    void *ctx;
} AsDockDropTarget;

static BOOL data_object_has_droppable_files(IDataObject *data)
{
    if (!data) return FALSE;
    FORMATETC fmt = { CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM med = {0};
    if (FAILED(data->lpVtbl->GetData(data, &fmt, &med))) {
        return FALSE;
    }

    BOOL any = FALSE;
    if (med.tymed == TYMED_HGLOBAL && med.hGlobal) {
        HDROP hdrop = (HDROP)GlobalLock(med.hGlobal);
        if (hdrop) {
            UINT count = DragQueryFileW(hdrop, 0xFFFFFFFFu, NULL, 0);
            wchar_t path[AS_PATH_CAP];
            for (UINT i = 0; i < count && i < 64; i++) {
                if (DragQueryFileW(hdrop, i, path, ARRAYSIZE(path)) > 0 &&
                    as_dock_drop_is_droppable_path(path)) {
                    any = TRUE;
                    break;
                }
            }
            GlobalUnlock(med.hGlobal);
        }
    }
    ReleaseStgMedium(&med);
    return any;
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
    if (r == 0) free(t);
    return (ULONG)r;
}

static HRESULT STDMETHODCALLTYPE drop_drag_enter(IDropTarget *self, IDataObject *data,
    DWORD grfKeyState, POINTL pt, DWORD *pdwEffect)
{
    (void)grfKeyState;
    AsDockDropTarget *t = (AsDockDropTarget *)self;
    t->valid_drop = data_object_has_droppable_files(data);
    if (pdwEffect) {
        *pdwEffect = t->valid_drop ? DROPEFFECT_LINK : DROPEFFECT_NONE;
    }
    if (t->valid_drop && t->on_drag_over) {
        POINT cpt = { pt.x, pt.y };
        ScreenToClient(t->hwnd, &cpt);
        t->on_drag_over(cpt, t->ctx);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE drop_drag_over(IDropTarget *self, DWORD grfKeyState,
    POINTL pt, DWORD *pdwEffect)
{
    (void)grfKeyState;
    AsDockDropTarget *t = (AsDockDropTarget *)self;
    if (pdwEffect) {
        *pdwEffect = t->valid_drop ? DROPEFFECT_LINK : DROPEFFECT_NONE;
    }
    if (t->valid_drop && t->on_drag_over) {
        POINT cpt = { pt.x, pt.y };
        ScreenToClient(t->hwnd, &cpt);
        t->on_drag_over(cpt, t->ctx);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE drop_drag_leave(IDropTarget *self)
{
    AsDockDropTarget *t = (AsDockDropTarget *)self;
    if (t->valid_drop && t->on_drag_over) t->on_drag_over((POINT){ -1, -1 }, t->ctx);
    t->valid_drop = FALSE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE drop_on_drop(IDropTarget *self, IDataObject *data,
    DWORD grfKeyState, POINTL pt, DWORD *pdwEffect)
{
    (void)grfKeyState;
    AsDockDropTarget *t = (AsDockDropTarget *)self;
    BOOL valid = data_object_has_droppable_files(data);
    if (t->valid_drop && t->on_drag_over) t->on_drag_over((POINT){ -1, -1 }, t->ctx);
    t->valid_drop = FALSE;

    if (!valid || !t->on_drop) {
        if (pdwEffect) *pdwEffect = DROPEFFECT_NONE;
        return S_OK;
    }

    FORMATETC fmt = { CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM med = {0};
    if (SUCCEEDED(data->lpVtbl->GetData(data, &fmt, &med))) {
        if (med.tymed == TYMED_HGLOBAL && med.hGlobal) {
            HDROP hdrop = (HDROP)GlobalLock(med.hGlobal);
            if (hdrop) {
                wchar_t storage[AS_MAX_DROP_FILES][AS_PATH_CAP];
                const wchar_t *ptrs[AS_MAX_DROP_FILES];
                int out_count = 0;

                UINT total = DragQueryFileW(hdrop, 0xFFFFFFFFu, NULL, 0);
                for (UINT i = 0; i < total && out_count < AS_MAX_DROP_FILES; i++) {
                    if (DragQueryFileW(hdrop, i, storage[out_count], AS_PATH_CAP) > 0 &&
                        as_dock_drop_is_droppable_path(storage[out_count])) {
                        ptrs[out_count] = storage[out_count];
                        out_count++;
                    }
                }
                GlobalUnlock(med.hGlobal);

                if (out_count > 0) {
                    POINT cpt = { pt.x, pt.y };
                    ScreenToClient(t->hwnd, &cpt);
                    t->on_drop(ptrs, out_count, cpt, t->ctx);
                }
            }
        }
        ReleaseStgMedium(&med);
    }

    if (pdwEffect) *pdwEffect = DROPEFFECT_LINK;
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

BOOL as_dock_drop_register(HWND hwnd, AsDockFilesDropCallback on_drop, AsDockDragOverCallback on_drag_over, void *ctx)
{
    if (!hwnd || !IsWindow(hwnd)) return FALSE;
    as_dock_drop_revoke(hwnd);

    AsDockDropTarget *t = (AsDockDropTarget *)calloc(1, sizeof(AsDockDropTarget));
    if (!t) return FALSE;
    t->iface.lpVtbl = &g_drop_vtbl;
    t->ref_count = 1;
    t->hwnd = hwnd;
    t->on_drop = on_drop;
    t->on_drag_over = on_drag_over;
    t->ctx = ctx;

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
