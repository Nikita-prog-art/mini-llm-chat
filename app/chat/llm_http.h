#pragma once

// One HTTP/1.1 request, run as a fiber on the executor's IO reactor.
//
// connect, send, recv and the body framing are ordinary blocking calls: inside a
// fiber they park it on the reactor instead of the thread, so the frame loop
// keeps painting while the proxy answers and the code stays a straight line
// instead of a state machine. Only plain http:// is supported.
//
// Lifetime: the request object and its transient state come from the caller's
// pool; the fiber runs on the caller's executor and reports through the sink.
// start() returns before any callback runs, and the sink is only called from the
// executor's own thread, so a UI never needs a hand-off queue.

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace stl {
    class ObjPool;
    struct CoroExecutor;
}

namespace chat {
    struct HttpSink {
        virtual ~HttpSink() noexcept = default;
        virtual void onHttpBody(stl::StringView bytes) = 0;
        virtual void onHttpDone(u32 status, stl::StringView error) = 0;
    };

    class HttpRequest {
    public:
        struct Impl;

        // Allocated from `pool` and run on `exec`, which must outlive it.
        static HttpRequest *create(stl::ObjPool *pool, stl::CoroExecutor *exec);

        HttpRequest(HttpRequest const &) = delete;
        HttpRequest &operator=(HttpRequest const &) = delete;

        // Parses the URL, builds the request and spawns the fiber. Returns false
        // with a message in `error` for a bad URL or when the runtime cannot make
        // a socket; everything after the spawn is reported through `sink`, which
        // is bound for the whole life of the request. A request cannot finish
        // into the void: by the time the fiber runs, the sink is known.
        bool start(stl::StringView method, stl::StringView baseUrl, stl::StringView path,
                   stl::StringView body, stl::Buffer &error, HttpSink &sink);

        // Cancels the current request: closes the socket through shutdown() and
        // silences its sink. The old fiber may still be parked in the reactor,
        // so start() keeps its state isolated and never reuses its Impl while
        // that fiber is alive.
        void cancel() noexcept;

        bool active() const noexcept;

        u32 status() const noexcept;

        size_t bodyBytes() const noexcept;

        // Public only so that ObjPool::make can reach it; create() is the way in.
        HttpRequest(stl::ObjPool *pool, stl::CoroExecutor *exec) noexcept;

    private:
        stl::ObjPool *pool_ = nullptr;
        stl::CoroExecutor *exec_ = nullptr;
        Impl *current_ = nullptr;
        Impl *all_ = nullptr;
    };
}
