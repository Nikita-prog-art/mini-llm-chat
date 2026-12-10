#pragma once

// A single-request, non-blocking HTTP/1.1 client for the loopback safeproxy.
//
// The caller owns the frame loop: start() prepares and begins the request,
// then pump() is called every frame until active() becomes false. pump() never
// blocks (zero-millisecond polls only). Only plain http:// is supported.

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace chat {
    struct HttpSink {
        virtual ~HttpSink() noexcept = default;
        virtual void onHttpBody(stl::StringView bytes) = 0;
        virtual void onHttpDone(u32 status, stl::StringView error) = 0;
    };

    class HttpClient {
    public:
        enum class State : u8 {
            Idle,
            Connecting,
            Sending,
            Receiving,
            Done,
            Failed
        };

        HttpClient() noexcept;
        ~HttpClient();

        HttpClient(HttpClient const&) = delete;
        HttpClient& operator=(HttpClient const&) = delete;

        bool start(stl::StringView method, stl::StringView baseUrl, stl::StringView path, stl::StringView body, stl::Buffer& error);
        void pump(HttpSink& sink);

        bool active() const noexcept;
        State state() const noexcept;
        u32 status() const noexcept;
        size_t bodyBytes() const noexcept;
        void cancel() noexcept;

    private:
        enum class BodyFraming : u8 {
            None,
            ContentLength,
            Chunked,
            UntilClose
        };
        enum class ChunkState : u8 {
            Size,
            Data,
            DataCrlf,
            Trailers,
            Done
        };

        int fd_ = -1;
        State state_ = State::Idle;
        u32 status_ = 0;
        size_t bodyBytes_ = 0;
        // A refused loopback port answers instantly, but a filtered one can drop
        // the SYN forever; the pump fails the request after this budget.
        u64 connectStartedUs_ = 0;

        stl::Buffer request_;
        size_t sendOffset_ = 0;
        stl::Buffer inbox_;
        stl::Buffer errorText_;

        bool headerDone_ = false;
        bool doneNotified_ = false;
        BodyFraming framing_ = BodyFraming::None;
        ChunkState chunk_ = ChunkState::Size;
        u64 remaining_ = 0;

        u8 rx_[16384];

        void closeFd() noexcept;
        bool parseHead(stl::StringView block) noexcept;
        bool processInbox(HttpSink& sink);
        bool chunkStep(HttpSink& sink, bool& progress);
        void consume(size_t n) noexcept;
        void complete(HttpSink& sink);
        void fail(HttpSink& sink, stl::StringView message);
        void failErrno(HttpSink& sink, stl::StringView what, int err);
        bool bodyComplete() const noexcept;
        bool handleEof(HttpSink& sink);
    };
}
