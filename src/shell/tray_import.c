#include "tray_import.h"
#include <shlobj.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum {
    k_chunk_bytes = 1 << 20,
    /* A record that starts in the last bytes of a chunk is read again at the
       start of the next one; duplicates are removed by identity. */
    k_overlap_bytes = ((AS_TRAY_IMPORT_PREFIX + AS_TRAY_IMPORT_RECORD + 7) / 8) * 8
};

static UINT64 rd64(const BYTE *p)
{
    UINT64 v;
    memcpy(&v, p, sizeof(v));
    return v;
}

static UINT rd32(const BYTE *p)
{
    UINT v;
    memcpy(&v, p, sizeof(v));
    return v;
}

/* Class signature words point into a loaded module (x64 user space top) */
static BOOL module_pointer(UINT64 v)
{
    return v >= 0x00007FF000000000ull && v < 0x0000800000000000ull;
}

static BOOL plausible_sig(UINT64 a, UINT64 b, UINT64 c)
{
    if (!module_pointer(a) || !module_pointer(b) || !module_pointer(c)) return FALSE;
    UINT64 lo = a < b ? (a < c ? a : c) : (b < c ? b : c);
    UINT64 hi = a > b ? (a > c ? a : c) : (b > c ? b : c);
    return hi - lo < 0x10000ull;
}

BOOL as_tray_import_learn(const BYTE *buf, size_t len,
    const AsTrayImportAnchor *anchors, int anchor_count, AsTrayImportSig *out_sig)
{
    if (!buf || !anchors || anchor_count <= 0 || !out_sig) return FALSE;
    if (len < AS_TRAY_IMPORT_PREFIX + AS_TRAY_IMPORT_RECORD) return FALSE;
    for (size_t i = AS_TRAY_IMPORT_PREFIX; i + AS_TRAY_IMPORT_RECORD <= len; i += 8) {
        const BYTE *rec = buf + i;
        UINT64 s0 = rd64(rec - 32);
        if (!module_pointer(s0)) continue;
        UINT64 hwnd = rd64(rec);
        if (!hwnd) continue;
        for (int k = 0; k < anchor_count; k++) {
            const AsTrayImportAnchor *a = &anchors[k];
            if (a->hwnd != hwnd || !a->callback) continue;
            if (rd32(rec + AS_TRAY_IMPORT_OFF_UID) != a->uid) continue;
            if (rd32(rec + AS_TRAY_IMPORT_OFF_VERSION) != a->version) continue;
            if (rd32(rec + AS_TRAY_IMPORT_OFF_CALLBACK) != a->callback) continue;
            if (a->has_guid && memcmp(rec + AS_TRAY_IMPORT_OFF_GUID, &a->guid, sizeof(GUID)) != 0) continue;
            UINT64 s1 = rd64(rec - 24), s2 = rd64(rec - 16);
            if (!plausible_sig(s0, s1, s2)) continue;
            out_sig->v[0] = s0;
            out_sig->v[1] = s1;
            out_sig->v[2] = s2;
            return TRUE;
        }
    }
    return FALSE;
}

int as_tray_import_extract(const BYTE *buf, size_t len, const AsTrayImportSig *sig,
    AsTrayImportRecord *out, int count, int cap)
{
    if (!buf || !sig || !out || count < 0) return count < 0 ? 0 : count;
    for (size_t i = 0; i + AS_TRAY_IMPORT_PREFIX + AS_TRAY_IMPORT_RECORD <= len && count < cap; i += 8) {
        if (rd64(buf + i) != sig->v[0] || rd64(buf + i + 8) != sig->v[1] ||
            rd64(buf + i + 16) != sig->v[2]) continue;
        const BYTE *rec = buf + i + AS_TRAY_IMPORT_PREFIX;
        AsTrayImportRecord *r = &out[count];
        memset(r, 0, sizeof(*r));
        r->hwnd = rd64(rec);
        r->uid = rd32(rec + AS_TRAY_IMPORT_OFF_UID);
        memcpy(&r->guid, rec + AS_TRAY_IMPORT_OFF_GUID, sizeof(GUID));
        static const GUID zero = { 0, 0, 0, { 0, 0, 0, 0, 0, 0, 0, 0 } };
        r->has_guid = memcmp(&r->guid, &zero, sizeof(GUID)) != 0;
        r->version = rd32(rec + AS_TRAY_IMPORT_OFF_VERSION);
        r->callback = rd32(rec + AS_TRAY_IMPORT_OFF_CALLBACK);
        r->shown = rd64(rec + AS_TRAY_IMPORT_OFF_VIEW) != 0;
        r->icon = rd64(rec + AS_TRAY_IMPORT_OFF_ICON);
        memcpy(r->exe_buf, rec + AS_TRAY_IMPORT_OFF_EXE, sizeof(r->exe_buf));
        r->exe_len = rd64(rec + AS_TRAY_IMPORT_OFF_EXE + 16);
        r->exe_cap = rd64(rec + AS_TRAY_IMPORT_OFF_EXE + 24);
        if (!r->hwnd) continue;
        count++;
    }
    return count;
}

/* ---------------------------------------------------------------------- */

typedef BOOL (*AsChunkFn)(const BYTE *buf, size_t len, void *ctx);

static void walk_private_memory(HANDLE proc, BYTE *chunk, AsChunkFn fn, void *ctx)
{
    MEMORY_BASIC_INFORMATION mbi;
    UINT_PTR addr = 0;
    while (VirtualQueryEx(proc, (LPCVOID)addr, &mbi, sizeof(mbi)) == sizeof(mbi)) {
        UINT_PTR base = (UINT_PTR)mbi.BaseAddress;
        SIZE_T size = mbi.RegionSize;
        if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE && mbi.Protect == PAGE_READWRITE) {
            for (SIZE_T off = 0; off < size; off += k_chunk_bytes - k_overlap_bytes) {
                SIZE_T want = size - off;
                if (want > k_chunk_bytes) want = k_chunk_bytes;
                SIZE_T got = 0;
                if (ReadProcessMemory(proc, (LPCVOID)(base + off), chunk, want, &got) && got) {
                    if (!fn(chunk, got, ctx)) return;
                }
                if (want < k_chunk_bytes) break;
            }
        }
        UINT_PTR next = base + size;
        if (next <= addr) break;
        addr = next;
    }
}

typedef struct {
    const AsTrayImportAnchor *anchors;
    int anchor_count;
    AsTrayImportSig sig;
    BOOL learned;
    AsTrayImportRecord *raw;
    int raw_count;
    int raw_cap;
} AsScanCtx;

static BOOL learn_chunk(const BYTE *buf, size_t len, void *ctx)
{
    AsScanCtx *c = (AsScanCtx *)ctx;
    c->learned = as_tray_import_learn(buf, len, c->anchors, c->anchor_count, &c->sig);
    return !c->learned;
}

static BOOL extract_chunk(const BYTE *buf, size_t len, void *ctx)
{
    AsScanCtx *c = (AsScanCtx *)ctx;
    c->raw_count = as_tray_import_extract(buf, len, &c->sig, c->raw, c->raw_count, c->raw_cap);
    return c->raw_count < c->raw_cap;
}

void as_tray_import_resolve_path(const wchar_t *in, wchar_t *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!in) return;
    const wchar_t *close = in[0] == L'{' ? wcschr(in, L'}') : NULL;
    if (close && close - in == 37) {
        wchar_t guid_text[39];
        memcpy(guid_text, in, 38 * sizeof(wchar_t));
        guid_text[38] = 0;
        GUID id;
        PWSTR folder = NULL;
        if (SUCCEEDED(CLSIDFromString(guid_text, &id)) &&
            SUCCEEDED(SHGetKnownFolderPath(&id, 0, NULL, &folder)) && folder) {
            _snwprintf(out, cap, L"%s%s", folder, close + 1);
            out[cap - 1] = 0;
            CoTaskMemFree(folder);
            return;
        }
        if (folder) CoTaskMemFree(folder);
    }
    wcsncpy(out, in, cap - 1);
    out[cap - 1] = 0;
}

/* Explorer keeps the exe as an MSVC std::wstring: text inline while it fits
   in 8 wchar_t (capacity 7), otherwise the first 8 bytes point to it. */
static void read_exe(HANDLE proc, AsTrayImportRecord *r)
{
    wchar_t raw[260];
    raw[0] = 0;
    UINT64 n = r->exe_len;
    if (n == 0 || n >= ARRAYSIZE(raw) || r->exe_cap < n) return;
    if (r->exe_cap < 8) {
        memcpy(raw, r->exe_buf, (size_t)n * sizeof(wchar_t));
    } else {
        UINT64 p = rd64(r->exe_buf);
        SIZE_T got = 0;
        if (!ReadProcessMemory(proc, (LPCVOID)(UINT_PTR)p, raw, (SIZE_T)n * sizeof(wchar_t), &got) ||
            got != (SIZE_T)n * sizeof(wchar_t)) return;
    }
    raw[n] = 0;
    for (UINT64 i = 0; i < n; i++) {
        if (raw[i] < 32) return;
    }
    as_tray_import_resolve_path(raw, r->exe, ARRAYSIZE(r->exe));
}

static BOOL same_identity(const AsTrayImportRecord *a, const AsTrayImportRecord *b)
{
    if (a->has_guid || b->has_guid) {
        return a->has_guid && b->has_guid && IsEqualGUID(&a->guid, &b->guid);
    }
    return a->hwnd == b->hwnd && a->uid == b->uid;
}

int as_tray_import_scan(DWORD explorer_pid, const AsTrayImportAnchor *anchors, int anchor_count,
    AsTrayImportRecord *out, int cap)
{
    if (!explorer_pid || !anchors || anchor_count <= 0 || !out || cap <= 0) return 0;
    HANDLE proc = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, explorer_pid);
    if (!proc) return -1;
    BYTE *chunk = (BYTE *)VirtualAlloc(NULL, k_chunk_bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    int raw_cap = 512;
    AsTrayImportRecord *raw = (AsTrayImportRecord *)calloc((size_t)raw_cap, sizeof(*raw));
    int n = 0;
    if (chunk && raw) {
        AsScanCtx ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.anchors = anchors;
        ctx.anchor_count = anchor_count;
        ctx.raw = raw;
        ctx.raw_cap = raw_cap;
        walk_private_memory(proc, chunk, learn_chunk, &ctx);
        if (!ctx.learned) {
            n = -2;
        } else {
            walk_private_memory(proc, chunk, extract_chunk, &ctx);
            for (int i = 0; i < ctx.raw_count && n < cap; i++) {
                AsTrayImportRecord *r = &raw[i];
                if (!r->shown || !r->callback || r->hwnd > 0xFFFFFFFFull) continue;
                HWND owner = (HWND)(UINT_PTR)r->hwnd;
                if (!IsWindow(owner)) continue;
                DWORD pid = 0;
                GetWindowThreadProcessId(owner, &pid);
                if (!pid || pid == explorer_pid) continue;
                BOOL dup = FALSE;
                for (int k = 0; k < n; k++) {
                    if (same_identity(&out[k], r)) { dup = TRUE; break; }
                }
                if (dup) continue;
                read_exe(proc, r);
                out[n++] = *r;
            }
        }
    }
    if (raw) free(raw);
    if (chunk) VirtualFree(chunk, 0, MEM_RELEASE);
    CloseHandle(proc);
    return n;
}
