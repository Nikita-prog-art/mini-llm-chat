#pragma once

// Chat-completions (OpenAI-compatible streaming deltas) and model-list clients
// layered on HttpRequest, SseDecoder and JsonDoc. The request runs as a fiber;
// bind() only says where its callbacks go.

#include "llm_http.h"
#include "sse.h"

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace stl {
    class ObjPool;
    struct CoroExecutor;
}

namespace chat {
    struct WireMessage {
        stl::StringView role;
        stl::StringView content;
    };

    struct ChatSink {
        virtual ~ChatSink() noexcept = default;
        virtual void onChatReasoning(stl::StringView text) = 0;
        virtual void onChatContent(stl::StringView text) = 0;
        virtual void onChatFinished(stl::StringView finishReason) = 0;
        virtual void onChatError(stl::StringView message) = 0;
    };

    class ChatClient: private HttpSink, private SseSink {
    public:
        ChatClient(stl::ObjPool* pool, stl::CoroExecutor* exec) noexcept;
        ~ChatClient();

        // Binds the sink the request reports to. Its callbacks run on the
        // executor's thread between frames, so the binding lasts until the next
        // one: it is not scoped to a frame any more.
        void bind(ChatSink& sink) noexcept;

        bool start(stl::StringView baseUrl, stl::StringView model, stl::StringView systemPrompt, WireMessage const* messages, size_t count, stl::Buffer& error, stl::StringView reasoningEffort = stl::StringView{});

        bool active() const noexcept;
        void cancel() noexcept;
        u32 status() const noexcept;

    private:
        void onHttpBody(stl::StringView bytes) override;
        void onHttpDone(u32 status, stl::StringView error) override;
        void onSseData(stl::StringView data) override;

        void finishNow();
        void failChat(stl::StringView message);
        void handleDone(u32 status, stl::StringView error);
        void deliverErrorText(stl::StringView message);
        void deliverFinished();

        HttpRequest* http_;
        SseDecoder sse_;
        ChatSink* sink_ = nullptr;
        // A fiber can answer before the frame that binds the sink: bytes and the
        // completion wait here until bind(), then are replayed in order.
        stl::Buffer pendingBody_;
        stl::Buffer doneError_;
        u32 doneStatus_ = 0;
        bool httpDone_ = false;
        bool delivered_ = false;
        bool cancelled_ = false;
        stl::Buffer errorBody_;
        stl::Buffer errorText_;
        stl::Buffer finishReason_;
        bool finished_ = false;
        bool errored_ = false;
        bool sawChunk_ = false;
        bool parseFailed_ = false;
        bool anyContent_ = false;
    };

    struct ModelsSink {
        virtual ~ModelsSink() noexcept = default;
        virtual void onModelsBody(stl::StringView json) = 0;
        virtual void onModelsError(stl::StringView message) = 0;
    };

    class ModelsClient: private HttpSink {
    public:
        ModelsClient(stl::ObjPool* pool, stl::CoroExecutor* exec) noexcept;
        ~ModelsClient();

        void bind(ModelsSink& sink) noexcept;

        bool start(stl::StringView baseUrl, stl::Buffer& error);

        bool active() const noexcept;
        void cancel() noexcept;

    private:
        void onHttpBody(stl::StringView bytes) override;
        void onHttpDone(u32 status, stl::StringView error) override;

        void deliver();

        HttpRequest* http_;
        ModelsSink* sink_ = nullptr;
        stl::Buffer body_;
        stl::Buffer errorText_;
        stl::Buffer outcomeError_;
        u32 status_ = 0;
        bool done_ = false;
        bool delivered_ = false;
        bool cancelled_ = false;
        bool tooLarge_ = false;
    };
}
