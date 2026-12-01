// Read-only COM vtables verified against Open-Shell JumpLists.cpp and Windows 11 build 26100.
#include "jumplist.h"
#include "../core/log.h"
#include <objbase.h>
#include <shlobj.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <propkey.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stdio.h>
static const GUID custom_class={0x77f10cf0,0x3db5,0x4966,{0xb5,0x20,0xb7,0xc5,0x4f,0xd3,0x5e,0xd6}};
static const GUID auto_class={0xf0ae1542,0xf497,0x484b,{0xa1,0x75,0xa2,0x0d,0xb0,0x91,0x44,0xba}};
static const GUID custom_iid={0x507101cd,0xf6ad,0x46c8,{0x8e,0x20,0xee,0xb9,0xe6,0xba,0xc4,0x7f}};
static const GUID auto_iid={0xe9c5ef8d,0xfd41,0x4f72,{0xba,0x87,0xeb,0x03,0xba,0xd5,0x81,0x7c}};
struct Category { int type; union { LPWSTR name; int subtype; }; int count; int spare[10]; };
struct CustomList: IUnknown {
    virtual HRESULT STDMETHODCALLTYPE slot3()=0;
    virtual HRESULT STDMETHODCALLTYPE SetApplicationID(LPCWSTR)=0;
    virtual HRESULT STDMETHODCALLTYPE slot5()=0;
    virtual HRESULT STDMETHODCALLTYPE GetCategoryCount(UINT*)=0;
    virtual HRESULT STDMETHODCALLTYPE GetCategory(UINT,int,Category*)=0;
    virtual HRESULT STDMETHODCALLTYPE slot8()=0;
    virtual HRESULT STDMETHODCALLTYPE Enumerate(UINT,REFIID,void**)=0;
};
struct AutomaticList: IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Initialize(LPCWSTR,LPCWSTR,LPCWSTR)=0;
    virtual HRESULT STDMETHODCALLTYPE HasList(BOOL*)=0;
    virtual HRESULT STDMETHODCALLTYPE GetList(int,UINT,UINT,REFIID,void**)=0;
};

template <class T> struct ComPtr {
    T *p = nullptr;
    ~ComPtr() { if (p) p->Release(); }
    T *operator->() const { return p; }
    void **out() { return reinterpret_cast<void **>(&p); }
};

enum { k_per_file_max = 8 * 1024 * 1024, k_cache_count = 4 };
enum GroupRank { Custom, Pinned, Standard, Tasks };

static const wchar_t k_pinned[] = L"\u5DF2\u56FA\u5B9A";
static const wchar_t k_recent[] = L"\u6700\u8FD1";
static const wchar_t k_frequent[] = L"\u5E38\u7528";
static const wchar_t k_tasks[] = L"\u4EFB\u52A1";
static const wchar_t k_custom[] = L"\u8DF3\u8F6C\u5217\u8868";
static const PROPERTYKEY k_title = {{0xf29f85e0,0x4ff9,0x1068,{0xab,0x91,0x08,0x00,0x2b,0x27,0xb3,0xd9}},2};
static const GUID k_app_props = {0x9f4c2855,0x9f79,0x4b39,{0xa8,0xd0,0xe1,0xd4,0x2d,0xe1,0xd5,0xf3}};
static const PROPERTYKEY k_appid = {k_app_props,5};
static const PROPERTYKEY k_separator = {k_app_props,6};
static const PROPERTYKEY k_host = {k_app_props,14};
static const PROPERTYKEY k_activation = {k_app_props,20};

struct JumpRequest {
    wchar_t id[AS_PATH_CAP], exe[AS_PATH_CAP], shortcut[AS_PATH_CAP];
    AsJumpListMethod method;
    int limit;
    UINT dpi;
    HWND notify;
    UINT message;
    UINT_PTR token;
};

struct JumpItem {
    AsJumpEntry view;
    wchar_t path[AS_PATH_CAP], args[AS_PATH_CAP], work[AS_PATH_CAP];
    ITEMIDLIST *pidl;
    BYTE *link_bytes;
    UINT link_size;
};

struct JumpGroup {
    wchar_t title[160];
    GroupRank rank;
    int count;
};

struct AsJumpList {
    volatile LONG refs;
    JumpRequest request;
    ULONGLONG when;
    int groups, count;
    JumpGroup group[AS_JUMP_MAX_GROUPS];
    JumpItem items[AS_JUMP_MAX_ENTRIES];
};

static SRWLOCK g_lock = SRWLOCK_INIT;
static AsJumpList *g_cache[k_cache_count];
static UINT_PTR g_requested;
static LONG g_epoch;
static LONG g_workers;
static LONG g_com_unavailable;
static const wchar_t *k_chrome = L"Chrome";
static const wchar_t *k_edge = L"MSEdge";
static const wchar_t *k_explorer = L"Microsoft.Windows.Explorer";

static void free_item(JumpItem *item)
{
    as_bitmap_destroy(const_cast<AsBitmap *>(item->view.icon));
    CoTaskMemFree(item->pidl);
    free(item->link_bytes);
    memset(item, 0, sizeof(*item));
}

static AsJumpList *retain(AsJumpList *value)
{
    if (value) InterlockedIncrement(&value->refs);
    return value;
}

extern "C" void as_jump_list_release(AsJumpList *value)
{
    if (!value || InterlockedDecrement(&value->refs)) return;
    for (int i = 0; i < value->count; i++) free_item(&value->items[i]);
    free(value);
}

extern "C" int as_jump_list_count(const AsJumpList *value) { return value ? value->count : 0; }
extern "C" const AsJumpEntry *as_jump_list_entry(const AsJumpList *value, int index)
{
    return value && index >= 0 && index < value->count ? &value->items[index].view : nullptr;
}

extern "C" const wchar_t *as_jump_list_group(const AsJumpList *value, unsigned group)
{
    return value && group < static_cast<unsigned>(value->groups) ? value->group[group].title : L"";
}

static void localize(const wchar_t *input, wchar_t *out, int cap)
{
    if (!input || !*input) return;
    if (*input != L'@' || FAILED(SHLoadIndirectString(input, out, static_cast<UINT>(cap), nullptr))) {
        lstrcpynW(out, input, cap);
    }
}

static void get_prop_string(IPropertyStore *store, REFPROPERTYKEY key, wchar_t *out, int cap)
{
    PROPVARIANT p = {};
    if (store && SUCCEEDED(store->GetValue(key, &p)) && p.vt == VT_LPWSTR && p.pwszVal) {
        if (IsEqualPropertyKey(key, k_title)) localize(p.pwszVal, out, cap);
        else lstrcpynW(out, p.pwszVal, cap);
    }
    PropVariantClear(&p);
}

static int add_group(AsJumpList *value, GroupRank rank, const wchar_t *title)
{
    for (int i = 0; i < value->groups; i++) {
        if (value->group[i].rank == rank && !wcscmp(value->group[i].title, title)) return i;
    }
    int reserve = rank == Custom ? 4 : (rank == Pinned ? 3 : (rank == Standard ? 1 : 0));
    if (value->groups >= AS_JUMP_MAX_GROUPS - reserve) return -1;
    int pos = value->groups++;
    value->group[pos].rank = rank;
    localize(title, value->group[pos].title, ARRAYSIZE(value->group[pos].title));
    return pos;
}

static bool can_add(const AsJumpList *value, int group)
{
    if (group < 0 || value->group[group].count >= value->request.limit) return false;
    int reserve = value->group[group].rank == Tasks ? 0 : value->request.limit;
    return value->count < AS_JUMP_MAX_ENTRIES - reserve;
}

static void pack_link(IShellLinkW *link, JumpItem *item)
{
    ComPtr<IPersistStream> persist;
    if (FAILED(link->QueryInterface(IID_IPersistStream, persist.out()))) return;
    ComPtr<IStream> memory;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &memory.p)) ||
        FAILED(persist->Save(memory.p, FALSE))) return;
    STATSTG properties = {};
    HGLOBAL storage;
    if (FAILED(memory->Stat(&properties, STATFLAG_NONAME)) ||
        properties.cbSize.QuadPart > 128 * 1024 || !properties.cbSize.QuadPart ||
        FAILED(GetHGlobalFromStream(memory.p, &storage))) return;
    const void *src = GlobalLock(storage);
    if (!src) return;
    item->link_size = properties.cbSize.LowPart;
    item->link_bytes = static_cast<BYTE *>(malloc(item->link_size));
    if (item->link_bytes) memcpy(item->link_bytes, src, item->link_size);
    else item->link_size = 0;
    GlobalUnlock(storage);
}

static AsBitmap *icon_for_pidl(PCIDLIST_ABSOLUTE pidl, UINT dpi)
{
    if (!pidl) return nullptr;
    ComPtr<IShellItemImageFactory> factory;
    if (FAILED(SHCreateItemFromIDList(pidl, IID_IShellItemImageFactory, factory.out()))) return nullptr;
    int side = as_dpi_scale(16, dpi);
    HBITMAP image = nullptr;
    if (FAILED(factory->GetImage(SIZE{side, side}, SIIGBF_ICONONLY, &image)) || !image) return nullptr;
    AsBitmap *bmp = as_bitmap_from_hbitmap_sta(image, side);
    DeleteObject(image);
    return bmp;
}

static void stem(const wchar_t *path, wchar_t *out, int cap)
{
    const wchar_t *base = wcsrchr(path, L'\\');
    lstrcpynW(out, base && base[1] ? base + 1 : path, cap);
}

static void bind_names(JumpItem *item, PCIDLIST_ABSOLUTE pidl)
{
    if (!pidl) return;
    PWSTR name = nullptr;
    if (!item->view.label[0] && SUCCEEDED(SHGetNameFromIDList(pidl, SIGDN_NORMALDISPLAY, &name))) {
        lstrcpynW(item->view.label, name, ARRAYSIZE(item->view.label));
        CoTaskMemFree(name);
    }
    name = nullptr;
    if (SUCCEEDED(SHGetNameFromIDList(pidl, SIGDN_DESKTOPABSOLUTEPARSING, &name))) {
        if (!item->path[0]) lstrcpynW(item->path, name, ARRAYSIZE(item->path));
        else lstrcpynW(item->view.tooltip, name, ARRAYSIZE(item->view.tooltip));
        CoTaskMemFree(name);
    }
}

static void add_item(AsJumpList *value, int group, IUnknown *object)
{
    if (!object || !can_add(value, group)) return;
    JumpItem *item = &value->items[value->count];
    ComPtr<IShellLinkW> link;
    if (SUCCEEDED(object->QueryInterface(IID_IShellLinkW, link.out()))) {
        ComPtr<IPropertyStore> properties;
        if (SUCCEEDED(link->QueryInterface(IID_IPropertyStore, properties.out()))) {
            PROPVARIANT flag = {};
            item->view.separator = SUCCEEDED(properties->GetValue(k_separator, &flag)) &&
                flag.vt == VT_BOOL && flag.boolVal;
            PropVariantClear(&flag);
            get_prop_string(properties.p, k_title, item->view.label, ARRAYSIZE(item->view.label));
        }
        if (!item->view.separator) {
            link->GetPath(item->path, ARRAYSIZE(item->path), nullptr, SLGP_RAWPATH);
            link->GetArguments(item->args, ARRAYSIZE(item->args));
            link->GetWorkingDirectory(item->work, ARRAYSIZE(item->work));
            link->GetIDList(&item->pidl);
            bind_names(item, item->pidl);
            if (!item->view.label[0]) link->GetDescription(item->view.label, ARRAYSIZE(item->view.label));
            pack_link(link.p, item);
        }
    } else if (SUCCEEDED(SHGetIDListFromObject(object, &item->pidl))) {
        bind_names(item, item->pidl);
    }

    if (!item->view.separator) {
        if (!item->view.label[0]) stem(item->path, item->view.label, ARRAYSIZE(item->view.label));
        if (!item->view.label[0] || (!item->pidl && !item->path[0] && !item->link_bytes)) {
            free_item(item);
            return;
        }
        for (int i = 0; i < value->count; i++) {
            const JumpItem &other = value->items[i];
            GroupRank other_rank = value->group[other.view.group].rank;
            GroupRank this_rank = value->group[group].rank;
            if (item->path[0] &&
                (other.view.group == static_cast<unsigned>(group) || (this_rank == Standard && other_rank == Pinned)) &&
                !_wcsicmp(other.path, item->path) && !wcscmp(other.args, item->args)) {
                free_item(item);
                return;
            }
        }

        item->view.available = TRUE;
        if (item->path[0] && item->path[1] == L':' && GetDriveTypeW((wchar_t[4]){item->path[0],L':',L'\\',0}) == DRIVE_FIXED) {
            wchar_t target[AS_PATH_CAP];
            DWORD n = ExpandEnvironmentStringsW(item->path, target, ARRAYSIZE(target));
            if (n && n < ARRAYSIZE(target) && GetFileAttributesW(target) == INVALID_FILE_ATTRIBUTES &&
                (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND)) {
                item->view.available = FALSE;
            }
        }
        if (!item->view.tooltip[0]) lstrcpynW(item->view.tooltip,
            item->path[0] ? item->path : item->view.label, ARRAYSIZE(item->view.tooltip));
        if (item->view.available) item->view.icon = icon_for_pidl(item->pidl, value->request.dpi);
    }
    item->view.group = static_cast<unsigned>(group);
    value->group[group].count++;
    value->count++;
}

static void add_collection(AsJumpList *value, int group, IObjectCollection *c)
{
    UINT count = 0;
    if (!c || FAILED(c->GetCount(&count))) return;
    for (UINT i = 0; i < count && i < 256 && can_add(value, group); i++) {
        ComPtr<IUnknown> object;
        if (SUCCEEDED(c->GetAt(i, IID_IUnknown, object.out()))) add_item(value, group, object.p);
    }
}

static bool read_com(AsJumpList *value, const wchar_t *id)
{
    if (InterlockedCompareExchange(&g_com_unavailable, 0, 0)) return false;
    ComPtr<CustomList> custom;
    ComPtr<AutomaticList> automatic;
    HRESULT c = CoCreateInstance(custom_class, nullptr, CLSCTX_INPROC_SERVER, custom_iid, custom.out());
    HRESULT a = CoCreateInstance(auto_class, nullptr, CLSCTX_INPROC_SERVER, auto_iid, automatic.out());
    if (FAILED(c) && FAILED(a)) {
        InterlockedExchange(&g_com_unavailable, 1);
        as_log_info("jumplist: private COM unavailable custom=0x%08lX automatic=0x%08lX",
            static_cast<unsigned long>(c), static_cast<unsigned long>(a));
        return false;
    }
    UINT categories = 0;
    bool has_custom = SUCCEEDED(c) && SUCCEEDED(custom->SetApplicationID(id)) &&
        SUCCEEDED(custom->GetCategoryCount(&categories));
    bool has_auto = SUCCEEDED(a) && SUCCEEDED(automatic->Initialize(id, nullptr, nullptr));
    int known = 0, task = -1;
    for (UINT i = 0; has_custom && i < categories && i < 48; i++) {
        Category cat = {};
        if (FAILED(custom->GetCategory(i, 1, &cat))) continue;
        if (cat.type == 0) {
            int group = add_group(value, Custom, cat.name ? cat.name : k_custom);
            CoTaskMemFree(cat.name);
            ComPtr<IObjectCollection> items;
            if (can_add(value, group) && SUCCEEDED(custom->Enumerate(i, IID_IObjectCollection, items.out()))) {
                add_collection(value, group, items.p);
            }
        } else if (cat.type == 1 && (cat.subtype == 1 || cat.subtype == 2)) {
            known = 3 - cat.subtype;
        } else if (cat.type == 2 && task < 0) {
            task = static_cast<int>(i);
        }
    }
    if (has_auto) {
        ComPtr<IObjectCollection> pinned, recent;
        const UINT limit = static_cast<UINT>(value->request.limit);
        if (SUCCEEDED(automatic->GetList(0, limit, 1, IID_IObjectCollection, pinned.out()))) {
            add_collection(value, add_group(value, Pinned, k_pinned), pinned.p);
        }
        const int kind = known ? known : 1;
        if (SUCCEEDED(automatic->GetList(kind, limit * 2, 1, IID_IObjectCollection, recent.out()))) {
            add_collection(value, add_group(value, Standard, kind == 2 ? k_frequent : k_recent), recent.p);
        }
    }
    if (task >= 0) {
        ComPtr<IObjectCollection> items;
        if (SUCCEEDED(custom->Enumerate(static_cast<UINT>(task), IID_IObjectCollection, items.out()))) {
            add_collection(value, add_group(value, Tasks, k_tasks), items.p);
        }
    }
    return value->count > 0;
}

/* Windows hashes the uppercase UTF-16LE AppID, with an all-ones initial
   register and no final XOR. Chrome and MSEdge match their local filenames. */
static UINT64 app_hash(const wchar_t *id)
{
    wchar_t upper[AS_PATH_CAP];
    lstrcpynW(upper, id, ARRAYSIZE(upper));
    LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, id, -1, upper, ARRAYSIZE(upper), nullptr, nullptr, 0);
    UINT64 crc = UINT64_MAX;
    for (const wchar_t *p = upper; *p; p++) {
        UINT bits = static_cast<UINT>(*p);
        for (int n = 0; n < 16; n++, bits >>= 1) {
            bool set = ((crc ^ bits) & 1) != 0;
            crc >>= 1;
            if (set) crc ^= 0x92c64265d32139a4ULL;
        }
    }
    return crc;
}

static IStream *open_file_snapshot(const wchar_t *path)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return nullptr;
    LARGE_INTEGER length = {};
    DWORD n = 0;
    IStream *result = nullptr;
    if (GetFileSizeEx(file, &length) && length.QuadPart > 0 && length.QuadPart <= k_per_file_max) {
        DWORD size = length.LowPart;
        BYTE *bytes = static_cast<BYTE *>(malloc(size));
        if (bytes && ReadFile(file, bytes, size, &n, nullptr) && n == size) result = SHCreateMemStream(bytes, size);
        free(bytes);
    }
    CloseHandle(file);
    return result;
}

template<class T> static bool read_exact(IStream *s, T *value)
{
    ULONG n = 0;
    return SUCCEEDED(s->Read(value, sizeof(*value), &n)) && n == sizeof(*value);
}

static bool skip(IStream *s, LONGLONG bytes)
{
    LARGE_INTEGER distance;
    distance.QuadPart = bytes;
    return SUCCEEDED(s->Seek(distance, STREAM_SEEK_CUR, nullptr));
}

static bool copy_to_lock_bytes(IStream *in, ILockBytes **out)
{
    STATSTG stat = {};
    if (FAILED(in->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.QuadPart > k_per_file_max) return false;
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, stat.cbSize.LowPart);
    if (!memory) return false;
    void *dst = GlobalLock(memory);
    ULONG n = 0;
    bool ok = dst && SUCCEEDED(in->Read(dst, stat.cbSize.LowPart, &n)) && n == stat.cbSize.LowPart;
    if (dst) GlobalUnlock(memory);
    if (ok && SUCCEEDED(CreateILockBytesOnHGlobal(memory, TRUE, out))) return true;
    GlobalFree(memory);
    return false;
}

static bool read_link_object(IStream *stream, ComPtr<IPersistStream> &link)
{
    return SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IPersistStream, link.out())) &&
        SUCCEEDED(link->Load(stream));
}

static bool read_custom_entry(IStream *stream, AsJumpList *value, int group)
{
    GUID type;
    if (!read_exact(stream, &type)) return false;
    if (IsEqualGUID(type, CLSID_ShellLink)) {
        ComPtr<IPersistStream> link;
        if (!read_link_object(stream, link)) return false;
        add_item(value, group, link.p);
        return true;
    }
    if (!IsEqualGUID(type, CLSID_ShellItem)) return false;
    ComPtr<IPersistStream> saved_item;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellItem, nullptr, CLSCTX_INPROC_SERVER,
            IID_IPersistStream, saved_item.out()))) {
        if (FAILED(saved_item->Load(stream))) return false;
        add_item(value, group, saved_item.p);
        return true;
    }
    /* ILLoadFromStream's documented wire representation is a WORD size and
       a bounded IDList. Validate the item boundaries before passing to Shell. */
    USHORT size = 0;
    if (!read_exact(stream, &size) || size < sizeof(USHORT)) return false;
    auto *bytes = static_cast<BYTE *>(malloc(size));
    if (!bytes) return false;
    ULONG n = 0;
    bool valid = SUCCEEDED(stream->Read(bytes, size, &n)) && n == size;
    USHORT pos = 0;
    while (valid && pos <= size - sizeof(USHORT)) {
        USHORT item_size;
        memcpy(&item_size, bytes + pos, sizeof(item_size));
        if (!item_size) break;
        if (item_size < sizeof(USHORT) || item_size > size - pos - sizeof(USHORT)) {
            valid = false;
            break;
        }
        pos += item_size;
    }
    ComPtr<IShellItem> item;
    if (valid && pos == size - sizeof(USHORT) &&
        SUCCEEDED(SHCreateItemFromIDList(reinterpret_cast<PCIDLIST_ABSOLUTE>(bytes), IID_IShellItem, item.out()))) {
        add_item(value, group, item.p);
    }
    free(bytes);
    return valid && pos == size - sizeof(USHORT);
}

static int read_custom(AsJumpList *value, const wchar_t *path)
{
    ComPtr<IStream> file;
    file.p = open_file_snapshot(path);
    UINT32 version, categories, reserved;
    if (!file.p || !read_exact(file.p, &version) || version != 2 || !read_exact(file.p, &categories) ||
        categories > 64 || !read_exact(file.p, &reserved)) return 0;
    int known = 0;
    for (UINT32 i = 0; i < categories; i++) {
        UINT32 type, entries = 0, footer;
        if (!read_exact(file.p, &type) || type > 2) break;
        if (type == 1) {
            UINT32 id;
            if (!read_exact(file.p, &id)) break;
            if (id == 1 || id == 2) known = 3 - static_cast<int>(id);
        } else {
            wchar_t name[160] = {};
            if (type == 0) {
                UINT16 chars;
                if (!read_exact(file.p, &chars) || chars > 2048) break;
                UINT keep = chars < ARRAYSIZE(name) ? chars : ARRAYSIZE(name) - 1;
                ULONG n = 0;
                if (FAILED(file->Read(name, keep * sizeof(wchar_t), &n)) || n != keep * sizeof(wchar_t) ||
                    !skip(file.p, (chars - keep) * sizeof(wchar_t))) break;
            }
            if (!read_exact(file.p, &entries) || entries > 512) break;
            int group = add_group(value, type == 2 ? Tasks : Custom, type == 2 ? k_tasks : (name[0] ? name : k_custom));
            for (UINT32 j = 0; j < entries; j++) {
                if (!read_custom_entry(file.p, value, group)) return known;
            }
        }
        if (!read_exact(file.p, &footer) || footer != 0xbabffbab) break;
    }
    return known;
}

struct DestRecord { UINT32 id, pin; UINT64 time; UINT32 uses; };
static int compare_dest(const void *a, const void *b)
{
    const DestRecord &x = *static_cast<const DestRecord *>(a);
    const DestRecord &y = *static_cast<const DestRecord *>(b);
    if (x.pin != y.pin) return x.pin < y.pin ? -1 : 1;
    return x.time == y.time ? 0 : (x.time > y.time ? -1 : 1);
}

static int compare_frequent(const void *a, const void *b)
{
    const DestRecord &x = *static_cast<const DestRecord *>(a);
    const DestRecord &y = *static_cast<const DestRecord *>(b);
    if (x.pin == UINT32_MAX && y.pin == UINT32_MAX && x.uses != y.uses) return x.uses > y.uses ? -1 : 1;
    return compare_dest(a, b);
}

static void read_automatic(AsJumpList *value, const wchar_t *path, int known)
{
    ComPtr<IStream> snapshot;
    snapshot.p = open_file_snapshot(path);
    ComPtr<ILockBytes> bytes;
    ComPtr<IStorage> root;
    if (!snapshot.p || !copy_to_lock_bytes(snapshot.p, &bytes.p) ||
        FAILED(StgOpenStorageOnILockBytes(bytes.p, nullptr, STGM_READ | STGM_SHARE_EXCLUSIVE, nullptr, 0, &root.p))) return;
    ComPtr<IStream> directory;
    if (FAILED(root->OpenStream(L"DestList", nullptr, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &directory.p))) return;
    UINT32 version, count;
    /* Windows 11 build 26100 uses version 6 with the same extended stride. */
    if (!read_exact(directory.p, &version) || (version != 1 && version != 3 && version != 4 && version != 6) ||
        !read_exact(directory.p, &count) || count > 4096 || !skip(directory.p, 24)) return;
    int fixed = version == 1 ? 114 : 130;
    DestRecord *items = static_cast<DestRecord *>(calloc(count, sizeof(*items)));
    if (!items) return;
    UINT n = 0;
    for (; n < count; n++) {
        BYTE header[130];
        ULONG read = 0;
        if (FAILED(directory->Read(header, fixed, &read)) || read != static_cast<ULONG>(fixed)) break;
        UINT16 chars;
        memcpy(&items[n].id, header + 88, 4);
        memcpy(&items[n].time, header + 100, 8);
        memcpy(&items[n].pin, header + 108, 4);
        if (version != 1) memcpy(&items[n].uses, header + 116, 4);
        memcpy(&chars, header + fixed - 2, 2);
        if (!skip(directory.p, chars * 2 + (version == 1 ? 0 : 4))) break;
    }
    qsort(items, n, sizeof(*items), known == 2 ? compare_frequent : compare_dest);
    int pinned = add_group(value, Pinned, k_pinned);
    int recent = add_group(value, Standard, known == 2 ? k_frequent : k_recent);
    for (UINT i = 0; i < n; i++) {
        int group = items[i].pin == UINT32_MAX ? recent : pinned;
        if (!can_add(value, group)) continue;
        wchar_t stream[16];
        swprintf(stream, ARRAYSIZE(stream), L"%x", items[i].id);
        ComPtr<IStream> in;
        if (FAILED(root->OpenStream(stream, nullptr, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &in.p))) continue;
        ComPtr<IPersistStream> link;
        if (read_link_object(in.p, link)) add_item(value, group, link.p);
    }
    free(items);
}

static void read_files(AsJumpList *value, const wchar_t *id)
{
    PWSTR dir = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Recent, KF_FLAG_DONT_VERIFY, nullptr, &dir))) return;
    wchar_t a[AS_PATH_CAP], c[AS_PATH_CAP];
    const auto hash = static_cast<unsigned long long>(app_hash(id));
    swprintf(a, ARRAYSIZE(a), L"%ls\\AutomaticDestinations\\%llx.automaticDestinations-ms", dir, hash);
    swprintf(c, ARRAYSIZE(c), L"%ls\\CustomDestinations\\%llx.customDestinations-ms", dir, hash);
    if (hash < 0x1000000000000000ULL) {
        if (GetFileAttributesW(a) == INVALID_FILE_ATTRIBUTES) {
            swprintf(a, ARRAYSIZE(a), L"%ls\\AutomaticDestinations\\%016llx.automaticDestinations-ms", dir, hash);
        }
        if (GetFileAttributesW(c) == INVALID_FILE_ATTRIBUTES) {
            swprintf(c, ARRAYSIZE(c), L"%ls\\CustomDestinations\\%016llx.customDestinations-ms", dir, hash);
        }
    }
    CoTaskMemFree(dir);
    int known = read_custom(value, c);
    read_automatic(value, a, known);
}

static bool known_folder_id(const wchar_t *path, wchar_t *out, int cap)
{
    struct Folder { const KNOWNFOLDERID *id; };
    static const Folder folders[] = {
        { &FOLDERID_ProgramFilesX86 }, { &FOLDERID_ProgramFilesX64 }, { &FOLDERID_ProgramFiles },
        { &FOLDERID_SystemX86 }, { &FOLDERID_System }, { &FOLDERID_LocalAppData },
        { &FOLDERID_RoamingAppData }, { &FOLDERID_Windows }
    };
    for (const auto &folder : folders) {
        PWSTR prefix = nullptr;
        if (FAILED(SHGetKnownFolderPath(*folder.id, KF_FLAG_DONT_VERIFY, nullptr, &prefix)) || !prefix) continue;
        size_t n = wcslen(prefix);
        bool match = n && !_wcsnicmp(path, prefix, n) && path[n] == L'\\';
        CoTaskMemFree(prefix);
        if (!match) continue;
        wchar_t guid[40];
        if (!StringFromGUID2(*folder.id, guid, ARRAYSIZE(guid))) return false;
        return swprintf(out, cap, L"%ls%ls", guid, path + n) > 0;
    }
    return false;
}

static void reorder_groups(AsJumpList *value)
{
    for (int i = 1; i < value->count; i++) {
        JumpItem item = value->items[i];
        int j = i;
        const JumpGroup &group = value->group[item.view.group];
        while (j > 0) {
            unsigned prev = value->items[j - 1].view.group;
            if (value->group[prev].rank < group.rank ||
                (value->group[prev].rank == group.rank && prev <= item.view.group)) break;
            value->items[j] = value->items[j - 1];
            j--;
        }
        value->items[j] = item;
    }
}

static bool read_id(AsJumpList *value, const wchar_t *id)
{
    if (!id || !*id) return false;
    ULONGLONG before = GetTickCount64();
    bool used_com = value->request.method != AS_JUMP_LIST_FILES && read_com(value, id);
    if (!used_com && value->request.method != AS_JUMP_LIST_COM) {
        value->groups = 0;
        memset(value->group, 0, sizeof(value->group));
        read_files(value, id);
    }
    if (!value->count) return false;
    reorder_groups(value);
    int nonempty = 0;
    for (int i = 0; i < value->groups; i++) if (value->group[i].count) nonempty++;
    as_log_info("jumplist: method=%s appid=%016llx categories=%d items=%d ms=%llu",
        used_com ? "A" : "B", static_cast<unsigned long long>(app_hash(id)), nonempty, value->count,
        static_cast<unsigned long long>(GetTickCount64() - before));
    return true;
}

static void retrieve(AsJumpList *value)
{
    const auto &r = value->request;
    if (read_id(value, r.id)) return;
    if (r.shortcut[0]) {
        ComPtr<IShellLinkW> link;
        ComPtr<IPersistFile> file;
        ComPtr<IPropertyStore> props;
        wchar_t id[160] = {};
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, link.out())) &&
            SUCCEEDED(link->QueryInterface(IID_IPersistFile, file.out())) && SUCCEEDED(file->Load(r.shortcut, STGM_READ)) &&
            SUCCEEDED(link->QueryInterface(IID_IPropertyStore, props.out()))) {
            get_prop_string(props.p, k_appid, id, ARRAYSIZE(id));
            if (_wcsicmp(id, r.id) && read_id(value, id)) return;
        }
    }
    /* A profile-specific AppID must never fall through to a different profile's list. */
    if (r.id[0] && !wcschr(r.id, L'\\') && !wcschr(r.id, L':')) return;
    const wchar_t *base = wcsrchr(r.exe, L'\\');
    base = base ? base + 1 : r.exe;
    const wchar_t *known = !_wcsicmp(base, L"chrome.exe") ? k_chrome : (!_wcsicmp(base, L"msedge.exe") ? k_edge :
        (!_wcsicmp(base, L"explorer.exe") ? k_explorer : nullptr));
    if (known && _wcsicmp(known, r.id) && read_id(value, known)) return;
    wchar_t normalized[AS_PATH_CAP];
    if (r.exe[0] && known_folder_id(r.exe, normalized, ARRAYSIZE(normalized)) && read_id(value, normalized)) return;
    if (r.exe[0]) read_id(value, r.exe);
}

struct ReadJob { AsJumpList *value; LONG epoch; };

static DWORD WINAPI read_worker(void *arg)
{
    ReadJob job = *static_cast<ReadJob *>(arg);
    free(arg);
    auto *value = job.value;
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(hr)) {
        retrieve(value);
        CoUninitialize();
    }
    value->when = GetTickCount64();
    AsJumpList *evicted = nullptr;
    AcquireSRWLockExclusive(&g_lock);
    bool publish = job.epoch == g_epoch && value->request.token == g_requested;
    if (publish) {
        int slot = 0;
        for (int i = 0; i < k_cache_count; i++) {
            if (!g_cache[i] || g_cache[i]->when < g_cache[slot]->when) slot = i;
            if (!g_cache[slot]) break;
        }
        evicted = g_cache[slot];
        g_cache[slot] = retain(value);
    }
    ReleaseSRWLockExclusive(&g_lock);
    if (publish && value->request.notify && value->request.message) {
        PostMessageW(value->request.notify, value->request.message, value->request.token, 0);
    }
    as_jump_list_release(evicted);
    as_jump_list_release(value);
    InterlockedDecrement(&g_workers);
    return 0;
}

static bool matches(const JumpRequest &a, const JumpRequest &b)
{
    return a.dpi == b.dpi && a.method == b.method && a.limit == b.limit &&
        !_wcsicmp(a.id, b.id) && !_wcsicmp(a.exe, b.exe) && !_wcsicmp(a.shortcut, b.shortcut);
}

extern "C" AsJumpList *as_jump_list_request(HWND notify, UINT msg, UINT_PTR token, const wchar_t *appid,
    const wchar_t *exe, const wchar_t *shortcut, AsJumpListMethod method, int per_group, UINT dpi)
{
    JumpRequest r = {};
    r.notify = notify;
    r.message = msg;
    r.token = token;
    r.method = method;
    r.limit = per_group < 1 ? 1 : (per_group > 10 ? 10 : per_group);
    r.dpi = dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
    if (appid) lstrcpynW(r.id, appid, ARRAYSIZE(r.id));
    if (exe) lstrcpynW(r.exe, exe, ARRAYSIZE(r.exe));
    if (shortcut) lstrcpynW(r.shortcut, shortcut, ARRAYSIZE(r.shortcut));
    if (!r.id[0] && !r.exe[0] && !r.shortcut[0]) return nullptr;

    AsJumpList *found = nullptr;
    AcquireSRWLockExclusive(&g_lock);
    g_requested = token;
    LONG epoch = g_epoch;
    for (int i = 0; i < k_cache_count; i++) {
        AsJumpList *v = g_cache[i];
        if (v && matches(v->request, r) && GetTickCount64() - v->when <= 30000 &&
            (!found || v->when > found->when)) found = v;
    }
    retain(found);
    ReleaseSRWLockExclusive(&g_lock);
    if (InterlockedIncrement(&g_workers) <= 2) {
        auto *value = static_cast<AsJumpList *>(calloc(1, sizeof(AsJumpList)));
        auto *job = static_cast<ReadJob *>(malloc(sizeof(ReadJob)));
        if (value && job) {
            value->refs = 1;
            value->request = r;
            *job = ReadJob{value, epoch};
            HANDLE worker = CreateThread(nullptr, 0, read_worker, job, 0, nullptr);
            if (worker) {
                CloseHandle(worker);
                return found;
            }
        }
        free(job);
        free(value);
    }
    InterlockedDecrement(&g_workers);
    return found;
}

extern "C" AsJumpList *as_jump_list_lookup(UINT_PTR token)
{
    AsJumpList *out = nullptr;
    AcquireSRWLockShared(&g_lock);
    for (auto *value : g_cache) {
        if (value && value->request.token == token) {
            out = retain(value);
            break;
        }
    }
    ReleaseSRWLockShared(&g_lock);
    return out;
}

extern "C" void as_jump_list_clear(void)
{
    AsJumpList *old[k_cache_count];
    AcquireSRWLockExclusive(&g_lock);
    g_epoch++;
    g_requested = 0;
    memcpy(old, g_cache, sizeof(old));
    memset(g_cache, 0, sizeof(g_cache));
    ReleaseSRWLockExclusive(&g_lock);
    for (auto *value : old) as_jump_list_release(value);
}

static bool invoke_context(IContextMenu *menu, const wchar_t *params)
{
    HMENU commands = CreatePopupMenu();
    if (!menu || !commands) {
        if (commands) DestroyMenu(commands);
        return false;
    }
    bool ok = false;
    if (SUCCEEDED(menu->QueryContextMenu(commands, 0, 1, 0x7fff, CMF_DEFAULTONLY))) {
        UINT selection = GetMenuDefaultItem(commands, FALSE, GMDI_USEDISABLED);
        if (selection != static_cast<UINT>(-1) && selection >= 1 && selection <= 0x7fff) {
            CMINVOKECOMMANDINFOEX info = {};
            info.cbSize = sizeof(info);
            info.fMask = CMIC_MASK_UNICODE | CMIC_MASK_FLAG_NO_UI;
            info.lpVerb = MAKEINTRESOURCEA(selection - 1);
            info.lpVerbW = MAKEINTRESOURCEW(selection - 1);
            info.lpParametersW = params && *params ? params : nullptr;
            info.nShow = SW_SHOWNORMAL;
            ok = SUCCEEDED(menu->InvokeCommand(reinterpret_cast<CMINVOKECOMMANDINFO *>(&info)));
        }
    }
    DestroyMenu(commands);
    return ok;
}

static bool execute_link(ComPtr<IPersistStream> &link)
{
    wchar_t id[160] = {}, activation[AS_PATH_CAP] = {};
    ComPtr<IPropertyStore> props;
    if (SUCCEEDED(link->QueryInterface(IID_IPropertyStore, props.out()))) {
        get_prop_string(props.p, k_appid, id, ARRAYSIZE(id));
        get_prop_string(props.p, k_activation, activation, ARRAYSIZE(activation));
        ComPtr<IShellItem2> app;
        ULONG modern = 0;
        if (id[0] && SUCCEEDED(SHCreateItemInKnownFolder(FOLDERID_AppsFolder, 0, id, IID_IShellItem2, app.out())) &&
            SUCCEEDED(app->GetUInt32(k_host, &modern)) && modern) {
            ComPtr<IContextMenu> menu;
            if (SUCCEEDED(app->BindToHandler(nullptr, BHID_SFUIObject, IID_IContextMenu, menu.out()))) {
                return invoke_context(menu.p, activation);
            }
        }
    }
    ComPtr<IContextMenu> menu;
    return SUCCEEDED(link->QueryInterface(IID_IContextMenu, menu.out())) && invoke_context(menu.p, nullptr);
}

struct ExecuteJob { AsJumpList *value; int index; HWND notify; UINT message; };

static DWORD WINAPI execute_worker(void *arg)
{
    ExecuteJob job = *static_cast<ExecuteJob *>(arg);
    free(arg);
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const JumpItem &item = job.value->items[job.index];
    bool ok = false;
    if (SUCCEEDED(hr)) {
        if (item.link_bytes) {
            ComPtr<IStream> stream;
            stream.p = SHCreateMemStream(item.link_bytes, item.link_size);
            ComPtr<IPersistStream> link;
            if (stream.p && read_link_object(stream.p, link)) ok = execute_link(link);
        }
        if (!ok) {
            SHELLEXECUTEINFOW info = {};
            info.cbSize = sizeof(info);
            info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
            info.nShow = SW_SHOWNORMAL;
            const bool use_pidl = item.pidl && (!item.link_bytes || !item.path[0]);
            if (use_pidl) {
                info.fMask |= SEE_MASK_IDLIST;
                info.lpIDList = item.pidl;
            } else {
                info.lpFile = item.path;
                info.lpParameters = item.args[0] ? item.args : nullptr;
                info.lpDirectory = item.work[0] ? item.work : nullptr;
            }
            ok = ShellExecuteExW(&info);
        }
        CoUninitialize();
    }
    if (job.notify && job.message) PostMessageW(job.notify, job.message, ok ? 1 : 0, 0);
    as_jump_list_release(job.value);
    return 0;
}

extern "C" BOOL as_jump_list_execute_async(AsJumpList *value, int index, HWND notify, UINT msg)
{
    const AsJumpEntry *entry = as_jump_list_entry(value, index);
    if (!entry || !entry->available || entry->separator) return FALSE;
    auto *job = static_cast<ExecuteJob *>(malloc(sizeof(ExecuteJob)));
    if (!job) return FALSE;
    *job = ExecuteJob{retain(value), index, notify, msg};
    AllowSetForegroundWindow(ASFW_ANY);
    HANDLE worker = CreateThread(nullptr, 0, execute_worker, job, 0, nullptr);
    if (!worker) {
        as_jump_list_release(value);
        free(job);
        return FALSE;
    }
    CloseHandle(worker);
    return TRUE;
}

static bool make_test_list(const wchar_t *path)
{
    ComPtr<IStream> stream;
    if (FAILED(SHCreateStreamOnFileEx(path, STGM_WRITE | STGM_SHARE_EXCLUSIVE | STGM_CREATE,
            FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &stream.p))) return false;
    UINT32 header[] = { 2, 1, 0, 2, 1 };
    UINT32 footer = 0xbabffbab;
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistStream> persist;
    wchar_t exe[AS_PATH_CAP];
    if (!GetSystemDirectoryW(exe, ARRAYSIZE(exe) - 16)) return false;
    wcscat(exe, L"\\notepad.exe");
    return SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, link.out())) &&
        SUCCEEDED(link->SetPath(exe)) && SUCCEEDED(link->SetArguments(L"/a")) &&
        SUCCEEDED(link->SetDescription(L"Selftest")) && SUCCEEDED(link->QueryInterface(IID_IPersistStream, persist.out())) &&
        SUCCEEDED(stream->Write(header, sizeof(header), nullptr)) &&
        SUCCEEDED(stream->Write(&CLSID_ShellLink, sizeof(GUID), nullptr)) &&
        SUCCEEDED(persist->Save(stream.p, FALSE)) && SUCCEEDED(stream->Write(&footer, sizeof(footer), nullptr));
}

extern "C" BOOL as_jump_list_selftest(const wchar_t *directory)
{
    if (app_hash(L"Chrome") != 0x5d696d521de238c3ULL ||
        app_hash(L"MSEdge") != 0xccba5a5986c77e43ULL) return FALSE;
    wchar_t file[AS_PATH_CAP];
    if (swprintf(file, ARRAYSIZE(file), L"%ls\\jumplist-selftest-%lu.tmp", directory,
            static_cast<unsigned long>(GetCurrentProcessId())) < 0) return FALSE;
    auto *value = static_cast<AsJumpList *>(calloc(1, sizeof(AsJumpList)));
    if (!value) return FALSE;
    value->refs = 1;
    value->request.limit = 10;
    value->request.dpi = USER_DEFAULT_SCREEN_DPI;
    BOOL ok = make_test_list(file);
    if (ok) {
        read_custom(value, file);
        ok = value->count == 1 && value->group[value->items[0].view.group].rank == Tasks &&
            !wcscmp(value->items[0].args, L"/a") && value->items[0].link_size > 0;
    }
    as_jump_list_release(value);
    DeleteFileW(file);
    return ok;
}
