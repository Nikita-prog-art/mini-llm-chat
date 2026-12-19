#include "json.h"

#include <std/sys/crt.h>

#include <stdlib.h>

namespace chat {
    namespace {
        constexpr u32 jsonMaxDepth = 64;

        bool isJsonSpace(u8 ch) noexcept {
            return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r';
        }

        bool isDigit(u8 ch) noexcept {
            return ch >= '0' && ch <= '9';
        }

        int hexValue(u8 ch) noexcept {
            if (ch >= '0' && ch <= '9') {
                return ch - '0';
            }

            if (ch >= 'a' && ch <= 'f') {
                return ch - 'a' + 10;
            }

            if (ch >= 'A' && ch <= 'F') {
                return ch - 'A' + 10;
            }

            return -1;
        }

        u32 utf8Length(u32 cp) noexcept {
            if (cp < 0x80) {
                return 1;
            }

            if (cp < 0x800) {
                return 2;
            }

            if (cp < 0x10000) {
                return 3;
            }

            return 4;
        }

        void appendByte(stl::Buffer& out, u8 ch) {
            out.append(&ch, 1);
        }

        void appendUtf8(stl::Buffer& out, u32 cp) {
            u8 bytes[4];
            u32 len = 0;

            if (cp < 0x80) {
                bytes[len++] = (u8)cp;
            } else if (cp < 0x800) {
                bytes[len++] = (u8)(0xC0 | (cp >> 6));
                bytes[len++] = (u8)(0x80 | (cp & 0x3F));
            } else if (cp < 0x10000) {
                bytes[len++] = (u8)(0xE0 | (cp >> 12));
                bytes[len++] = (u8)(0x80 | ((cp >> 6) & 0x3F));
                bytes[len++] = (u8)(0x80 | (cp & 0x3F));
            } else {
                bytes[len++] = (u8)(0xF0 | (cp >> 18));
                bytes[len++] = (u8)(0x80 | ((cp >> 12) & 0x3F));
                bytes[len++] = (u8)(0x80 | ((cp >> 6) & 0x3F));
                bytes[len++] = (u8)(0x80 | (cp & 0x3F));
            }

            out.append(bytes, len);
        }

        void appendReplacement(stl::Buffer& out) {
            appendUtf8(out, 0xFFFD);
        }

        // Length of the valid UTF-8 sequence starting at `p`, or 0 when the
        // byte there does not begin one.
        u32 validUtf8Length(const u8* p, const u8* end) noexcept {
            if (p >= end) {
                return 0;
            }

            const u8 b0 = p[0];

            if (b0 < 0x80) {
                return 1;
            }

            if (b0 >= 0xC2 && b0 <= 0xDF) {
                if (p + 1 < end && (p[1] & 0xC0) == 0x80) {
                    return 2;
                }

                return 0;
            }

            if (b0 >= 0xE0 && b0 <= 0xEF) {
                if (p + 2 >= end) {
                    return 0;
                }

                const u8 b1 = p[1];
                const u8 b2 = p[2];

                if ((b2 & 0xC0) != 0x80) {
                    return 0;
                }

                if (b0 == 0xE0) {
                    return (b1 >= 0xA0 && b1 <= 0xBF) ? 3 : 0;
                }

                if (b0 == 0xED) {
                    return (b1 >= 0x80 && b1 <= 0x9F) ? 3 : 0;
                }

                return (b1 & 0xC0) == 0x80 ? 3 : 0;
            }

            if (b0 >= 0xF0 && b0 <= 0xF4) {
                if (p + 3 >= end) {
                    return 0;
                }

                const u8 b1 = p[1];

                if ((p[2] & 0xC0) != 0x80 || (p[3] & 0xC0) != 0x80) {
                    return 0;
                }

                if (b0 == 0xF0) {
                    return (b1 >= 0x90 && b1 <= 0xBF) ? 4 : 0;
                }

                if (b0 == 0xF4) {
                    return (b1 >= 0x80 && b1 <= 0x8F) ? 4 : 0;
                }

                return (b1 & 0xC0) == 0x80 ? 4 : 0;
            }

            return 0;
        }

    }

    struct JsonParser {
        stl::ObjPool* pool = nullptr;
        const u8* begin = nullptr;
        const u8* p = nullptr;
        const u8* end = nullptr;
        u32 errorOffset = 0;
        bool failed = false;

        void failAt(const u8* at) noexcept {
            if (!failed) {
                failed = true;
                errorOffset = at > begin ? (u32)(at - begin) : 0;
            }
        }

        void skipSpace() noexcept {
            while (p < end && isJsonSpace(*p)) {
                ++p;
            }
        }

        bool readHex4(const u8* at, u32& out) noexcept {
            if (at + 4 > end) {
                return false;
            }

            u32 value = 0;

            for (u32 i = 0; i < 4; ++i) {
                int digit = hexValue(at[i]);

                if (digit < 0) {
                    return false;
                }

                value = (value << 4) | (u32)digit;
            }

            out = value;

            return true;
        }

        // `p` points at the opening quote. Measures and (when `out` is
        // non-null) decodes the string body, leaving `p` just past the
        // closing quote.
        bool scanString(size_t& outLen, u8* out) noexcept {
            const u8* cur = p + 1;
            size_t len = 0;

            while (true) {
                if (cur >= end) {
                    failAt(end);

                    return false;
                }

                const u8 ch = *cur;

                if (ch == '"') {
                    ++cur;
                    p = cur;
                    outLen = len;

                    return true;
                }

                if (ch < 0x20) {
                    failAt(cur);

                    return false;
                }

                if (ch != '\\') {
                    if (out) {
                        out[len] = ch;
                    }

                    ++len;
                    ++cur;

                    continue;
                }

                const u8* esc = cur;
                ++cur;

                if (cur >= end) {
                    failAt(end);

                    return false;
                }

                const u8 kind = *cur;

                if (kind == '"' || kind == '\\' || kind == '/') {
                    if (out) {
                        out[len] = kind;
                    }

                    ++len;
                    ++cur;

                    continue;
                }

                u8 simple = 0;
                bool isSimple = true;

                switch (kind) {
                    case 'b':
                        simple = 0x08;
                        break;

                    case 'f':
                        simple = 0x0C;
                        break;

                    case 'n':
                        simple = 0x0A;
                        break;

                    case 'r':
                        simple = 0x0D;
                        break;

                    case 't':
                        simple = 0x09;
                        break;

                    default:
                        isSimple = false;
                        break;
                }

                if (isSimple) {
                    if (out) {
                        out[len] = simple;
                    }

                    ++len;
                    ++cur;

                    continue;
                }

                if (kind != 'u') {
                    failAt(cur);

                    return false;
                }

                u32 cp = 0;

                if (!readHex4(cur + 1, cp)) {
                    failAt(cur);

                    return false;
                }

                cur += 5;

                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    if (cur + 1 >= end || cur[0] != '\\' || cur[1] != 'u') {
                        failAt(cur);

                        return false;
                    }

                    u32 low = 0;

                    if (!readHex4(cur + 2, low) || low < 0xDC00 || low > 0xDFFF) {
                        failAt(cur);

                        return false;
                    }

                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    cur += 6;
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    failAt(esc);

                    return false;
                }

                const u32 n = utf8Length(cp);

                if (out) {
                    u8 bytes[4];
                    u32 at = 0;

                    if (cp < 0x80) {
                        bytes[at++] = (u8)cp;
                    } else if (cp < 0x800) {
                        bytes[at++] = (u8)(0xC0 | (cp >> 6));
                        bytes[at++] = (u8)(0x80 | (cp & 0x3F));
                    } else if (cp < 0x10000) {
                        bytes[at++] = (u8)(0xE0 | (cp >> 12));
                        bytes[at++] = (u8)(0x80 | ((cp >> 6) & 0x3F));
                        bytes[at++] = (u8)(0x80 | (cp & 0x3F));
                    } else {
                        bytes[at++] = (u8)(0xF0 | (cp >> 18));
                        bytes[at++] = (u8)(0x80 | ((cp >> 12) & 0x3F));
                        bytes[at++] = (u8)(0x80 | ((cp >> 6) & 0x3F));
                        bytes[at++] = (u8)(0x80 | (cp & 0x3F));
                    }

                    for (u32 i = 0; i < n; ++i) {
                        out[len + i] = bytes[i];
                    }
                }

                len += n;
            }
        }

        bool parseString(stl::StringView& out) noexcept {
            const u8* open = p;
            size_t len = 0;

            if (!scanString(len, nullptr)) {
                return false;
            }

            u8* dst = (u8*)pool->allocate(len ? len : 1);
            size_t written = 0;

            p = open;

            if (!scanString(written, dst)) {
                return false;
            }

            out = stl::StringView(dst, len);

            return true;
        }

        bool expectWord(const u8* word, size_t len) noexcept {
            if ((size_t)(end - p) < len) {
                failAt(end);

                return false;
            }

            for (size_t i = 0; i < len; ++i) {
                if (p[i] != word[i]) {
                    failAt(p + i);

                    return false;
                }
            }

            p += len;

            return true;
        }

        bool parseNumber(JsonNode* node) noexcept {
            const u8* start = p;

            if (p < end && *p == '-') {
                ++p;
            }

            if (p >= end) {
                failAt(p);

                return false;
            }

            if (*p == '0') {
                ++p;
            } else if (*p >= '1' && *p <= '9') {
                ++p;

                while (p < end && isDigit(*p)) {
                    ++p;
                }
            } else {
                failAt(p);

                return false;
            }

            if (p < end && *p == '.') {
                ++p;

                if (p >= end || !isDigit(*p)) {
                    failAt(p);

                    return false;
                }

                while (p < end && isDigit(*p)) {
                    ++p;
                }
            }

            if (p < end && (*p == 'e' || *p == 'E')) {
                ++p;

                if (p < end && (*p == '+' || *p == '-')) {
                    ++p;
                }

                if (p >= end || !isDigit(*p)) {
                    failAt(p);

                    return false;
                }

                while (p < end && isDigit(*p)) {
                    ++p;
                }
            }

            const size_t len = (size_t)(p - start);
            char stack[64];

            if (len < sizeof(stack)) {
                for (size_t i = 0; i < len; ++i) {
                    stack[i] = (char)start[i];
                }

                stack[len] = '\0';
                node->num_ = ::strtod(stack, nullptr);
            } else {
                char* heap = (char*)pool->allocate(len + 1);

                for (size_t i = 0; i < len; ++i) {
                    heap[i] = (char)start[i];
                }

                heap[len] = '\0';
                node->num_ = ::strtod(heap, nullptr);
            }

            return true;
        }

        void push(JsonNode* node, stl::StringView key, JsonNode* value) {
            if (node->count_ == node->capacity_) {
                const u32 next = node->capacity_ ? node->capacity_ * 2 : 4;
                JsonNode::Entry* fresh = (JsonNode::Entry*)pool->allocate(sizeof(JsonNode::Entry) * (size_t)next);

                for (u32 i = 0; i < node->count_; ++i) {
                    fresh[i] = node->entries_[i];
                }

                node->entries_ = fresh;
                node->capacity_ = next;
            }

            node->entries_[node->count_].key = key;
            node->entries_[node->count_].value = value;
            ++node->count_;
        }

        JsonNode* parseObject(u32 depth) noexcept {
            if (depth >= jsonMaxDepth) {
                failAt(p);

                return nullptr;
            }

            JsonNode* node = pool->make<JsonNode>();
            node->type_ = JsonType::Object;
            ++p;
            skipSpace();

            if (p < end && *p == '}') {
                ++p;

                return node;
            }

            while (true) {
                skipSpace();

                if (p >= end) {
                    failAt(end);

                    return nullptr;
                }

                if (*p != '"') {
                    failAt(p);

                    return nullptr;
                }

                stl::StringView key;

                if (!parseString(key)) {
                    return nullptr;
                }

                skipSpace();

                if (p >= end || *p != ':') {
                    failAt(p);

                    return nullptr;
                }

                ++p;
                skipSpace();

                JsonNode* value = parseValue(depth + 1);

                if (!value) {
                    return nullptr;
                }

                push(node, key, value);
                skipSpace();

                if (p >= end) {
                    failAt(end);

                    return nullptr;
                }

                if (*p == ',') {
                    ++p;

                    continue;
                }

                if (*p == '}') {
                    ++p;

                    return node;
                }

                failAt(p);

                return nullptr;
            }
        }

        JsonNode* parseArray(u32 depth) noexcept {
            if (depth >= jsonMaxDepth) {
                failAt(p);

                return nullptr;
            }

            JsonNode* node = pool->make<JsonNode>();
            node->type_ = JsonType::Array;
            ++p;
            skipSpace();

            if (p < end && *p == ']') {
                ++p;

                return node;
            }

            while (true) {
                JsonNode* value = parseValue(depth + 1);

                if (!value) {
                    return nullptr;
                }

                push(node, stl::StringView(), value);
                skipSpace();

                if (p >= end) {
                    failAt(end);

                    return nullptr;
                }

                if (*p == ',') {
                    ++p;

                    continue;
                }

                if (*p == ']') {
                    ++p;

                    return node;
                }

                failAt(p);

                return nullptr;
            }
        }

        JsonNode* parseValue(u32 depth) noexcept {
            skipSpace();

            if (p >= end) {
                failAt(end);

                return nullptr;
            }

            const u8 ch = *p;

            if (ch == '{') {
                return parseObject(depth);
            }

            if (ch == '[') {
                return parseArray(depth);
            }

            if (ch == '"') {
                JsonNode* node = pool->make<JsonNode>();
                node->type_ = JsonType::String;

                if (!parseString(node->str_)) {
                    return nullptr;
                }

                return node;
            }

            if (ch == 't') {
                JsonNode* node = pool->make<JsonNode>();
                node->type_ = JsonType::Bool;
                node->bool_ = true;

                if (!expectWord(u8"true", 4)) {
                    return nullptr;
                }

                return node;
            }

            if (ch == 'f') {
                JsonNode* node = pool->make<JsonNode>();
                node->type_ = JsonType::Bool;
                node->bool_ = false;

                if (!expectWord(u8"false", 5)) {
                    return nullptr;
                }

                return node;
            }

            if (ch == 'n') {
                JsonNode* node = pool->make<JsonNode>();

                if (!expectWord(u8"null", 4)) {
                    return nullptr;
                }

                return node;
            }

            if (ch == '-' || isDigit(ch)) {
                JsonNode* node = pool->make<JsonNode>();
                node->type_ = JsonType::Number;

                if (!parseNumber(node)) {
                    return nullptr;
                }

                return node;
            }

            failAt(p);

            return nullptr;
        }
    };

    JsonType JsonNode::type() const noexcept {
        return type_;
    }

    bool JsonNode::boolean() const noexcept {
        return bool_;
    }

    double JsonNode::number() const noexcept {
        return type_ == JsonType::Number ? num_ : 0;
    }

    stl::StringView JsonNode::string() const noexcept {
        return type_ == JsonType::String ? str_ : stl::StringView();
    }

    u32 JsonNode::size() const noexcept {
        return (type_ == JsonType::Array || type_ == JsonType::Object) ? count_ : 0;
    }

    JsonNode const* JsonNode::at(u32 index) const noexcept {
        if (type_ != JsonType::Array || index >= count_) {
            return nullptr;
        }

        return entries_[index].value;
    }

    JsonNode const* JsonNode::member(stl::StringView name) const noexcept {
        if (type_ != JsonType::Object) {
            return nullptr;
        }

        for (u32 i = 0; i < count_; ++i) {
            if (entries_[i].key == name) {
                return entries_[i].value;
            }
        }

        return nullptr;
    }

    stl::StringView JsonNode::memberName(u32 index) const noexcept {
        if (type_ != JsonType::Object || index >= count_) {
            return stl::StringView();
        }

        return entries_[index].key;
    }

    JsonNode const* JsonNode::memberValue(u32 index) const noexcept {
        if (type_ != JsonType::Object || index >= count_) {
            return nullptr;
        }

        return entries_[index].value;
    }

    JsonArena::~JsonArena() noexcept {
        for (size_t i = 0; i < chunks_.length(); ++i) {
            delete chunks_[i];
        }
    }

    void JsonArena::reset() noexcept {
        for (size_t i = 0; i < chunks_.length(); ++i) {
            chunks_[i]->reset();
            chunkUsed_.mut(i) = 0;
        }
        chunkIndex_ = 0;
    }

    void* JsonArena::allocate(size_t len) {
        const size_t align = alignof(max_align_t);
        const size_t count = len == 0 ? 1 : len;

        for (;;) {
            if (chunkIndex_ >= chunks_.length()) {
                const size_t size = count + align < 4096 ? 4096 : count + align;
                chunks_.pushBack(new stl::Buffer(size));
                chunkUsed_.pushBack(0);
            }

            stl::Buffer* chunk = chunks_[chunkIndex_];
            const size_t used = chunkUsed_[chunkIndex_];
            const size_t start = (used + align - 1) & ~(align - 1);
            const size_t end = start + count;

            if (end <= chunk->capacity()) {
                chunkUsed_.mut(chunkIndex_) = end;
                return static_cast<u8*>(chunk->mutData()) + start;
            }

            ++chunkIndex_;
        }
    }

    JsonDoc::JsonDoc() = default;

    JsonDoc::JsonDoc(stl::StringView text) {
        parse(text);
    }

    void JsonDoc::parse(stl::StringView text) {
        arena_.reset();
        root_ = nullptr;
        ok_ = true;
        errorOffset_ = 0;

        if (text.empty()) {
            ok_ = false;

            return;
        }

        JsonParser parser;
        parser.pool = &arena_;
        parser.begin = text.data();
        parser.p = text.data();
        parser.end = text.data() + text.length();
        parser.skipSpace();

        if (parser.p >= parser.end) {
            ok_ = false;

            return;
        }

        JsonNode* node = parser.parseValue(0);

        if (!node) {
            ok_ = false;
            errorOffset_ = parser.errorOffset;

            return;
        }

        parser.skipSpace();

        if (parser.p != parser.end) {
            ok_ = false;
            errorOffset_ = (u32)(parser.p - parser.begin);

            return;
        }

        root_ = node;
    }

    bool JsonDoc::ok() const noexcept {
        return ok_;
    }

    u32 JsonDoc::errorOffset() const noexcept {
        return errorOffset_;
    }

    JsonNode const* JsonDoc::root() const noexcept {
        return root_;
    }

    JsonNode const* JsonDoc::get(stl::StringView path) const noexcept {
        if (path.empty()) {
            return root_;
        }

        JsonNode const* cur = root_;

        while (true) {
            stl::StringView step;
            stl::StringView rest;
            const bool hadSplit = path.split('/', step, rest);

            if (!hadSplit) {
                step = path;
            }

            if (!cur) {
                return nullptr;
            }

            if (step.empty()) {
                return nullptr;
            }

            if (cur->type() == JsonType::Array) {
                u64 index = 0;

                for (size_t i = 0; i < step.length(); ++i) {
                    const u8 ch = step[i];

                    if (ch < '0' || ch > '9') {
                        return nullptr;
                    }

                    index = index * 10 + (u64)(ch - '0');

                    if (index > 0xFFFFFFFFull) {
                        return nullptr;
                    }
                }

                cur = cur->at((u32)index);
            } else if (cur->type() == JsonType::Object) {
                cur = cur->member(step);
            } else {
                return nullptr;
            }

            if (!hadSplit) {
                return cur;
            }

            path = rest;
        }
    }

    void jsonAppendString(stl::Buffer& out, stl::StringView text) {
        static const u8 hex[] = u8"0123456789ABCDEF";

        appendByte(out, '"');

        const u8* p = text.data();
        const u8* end = p + text.length();

        while (p < end) {
            const u8 ch = *p;

            if (ch == '"') {
                appendByte(out, '\\');
                appendByte(out, '"');
                ++p;
            } else if (ch == '\\') {
                appendByte(out, '\\');
                appendByte(out, '\\');
                ++p;
            } else if (ch == 0x08) {
                appendByte(out, '\\');
                appendByte(out, 'b');
                ++p;
            } else if (ch == 0x0C) {
                appendByte(out, '\\');
                appendByte(out, 'f');
                ++p;
            } else if (ch == 0x0A) {
                appendByte(out, '\\');
                appendByte(out, 'n');
                ++p;
            } else if (ch == 0x0D) {
                appendByte(out, '\\');
                appendByte(out, 'r');
                ++p;
            } else if (ch == 0x09) {
                appendByte(out, '\\');
                appendByte(out, 't');
                ++p;
            } else if (ch < 0x20) {
                appendByte(out, '\\');
                appendByte(out, 'u');
                appendByte(out, '0');
                appendByte(out, '0');
                appendByte(out, hex[(ch >> 4) & 0x0F]);
                appendByte(out, hex[ch & 0x0F]);
                ++p;
            } else if (ch < 0x80) {
                appendByte(out, ch);
                ++p;
            } else {
                const u32 len = validUtf8Length(p, end);

                if (len == 0) {
                    appendReplacement(out);
                    ++p;
                } else {
                    out.append(p, len);
                    p += len;
                }
            }
        }

        appendByte(out, '"');
    }
}
