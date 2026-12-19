#pragma once

// Chat-completions (OpenAI-compatible streaming deltas) and model-list clients
// layered on HttpRequest, SseDecoder and JsonDoc. A start() launches the request
// on the executor and returns a Future; streamed chat deltas are drained between
// frames with poll(), and the final outcome is read with result(). Each request
// allocates its Outcome and Semaphore from its own pool; a cancelled producer
// keeps that pool alive through its capture until it finishes.

#include "llm_http.h"
#include "sse.h"

#include <std/lib/buffer.h>
#include <std/mem/obj_pool.h>
#include <std/str/view.h>
#include <std/sys/types.h>
#include <std/thr/future.h>

namespace stl {
    class ObjPool;
    struct CoroExecutor;
    struct Semaphore;
}

namespace chat {
    class JsonDoc;

    struct WireMessage {
        stl::StringView role;
        stl::StringView content;
    };

    struct ChatDelta {
        stl::StringView reasoning;
        stl::StringView content;
    };

    struct ChatResult {
        bool ok = false;
        stl::StringView error;
        stl::StringView finishReason;
    };

    class ChatClient: private HttpSink, private SseSink {
    public:
        ChatClient(stl::ObjPool* pool, stl::CoroExecutor* exec) noexcept;
        ~ChatClient();

        // Starts a request. Returns false with an immediate error for a bad URL
        // or a runtime that cannot make a socket; otherwise a Future is created
        // and result() reports the final outcome.
        bool start(stl::StringView baseUrl, stl::StringView model, stl::StringView systemPrompt, WireMessage const* messages, size_t count, stl::Buffer& error, stl::StringView reasoningEffort = stl::StringView{});

        // Moves the deltas that arrived since the previous poll into `out`.
        // Returns false when neither field has new bytes. The views point into
        // client-owned buffers and stay valid until the next poll/start.
        bool poll(ChatDelta& out) noexcept;

        // Non-blocking final outcome. Returns nullptr while the Future is still
        // running; once returned, the result is consumed and a new request may
        // start. The views stay valid until the next start.
        ChatResult const* result() noexcept;

        bool active() const noexcept;
        bool pending() const noexcept;
        void cancel() noexcept;
        u32 status() const noexcept;

    private:
        struct Outcome;

        void onHttpBody(stl::StringView bytes) override;
        void onHttpDone(u32 status, stl::StringView error) override;
        void onSseData(stl::StringView data) override;

        void finishNow();
        void failChat(stl::StringView message);
        void handleDone(u32 status, stl::StringView error);
        void completeOutcome(bool ok, stl::StringView error, stl::StringView finishReason);
        void deliverErrorText(stl::StringView message);

        HttpRequest* http_;
        SseDecoder sse_;
        stl::ObjPool* pool_;
        // Owns the current request's Outcome and coroutine Semaphore. Retained
        // until the next start() so result views stay valid; a cancelled
        // producer keeps its own Ref until it finishes.
        stl::ObjPool::Ref requestPool_{};
        JsonDoc* json_ = nullptr;
        stl::CoroExecutor* exec_;
        stl::Semaphore* done_ = nullptr;
        Outcome* outcome_ = nullptr;
        stl::Future<ChatResult> future_{};
        bool hasFuture_ = false;
        bool notified_ = false;
        stl::Buffer errorBody_;
        stl::Buffer errorText_;
        stl::Buffer finishReason_;
        stl::Buffer reasoning_;
        stl::Buffer content_;
        size_t exposedReasoning_ = 0;
        size_t exposedContent_ = 0;
        u32 doneStatus_ = 0;
        bool finished_ = false;
        bool errored_ = false;
        bool cancelled_ = false;
        bool sawChunk_ = false;
        bool parseFailed_ = false;
        bool anyContent_ = false;
        ChatResult resultCache_{};
    };

    struct ModelsResult {
        bool ok = false;
        stl::StringView body;
        stl::StringView error;
    };

    class ModelsClient: private HttpSink {
    public:
        ModelsClient(stl::ObjPool* pool, stl::CoroExecutor* exec) noexcept;
        ~ModelsClient();

        bool start(stl::StringView baseUrl, stl::Buffer& error);

        // Non-blocking final outcome; nullptr while the request is still in
        // flight. Once returned, the result is consumed.
        ModelsResult const* result() noexcept;

        bool active() const noexcept;
        bool pending() const noexcept;
        void cancel() noexcept;
        u32 status() const noexcept;

    private:
        struct Outcome;

        void onHttpBody(stl::StringView bytes) override;
        void onHttpDone(u32 status, stl::StringView error) override;
        void completeOutcome(bool ok, stl::StringView error);

        HttpRequest* http_;
        stl::ObjPool* pool_;
        stl::ObjPool::Ref requestPool_{};
        stl::CoroExecutor* exec_;
        stl::Semaphore* sem_ = nullptr;
        Outcome* outcome_ = nullptr;
        stl::Future<ModelsResult> future_{};
        bool hasFuture_ = false;
        bool notified_ = false;
        stl::Buffer errorText_;
        u32 status_ = 0;
        bool done_ = false;
        bool cancelled_ = false;
        bool tooLarge_ = false;
        ModelsResult resultCache_{};
    };
}
