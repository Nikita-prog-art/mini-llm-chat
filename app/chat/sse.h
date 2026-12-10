#pragma once

// Incremental Server-Sent-Events decoder. Bytes may arrive in arbitrary
// chunks; complete events fire through the sink as soon as their terminating
// blank line is seen. CRLF and LF are both accepted.

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace chat {
    struct SseSink {
        virtual ~SseSink() noexcept = default;
        virtual void onSseData(stl::StringView data) = 0;
    };

    class SseDecoder {
        stl::Buffer line_;
        stl::Buffer data_;
        bool hasData_ = false;

        void processLine(SseSink& sink);
        void dispatch(SseSink& sink);

    public:
        SseDecoder() noexcept;
        void reset() noexcept;

        void feed(stl::StringView bytes, SseSink& sink);
        void finish(SseSink& sink);
    };
}
