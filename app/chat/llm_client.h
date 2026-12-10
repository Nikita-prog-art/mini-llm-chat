#pragma once

// Chat-completions (OpenAI-compatible streaming deltas) and model-list clients
// layered on HttpClient, SseDecoder and JsonDoc. The caller pumps every frame.

#include "llm_http.h"
#include "sse.h"

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/sys/types.h>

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
        ChatClient() noexcept;
        ~ChatClient();

        bool start(stl::StringView baseUrl, stl::StringView model, stl::StringView systemPrompt, WireMessage const* messages, size_t count, stl::Buffer& error);
        void pump(ChatSink& sink);

        bool active() const noexcept;
        void cancel() noexcept;
        u32 status() const noexcept;

    private:
        void onHttpBody(stl::StringView bytes) override;
        void onHttpDone(u32 status, stl::StringView error) override;
        void onSseData(stl::StringView data) override;

        void finishNow();
        void failChat(stl::StringView message);

        HttpClient http_;
        SseDecoder sse_;
        ChatSink* sink_ = nullptr;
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
        ModelsClient() noexcept;
        ~ModelsClient();

        bool start(stl::StringView baseUrl, stl::Buffer& error);
        void pump(ModelsSink& sink);

        bool active() const noexcept;
        void cancel() noexcept;

    private:
        void onHttpBody(stl::StringView bytes) override;
        void onHttpDone(u32 status, stl::StringView error) override;

        HttpClient http_;
        ModelsSink* sink_ = nullptr;
        stl::Buffer body_;
        stl::Buffer errorText_;
        bool done_ = false;
    };
}
