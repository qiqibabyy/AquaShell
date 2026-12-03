/* Office Open XML text preview, included inside quick_look_content.cpp's
   anonymous namespace. ECMA-376 packages are ZIP files: the preview inflates
   only the XML parts that carry text and never runs embedded content. */

constexpr uint64_t kMaxOfficePartBytes = 48ull * 1024 * 1024;
constexpr size_t kMaxDocumentBytes = 512 * 1024;
constexpr UINT kMaxZipParts = 8192;
constexpr UINT kMaxOrderedParts = 1024;
constexpr UINT kMaxRelationships = 4096;
constexpr UINT kMaxSheetRows = 2000;
constexpr UINT kMaxSheetColumns = 64;
constexpr uint32_t kZipLocalHeader = 0x04034b50;

enum class OfficeFormat { none, legacy, word, slides, sheets };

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
        {L".doc", OfficeFormat::legacy}, {L".xls", OfficeFormat::legacy}, {L".ppt", OfficeFormat::legacy},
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

    /* Returns 0 for a complete code, >0 for an incomplete one, <0 when over-subscribed. */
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
        for (UINT i = 0; i < count; ++i) {
            if (_stricmp(parts[i].name, name) == 0) return &parts[i];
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
        /* ZIP64 extended information (APPNOTE 4.5.3) lists only the saturated fields, in this order. */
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
            package->parts[package->count++] = part;
        }
    }
    free(fields);
    return status;
}

/* Returns a NUL-terminated copy of one part. Free it with free(). */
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
    if (SUCCEEDED(status) && crc32_of(reinterpret_cast<const BYTE *>(text), static_cast<size_t>(part.size)) != part.crc)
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
    const char *name; /* Local name, after any namespace prefix. */
    size_t name_size;
    const char *attributes;
    size_t attributes_size;
    bool closing;
    bool empty;

    bool is(const char *local) const
    {
        return strlen(local) == name_size && memcmp(name, local, name_size) == 0;
    }
    /* A start tag or an empty-element tag. */
    bool opens() const { return !closing; }
    /* A start tag that has content to follow. */
    bool starts() const { return !closing && !empty; }
    /* An end tag or an empty-element tag. */
    bool ends() const { return closing || empty; }
};

/* A forgiving scanner for well-formed package XML. on_tag returns false to stop. */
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

/* Finds an attribute by local name. prefixed selects r:id over a plain id. */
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
    } named[] = {{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}};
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

/* Appends character data, mapping control characters other than tab and
   newline to spaces. flatten also turns tab and newline into spaces. */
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

/* WordprocessingML and DrawingML text. Paragraphs become lines, table cells
   are tab-separated, and alternate (fallback) content is skipped so a text
   box is not listed twice. */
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
            /* Tab stops in paragraph properties are also named tab; only a run's tab is text. */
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

/* Spreadsheet cell references such as "AB12": letters give the column. */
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

/* Returns false once the sheet hit the row limit. */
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
    return n > 0 && static_cast<size_t>(n) < cap;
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

/* Lists parts in the order the main part names them, such as slides in
   presentation.xml or sheets in workbook.xml, through its relationships. */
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

/* Fallback ordering by the number in names such as ppt/slides/slide12.xml. */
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
    snprintf(out, cap, "%s", "word/document.xml");
}

void section_heading(TextSink &text, const char *heading)
{
    if (text.size()) text.append("\n\n", 2);
    text.append(heading, strlen(heading));
    text.put('\n');
}

/* Tidies extracted UTF-8 into the preview text: trailing blanks are trimmed
   and runs of blank lines collapse to one. Returns false for no text. */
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

/* S_OK with text, S_FALSE when the document has no text, or a failure. */
HRESULT decode_office(const wchar_t *path, OfficeFormat format, as_ql_content *out,
    const DecodeCancellation &cancellation)
{
    if (format == OfficeFormat::legacy) return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    OfficePackage package;
    HRESULT status = open_office_package(path, &package);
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
    return finish_document_text(text, truncated, out) ? S_OK : S_FALSE;
}
