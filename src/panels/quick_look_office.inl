/* Office 文档纯原生解码（包含在 quick_look_content.cpp 的匿名命名空间中）：
   1. OOXML (.docx/.pptx/.xlsx) — 规范化路径、容错 ZIP、文字提取及纯图文档兜底
   2. Legacy Word (.doc/.wps) — 自动嗅探 OLE2 CFB (MS-DOC Piece Table)、RTF、HTML、改名 ZIP
   3. RTF (.rtf) — 原生控制字、\uN Unicode 与 \'xx ANSI/GBK 解码
   4. 0 字节新建空白文档 — 友好提示而非报错 */

constexpr uint64_t kMaxOfficePartBytes = 48ull * 1024 * 1024;
constexpr size_t kMaxDocumentBytes = 512 * 1024;
constexpr uint64_t kMaxLegacyDocBytes = 32ull * 1024 * 1024;
constexpr UINT kMaxZipParts = 8192;
constexpr UINT kMaxOrderedParts = 1024;
constexpr UINT kMaxRelationships = 4096;
constexpr UINT kMaxSheetRows = 2000;
constexpr UINT kMaxSheetColumns = 64;
constexpr uint32_t kZipLocalHeader = 0x04034b50;

enum class OfficeFormat { none, legacy_word, legacy_other, rtf, word, slides, sheets };

OfficeFormat office_format(const wchar_t *path)
{
    const wchar_t *name = wcsrchr(path, L'\\');
    const wchar_t *extension = wcsrchr(name ? name + 1 : path, L'.');
    if (!extension) return OfficeFormat::none;
    static const struct {
        const wchar_t *extension;
        OfficeFormat format;
    } formats[] = {
        {L".docx", OfficeFormat::word}, {L".docm", OfficeFormat::word},
        {L".dotx", OfficeFormat::word}, {L".dotm", OfficeFormat::word},
        {L".pptx", OfficeFormat::slides}, {L".pptm", OfficeFormat::slides},
        {L".ppsx", OfficeFormat::slides}, {L".ppsm", OfficeFormat::slides},
        {L".potx", OfficeFormat::slides}, {L".potm", OfficeFormat::slides},
        {L".xlsx", OfficeFormat::sheets}, {L".xlsm", OfficeFormat::sheets},
        {L".xltx", OfficeFormat::sheets}, {L".xltm", OfficeFormat::sheets},
        {L".doc", OfficeFormat::legacy_word}, {L".dot", OfficeFormat::legacy_word},
        {L".wps", OfficeFormat::legacy_word},
        {L".rtf", OfficeFormat::rtf},
        {L".xls", OfficeFormat::legacy_other}, {L".ppt", OfficeFormat::legacy_other},
    };
    for (const auto &entry : formats) {
        if (_wcsicmp(extension, entry.extension) == 0) return entry.format;
    }
    return OfficeFormat::none;
}

struct Crc32Table {
    uint32_t value[256];
    constexpr Crc32Table() : value()
    {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t crc = i;
            for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
            value[i] = crc;
        }
    }
};
constexpr Crc32Table kCrc32;

uint32_t crc32_of(const BYTE *data, size_t size)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < size; ++i) crc = kCrc32.value[(crc ^ data[i]) & 0xff] ^ (crc >> 8);
    return ~crc;
}

/* Raw DEFLATE (RFC 1951), canonical Huffman decoding after zlib's puff.c. */
struct Huffman {
    short count[16];
    short symbol[288];
};

class Inflater {
public:
    Inflater(const BYTE *in, size_t in_size, BYTE *out, size_t out_size)
        : in_(in), in_size_(in_size), out_(out), out_size_(out_size) {}

    bool run()
    {
        for (;;) {
            const int last = bits(1);
            const int type = bits(2);
            if (error_) return false;
            const bool ok = type == 0 ? stored() : type == 1 ? fixed() : type == 2 ? dynamic() : false;
            if (!ok || error_) return false;
            if (last) return out_pos_ == out_size_;
        }
    }

private:
    int bits(int need)
    {
        uint32_t value = bit_buffer_;
        while (bit_count_ < need) {
            if (in_pos_ >= in_size_) {
                error_ = true;
                return 0;
            }
            value |= static_cast<uint32_t>(in_[in_pos_++]) << bit_count_;
            bit_count_ += 8;
        }
        bit_buffer_ = value >> need;
        bit_count_ -= need;
        return static_cast<int>(value & ((1u << need) - 1));
    }

    bool stored()
    {
        bit_buffer_ = 0;
        bit_count_ = 0;
        if (in_size_ - in_pos_ < 4) return false;
        const size_t length = in_[in_pos_] | (in_[in_pos_ + 1] << 8);
        const size_t complement = in_[in_pos_ + 2] | (in_[in_pos_ + 3] << 8);
        in_pos_ += 4;
        if (length != (~complement & 0xffffu) || in_size_ - in_pos_ < length || out_size_ - out_pos_ < length)
            return false;
        memcpy(out_ + out_pos_, in_ + in_pos_, length);
        in_pos_ += length;
        out_pos_ += length;
        return true;
    }

    int decode(const Huffman &h)
    {
        int code = 0, first = 0, index = 0;
        for (int length = 1; length < 16; ++length) {
            code |= bits(1);
            if (error_) return -1;
            const int count = h.count[length];
            if (code - count < first) return h.symbol[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        return -1;
    }

    static int build(Huffman &h, const short *lengths, int n)
    {
        for (int i = 0; i < 16; ++i) h.count[i] = 0;
        for (int i = 0; i < n; ++i) h.count[lengths[i]]++;
        if (h.count[0] == n) return 0;
        int left = 1;
        for (int length = 1; length < 16; ++length) {
            left <<= 1;
            left -= h.count[length];
            if (left < 0) return left;
        }
        short offsets[16] = {};
        for (int length = 1; length < 15; ++length) offsets[length + 1] = offsets[length] + h.count[length];
        for (int i = 0; i < n; ++i) {
            if (lengths[i]) h.symbol[offsets[lengths[i]]++] = static_cast<short>(i);
        }
        return left;
    }

    bool codes(const Huffman &lengths, const Huffman &distances)
    {
        static const short base[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
            35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static const short extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
            3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static const short distance_base[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
            193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
        static const short distance_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
            7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
        for (;;) {
            int symbol = decode(lengths);
            if (symbol < 0 || error_) return false;
            if (symbol < 256) {
                if (out_pos_ >= out_size_) return false;
                out_[out_pos_++] = static_cast<BYTE>(symbol);
                continue;
            }
            if (symbol == 256) return true;
            symbol -= 257;
            if (symbol >= 29) return false;
            const size_t length = static_cast<size_t>(base[symbol] + bits(extra[symbol]));
            symbol = decode(distances);
            if (symbol < 0 || symbol >= 30 || error_) return false;
            const size_t distance = static_cast<size_t>(distance_base[symbol] + bits(distance_extra[symbol]));
            if (error_ || distance > out_pos_ || length > out_size_ - out_pos_) return false;
            BYTE *to = out_ + out_pos_;
            const BYTE *from = to - distance;
            for (size_t i = 0; i < length; ++i) to[i] = from[i];
            out_pos_ += length;
        }
    }

    bool fixed()
    {
        short sizes[288];
        Huffman lengths, distances;
        for (int i = 0; i < 288; ++i) sizes[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
        build(lengths, sizes, 288);
        for (int i = 0; i < 30; ++i) sizes[i] = 5;
        build(distances, sizes, 30);
        return codes(lengths, distances);
    }

    bool dynamic()
    {
        static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        const int literal_count = bits(5) + 257;
        const int distance_count = bits(5) + 1;
        const int code_count = bits(4) + 4;
        if (error_ || literal_count > 286 || distance_count > 30) return false;
        short sizes[316] = {};
        for (int i = 0; i < code_count; ++i) sizes[order[i]] = static_cast<short>(bits(3));
        if (error_) return false;
        Huffman lengths, distances;
        if (build(lengths, sizes, 19) != 0) return false;
        const int total = literal_count + distance_count;
        for (int index = 0; index < total;) {
            const int symbol = decode(lengths);
            if (symbol < 0 || error_) return false;
            if (symbol < 16) {
                sizes[index++] = static_cast<short>(symbol);
                continue;
            }
            short value = 0;
            int repeat = 0;
            if (symbol == 16) {
                if (!index) return false;
                value = sizes[index - 1];
                repeat = 3 + bits(2);
            } else if (symbol == 17) {
                repeat = 3 + bits(3);
            } else {
                repeat = 11 + bits(7);
            }
            if (error_ || index + repeat > total) return false;
            while (repeat-- > 0) sizes[index++] = value;
        }
        if (!sizes[256]) return false;
        int left = build(lengths, sizes, literal_count);
        if (left < 0 || (left > 0 && literal_count - lengths.count[0] != 1)) return false;
        left = build(distances, sizes + literal_count, distance_count);
        if (left < 0 || (left > 0 && distance_count - distances.count[0] != 1)) return false;
        return codes(lengths, distances);
    }

    const BYTE *in_;
    size_t in_size_;
    size_t in_pos_ = 0;
    uint32_t bit_buffer_ = 0;
    int bit_count_ = 0;
    BYTE *out_;
    size_t out_size_;
    size_t out_pos_ = 0;
    bool error_ = false;
};

struct ZipPart {
    char name[192];
    uint64_t local_offset;
    uint64_t compressed;
    uint64_t size;
    uint32_t crc;
    uint16_t method;
    uint16_t flags;
};

void normalize_zip_part_name(char *name)
{
    for (char *p = name; *p; ++p) {
        if (*p == '\\') *p = '/';
    }
    const char *s = name;
    while (s[0] == '/' || (s[0] == '.' && s[1] == '/')) {
        s += (s[0] == '.') ? 2 : 1;
    }
    if (s != name) memmove(name, s, strlen(s) + 1);
}

struct OfficePackage {
    ZipReader zip;
    ZipPart *parts = nullptr;
    UINT count = 0;

    OfficePackage() = default;
    OfficePackage(const OfficePackage &) = delete;
    OfficePackage &operator=(const OfficePackage &) = delete;
    ~OfficePackage() { free(parts); }

    const ZipPart *find(const char *name) const
    {
        char norm[192];
        snprintf(norm, sizeof(norm), "%s", name ? name : "");
        normalize_zip_part_name(norm);
        for (UINT i = 0; i < count; ++i) {
            if (_stricmp(parts[i].name, norm) == 0) return &parts[i];
        }
        return nullptr;
    }
};

HRESULT open_office_package(const wchar_t *path, OfficePackage *package)
{
    ZipReader &zip = package->zip;
    zip.file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (zip.file == INVALID_HANDLE_VALUE) return HRESULT_FROM_WIN32(GetLastError());
    LARGE_INTEGER size = {};
    if (!GetFileSizeEx(zip.file, &size)) return HRESULT_FROM_WIN32(GetLastError());
    zip.size = static_cast<uint64_t>(size.QuadPart);
    if (zip.size == 0) return S_FALSE;

    /* Password-protected OOXML is an OLE compound file, not a ZIP package. */
    BYTE signature[8];
    if (zip.read(0, signature, sizeof(signature)) && zip_u32(signature) == 0xe011cfd0u &&
        zip_u32(signature + 4) == 0xe11ab1a1u)
        return HRESULT_FROM_WIN32(ERROR_FILE_ENCRYPTED);

    constexpr size_t kFieldBytes = 2 * UINT16_MAX;
    auto *fields = static_cast<BYTE *>(malloc(kFieldBytes));
    if (!fields) return E_OUTOFMEMORY;
    ZipDirectory directory = {};
    HRESULT status = S_OK;
    if (!find_zip_directory(zip, fields, &directory)) status = E_FAIL;
    const UINT limit = directory.count > kMaxZipParts ? kMaxZipParts : static_cast<UINT>(directory.count);
    if (SUCCEEDED(status)) {
        package->parts = static_cast<ZipPart *>(calloc(limit ? limit : 1, sizeof(ZipPart)));
        if (!package->parts) status = E_OUTOFMEMORY;
    }
    uint64_t cursor = directory.offset;
    const uint64_t end = directory.offset + directory.size;
    for (UINT i = 0; SUCCEEDED(status) && i < limit; ++i) {
        BYTE header[kZipHeaderSize];
        if (cursor > end || end - cursor < sizeof(header) || !zip.read(cursor, header, sizeof(header)) ||
            zip_u32(header) != kZipHeader) {
            status = E_FAIL;
            break;
        }
        cursor += sizeof(header);
        const UINT name_size = zip_u16(header + 28);
        UINT extra_size = zip_u16(header + 30);
        const UINT comment_size = zip_u16(header + 32);
        if (name_size + extra_size + comment_size > end - cursor || !zip.read(cursor, fields, name_size + extra_size)) {
            status = E_FAIL;
            break;
        }
        cursor += name_size + extra_size + comment_size;

        ZipPart part = {};
        part.flags = zip_u16(header + 8);
        part.method = zip_u16(header + 10);
        part.crc = zip_u32(header + 16);
        part.compressed = zip_u32(header + 20);
        part.size = zip_u32(header + 24);
        part.local_offset = zip_u32(header + 42);
        for (const BYTE *extra = fields + name_size; extra_size >= 4;) {
            const UINT tag = zip_u16(extra);
            const UINT block = zip_u16(extra + 2);
            if (block > extra_size - 4) break;
            if (tag == 0x0001) {
                const BYTE *value = extra + 4;
                UINT left = block;
                uint64_t *targets[] = {&part.size, &part.compressed, &part.local_offset};
                for (uint64_t *target : targets) {
                    if (*target != UINT32_MAX) continue;
                    if (left < 8) break;
                    *target = zip_u64(value);
                    value += 8;
                    left -= 8;
                }
            }
            extra += block + 4;
            extra_size -= block + 4;
        }
        if (name_size && name_size < sizeof(part.name)) {
            memcpy(part.name, fields, name_size);
            part.name[name_size] = '\0';
            normalize_zip_part_name(part.name);
            package->parts[package->count++] = part;
        }
    }
    free(fields);
    return status;
}

HRESULT read_office_part(const OfficePackage &package, const ZipPart &part, char **xml, size_t *size)
{
    *xml = nullptr;
    *size = 0;
    if (part.flags & 1) return HRESULT_FROM_WIN32(ERROR_FILE_ENCRYPTED);
    if (part.size > kMaxOfficePartBytes) return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    if ((part.method != 0 && part.method != 8) || (part.method == 0 && part.compressed != part.size) ||
        part.compressed > 2 * kMaxOfficePartBytes)
        return E_FAIL;
    const ZipReader &zip = package.zip;
    BYTE local[30];
    if (!zip.read(part.local_offset, local, sizeof(local)) || zip_u32(local) != kZipLocalHeader) return E_FAIL;
    const uint64_t data = part.local_offset + sizeof(local) + zip_u16(local + 26) + zip_u16(local + 28);
    if (data > zip.size || part.compressed > zip.size - data) return E_FAIL;

    auto *packed = static_cast<BYTE *>(malloc(part.compressed ? static_cast<size_t>(part.compressed) : 1));
    auto *text = static_cast<char *>(malloc(static_cast<size_t>(part.size) + 1));
    HRESULT status = packed && text ? S_OK : E_OUTOFMEMORY;
    if (SUCCEEDED(status) && part.compressed && !zip.read(data, packed, static_cast<DWORD>(part.compressed))) status = E_FAIL;
    if (SUCCEEDED(status)) {
        if (part.method == 0) {
            memcpy(text, packed, static_cast<size_t>(part.size));
        } else {
            Inflater inflater(packed, static_cast<size_t>(part.compressed), reinterpret_cast<BYTE *>(text),
                static_cast<size_t>(part.size));
            if (!inflater.run()) status = E_FAIL;
        }
    }
    if (SUCCEEDED(status) && part.crc != 0 &&
        crc32_of(reinterpret_cast<const BYTE *>(text), static_cast<size_t>(part.size)) != part.crc)
        status = E_FAIL;
    free(packed);
    if (FAILED(status)) {
        free(text);
        return status;
    }
    text[part.size] = '\0';
    *xml = text;
    *size = static_cast<size_t>(part.size);
    return S_OK;
}

class TextSink {
public:
    explicit TextSink(size_t limit) : limit_(limit) {}
    TextSink(const TextSink &) = delete;
    TextSink &operator=(const TextSink &) = delete;
    ~TextSink() { free(data_); }

    void append(const char *text, size_t size)
    {
        if (truncated_ || failed_ || !size) return;
        if (size > limit_ - length_) {
            size = limit_ - length_;
            truncated_ = true;
        }
        if (!size || !reserve(length_ + size)) return;
        memcpy(data_ + length_, text, size);
        length_ += size;
    }
    void put(char ch) { append(&ch, 1); }
    void trim(char ch) { while (length_ && data_[length_ - 1] == ch) --length_; }
    void clear() { length_ = 0; }
    const char *data() const { return data_; }
    size_t size() const { return length_; }
    bool truncated() const { return truncated_; }
    bool failed() const { return failed_; }

private:
    bool reserve(size_t needed)
    {
        if (needed <= capacity_) return true;
        size_t next = capacity_ ? capacity_ * 2 : 4096;
        while (next < needed) next *= 2;
        if (next > limit_) next = limit_;
        char *grown = static_cast<char *>(realloc(data_, next));
        if (!grown) {
            failed_ = true;
            return false;
        }
        data_ = grown;
        capacity_ = next;
        return true;
    }

    char *data_ = nullptr;
    size_t length_ = 0;
    size_t capacity_ = 0;
    size_t limit_;
    bool truncated_ = false;
    bool failed_ = false;
};

bool xml_space(char ch)
{
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

const char *find_bytes(const char *from, const char *end, const char *needle)
{
    const size_t n = strlen(needle);
    while (from < end && static_cast<size_t>(end - from) >= n) {
        from = static_cast<const char *>(memchr(from, needle[0], static_cast<size_t>(end - from) - n + 1));
        if (!from) return nullptr;
        if (memcmp(from, needle, n) == 0) return from;
        ++from;
    }
    return nullptr;
}

struct XmlTag {
    const char *name;
    size_t name_size;
    const char *attributes;
    size_t attributes_size;
    bool closing;
    bool empty;

    bool is(const char *local) const
    {
        return strlen(local) == name_size && memcmp(name, local, name_size) == 0;
    }
    bool opens() const { return !closing; }
    bool starts() const { return !closing && !empty; }
    bool ends() const { return closing || empty; }
};

template<typename OnTag, typename OnText>
void scan_xml(const char *xml, size_t size, OnTag &&on_tag, OnText &&on_text)
{
    const char *p = xml;
    const char *const end = xml + size;
    while (p < end) {
        const char *open = static_cast<const char *>(memchr(p, '<', static_cast<size_t>(end - p)));
        if (!open) {
            on_text(p, static_cast<size_t>(end - p), false);
            return;
        }
        if (open > p) on_text(p, static_cast<size_t>(open - p), false);
        const char *q = open + 1;
        if (q < end && *q == '?') {
            const char *close = find_bytes(q, end, "?>");
            if (!close) return;
            p = close + 2;
            continue;
        }
        if (end - q >= 3 && memcmp(q, "!--", 3) == 0) {
            const char *close = find_bytes(q + 3, end, "-->");
            if (!close) return;
            p = close + 3;
            continue;
        }
        if (end - q >= 8 && memcmp(q, "![CDATA[", 8) == 0) {
            const char *close = find_bytes(q + 8, end, "]]>");
            if (!close) return;
            on_text(q + 8, static_cast<size_t>(close - (q + 8)), true);
            p = close + 3;
            continue;
        }
        const char *close = q;
        for (char quote = 0; close < end; ++close) {
            if (quote) {
                if (*close == quote) quote = 0;
            } else if (*close == '"' || *close == '\'') {
                quote = *close;
            } else if (*close == '>') {
                break;
            }
        }
        if (close >= end) return;
        p = close + 1;
        if (q < close && *q == '!') continue;

        XmlTag tag = {};
        tag.closing = q < close && *q == '/';
        if (tag.closing) ++q;
        const char *name_end = q;
        while (name_end < close && !xml_space(*name_end) && *name_end != '/') ++name_end;
        const char *colon = static_cast<const char *>(memchr(q, ':', static_cast<size_t>(name_end - q)));
        tag.name = colon ? colon + 1 : q;
        tag.name_size = static_cast<size_t>(name_end - tag.name);
        tag.empty = !tag.closing && close > q && close[-1] == '/';
        const char *attributes_end = tag.empty ? close - 1 : close;
        tag.attributes = name_end;
        tag.attributes_size = attributes_end > name_end ? static_cast<size_t>(attributes_end - name_end) : 0;
        if (tag.name_size && !on_tag(tag)) return;
    }
}

bool xml_attribute(const XmlTag &tag, const char *wanted, bool prefixed, const char **value, size_t *value_size)
{
    const char *p = tag.attributes;
    const char *const end = tag.attributes + tag.attributes_size;
    const size_t wanted_size = strlen(wanted);
    while (p < end) {
        while (p < end && xml_space(*p)) ++p;
        if (p >= end) return false;
        const char *name = p;
        while (p < end && *p != '=' && !xml_space(*p)) ++p;
        const char *name_end = p;
        while (p < end && xml_space(*p)) ++p;
        if (p >= end || *p != '=') return false;
        ++p;
        while (p < end && xml_space(*p)) ++p;
        if (p >= end || (*p != '"' && *p != '\'')) return false;
        const char quote = *p++;
        const char *start = p;
        while (p < end && *p != quote) ++p;
        if (p >= end) return false;
        const char *colon = static_cast<const char *>(memchr(name, ':', static_cast<size_t>(name_end - name)));
        const char *local = colon ? colon + 1 : name;
        if ((colon != nullptr) == prefixed && static_cast<size_t>(name_end - local) == wanted_size &&
            memcmp(local, wanted, wanted_size) == 0) {
            *value = start;
            *value_size = static_cast<size_t>(p - start);
            return true;
        }
        ++p;
    }
    return false;
}

size_t utf8_encode(uint32_t code, char *out)
{
    if (code < 0x80) {
        out[0] = static_cast<char>(code);
        return 1;
    }
    if (code < 0x800) {
        out[0] = static_cast<char>(0xc0 | (code >> 6));
        out[1] = static_cast<char>(0x80 | (code & 0x3f));
        return 2;
    }
    if (code < 0x10000) {
        out[0] = static_cast<char>(0xe0 | (code >> 12));
        out[1] = static_cast<char>(0x80 | ((code >> 6) & 0x3f));
        out[2] = static_cast<char>(0x80 | (code & 0x3f));
        return 3;
    }
    out[0] = static_cast<char>(0xf0 | (code >> 18));
    out[1] = static_cast<char>(0x80 | ((code >> 12) & 0x3f));
    out[2] = static_cast<char>(0x80 | ((code >> 6) & 0x3f));
    out[3] = static_cast<char>(0x80 | (code & 0x3f));
    return 4;
}

size_t decode_entity(const char *name, size_t size, char *out)
{
    static const struct {
        const char *name;
        char value;
    } named[] = {{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", ' '}};
    for (const auto &entity : named) {
        if (strlen(entity.name) == size && memcmp(entity.name, name, size) == 0) {
            out[0] = entity.value;
            return 1;
        }
    }
    if (size < 2 || name[0] != '#') return 0;
    const bool hex = name[1] == 'x' || name[1] == 'X';
    uint32_t code = 0;
    size_t digits = 0;
    for (size_t i = hex ? 2 : 1; i < size; ++i, ++digits) {
        const char ch = name[i];
        uint32_t digit = 0;
        if (ch >= '0' && ch <= '9') digit = static_cast<uint32_t>(ch - '0');
        else if (hex && ch >= 'a' && ch <= 'f') digit = static_cast<uint32_t>(ch - 'a' + 10);
        else if (hex && ch >= 'A' && ch <= 'F') digit = static_cast<uint32_t>(ch - 'A' + 10);
        else return 0;
        code = code * (hex ? 16 : 10) + digit;
        if (code > 0x10ffff) return 0;
    }
    if (!digits || !code || (code >= 0xd800 && code <= 0xdfff)) return 0;
    if (code < 0x20 && code != '\t' && code != '\n') code = ' ';
    return utf8_encode(code, out);
}

void append_plain(TextSink &out, const char *text, size_t size, bool flatten)
{
    size_t start = 0;
    for (size_t i = 0; i < size; ++i) {
        const unsigned char ch = static_cast<unsigned char>(text[i]);
        if (ch >= 0x20 || (!flatten && (ch == '\t' || ch == '\n'))) continue;
        out.append(text + start, i - start);
        if (ch != '\r') out.put(' ');
        start = i + 1;
    }
    out.append(text + start, size - start);
}

void append_xml_text(TextSink &out, const char *text, size_t size, bool raw, bool flatten = false)
{
    const char *end = text + size;
    while (text < end) {
        const char *amp = raw ? nullptr : static_cast<const char *>(memchr(text, '&', static_cast<size_t>(end - text)));
        append_plain(out, text, static_cast<size_t>((amp ? amp : end) - text), flatten);
        if (!amp) return;
        const size_t window = static_cast<size_t>(end - amp) < 12 ? static_cast<size_t>(end - amp) : 12;
        const char *semicolon = static_cast<const char *>(memchr(amp, ';', window));
        char decoded[4];
        const size_t decoded_size = semicolon ? decode_entity(amp + 1, static_cast<size_t>(semicolon - amp - 1), decoded) : 0;
        if (decoded_size) {
            if (flatten && (decoded[0] == '\t' || decoded[0] == '\n')) decoded[0] = ' ';
            out.append(decoded, decoded_size);
            text = semicolon + 1;
        } else {
            out.put('&');
            text = amp + 1;
        }
    }
}

void extract_markup_text(const char *xml, size_t size, TextSink &out)
{
    int skipped = 0, run = 0, cell = 0;
    bool capture = false;
    scan_xml(xml, size, [&](const XmlTag &tag) {
        if (tag.is("Fallback") || tag.is("moveFrom")) {
            if (tag.starts()) ++skipped;
            else if (tag.closing && skipped) --skipped;
            return true;
        }
        if (skipped) return true;
        if (tag.is("t")) {
            capture = tag.starts();
        } else if (tag.is("r")) {
            if (tag.starts()) ++run;
            else if (tag.closing && run) --run;
        } else if (tag.is("tc")) {
            if (tag.starts()) {
                ++cell;
            } else {
                if (tag.closing && cell) --cell;
                out.trim(' ');
                out.put('\t');
            }
        } else if (tag.is("tr")) {
            if (tag.ends()) {
                out.trim('\t');
                out.put('\n');
            }
        } else if (tag.is("p")) {
            if (tag.ends()) out.put(cell ? ' ' : '\n');
        } else if (tag.is("numPr")) {
            if (tag.opens()) out.append("\xe2\x80\xa2 ", 4);
        } else if (tag.is("br") || tag.is("cr")) {
            if (tag.opens()) out.put(cell ? ' ' : '\n');
        } else if (run && tag.opens()) {
            if (tag.is("tab") || tag.is("ptab")) out.put('\t');
            else if (tag.is("noBreakHyphen")) out.put('-');
        }
        return true;
    }, [&](const char *text, size_t n, bool raw) {
        if (capture && !skipped) append_xml_text(out, text, n, raw);
    });
}

struct SharedStrings {
    TextSink text{static_cast<size_t>(kMaxOfficePartBytes)};
    uint32_t *ends = nullptr;
    UINT count = 0;
    UINT capacity = 0;

    SharedStrings() = default;
    SharedStrings(const SharedStrings &) = delete;
    SharedStrings &operator=(const SharedStrings &) = delete;
    ~SharedStrings() { free(ends); }

    void push()
    {
        if (count == capacity) {
            const UINT next = capacity ? capacity * 2 : 256;
            auto *grown = static_cast<uint32_t *>(realloc(ends, next * sizeof(*ends)));
            if (!grown) return;
            ends = grown;
            capacity = next;
        }
        ends[count++] = static_cast<uint32_t>(text.size());
    }

    bool get(UINT index, const char **value, size_t *size) const
    {
        if (index >= count) return false;
        const uint32_t start = index ? ends[index - 1] : 0;
        *value = text.data() + start;
        *size = ends[index] - start;
        return true;
    }
};

void read_shared_strings(const char *xml, size_t size, SharedStrings &strings)
{
    bool item = false, capture = false;
    int phonetic = 0;
    scan_xml(xml, size, [&](const XmlTag &tag) {
        if (tag.is("si")) {
            item = tag.starts();
            if (tag.ends()) strings.push();
        } else if (tag.is("rPh")) {
            if (tag.starts()) ++phonetic;
            else if (tag.closing && phonetic) --phonetic;
        } else if (tag.is("t")) {
            capture = item && !phonetic && tag.starts();
        }
        return true;
    }, [&](const char *text, size_t n, bool raw) {
        if (capture) append_xml_text(strings.text, text, n, raw, true);
    });
}

int cell_column(const char *reference, size_t size)
{
    int column = 0;
    size_t i = 0;
    for (; i < size && i < 4; ++i) {
        char ch = reference[i];
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
        if (ch < 'A' || ch > 'Z') break;
        column = column * 26 + (ch - 'A' + 1);
    }
    return i ? column - 1 : -1;
}

bool extract_sheet(const char *xml, size_t size, const SharedStrings &strings, TextSink &out)
{
    TextSink value(32 * 1024);
    char type[16] = {};
    int column = -1, last_column = -1, written = 0;
    UINT rows = 0;
    bool cell = false, inline_string = false, capture = false, row_has_text = false, complete = true;
    int phonetic = 0;

    auto finish_cell = [&]() {
        cell = capture = false;
        if (!value.size() || column < 0 || column >= static_cast<int>(kMaxSheetColumns)) {
            value.clear();
            return;
        }
        const char *text = value.data();
        size_t text_size = value.size();
        if (strcmp(type, "s") == 0) {
            char digits[16] = {};
            memcpy(digits, text, text_size < sizeof(digits) - 1 ? text_size : sizeof(digits) - 1);
            if (!strings.get(static_cast<UINT>(strtoul(digits, nullptr, 10)), &text, &text_size)) text_size = 0;
        } else if (strcmp(type, "b") == 0) {
            const bool truth = text_size == 1 && text[0] == '1';
            text = truth ? "TRUE" : "FALSE";
            text_size = truth ? 4 : 5;
        }
        if (text_size) {
            for (int pad = row_has_text ? written : 0; pad < column; ++pad) out.put('\t');
            if (row_has_text && column <= written) out.put('\t');
            append_plain(out, text, text_size, true);
            written = column;
            row_has_text = true;
        }
        value.clear();
    };

    scan_xml(xml, size, [&](const XmlTag &tag) {
        if (tag.is("row")) {
            if (tag.opens()) {
                row_has_text = false;
                last_column = -1;
                written = 0;
            }
            if (tag.ends() && row_has_text) {
                out.trim('\t');
                out.put('\n');
                if (++rows >= kMaxSheetRows) {
                    complete = false;
                    return false;
                }
            }
        } else if (tag.is("c")) {
            if (tag.opens()) {
                cell = true;
                inline_string = false;
                value.clear();
                type[0] = '\0';
                const char *attribute = nullptr;
                size_t attribute_size = 0;
                if (xml_attribute(tag, "t", false, &attribute, &attribute_size) && attribute_size < sizeof(type)) {
                    memcpy(type, attribute, attribute_size);
                    type[attribute_size] = '\0';
                }
                column = xml_attribute(tag, "r", false, &attribute, &attribute_size) ?
                    cell_column(attribute, attribute_size) : last_column + 1;
                if (column < 0) column = last_column + 1;
                last_column = column;
            }
            if (tag.ends()) finish_cell();
        } else if (tag.is("v")) {
            capture = cell && tag.starts();
        } else if (tag.is("is")) {
            inline_string = cell && tag.starts();
        } else if (tag.is("rPh")) {
            if (tag.starts()) ++phonetic;
            else if (tag.closing && phonetic) --phonetic;
        } else if (tag.is("t")) {
            capture = cell && inline_string && !phonetic && tag.starts();
        }
        return true;
    }, [&](const char *text, size_t n, bool raw) {
        if (capture) append_xml_text(value, text, n, raw, true);
    });
    return complete;
}

struct Relationship {
    char id[64];
    char type[48];
    char target[192];
};

struct OrderedPart {
    char part[192];
    char title[128];
    unsigned long number;
};

void copy_attribute(char *out, size_t cap, const char *value, size_t size)
{
    const size_t n = size < cap - 1 ? size : cap - 1;
    memcpy(out, value, n);
    out[n] = '\0';
}

bool resolve_part(const char *base, const char *target, char *out, size_t cap)
{
    const int n = target[0] == '/' ? snprintf(out, cap, "%s", target + 1) : snprintf(out, cap, "%s%s", base, target);
    if (n <= 0 || static_cast<size_t>(n) >= cap) return false;
    normalize_zip_part_name(out);
    return out[0] != '\0';
}

UINT read_relationships(const OfficePackage &package, const char *name, Relationship *relationships, UINT cap)
{
    const ZipPart *part = package.find(name);
    char *xml = nullptr;
    size_t size = 0;
    if (!part || FAILED(read_office_part(package, *part, &xml, &size))) return 0;
    UINT count = 0;
    scan_xml(xml, size, [&](const XmlTag &tag) {
        if (count >= cap) return false;
        if (!tag.is("Relationship") || !tag.opens()) return true;
        const char *value = nullptr;
        size_t value_size = 0;
        Relationship relationship = {};
        if (xml_attribute(tag, "TargetMode", false, &value, &value_size) && value_size == 8 &&
            memcmp(value, "External", 8) == 0)
            return true;
        if (!xml_attribute(tag, "Id", false, &value, &value_size) || value_size >= sizeof(relationship.id)) return true;
        copy_attribute(relationship.id, sizeof(relationship.id), value, value_size);
        if (!xml_attribute(tag, "Target", false, &value, &value_size) || value_size >= sizeof(relationship.target))
            return true;
        copy_attribute(relationship.target, sizeof(relationship.target), value, value_size);
        if (xml_attribute(tag, "Type", false, &value, &value_size)) {
            size_t tail = value_size;
            while (tail && value[tail - 1] != '/') --tail;
            copy_attribute(relationship.type, sizeof(relationship.type), value + tail, value_size - tail);
        }
        relationships[count++] = relationship;
        return true;
    }, [](const char *, size_t, bool) {});
    free(xml);
    return count;
}

UINT ordered_parts(const OfficePackage &package, const char *main_part, const char *relationships_part,
    const char *base, const char *item_tag, OrderedPart *items, UINT cap)
{
    auto *relationships = static_cast<Relationship *>(malloc(kMaxRelationships * sizeof(Relationship)));
    if (!relationships) return 0;
    const UINT relationship_count = read_relationships(package, relationships_part, relationships, kMaxRelationships);
    const ZipPart *part = package.find(main_part);
    char *xml = nullptr;
    size_t size = 0;
    UINT count = 0;
    if (relationship_count && part && SUCCEEDED(read_office_part(package, *part, &xml, &size))) {
        scan_xml(xml, size, [&](const XmlTag &tag) {
            if (count >= cap) return false;
            const char *value = nullptr;
            size_t value_size = 0;
            if (!tag.is(item_tag) || !tag.opens() || !xml_attribute(tag, "id", true, &value, &value_size)) return true;
            for (UINT i = 0; i < relationship_count; ++i) {
                if (strlen(relationships[i].id) != value_size || memcmp(relationships[i].id, value, value_size) != 0)
                    continue;
                OrderedPart item = {};
                if (resolve_part(base, relationships[i].target, item.part, sizeof(item.part)) && package.find(item.part)) {
                    if (xml_attribute(tag, "name", false, &value, &value_size)) {
                        TextSink title(sizeof(item.title) - 1);
                        append_xml_text(title, value, value_size, false, true);
                        const size_t title_size = title.truncated() ?
                            utf8_prefix_size(reinterpret_cast<const BYTE *>(title.data()), static_cast<DWORD>(title.size())) :
                            title.size();
                        if (title_size) memcpy(item.title, title.data(), title_size);
                    }
                    item.number = count + 1;
                    items[count++] = item;
                }
                break;
            }
            return true;
        }, [](const char *, size_t, bool) {});
        free(xml);
    }
    free(relationships);
    return count;
}

int compare_ordered_parts(const void *left, const void *right)
{
    const unsigned long a = static_cast<const OrderedPart *>(left)->number;
    const unsigned long b = static_cast<const OrderedPart *>(right)->number;
    return a < b ? -1 : a > b ? 1 : 0;
}

UINT numbered_parts(const OfficePackage &package, const char *prefix, OrderedPart *items, UINT cap)
{
    const size_t prefix_size = strlen(prefix);
    UINT count = 0;
    for (UINT i = 0; i < package.count && count < cap; ++i) {
        const char *name = package.parts[i].name;
        if (_strnicmp(name, prefix, prefix_size) != 0) continue;
        const char *digits = name + prefix_size;
        char *after = nullptr;
        const unsigned long number = strtoul(digits, &after, 10);
        if (after == digits || _stricmp(after, ".xml") != 0) continue;
        items[count] = {};
        copy_attribute(items[count].part, sizeof(items[count].part), name, strlen(name));
        items[count].number = number;
        ++count;
    }
    qsort(items, count, sizeof(*items), compare_ordered_parts);
    return count;
}

void main_document_part(const OfficePackage &package, char *out, size_t cap)
{
    Relationship relationships[32];
    const UINT count = read_relationships(package, "_rels/.rels", relationships, ARRAYSIZE(relationships));
    for (UINT i = 0; i < count; ++i) {
        if (strcmp(relationships[i].type, "officeDocument") == 0 &&
            resolve_part("", relationships[i].target, out, cap) && package.find(out))
            return;
    }
    if (package.find("word/document.xml")) {
        snprintf(out, cap, "%s", "word/document.xml");
        return;
    }
    if (package.find("word/document2.xml")) {
        snprintf(out, cap, "%s", "word/document2.xml");
        return;
    }
    snprintf(out, cap, "%s", "word/document.xml");
}

void section_heading(TextSink &text, const char *heading)
{
    if (text.size()) text.append("\n\n", 2);
    text.append(heading, strlen(heading));
    text.put('\n');
}

bool finish_document_text(const TextSink &sink, bool truncated, as_ql_content *out)
{
    DWORD bytes = static_cast<DWORD>(sink.size());
    if (truncated) bytes = utf8_prefix_size(reinterpret_cast<const BYTE *>(sink.data()), bytes);
    if (!bytes) return false;
    const int chars = MultiByteToWideChar(CP_UTF8, 0, sink.data(), static_cast<int>(bytes), nullptr, 0);
    if (chars <= 0) return false;
    auto *text = static_cast<wchar_t *>(malloc((static_cast<size_t>(chars) + 1) * sizeof(wchar_t)));
    if (!text) return false;
    MultiByteToWideChar(CP_UTF8, 0, sink.data(), static_cast<int>(bytes), text, chars);
    size_t length = 0;
    int newlines = 0;
    for (int i = 0; i < chars; ++i) {
        const wchar_t ch = text[i];
        if (ch == L'\n') {
            while (length && (text[length - 1] == L' ' || text[length - 1] == L'\t')) --length;
            if (!length || ++newlines > 2) continue;
        } else {
            newlines = 0;
        }
        text[length++] = ch;
    }
    while (length && (text[length - 1] == L'\n' || text[length - 1] == L' ' || text[length - 1] == L'\t')) --length;
    if (!length) {
        free(text);
        return false;
    }
    text[length] = L'\0';
    out->text = text;
    out->truncated = truncated;
    return true;
}

/* ---------- 原生 RTF 解码器（支持 \uN Unicode 与 \'xx ANSI/GBK 中文） ---------- */

int hex_val(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

void flush_rtf_mbcs(char *buf, size_t &len, UINT codepage, TextSink &out)
{
    if (!len) return;
    wchar_t wide[128];
    const int wn = MultiByteToWideChar(codepage, 0, buf, static_cast<int>(len), wide, ARRAYSIZE(wide));
    if (wn > 0) {
        char utf8[384];
        const int un = WideCharToMultiByte(CP_UTF8, 0, wide, wn, utf8, sizeof(utf8), nullptr, nullptr);
        if (un > 0) out.append(utf8, static_cast<size_t>(un));
    }
    len = 0;
}

HRESULT decode_rtf_bytes(const BYTE *data, size_t size, as_ql_content *out)
{
    TextSink text(kMaxDocumentBytes);
    struct GroupState {
        int uc = 1;
        bool skip = false;
    };
    GroupState stack[64];
    int depth = 0;
    UINT codepage = CP_ACP;
    char mb_buf[64];
    size_t mb_len = 0;
    int skip_chars = 0;

    auto is_skipped_dest = [](const char *word, size_t wlen) {
        static const char *const ignored[] = {
            "fonttbl", "colortbl", "stylesheet", "info", "pict", "object",
            "header", "footer", "headerl", "headerr", "footerl", "footerr",
            "listtable", "listoverridetable", "themedata", "colorschememapping",
            "datastore", "latentstyles", "xmlnstbl", "rsidtbl", "mmathPr",
        };
        for (const char *s : ignored) {
            if (strlen(s) == wlen && memcmp(s, word, wlen) == 0) return true;
        }
        return false;
    };

    for (size_t i = 0; i < size && !text.truncated();) {
        const char ch = static_cast<char>(data[i]);
        if (ch == '{') {
            flush_rtf_mbcs(mb_buf, mb_len, codepage, text);
            if (depth + 1 < 64) {
                stack[depth + 1] = stack[depth];
                ++depth;
            }
            ++i;
            continue;
        }
        if (ch == '}') {
            flush_rtf_mbcs(mb_buf, mb_len, codepage, text);
            if (depth > 0) --depth;
            ++i;
            continue;
        }
        if (ch == '\r' || ch == '\n') {
            ++i;
            continue;
        }
        if (ch == '\\') {
            ++i;
            if (i >= size) break;
            const char next = static_cast<char>(data[i]);
            if (next == '\\' || next == '{' || next == '}') {
                flush_rtf_mbcs(mb_buf, mb_len, codepage, text);
                if (!stack[depth].skip) {
                    if (skip_chars > 0) --skip_chars;
                    else text.put(next);
                }
                ++i;
                continue;
            }
            if (next == '*') {
                flush_rtf_mbcs(mb_buf, mb_len, codepage, text);
                stack[depth].skip = true;
                ++i;
                continue;
            }
            if (next == '~') {
                flush_rtf_mbcs(mb_buf, mb_len, codepage, text);
                if (!stack[depth].skip) text.put(' ');
                ++i;
                continue;
            }
            if (next == '\'') {
                if (i + 2 < size) {
                    const int hi = hex_val(static_cast<char>(data[i + 1]));
                    const int lo = hex_val(static_cast<char>(data[i + 2]));
                    i += 3;
                    if (hi >= 0 && lo >= 0 && !stack[depth].skip) {
                        if (skip_chars > 0) {
                            --skip_chars;
                        } else {
                            if (mb_len >= sizeof(mb_buf)) flush_rtf_mbcs(mb_buf, mb_len, codepage, text);
                            mb_buf[mb_len++] = static_cast<char>((hi << 4) | lo);
                        }
                    }
                } else {
                    ++i;
                }
                continue;
            }
            if ((next >= 'a' && next <= 'z') || (next >= 'A' && next <= 'Z')) {
                flush_rtf_mbcs(mb_buf, mb_len, codepage, text);
                const size_t wstart = i;
                while (i < size && ((data[i] >= 'a' && data[i] <= 'z') || (data[i] >= 'A' && data[i] <= 'Z'))) ++i;
                const char *word = reinterpret_cast<const char *>(data + wstart);
                const size_t wlen = i - wstart;

                bool has_param = false;
                bool neg = false;
                long param = 0;
                if (i < size && (data[i] == '-' || (data[i] >= '0' && data[i] <= '9'))) {
                    has_param = true;
                    if (data[i] == '-') { neg = true; ++i; }
                    while (i < size && data[i] >= '0' && data[i] <= '9') {
                        param = param * 10 + (data[i] - '0');
                        ++i;
                    }
                    if (neg) param = -param;
                }
                if (i < size && data[i] == ' ') ++i;

                if (wlen == 7 && memcmp(word, "ansicpg", 7) == 0 && has_param && param > 0) {
                    codepage = static_cast<UINT>(param);
                } else if (wlen == 2 && memcmp(word, "uc", 2) == 0 && has_param && param >= 0 && param <= 8) {
                    stack[depth].uc = static_cast<int>(param);
                } else if (is_skipped_dest(word, wlen)) {
                    stack[depth].skip = true;
                } else if (!stack[depth].skip) {
                    if (wlen == 1 && word[0] == 'u' && has_param) {
                        uint32_t cp = param < 0 ? static_cast<uint32_t>(param + 65536) : static_cast<uint32_t>(param);
                        if (cp >= 0x20 && cp <= 0xffff && !(cp >= 0xd800 && cp <= 0xdfff)) {
                            char u8[4];
                            text.append(u8, utf8_encode(cp, u8));
                        }
                        skip_chars = stack[depth].uc;
                    } else if ((wlen == 3 && memcmp(word, "par", 3) == 0) ||
                        (wlen == 4 && memcmp(word, "line", 4) == 0) ||
                        (wlen == 3 && memcmp(word, "row", 3) == 0)) {
                        text.put('\n');
                    } else if ((wlen == 3 && memcmp(word, "tab", 3) == 0) ||
                        (wlen == 4 && memcmp(word, "cell", 4) == 0)) {
                        text.put('\t');
                    }
                }
                continue;
            }
            ++i;
            continue;
        }
        flush_rtf_mbcs(mb_buf, mb_len, codepage, text);
        if (!stack[depth].skip) {
            if (skip_chars > 0) --skip_chars;
            else if (static_cast<unsigned char>(ch) >= 0x20) text.put(ch);
        }
        ++i;
    }
    flush_rtf_mbcs(mb_buf, mb_len, codepage, text);
    return finish_document_text(text, text.truncated(), out) ? S_OK : S_FALSE;
}

/* ---------- HTML 伪装 .doc 文本提取 ---------- */

HRESULT decode_html_doc_bytes(const BYTE *data, size_t size, as_ql_content *out)
{
    TextSink text(kMaxDocumentBytes);
    int skip_depth = 0;
    scan_xml(reinterpret_cast<const char *>(data), size, [&](const XmlTag &tag) {
        if (_strnicmp(tag.name, "style", tag.name_size) == 0 || _strnicmp(tag.name, "script", tag.name_size) == 0 ||
            _strnicmp(tag.name, "head", tag.name_size) == 0) {
            if (tag.starts()) ++skip_depth;
            else if (tag.closing && skip_depth) --skip_depth;
            return true;
        }
        if (skip_depth) return true;
        if ((tag.name_size == 1 && (tag.name[0] == 'p' || tag.name[0] == 'P')) ||
            (tag.name_size == 2 && (_strnicmp(tag.name, "br", 2) == 0 || _strnicmp(tag.name, "tr", 2) == 0)) ||
            (tag.name_size == 3 && _strnicmp(tag.name, "div", 3) == 0)) {
            if (tag.ends() || _strnicmp(tag.name, "br", 2) == 0) text.put('\n');
        } else if (tag.name_size == 2 && _strnicmp(tag.name, "td", 2) == 0 && tag.ends()) {
            text.put('\t');
        }
        return !text.truncated();
    }, [&](const char *t, size_t n, bool raw) {
        if (!skip_depth) append_xml_text(text, t, n, raw);
    });
    return finish_document_text(text, text.truncated(), out) ? S_OK : S_FALSE;
}

/* ---------- 原生 MS-CFB (OLE2) + MS-DOC (.doc) 文本片表解析器 ---------- */

struct CfbArchive {
    const BYTE *buf = nullptr;
    size_t size = 0;
    uint32_t sector_size = 512;
    uint32_t mini_sector_size = 64;
    uint32_t mini_cutoff = 4096;
    uint32_t dir_start = 0;
    uint32_t minifat_start = 0xFFFFFFFEu;
    uint32_t *fat = nullptr;
    size_t fat_count = 0;
    uint32_t *minifat = nullptr;
    size_t minifat_count = 0;
    BYTE *ministream = nullptr;
    size_t ministream_size = 0;

    ~CfbArchive()
    {
        free(fat);
        free(minifat);
        free(ministream);
    }

    const BYTE *sector_ptr(uint32_t sid) const
    {
        const uint64_t off = (static_cast<uint64_t>(sid) + 1ull) * sector_size;
        if (off > size || sector_size > size - off) return nullptr;
        return buf + off;
    }

    BYTE *read_chain(uint32_t start_sid, uint64_t stream_size, size_t *out_size) const
    {
        if (out_size) *out_size = 0;
        if (start_sid >= 0xFFFFFFFAu || stream_size == 0 || stream_size > kMaxLegacyDocBytes) return nullptr;
        auto *dst = static_cast<BYTE *>(malloc(static_cast<size_t>(stream_size)));
        if (!dst) return nullptr;
        size_t copied = 0;
        uint32_t sid = start_sid;
        size_t hops = 0;
        const size_t max_hops = fat_count + 1;
        while (copied < stream_size && sid < fat_count && hops++ < max_hops) {
            const BYTE *sec = sector_ptr(sid);
            if (!sec) break;
            const size_t chunk = (stream_size - copied < sector_size) ? static_cast<size_t>(stream_size - copied) : sector_size;
            memcpy(dst + copied, sec, chunk);
            copied += chunk;
            sid = fat[sid];
        }
        if (copied == 0) {
            free(dst);
            return nullptr;
        }
        if (out_size) *out_size = copied;
        return dst;
    }

    BYTE *read_mini_chain(uint32_t start_sid, uint64_t stream_size, size_t *out_size) const
    {
        if (out_size) *out_size = 0;
        if (!ministream || start_sid >= 0xFFFFFFFAu || stream_size == 0 || stream_size > kMaxLegacyDocBytes) return nullptr;
        auto *dst = static_cast<BYTE *>(malloc(static_cast<size_t>(stream_size)));
        if (!dst) return nullptr;
        size_t copied = 0;
        uint32_t sid = start_sid;
        size_t hops = 0;
        const size_t max_hops = minifat_count + 1;
        while (copied < stream_size && sid < minifat_count && hops++ < max_hops) {
            const uint64_t off = static_cast<uint64_t>(sid) * mini_sector_size;
            if (off >= ministream_size) break;
            size_t avail = ministream_size - static_cast<size_t>(off);
            if (avail > mini_sector_size) avail = mini_sector_size;
            const size_t chunk = (stream_size - copied < avail) ? static_cast<size_t>(stream_size - copied) : avail;
            memcpy(dst + copied, ministream + off, chunk);
            copied += chunk;
            sid = minifat[sid];
        }
        if (copied == 0) {
            free(dst);
            return nullptr;
        }
        if (out_size) *out_size = copied;
        return dst;
    }

    bool init(const BYTE *data, size_t len)
    {
        if (!data || len < 512) return false;
        if (zip_u32(data) != 0xe011cfd0u || zip_u32(data + 4) != 0xe11ab1a1u) return false;
        buf = data;
        size = len;
        const uint16_t sec_shift = zip_u16(data + 30);
        const uint16_t mini_shift = zip_u16(data + 32);
        if (sec_shift != 9 && sec_shift != 12) return false;
        if (mini_shift < 3 || mini_shift > 10) return false;
        sector_size = 1u << sec_shift;
        mini_sector_size = 1u << mini_shift;
        if (len < sector_size) return false;

        const uint32_t num_fat = zip_u32(data + 44);
        dir_start = zip_u32(data + 48);
        mini_cutoff = zip_u32(data + 56);
        minifat_start = zip_u32(data + 60);
        const uint32_t num_minifat = zip_u32(data + 64);
        uint32_t difat_sid = zip_u32(data + 68);
        const uint32_t num_difat = zip_u32(data + 72);

        if (!num_fat || num_fat > 8192) return false;
        const uint32_t entries_per_sec = sector_size / 4;
        fat_count = static_cast<size_t>(num_fat) * entries_per_sec;
        fat = static_cast<uint32_t *>(malloc(fat_count * sizeof(uint32_t)));
        if (!fat) return false;

        size_t fat_idx = 0;
        auto load_fat_sector = [&](uint32_t sid) {
            if (fat_idx >= fat_count || sid >= 0xFFFFFFFAu) return;
            const BYTE *sec = sector_ptr(sid);
            if (!sec) return;
            for (uint32_t k = 0; k < entries_per_sec && fat_idx < fat_count; ++k) {
                fat[fat_idx++] = zip_u32(sec + k * 4);
            }
        };

        for (uint32_t i = 0; i < 109 && fat_idx < fat_count; ++i) {
            load_fat_sector(zip_u32(data + 76 + i * 4));
        }
        for (uint32_t d = 0; d < num_difat && difat_sid < 0xFFFFFFFAu && fat_idx < fat_count; ++d) {
            const BYTE *dsec = sector_ptr(difat_sid);
            if (!dsec) break;
            for (uint32_t k = 0; k < entries_per_sec - 1 && fat_idx < fat_count; ++k) {
                load_fat_sector(zip_u32(dsec + k * 4));
            }
            difat_sid = zip_u32(dsec + (entries_per_sec - 1) * 4);
        }
        fat_count = fat_idx;
        if (!fat_count) return false;

        /* 读取 MiniFAT（如有） */
        if (num_minifat > 0 && num_minifat < 4096 && minifat_start < 0xFFFFFFFAu) {
            size_t mf_bytes = 0;
            BYTE *mf_raw = read_chain(minifat_start, static_cast<uint64_t>(num_minifat) * sector_size, &mf_bytes);
            if (mf_raw && mf_bytes >= 4) {
                minifat_count = mf_bytes / 4;
                minifat = static_cast<uint32_t *>(malloc(minifat_count * sizeof(uint32_t)));
                if (minifat) {
                    for (size_t k = 0; k < minifat_count; ++k) minifat[k] = zip_u32(mf_raw + k * 4);
                }
            }
            free(mf_raw);
        }

        /* 从目录第 0 项（Root Entry）读取 MiniStream */
        const BYTE *root_sec = sector_ptr(dir_start);
        if (root_sec) {
            const uint32_t root_sid = zip_u32(root_sec + 116);
            const uint32_t root_size = zip_u32(root_sec + 120);
            if (root_sid < 0xFFFFFFFAu && root_size > 0 && root_size <= kMaxLegacyDocBytes) {
                ministream = read_chain(root_sid, root_size, &ministream_size);
            }
        }
        return true;
    }

    BYTE *read_stream(const wchar_t *target_name, size_t *out_size) const
    {
        if (out_size) *out_size = 0;
        uint32_t sid = dir_start;
        size_t hops = 0;
        const size_t max_hops = fat_count + 1;
        while (sid < fat_count && hops++ < max_hops) {
            const BYTE *sec = sector_ptr(sid);
            if (!sec) break;
            for (uint32_t off = 0; off + 128 <= sector_size; off += 128) {
                const BYTE *ent = sec + off;
                const BYTE type = ent[66];
                if (type != 2) continue; /* 仅普通流（Stream Object） */
                uint16_t name_bytes = zip_u16(ent + 64);
                if (name_bytes < 2 || name_bytes > 64) continue;
                wchar_t name[34] = {};
                const UINT chars = (name_bytes / 2) - 1;
                for (UINT c = 0; c < chars && c < 32; ++c) name[c] = static_cast<wchar_t>(zip_u16(ent + c * 2));
                if (_wcsicmp(name, target_name) == 0) {
                    const uint32_t start = zip_u32(ent + 116);
                    uint64_t slen = zip_u32(ent + 120);
                    if (sector_size == 4096) slen |= static_cast<uint64_t>(zip_u32(ent + 124)) << 32;
                    if (slen < mini_cutoff && ministream && minifat) {
                        return read_mini_chain(start, slen, out_size);
                    }
                    return read_chain(start, slen, out_size);
                }
            }
            sid = fat[sid];
        }
        return nullptr;
    }
};

void append_doc_wchar(wchar_t ch, int &field_depth, bool &field_result, TextSink &out)
{
    if (ch == 0x0013) { ++field_depth; field_result = false; return; }
    if (ch == 0x0014) { if (field_depth > 0) field_result = true; return; }
    if (ch == 0x0015) { if (field_depth > 0) --field_depth; field_result = false; return; }
    if (field_depth > 0 && !field_result) return;

    if (ch == L'\r' || ch == 0x000b || ch == 0x000c) {
        out.put('\n');
    } else if (ch == 0x0007 || ch == L'\t') {
        out.put('\t');
    } else if (ch >= 0x0020 && !(ch >= 0xd800 && ch <= 0xdfff)) {
        char u8[4];
        out.append(u8, utf8_encode(static_cast<uint32_t>(ch), u8));
    }
}

HRESULT decode_legacy_word_ole(const BYTE *file_data, size_t file_size, as_ql_content *out)
{
    CfbArchive cfb;
    if (!cfb.init(file_data, file_size)) return E_FAIL;

    size_t wd_size = 0;
    BYTE *wd = cfb.read_stream(L"WordDocument", &wd_size);
    if (!wd || wd_size < 0x0200) {
        free(wd);
        return E_FAIL;
    }

    /* 检测 FIB 签名与加密位（MS-DOC 2.5.1 FibBase） */
    const uint16_t w_ident = zip_u16(wd);
    const uint16_t flags_a = zip_u16(wd + 10);
    if (w_ident == 0xA5EC && (flags_a & 0x0100u)) {
        free(wd);
        return HRESULT_FROM_WIN32(ERROR_FILE_ENCRYPTED);
    }

    const bool use_1table = (flags_a & 0x0200u) != 0;
    size_t tbl_size = 0;
    BYTE *tbl = cfb.read_stream(use_1table ? L"1Table" : L"0Table", &tbl_size);

    TextSink text(kMaxDocumentBytes);
    bool extracted_piece_table = false;

    if (w_ident == 0xA5EC && tbl && tbl_size > 0 && wd_size >= 0x01AA) {
        const uint32_t ccp_text = zip_u32(wd + 0x004C);
        const uint32_t fc_clx = zip_u32(wd + 0x01A2);
        const uint32_t lcb_clx = zip_u32(wd + 0x01A6);
        if (lcb_clx > 0 && fc_clx < tbl_size && lcb_clx <= tbl_size - fc_clx) {
            const BYTE *clx = tbl + fc_clx;
            size_t pos = 0;
            /* 跳过 Prc 项（clxt == 1）找到 Pcdt（clxt == 2） */
            while (pos < lcb_clx && clx[pos] == 0x01) {
                if (pos + 3 > lcb_clx) break;
                const uint16_t cb_grp = zip_u16(clx + pos + 1);
                pos += 3 + cb_grp;
            }
            if (pos + 5 <= lcb_clx && clx[pos] == 0x02) {
                const uint32_t lcb_pcdt = zip_u32(clx + pos + 1);
                const BYTE *pcdt = clx + pos + 5;
                if (lcb_pcdt <= lcb_clx - (pos + 5) && lcb_pcdt >= 12 && ((lcb_pcdt - 4) % 12) == 0) {
                    const uint32_t n = (lcb_pcdt - 4) / 12;
                    const BYTE *pcds = pcdt + (static_cast<size_t>(n) + 1) * 4;
                    int field_depth = 0;
                    bool field_result = false;
                    for (uint32_t i = 0; i < n && !text.truncated(); ++i) {
                        const uint32_t cp_start = zip_u32(pcdt + i * 4);
                        const uint32_t cp_end = zip_u32(pcdt + (i + 1) * 4);
                        if (cp_end <= cp_start) continue;
                        if (ccp_text > 0 && cp_start >= ccp_text) break;
                        const uint32_t effective_end = (ccp_text > 0 && cp_end > ccp_text) ? ccp_text : cp_end;
                        const uint32_t chars = effective_end - cp_start;
                        const uint32_t fc_raw = zip_u32(pcds + i * 8 + 2);
                        const bool compressed = (fc_raw & 0x40000000u) != 0;
                        const uint32_t fc = compressed ? ((fc_raw & 0x3FFFFFFFu) >> 1) : (fc_raw & 0x3FFFFFFFu);
                        if (compressed) {
                            if (fc >= wd_size) continue;
                            const size_t avail = wd_size - fc;
                            const size_t cnt = chars < avail ? chars : avail;
                            for (size_t k = 0; k < cnt && !text.truncated(); ++k) {
                                const BYTE b = wd[fc + k];
                                wchar_t wch = b;
                                if (b >= 0x80) {
                                    MultiByteToWideChar(1252, 0, reinterpret_cast<const char *>(&b), 1, &wch, 1);
                                }
                                append_doc_wchar(wch, field_depth, field_result, text);
                            }
                        } else {
                            if (fc >= wd_size) continue;
                            const size_t avail_chars = (wd_size - fc) / 2;
                            const size_t cnt = chars < avail_chars ? chars : avail_chars;
                            for (size_t k = 0; k < cnt && !text.truncated(); ++k) {
                                const wchar_t wch = static_cast<wchar_t>(zip_u16(wd + fc + k * 2));
                                append_doc_wchar(wch, field_depth, field_result, text);
                            }
                        }
                    }
                    extracted_piece_table = text.size() > 0;
                }
            }
        }
    }

    /* 兜底：若非标准 FIB，则扫描 WordDocument 连续可读 UTF-16LE 片段 */
    if (!extracted_piece_table && wd_size > 1024) {
        size_t run_start = 0, run_chars = 0;
        for (size_t off = 512; off + 1 < wd_size && !text.truncated(); off += 2) {
            const wchar_t wch = static_cast<wchar_t>(zip_u16(wd + off));
            const bool printable = (wch >= 0x20 && wch <= 0x7e) || (wch >= 0x4e00 && wch <= 0x9fff) ||
                (wch >= 0x3000 && wch <= 0x303f) || (wch >= 0xff00 && wch <= 0xffef) ||
                wch == L'\r' || wch == L'\n' || wch == L'\t';
            if (printable) {
                if (run_chars == 0) run_start = off;
                ++run_chars;
            } else {
                if (run_chars >= 6) {
                    int fd = 0;
                    bool fr = false;
                    for (size_t k = 0; k < run_chars && !text.truncated(); ++k) {
                        append_doc_wchar(static_cast<wchar_t>(zip_u16(wd + run_start + k * 2)), fd, fr, text);
                    }
                    text.put('\n');
                }
                run_chars = 0;
            }
        }
    }

    free(tbl);
    free(wd);
    return finish_document_text(text, text.truncated(), out) ? S_OK : S_FALSE;
}

/* 尝试从纯图片 .docx（如扫描件文档）中取出首张内嵌图片预览 */
bool try_decode_word_embedded_image(const OfficePackage &package, Bounds limit, as_ql_content *out)
{
    for (UINT i = 0; i < package.count; ++i) {
        const ZipPart &p = package.parts[i];
        if (_strnicmp(p.name, "word/media/", 11) != 0 || p.size == 0 || p.size > kMaxZipPreviewBytes) continue;
        char *raw = nullptr;
        size_t raw_size = 0;
        if (FAILED(read_office_part(package, p, &raw, &raw_size))) continue;
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool need_uninit = (com == S_OK || com == S_FALSE);
        bool ok = false;
        if (SUCCEEDED(com) || com == RPC_E_CHANGED_MODE) {
            if (SUCCEEDED(decode_image_memory(reinterpret_cast<const BYTE *>(raw), raw_size, limit, out))) {
                out->kind = AS_QL_IMAGE;
                ok = true;
            }
            if (need_uninit) CoUninitialize();
        }
        free(raw);
        if (ok) return true;
    }
    return false;
}

/* 读取整文件到内存（仅用于 .doc / .rtf / .wps，严格限量 <= 32 MB） */
BYTE *read_bounded_file(const wchar_t *path, uint64_t max_bytes, size_t *out_size, HRESULT *out_hr)
{
    *out_size = 0;
    *out_hr = S_OK;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        *out_hr = HRESULT_FROM_WIN32(GetLastError());
        return nullptr;
    }
    LARGE_INTEGER sz = {};
    if (!GetFileSizeEx(f, &sz)) {
        *out_hr = HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(f);
        return nullptr;
    }
    if (sz.QuadPart == 0) {
        CloseHandle(f);
        *out_hr = S_FALSE;
        return nullptr;
    }
    if (static_cast<uint64_t>(sz.QuadPart) > max_bytes) {
        CloseHandle(f);
        *out_hr = HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        return nullptr;
    }
    const DWORD bytes = static_cast<DWORD>(sz.QuadPart);
    BYTE *buf = static_cast<BYTE *>(malloc(bytes + 1));
    if (!buf) {
        CloseHandle(f);
        *out_hr = E_OUTOFMEMORY;
        return nullptr;
    }
    DWORD got = 0;
    const BOOL ok = ReadFile(f, buf, bytes, &got, nullptr);
    CloseHandle(f);
    if (!ok || !got) {
        free(buf);
        *out_hr = E_FAIL;
        return nullptr;
    }
    buf[got] = 0;
    *out_size = got;
    return buf;
}

/* S_OK with text (or AS_QL_IMAGE for image-only docx), S_FALSE when empty, or failure. */
HRESULT decode_office(const wchar_t *path, OfficeFormat format, Bounds limit, as_ql_content *out,
    const DecodeCancellation &cancellation)
{
    if (format == OfficeFormat::legacy_other) return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);

    if (format == OfficeFormat::rtf || format == OfficeFormat::legacy_word) {
        if (cancellation.requested()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        size_t fsize = 0;
        HRESULT hr = S_OK;
        BYTE *fdata = read_bounded_file(path, kMaxLegacyDocBytes, &fsize, &hr);
        if (!fdata) return hr; /* S_FALSE = 空文件 */

        /* 魔数嗅探：兼容 RTF、HTML 伪装 .doc、改名 .docx 以及真正的 OLE2 .doc */
        size_t lead = 0;
        while (lead < fsize && (fdata[lead] == ' ' || fdata[lead] == '\t' || fdata[lead] == '\r' || fdata[lead] == '\n')) ++lead;
        if (fsize - lead >= 5 && memcmp(fdata + lead, "{\\rtf", 5) == 0) {
            hr = decode_rtf_bytes(fdata + lead, fsize - lead, out);
            free(fdata);
            return hr;
        }
        if (fsize >= 4 && zip_u32(fdata) == kZipLocalHeader) {
            free(fdata);
            format = OfficeFormat::word; /* 实际上是 ZIP/OOXML，转入下方 OOXML 解析 */
        } else if (fsize >= 8 && zip_u32(fdata) == 0xe011cfd0u && zip_u32(fdata + 4) == 0xe11ab1a1u) {
            hr = decode_legacy_word_ole(fdata, fsize, out);
            free(fdata);
            return hr;
        } else if (fsize - lead >= 5 &&
            (_strnicmp(reinterpret_cast<const char *>(fdata + lead), "<html", 5) == 0 ||
             _strnicmp(reinterpret_cast<const char *>(fdata + lead), "<!doc", 5) == 0 ||
             _strnicmp(reinterpret_cast<const char *>(fdata + lead), "<?xml", 5) == 0 ||
             _strnicmp(reinterpret_cast<const char *>(fdata + lead), "MIME-", 5) == 0)) {
            hr = decode_html_doc_bytes(fdata + lead, fsize - lead, out);
            free(fdata);
            return hr;
        } else {
            free(fdata);
            return E_FAIL;
        }
    }

    OfficePackage package;
    HRESULT status = open_office_package(path, &package);
    if (status == S_FALSE) return S_FALSE; /* 0 字节新建空白文档 */
    if (FAILED(status)) return status;
    if (cancellation.requested()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);

    TextSink text(kMaxDocumentBytes);
    bool truncated = false;
    char *xml = nullptr;
    size_t size = 0;
    if (format == OfficeFormat::word) {
        char name[192];
        main_document_part(package, name, sizeof(name));
        const ZipPart *part = package.find(name);
        if (!part) return E_FAIL;
        status = read_office_part(package, *part, &xml, &size);
        if (FAILED(status)) return status;
        extract_markup_text(xml, size, text);
        free(xml);
    } else {
        auto *items = static_cast<OrderedPart *>(malloc(kMaxOrderedParts * sizeof(OrderedPart)));
        if (!items) return E_OUTOFMEMORY;
        const bool slides = format == OfficeFormat::slides;
        UINT count = slides ?
            ordered_parts(package, "ppt/presentation.xml", "ppt/_rels/presentation.xml.rels", "ppt/", "sldId", items, kMaxOrderedParts) :
            ordered_parts(package, "xl/workbook.xml", "xl/_rels/workbook.xml.rels", "xl/", "sheet", items, kMaxOrderedParts);
        if (!count) count = numbered_parts(package, slides ? "ppt/slides/slide" : "xl/worksheets/sheet", items, kMaxOrderedParts);
        SharedStrings strings;
        if (!slides) {
            const ZipPart *part = package.find("xl/sharedStrings.xml");
            if (part && SUCCEEDED(read_office_part(package, *part, &xml, &size))) {
                read_shared_strings(xml, size, strings);
                free(xml);
            }
        }
        status = count ? S_OK : E_FAIL;
        UINT shown = 0;
        for (UINT i = 0; SUCCEEDED(status) && i < count && !text.truncated(); ++i) {
            if (cancellation.requested()) {
                status = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                break;
            }
            if (!slides && !strstr(items[i].part, "worksheets/")) continue;
            const ZipPart *part = package.find(items[i].part);
            if (!part || FAILED(read_office_part(package, *part, &xml, &size))) continue;
            char heading[192];
            ++shown;
            if (slides) snprintf(heading, sizeof(heading), "\xe2\x80\x94 \xe7\xac\xac %u \xe9\xa1\xb5 \xe2\x80\x94", shown);
            else if (items[i].title[0]) snprintf(heading, sizeof(heading), "\xe2\x80\x94 %s \xe2\x80\x94", items[i].title);
            else snprintf(heading, sizeof(heading), "\xe2\x80\x94 \xe5\xb7\xa5\xe4\xbd\x9c\xe8\xa1\xa8 %u \xe2\x80\x94", shown);
            section_heading(text, heading);
            if (slides) extract_markup_text(xml, size, text);
            else if (!extract_sheet(xml, size, strings, text)) truncated = true;
            free(xml);
        }
        free(items);
        if (FAILED(status)) return status;
    }
    if (text.failed()) return E_OUTOFMEMORY;
    truncated = truncated || text.truncated();
    if (finish_document_text(text, truncated, out)) return S_OK;
    if (format == OfficeFormat::word && try_decode_word_embedded_image(package, limit, out)) return S_OK;
    return S_FALSE;
}
