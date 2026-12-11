#include "llm_client.h"

#include "json.h"

#include <std/sys/crt.h>

namespace chat {
    namespace {
        constexpr size_t maxErrorBody = 65536;
        constexpr size_t maxErrorText = 500;

        void appendBytes(stl::Buffer& out, stl::StringView text) {
            out.append(text.data(), text.length());
        }

        stl::StringView trimAscii(stl::StringView text) noexcept {
            size_t begin = 0;
            size_t end = text.length();

            while (begin < end) {
                const u8 ch = text[begin];

                if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') {
                    break;
                }

                ++begin;
            }

            while (end > begin) {
                const u8 ch = text[end - 1];

                if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') {
                    break;
                }

                --end;
            }

            return stl::StringView(text.data() + begin, end - begin);
        }

        void appendWireMessage(stl::Buffer& out, stl::StringView role, stl::StringView content) {
            appendBytes(out, u8"{\"role\":");
            jsonAppendString(out, role);
            appendBytes(out, u8",\"content\":");
            jsonAppendString(out, content);
            appendBytes(out, u8"}");
        }

        // Most useful human-readable text from an API error body.
        stl::StringView errorMessage(stl::StringView body, stl::Buffer& scratch) {
            JsonDoc doc(body);

            if (doc.ok()) {
                JsonNode const* message = doc.get(u8"error/message");

                if (message && message->type() == JsonType::String && !message->string().empty()) {
                    scratch.reset();
                    appendBytes(scratch, message->string());

                    return stl::StringView(scratch);
                }

                JsonNode const* error = doc.get(u8"error");

                if (error && error->type() == JsonType::String && !error->string().empty()) {
                    scratch.reset();
                    appendBytes(scratch, error->string());

                    return stl::StringView(scratch);
                }
            }

            stl::StringView text = trimAscii(body);

            if (text.length() > maxErrorText) {
                text = text.prefix(maxErrorText);
            }

            scratch.reset();

            if (text.empty()) {
                appendBytes(scratch, u8"request failed");
            } else {
                appendBytes(scratch, text);
            }

            return stl::StringView(scratch);
        }
    }

    ChatClient::ChatClient(stl::ObjPool* pool, stl::CoroExecutor* exec) noexcept
        : http_(HttpRequest::create(pool, exec)) {
    }

    ChatClient::~ChatClient() {
        cancel();
    }

    bool ChatClient::start(stl::StringView baseUrl, stl::StringView model, stl::StringView systemPrompt, WireMessage const* messages, size_t count, stl::Buffer& error) {
        http_->cancel();
        sse_.reset();
        sink_ = nullptr;
        errorBody_.reset();
        errorText_.reset();
        finishReason_.reset();
        finished_ = false;
        errored_ = false;
        sawChunk_ = false;
        parseFailed_ = false;
        anyContent_ = false;

        stl::Buffer body;
        appendBytes(body, u8"{\"model\":");
        jsonAppendString(body, model);
        appendBytes(body, u8",\"stream\":true,\"messages\":[");
        bool comma = false;

        if (!systemPrompt.empty()) {
            appendWireMessage(body, stl::StringView(u8"system"), systemPrompt);
            comma = true;
        }

        for (size_t i = 0; i < count; ++i) {
            if (comma) {
                appendBytes(body, u8",");
            }

            comma = true;
            appendWireMessage(body, messages[i].role, messages[i].content);
        }

        appendBytes(body, u8"]}");

        return http_->start(stl::StringView(u8"POST"), baseUrl, stl::StringView(u8"/chat/completions"), stl::StringView(body), error);
    }

    void ChatClient::bind(ChatSink& sink) noexcept {
        if (finished_ || errored_) {
            return;
        }

        sink_ = &sink;
        http_->bind(*this);
    }

    bool ChatClient::active() const noexcept {
        return http_->active() && !finished_ && !errored_;
    }

    void ChatClient::cancel() noexcept {
        http_->cancel();
        sink_ = nullptr;
        finished_ = true;
    }

    u32 ChatClient::status() const noexcept {
        return http_->status();
    }

    void ChatClient::finishNow() {
        if (finished_ || errored_) {
            return;
        }

        finished_ = true;

        if (sink_) {
            sink_->onChatFinished(stl::StringView(finishReason_));
        }
    }

    void ChatClient::failChat(stl::StringView message) {
        if (finished_ || errored_) {
            return;
        }

        errored_ = true;
        http_->cancel();

        if (sink_) {
            if (message.empty()) {
                message = stl::StringView(u8"transport error");
            }

            sink_->onChatError(message);
        }
    }

    void ChatClient::onHttpBody(stl::StringView bytes) {
        if (!sink_ || finished_ || errored_) {
            return;
        }

        const u32 code = http_->status();

        if (code < 200 || code >= 300) {
            if (errorBody_.used() < maxErrorBody) {
                const size_t room = maxErrorBody - errorBody_.used();
                appendBytes(errorBody_, stl::StringView(bytes.data(), bytes.length() < room ? bytes.length() : room));
            }

            return;
        }

        sse_.feed(bytes, *this);
    }

    void ChatClient::onHttpDone(u32 status, stl::StringView error) {
        if (!sink_ || finished_ || errored_) {
            return;
        }

        if (!error.empty()) {
            failChat(error);

            return;
        }

        if (status < 200 || status >= 300) {
            const stl::StringView message = errorMessage(stl::StringView(errorBody_), errorText_);
            errored_ = true;

            if (sink_) {
                sink_->onChatError(message);
            }

            return;
        }

        sse_.finish(*this);

        if (finished_ || errored_) {
            return;
        }

        if (parseFailed_ && !sawChunk_ && !anyContent_) {
            errored_ = true;

            if (sink_) {
                sink_->onChatError(stl::StringView(u8"invalid JSON in the event stream"));
            }

            return;
        }

        finishNow();
    }

    void ChatClient::onSseData(stl::StringView data) {
        if (!sink_ || finished_ || errored_) {
            return;
        }

        if (trimAscii(data) == stl::StringView(u8"[DONE]")) {
            if (parseFailed_ && !sawChunk_ && !anyContent_) {
                errored_ = true;

                if (sink_) {
                    sink_->onChatError(stl::StringView(u8"invalid JSON in the event stream"));
                }

                return;
            }

            finishNow();

            return;
        }

        JsonDoc doc(data);

        if (!doc.ok()) {
            parseFailed_ = true;

            return;
        }

        JsonNode const* choice = doc.get(u8"choices/0");

        if (!choice) {
            parseFailed_ = true;

            return;
        }

        sawChunk_ = true;

        JsonNode const* finish = doc.get(u8"choices/0/finish_reason");

        if (finish && finish->type() == JsonType::String && !finish->string().empty()) {
            finishReason_.reset();
            appendBytes(finishReason_, finish->string());
        }

        JsonNode const* reasoning = doc.get(u8"choices/0/delta/reasoning_content");

        if (reasoning && reasoning->type() == JsonType::String && !reasoning->string().empty()) {
            sink_->onChatReasoning(reasoning->string());

            if (finished_ || errored_) {
                return;
            }
        }

        JsonNode const* content = doc.get(u8"choices/0/delta/content");

        if (content && content->type() == JsonType::String && !content->string().empty()) {
            anyContent_ = true;
            sink_->onChatContent(content->string());
        }
    }

    ModelsClient::ModelsClient(stl::ObjPool* pool, stl::CoroExecutor* exec) noexcept
        : http_(HttpRequest::create(pool, exec)) {
    }

    ModelsClient::~ModelsClient() {
        cancel();
    }

    bool ModelsClient::start(stl::StringView baseUrl, stl::Buffer& error) {
        http_->cancel();
        sink_ = nullptr;
        body_.reset();
        errorText_.reset();
        done_ = false;

        return http_->start(stl::StringView(u8"GET"), baseUrl, stl::StringView(u8"/models"), stl::StringView(), error);
    }

    void ModelsClient::bind(ModelsSink& sink) noexcept {
        if (done_) {
            return;
        }

        sink_ = &sink;
        http_->bind(*this);
    }

    bool ModelsClient::active() const noexcept {
        return http_->active() && !done_;
    }

    void ModelsClient::cancel() noexcept {
        http_->cancel();
        sink_ = nullptr;
        done_ = true;
    }

    void ModelsClient::onHttpBody(stl::StringView bytes) {
        if (!sink_) {
            return;
        }

        body_.append(bytes.data(), bytes.length());
    }

    void ModelsClient::onHttpDone(u32 status, stl::StringView error) {
        if (!sink_ || done_) {
            return;
        }

        done_ = true;

        if (!error.empty()) {
            sink_->onModelsError(error);

            return;
        }

        if (status < 200 || status >= 300) {
            sink_->onModelsError(errorMessage(stl::StringView(body_), errorText_));

            return;
        }

        sink_->onModelsBody(stl::StringView(body_));
    }
}
