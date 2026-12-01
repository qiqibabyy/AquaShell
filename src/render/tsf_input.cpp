#include "tsf_input.h"
#include <msctf.h>
#include <textstor.h>
#include <olectl.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifndef TS_SS_NOHIDDENCARET
#define TS_SS_NOHIDDENCARET 0x20
#endif

/* Explicit GUID constants so linking never depends on optional msctf import libraries */
static const CLSID k_clsid_tf_thread_mgr = {
    0x529A9E6Bu, 0x6587u, 0x4F23u, { 0xABu, 0x9Eu, 0x9Cu, 0x7Du, 0x68u, 0x3Eu, 0x3Cu, 0x50u }
};
static const IID k_iid_tf_thread_mgr = {
    0xAA80E801u, 0x2021u, 0x11D2u, { 0x93u, 0xE0u, 0x00u, 0x60u, 0xB0u, 0x67u, 0xB8u, 0x6Eu }
};
static const IID k_iid_text_store_acp = {
    0x28888FE3u, 0xC2A0u, 0x483Au, { 0xA3u, 0xEAu, 0x8Cu, 0xB1u, 0xCEu, 0x51u, 0xFFu, 0x3Du }
};
static const IID k_iid_text_store_acp_sink = {
    0x22D44C94u, 0xA419u, 0x4542u, { 0xA2u, 0x72u, 0xAEu, 0x26u, 0x09u, 0x3Eu, 0xCEu, 0xCFu }
};
static const IID k_iid_tf_ctx_owner_comp_sink = {
    0x5F20AA40u, 0xB57Au, 0x4F34u, { 0x96u, 0xABu, 0x35u, 0x76u, 0xF3u, 0x77u, 0xCCu, 0x79u }
};
static const IID k_iid_tf_range_acp = {
    0x057A6296u, 0x029Bu, 0x4154u, { 0xB7u, 0x9Au, 0x0Du, 0x46u, 0x1Du, 0x4Eu, 0xA9u, 0x4Cu }
};

static const TsViewCookie k_view_cookie = 1;

class AsTextStore final : public ITextStoreACP, public ITfContextOwnerCompositionSink {
public:
    HWND hwnd = nullptr;
    wchar_t *buf = nullptr;
    size_t cap = 0;
    AsTsfTextChangedCallback on_changed = nullptr;
    AsTsfGetRectsCallback get_rects = nullptr;
    void *ctx = nullptr;

    ITextStoreACPSink *sink = nullptr;
    DWORD sink_mask = 0;
    DWORD lock_type = 0;
    BOOL pending_lock = FALSE;
    DWORD pending_lock_flags = 0;

    LONG sel_start = 0;
    LONG sel_end = 0;
    BOOL composing = FALSE;
    LONG comp_start = 0;
    LONG comp_end = 0;
    BOOL dirty_in_lock = FALSE;

    AsTextStore() : ref_count_(1) {}

    static void *operator new(size_t n) { return calloc(1, n); }
    static void operator delete(void *p) { free(p); }

    ~AsTextStore()
    {
        if (sink) {
            sink->Release();
            sink = nullptr;
        }
    }

    LONG text_len() const
    {
        return buf ? (LONG)wcslen(buf) : 0;
    }

    void clamp_selection()
    {
        LONG n = text_len();
        if (sel_start < 0) sel_start = 0;
        if (sel_end < 0) sel_end = 0;
        if (sel_start > n) sel_start = n;
        if (sel_end > n) sel_end = n;
        if (sel_start > sel_end) {
            LONG t = sel_start;
            sel_start = sel_end;
            sel_end = t;
        }
    }

    /* IUnknown */
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, k_iid_text_store_acp)) {
            *ppv = static_cast<ITextStoreACP *>(this);
            AddRef();
            return S_OK;
        }
        if (IsEqualIID(riid, k_iid_tf_ctx_owner_comp_sink)) {
            *ppv = static_cast<ITfContextOwnerCompositionSink *>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return (ULONG)InterlockedIncrement(&ref_count_);
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        ULONG c = (ULONG)InterlockedDecrement(&ref_count_);
        if (c == 0) delete this;
        return c;
    }

    /* ITextStoreACP */
    HRESULT STDMETHODCALLTYPE AdviseSink(REFIID riid, IUnknown *punk, DWORD dwMask) override
    {
        if (!IsEqualIID(riid, k_iid_text_store_acp_sink) || !punk) return E_INVALIDARG;
        if (sink) {
            if (sink == static_cast<void *>(punk)) {
                sink_mask = dwMask;
                return S_OK;
            }
            return CONNECT_E_ADVISELIMIT;
        }
        HRESULT hr = punk->QueryInterface(k_iid_text_store_acp_sink, (void **)&sink);
        if (FAILED(hr)) return hr;
        sink_mask = dwMask;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE UnadviseSink(IUnknown *punk) override
    {
        if (!sink || !punk) return CONNECT_E_NOCONNECTION;
        IUnknown *sunk = nullptr;
        IUnknown *punk_id = nullptr;
        sink->QueryInterface(IID_IUnknown, (void **)&sunk);
        punk->QueryInterface(IID_IUnknown, (void **)&punk_id);
        BOOL same = (sunk == punk_id);
        if (sunk) sunk->Release();
        if (punk_id) punk_id->Release();
        if (!same) return CONNECT_E_NOCONNECTION;
        sink->Release();
        sink = nullptr;
        sink_mask = 0;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE RequestLock(DWORD dwLockFlags, HRESULT *phrSession) override
    {
        if (!phrSession) return E_INVALIDARG;
        *phrSession = E_FAIL;
        if (!sink) return E_UNEXPECTED;

        if (lock_type != 0) {
            if (dwLockFlags & TS_LF_SYNC) {
                *phrSession = TS_E_SYNCHRONOUS;
                return S_OK;
            }
            pending_lock = TRUE;
            pending_lock_flags = dwLockFlags;
            *phrSession = TS_S_ASYNC;
            return S_OK;
        }

        lock_type = dwLockFlags & TS_LF_READWRITE;
        dirty_in_lock = FALSE;
        *phrSession = sink->OnLockGranted(lock_type);
        BOOL notify_ui = dirty_in_lock;
        dirty_in_lock = FALSE;
        lock_type = 0;

        if (notify_ui && on_changed) {
            on_changed(ctx);
        }

        while (pending_lock && sink) {
            DWORD next_flags = pending_lock_flags;
            pending_lock = FALSE;
            pending_lock_flags = 0;
            lock_type = next_flags & TS_LF_READWRITE;
            dirty_in_lock = FALSE;
            sink->OnLockGranted(lock_type);
            BOOL next_ui = dirty_in_lock;
            dirty_in_lock = FALSE;
            lock_type = 0;
            if (next_ui && on_changed) on_changed(ctx);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetStatus(TS_STATUS *pdcs) override
    {
        if (!pdcs) return E_INVALIDARG;
        pdcs->dwDynamicFlags = 0;
        pdcs->dwStaticFlags = TS_SS_NOHIDDENCARET;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE QueryInsert(LONG acpTestStart, LONG acpTestEnd, ULONG cch,
        LONG *pacpResultStart, LONG *pacpResultEnd) override
    {
        (void)cch;
        LONG n = text_len();
        if (acpTestStart < 0 || acpTestStart > acpTestEnd || acpTestEnd > n) return E_INVALIDARG;
        if (pacpResultStart) *pacpResultStart = acpTestStart;
        if (pacpResultEnd) *pacpResultEnd = acpTestEnd;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetSelection(ULONG ulIndex, ULONG ulCount,
        TS_SELECTION_ACP *pSelection, ULONG *pcFetched) override
    {
        if (!pSelection || !pcFetched) return E_INVALIDARG;
        *pcFetched = 0;
        if ((lock_type & TS_LF_READ) == 0) return TS_E_NOLOCK;
        if (ulCount == 0) return S_OK;
        if (ulIndex != 0 && ulIndex != TS_DEFAULT_SELECTION) return TS_E_NOSELECTION;

        clamp_selection();
        pSelection[0].acpStart = sel_start;
        pSelection[0].acpEnd = sel_end;
        pSelection[0].style.ase = TS_AE_END;
        pSelection[0].style.fInterimChar = FALSE;
        *pcFetched = 1;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetSelection(ULONG ulCount, const TS_SELECTION_ACP *pSelection) override
    {
        if ((lock_type & TS_LF_READWRITE) != TS_LF_READWRITE) return TS_E_NOLOCK;
        if (ulCount != 1 || !pSelection) return E_INVALIDARG;
        LONG n = text_len();
        LONG s = pSelection[0].acpStart;
        LONG e = pSelection[0].acpEnd;
        if (s < 0) s = 0;
        if (e < 0) e = 0;
        if (s > n) s = n;
        if (e > n) e = n;
        if (s > e) { LONG t = s; s = e; e = t; }
        sel_start = s;
        sel_end = e;
        dirty_in_lock = TRUE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetText(LONG acpStart, LONG acpEnd,
        WCHAR *pchPlain, ULONG cchPlainReq, ULONG *pcchPlainRet,
        TS_RUNINFO *prgRunInfo, ULONG cRunInfoReq, ULONG *pcRunInfoRet,
        LONG *pacpNext) override
    {
        if ((lock_type & TS_LF_READ) == 0) return TS_E_NOLOCK;
        LONG n = text_len();
        if (acpStart < 0 || acpStart > n) return TS_E_INVALIDPOS;
        if (acpEnd == -1 || acpEnd > n) acpEnd = n;
        if (acpEnd < acpStart) return TS_E_INVALIDPOS;

        ULONG avail = (ULONG)(acpEnd - acpStart);
        ULONG copy_n = avail;
        if (pchPlain && cchPlainReq < copy_n) copy_n = cchPlainReq;
        if (!pchPlain && cchPlainReq == 0) copy_n = 0;

        if (pchPlain && copy_n > 0) {
            memcpy(pchPlain, buf + acpStart, (size_t)copy_n * sizeof(WCHAR));
        }
        if (pcchPlainRet) *pcchPlainRet = copy_n;

        if (prgRunInfo && cRunInfoReq > 0) {
            if (copy_n > 0) {
                prgRunInfo[0].uCount = copy_n;
                prgRunInfo[0].type = TS_RT_PLAIN;
                if (pcRunInfoRet) *pcRunInfoRet = 1;
            } else {
                if (pcRunInfoRet) *pcRunInfoRet = 0;
            }
        } else if (pcRunInfoRet) {
            *pcRunInfoRet = 0;
        }

        if (pacpNext) *pacpNext = acpStart + (LONG)copy_n;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetText(DWORD dwFlags, LONG acpStart, LONG acpEnd,
        const WCHAR *pchText, ULONG cch, TS_TEXTCHANGE *pChange) override
    {
        (void)dwFlags;
        if ((lock_type & TS_LF_READWRITE) != TS_LF_READWRITE) return TS_E_NOLOCK;
        if (!buf || cap < 2) return E_FAIL;

        LONG n = text_len();
        if (acpStart < 0 || acpStart > n) return TS_E_INVALIDPOS;
        if (acpEnd == -1 || acpEnd > n) acpEnd = n;
        if (acpEnd < acpStart) return TS_E_INVALIDPOS;

        LONG tail = n - acpEnd;
        LONG max_insert = (LONG)(cap - 1) - acpStart - tail;
        if (max_insert < 0) max_insert = 0;
        ULONG ins = cch;
        if ((LONG)ins > max_insert) ins = (ULONG)max_insert;

        memmove(buf + acpStart + ins, buf + acpEnd, (size_t)(tail + 1) * sizeof(wchar_t));
        if (ins > 0 && pchText) {
            memcpy(buf + acpStart, pchText, (size_t)ins * sizeof(wchar_t));
        }
        buf[cap - 1] = 0;

        LONG new_end = acpStart + (LONG)ins;
        sel_start = new_end;
        sel_end = new_end;
        if (pChange) {
            pChange->acpStart = acpStart;
            pChange->acpOldEnd = acpEnd;
            pChange->acpNewEnd = new_end;
        }
        dirty_in_lock = TRUE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetFormattedText(LONG, LONG, IDataObject **) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetEmbedded(LONG, REFGUID, REFIID, IUnknown **) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueryInsertEmbedded(const GUID *, const FORMATETC *, WINBOOL *pf) override
    {
        if (pf) *pf = FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE InsertEmbedded(DWORD, LONG, LONG, IDataObject *, TS_TEXTCHANGE *) override { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE InsertTextAtSelection(DWORD dwFlags, const WCHAR *pchText, ULONG cch,
        LONG *pacpStart, LONG *pacpEnd, TS_TEXTCHANGE *pChange) override
    {
        if ((lock_type & TS_LF_READWRITE) != TS_LF_READWRITE) return TS_E_NOLOCK;
        clamp_selection();

        LONG s = sel_start;
        LONG e = sel_end;
        if (dwFlags & TS_IAS_QUERYONLY) {
            if (pacpStart) *pacpStart = s;
            if (pacpEnd) *pacpEnd = e;
            return S_OK;
        }

        TS_TEXTCHANGE tc = {};
        HRESULT hr = SetText(0, s, e, pchText, cch, &tc);
        if (FAILED(hr)) return hr;

        if (!(dwFlags & TS_IAS_NOQUERY)) {
            if (pacpStart) *pacpStart = tc.acpStart;
            if (pacpEnd) *pacpEnd = tc.acpNewEnd;
        }
        if (pChange) *pChange = tc;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE InsertEmbeddedAtSelection(DWORD, IDataObject *, LONG *, LONG *, TS_TEXTCHANGE *) override
    {
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE RequestSupportedAttrs(DWORD, ULONG, const TS_ATTRID *) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE RequestAttrsAtPosition(LONG, ULONG, const TS_ATTRID *, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE RequestAttrsTransitioningAtPosition(LONG, ULONG, const TS_ATTRID *, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE FindNextAttrTransition(LONG, LONG, ULONG, const TS_ATTRID *, DWORD,
        LONG *pacpNext, WINBOOL *pfFound, LONG *plFoundOffset) override
    {
        if (pacpNext) *pacpNext = 0;
        if (pfFound) *pfFound = FALSE;
        if (plFoundOffset) *plFoundOffset = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE RetrieveRequestedAttrs(ULONG, TS_ATTRVAL *, ULONG *pcFetched) override
    {
        if (pcFetched) *pcFetched = 0;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetEndACP(LONG *pacp) override
    {
        if ((lock_type & TS_LF_READ) == 0) return TS_E_NOLOCK;
        if (!pacp) return E_INVALIDARG;
        *pacp = text_len();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetActiveView(TsViewCookie *pvcView) override
    {
        if (!pvcView) return E_INVALIDARG;
        *pvcView = k_view_cookie;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetACPFromPoint(TsViewCookie, const POINT *, DWORD, LONG *pacp) override
    {
        if (!pacp) return E_INVALIDARG;
        *pacp = sel_end;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetTextExt(TsViewCookie vcView, LONG acpStart, LONG acpEnd,
        RECT *prc, WINBOOL *pfClipped) override
    {
        (void)acpStart; (void)acpEnd;
        if (vcView != k_view_cookie || !prc || !pfClipped) return E_INVALIDARG;
        if ((lock_type & TS_LF_READ) == 0) return TS_E_NOLOCK;
        RECT caret_rc = {}, box_rc = {};
        if (get_rects) get_rects(ctx, &caret_rc, &box_rc);
        *prc = caret_rc;
        *pfClipped = FALSE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetScreenExt(TsViewCookie vcView, RECT *prc) override
    {
        if (vcView != k_view_cookie || !prc) return E_INVALIDARG;
        RECT caret_rc = {}, box_rc = {};
        if (get_rects) get_rects(ctx, &caret_rc, &box_rc);
        *prc = box_rc;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetWnd(TsViewCookie vcView, HWND *phwnd) override
    {
        if (vcView != k_view_cookie || !phwnd) return E_INVALIDARG;
        *phwnd = hwnd;
        return S_OK;
    }

    /* ITfContextOwnerCompositionSink */
    void update_comp_range(ITfRange *range)
    {
        if (!range) return;
        ITfRangeACP *racp = nullptr;
        if (SUCCEEDED(range->QueryInterface(k_iid_tf_range_acp, (void **)&racp)) && racp) {
            LONG acp = 0, len = 0;
            if (SUCCEEDED(racp->GetExtent(&acp, &len))) {
                comp_start = acp;
                comp_end = acp + len;
            }
            racp->Release();
        }
    }

    HRESULT STDMETHODCALLTYPE OnStartComposition(ITfCompositionView *pComp, WINBOOL *pfOk) override
    {
        if (pfOk) *pfOk = TRUE;
        composing = TRUE;
        comp_start = sel_start;
        comp_end = sel_end;
        if (pComp) {
            ITfRange *r = nullptr;
            if (SUCCEEDED(pComp->GetRange(&r)) && r) {
                update_comp_range(r);
                r->Release();
            }
        }
        dirty_in_lock = TRUE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnUpdateComposition(ITfCompositionView *pComp, ITfRange *pRangeNew) override
    {
        composing = TRUE;
        if (pRangeNew) {
            update_comp_range(pRangeNew);
        } else if (pComp) {
            ITfRange *r = nullptr;
            if (SUCCEEDED(pComp->GetRange(&r)) && r) {
                update_comp_range(r);
                r->Release();
            }
        }
        dirty_in_lock = TRUE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnEndComposition(ITfCompositionView *pComp) override
    {
        (void)pComp;
        composing = FALSE;
        comp_start = 0;
        comp_end = 0;
        dirty_in_lock = TRUE;
        return S_OK;
    }

private:
    LONG ref_count_;
};

struct AsTsfInput {
    ITfThreadMgr *thread_mgr;
    ITfDocumentMgr *doc_mgr;
    ITfContext *context;
    AsTextStore *store;
    TfClientId client_id;
    TfEditCookie edit_cookie;
    BOOL active;
};

extern "C" AsTsfInput *as_tsf_create(
    HWND hwnd,
    wchar_t *text_buf,
    size_t text_cap,
    AsTsfTextChangedCallback on_changed,
    AsTsfGetRectsCallback get_rects,
    void *ctx)
{
    AsTsfInput *tsf = (AsTsfInput *)calloc(1, sizeof(AsTsfInput));
    if (!tsf) return nullptr;

    tsf->store = new AsTextStore();
    if (!tsf->store) {
        free(tsf);
        return nullptr;
    }
    tsf->store->hwnd = hwnd;
    tsf->store->buf = text_buf;
    tsf->store->cap = text_cap;
    tsf->store->on_changed = on_changed;
    tsf->store->get_rects = get_rects;
    tsf->store->ctx = ctx;

    HRESULT hr = CoCreateInstance(k_clsid_tf_thread_mgr, nullptr, CLSCTX_INPROC_SERVER,
        k_iid_tf_thread_mgr, (void **)&tsf->thread_mgr);
    if (FAILED(hr) || !tsf->thread_mgr) return tsf;

    hr = tsf->thread_mgr->Activate(&tsf->client_id);
    if (FAILED(hr)) {
        tsf->thread_mgr->Release();
        tsf->thread_mgr = nullptr;
        return tsf;
    }

    hr = tsf->thread_mgr->CreateDocumentMgr(&tsf->doc_mgr);
    if (FAILED(hr) || !tsf->doc_mgr) {
        tsf->thread_mgr->Deactivate();
        tsf->thread_mgr->Release();
        tsf->thread_mgr = nullptr;
        return tsf;
    }

    hr = tsf->doc_mgr->CreateContext(tsf->client_id, 0,
        static_cast<ITextStoreACP *>(tsf->store), &tsf->context, &tsf->edit_cookie);
    if (FAILED(hr) || !tsf->context) {
        tsf->doc_mgr->Release();
        tsf->doc_mgr = nullptr;
        tsf->thread_mgr->Deactivate();
        tsf->thread_mgr->Release();
        tsf->thread_mgr = nullptr;
        return tsf;
    }

    hr = tsf->doc_mgr->Push(tsf->context);
    if (FAILED(hr)) {
        tsf->context->Release();
        tsf->context = nullptr;
        tsf->doc_mgr->Release();
        tsf->doc_mgr = nullptr;
        tsf->thread_mgr->Deactivate();
        tsf->thread_mgr->Release();
        tsf->thread_mgr = nullptr;
        return tsf;
    }

    tsf->active = TRUE;
    return tsf;
}

extern "C" void as_tsf_destroy(AsTsfInput *tsf)
{
    if (!tsf) return;
    if (tsf->active && tsf->thread_mgr) {
        tsf->thread_mgr->SetFocus(nullptr);
    }
    if (tsf->doc_mgr) {
        tsf->doc_mgr->Pop(TF_POPF_ALL);
        tsf->doc_mgr->Release();
        tsf->doc_mgr = nullptr;
    }
    if (tsf->context) {
        tsf->context->Release();
        tsf->context = nullptr;
    }
    if (tsf->thread_mgr) {
        tsf->thread_mgr->Deactivate();
        tsf->thread_mgr->Release();
        tsf->thread_mgr = nullptr;
    }
    if (tsf->store) {
        tsf->store->on_changed = nullptr;
        tsf->store->get_rects = nullptr;
        tsf->store->Release();
        tsf->store = nullptr;
    }
    free(tsf);
}

extern "C" BOOL as_tsf_is_active(const AsTsfInput *tsf)
{
    return (tsf && tsf->active) ? TRUE : FALSE;
}

extern "C" BOOL as_tsf_is_composing(const AsTsfInput *tsf)
{
    return (tsf && tsf->active && tsf->store && tsf->store->composing) ? TRUE : FALSE;
}

extern "C" void as_tsf_get_selection(const AsTsfInput *tsf, int *out_start, int *out_end)
{
    if (!tsf || !tsf->store) {
        if (out_start) *out_start = 0;
        if (out_end) *out_end = 0;
        return;
    }
    tsf->store->clamp_selection();
    if (out_start) *out_start = (int)tsf->store->sel_start;
    if (out_end) *out_end = (int)tsf->store->sel_end;
}

extern "C" void as_tsf_get_composition(const AsTsfInput *tsf, int *out_start, int *out_end)
{
    if (!tsf || !tsf->store || !tsf->store->composing) {
        if (out_start) *out_start = 0;
        if (out_end) *out_end = 0;
        return;
    }
    if (out_start) *out_start = (int)tsf->store->comp_start;
    if (out_end) *out_end = (int)tsf->store->comp_end;
}

extern "C" void as_tsf_on_focus(AsTsfInput *tsf, BOOL focused)
{
    if (!tsf || !tsf->active || !tsf->thread_mgr) return;
    tsf->thread_mgr->SetFocus(focused ? tsf->doc_mgr : nullptr);
}

extern "C" void as_tsf_notify_app_edit(AsTsfInput *tsf, int edit_start, int old_end, int new_end, int sel_start, int sel_end)
{
    if (!tsf || !tsf->store) return;
    tsf->store->sel_start = sel_start;
    tsf->store->sel_end = sel_end;
    tsf->store->clamp_selection();

    if (tsf->active && tsf->store->sink && tsf->store->lock_type == 0) {
        if (tsf->store->sink_mask & TS_AS_TEXT_CHANGE) {
            TS_TEXTCHANGE tc = { (LONG)edit_start, (LONG)old_end, (LONG)new_end };
            tsf->store->sink->OnTextChange(0, &tc);
        }
        if (tsf->store->sink_mask & TS_AS_SEL_CHANGE) {
            tsf->store->sink->OnSelectionChange();
        }
    }
}

extern "C" void as_tsf_notify_selection(AsTsfInput *tsf, int sel_start, int sel_end)
{
    if (!tsf || !tsf->store) return;
    tsf->store->sel_start = sel_start;
    tsf->store->sel_end = sel_end;
    tsf->store->clamp_selection();

    if (tsf->active && tsf->store->sink && tsf->store->lock_type == 0) {
        if (tsf->store->sink_mask & TS_AS_SEL_CHANGE) {
            tsf->store->sink->OnSelectionChange();
        }
    }
}

extern "C" void as_tsf_notify_layout_changed(AsTsfInput *tsf)
{
    if (!tsf || !tsf->active || !tsf->store || !tsf->store->sink || tsf->store->lock_type != 0) return;
    if (tsf->store->sink_mask & TS_AS_LAYOUT_CHANGE) {
        tsf->store->sink->OnLayoutChange(TS_LC_CHANGE, k_view_cookie);
    }
}
