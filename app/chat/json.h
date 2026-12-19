#pragma once

// A small, allocation-bounded JSON reader for the chat wire layer.
//
// The document owns a single stl::ObjPool; every node and every decoded string
// lives in it, so a JsonDoc is freed (and every JsonNode borrowed from it is
// invalidated) as one pool. Parsing is a plain recursive descent with a fixed
// depth limit, so hostile input cannot exhaust the C++ stack.

#include <std/lib/buffer.h>
#include <std/lib/vector.h>
#include <std/mem/obj_pool.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace chat {
    enum class JsonType : u8 {
        Null,
        Bool,
        Number,
        String,
        Array,
        Object
    };

    class JsonNode;

    // A reset-only bump arena for one parse. JsonDoc keeps it alive across
    // parse() calls, so repeated SSE events reuse the high-water buffer instead
    // of allocating and freeing an ObjPool per event.
    class JsonArena final : public stl::ObjPool {
    public:
        JsonArena() noexcept = default;
        ~JsonArena() noexcept override = default;

        void reset() noexcept;
        void* allocate(size_t len) override;
        void submit(stl::Disposable*) noexcept override {}

    private:
        // Stable chunks: nodes/strings keep their addresses while a parse grows,
        // and a later parse reuses the chunks instead of allocating per event.
        // The chunk pool owns the Buffer objects; reset() just rewinds them.
        stl::ObjPool::Ref chunkPool_{stl::ObjPool::fromMemory()};
        stl::Vector<stl::Buffer*> chunks_{};
        stl::Vector<size_t> chunkUsed_{};
        size_t chunkIndex_ = 0;
    };

    class JsonDoc {
        JsonArena arena_;
        JsonNode* root_ = nullptr;
        bool ok_ = true;
        u32 errorOffset_ = 0;

    public:
        JsonDoc();

        explicit JsonDoc(stl::StringView text);
        void parse(stl::StringView text);

        bool ok() const noexcept;
        u32 errorOffset() const noexcept;
        JsonNode const* root() const noexcept;

        // "/"-separated path lookup: get(u8"choices/0/delta/content").
        // Empty path returns root(); a missing or invalid step returns nullptr.
        JsonNode const* get(stl::StringView path) const noexcept;

        JsonDoc(JsonDoc const&) = delete;
        JsonDoc& operator=(JsonDoc const&) = delete;
    };

    class JsonNode {
    public:
        JsonType type() const noexcept;
        bool boolean() const noexcept;
        double number() const noexcept;
        stl::StringView string() const noexcept;
        u32 size() const noexcept;

        JsonNode const* at(u32 index) const noexcept;
        JsonNode const* member(stl::StringView name) const noexcept;
        stl::StringView memberName(u32 index) const noexcept;
        JsonNode const* memberValue(u32 index) const noexcept;

    private:
        friend struct JsonParser;

        struct Entry {
            stl::StringView key;
            JsonNode* value;
        };

        JsonType type_ = JsonType::Null;
        bool bool_ = false;
        double num_ = 0;
        stl::StringView str_;
        Entry* entries_ = nullptr;
        u32 count_ = 0;
        u32 capacity_ = 0;
    };

    // Appends a JSON string literal (including the surrounding quotes).
    // Escapes '"', '\\', \b \f \n \r \t and other bytes < 0x20 as \u00XX.
    // Valid UTF-8 passes through unchanged; an invalid byte becomes U+FFFD.
    void jsonAppendString(stl::Buffer& out, stl::StringView text);
}
