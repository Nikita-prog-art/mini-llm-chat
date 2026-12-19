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
        // A bound sink sees deltas as they arrive; until then the body waits here,
        // and one frame of a long answer is far below this.
        constexpr size_t maxPendingBody = 4u << 20;
        constexpr size_t maxModelsBody = 4u << 20;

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

    bool ChatClient::start(stl::StringView baseUrl, stl::StringView model, stl::StringView systemPrompt, WireMessage const* messages, size_t count, stl::Buffer& error, stl::StringView reasoningEffort) {
        http_->cancel();
        sse_.reset();
        sink_ = nullptr;
        pendingBody_.reset();
        doneError_.reset();
        doneStatus_ = 0;
        httpDone_ = false;
        delivered_ = false;
        cancelled_ = false;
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
        if (!reasoningEffort.empty()) {
            appendBytes(body, u8",\"reasoning_effort\":");
            jsonAppendString(body, reasoningEffort);
        }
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

        return http_->start(stl::StringView(u8"POST"), baseUrl, stl::StringView(u8"/chat/completions"), stl::StringView(body), error, *this);
    }

    void ChatClient::bind(ChatSink& sink) noexcept {
        if (cancelled_) {
            return;
        }

        sink_ = &sink;

        // Bytes that arrived before this frame, then the completion if it is
        // already here: the request reports from its own thread, and the UI only
        // learns where to put the answer when it gets a frame.
        if (pendingBody_.used() != 0) {
            const stl::StringView replay(pendingBody_);
            sse_.feed(replay, *this);
            pendingBody_.reset();
        }

        if (httpDone_ && !finished_ && !errored_) {
            handleDone(doneStatus_, stl::StringView(doneError_));
        }
    }

    bool ChatClient::active() const noexcept {
        return http_->active() && !finished_ && !errored_;
    }

    void ChatClient::cancel() noexcept {
        http_->cancel();
        sink_ = nullptr;
        cancelled_ = true;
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
        // [DONE] ends the stream before the server has to close the HTTP
        // connection; cancel the still-running request so its fiber does not
        // linger on the socket (or get reused by the next start()).
        http_->cancel();
        deliverFinished();
    }

    void ChatClient::deliverFinished() {
        if (delivered_) {
            return;
        }

        delivered_ = true;

        if (sink_ != nullptr) {
            sink_->onChatFinished(stl::StringView(finishReason_));
        }
    }

    void ChatClient::deliverErrorText(stl::StringView message) {
        if (delivered_) {
            return;
        }

        delivered_ = true;
        http_->cancel();

        if (sink_ != nullptr) {
            sink_->onChatError(message);
        }
    }

    void ChatClient::failChat(stl::StringView message) {
        if (finished_ || errored_) {
            return;
        }

        errored_ = true;
        http_->cancel();
        deliverErrorText(message.empty() ? stl::StringView(u8"transport error") : message);
    }

    void ChatClient::onHttpBody(stl::StringView bytes) {
        if (finished_ || errored_ || cancelled_) {
            return;
        }

        const u32 code = http_->status();

        if (code < 200 || code >= 300) {
            // An error body is not an event stream: it is parsed once the status
            // says the request failed, whether or not a sink is bound yet.
            if (errorBody_.used() < maxErrorBody) {
                const size_t room = maxErrorBody - errorBody_.used();
                appendBytes(errorBody_, stl::StringView(bytes.data(), bytes.length() < room ? bytes.length() : room));
            }

            return;
        }

        if (sink_ == nullptr) {
            if (pendingBody_.used() < maxPendingBody) {
                appendBytes(pendingBody_, bytes);
            }

            return;
        }

        sse_.feed(bytes, *this);
    }

    void ChatClient::onHttpDone(u32 status, stl::StringView error) {
        if (finished_ || errored_ || cancelled_) {
            return;
        }

        if (sink_ == nullptr) {
            // Not delivered yet: bind() replays the body and then finishes.
            httpDone_ = true;
            doneStatus_ = status;
            doneError_.reset();
            appendBytes(doneError_, error);

            return;
        }

        handleDone(status, error);
    }

    void ChatClient::handleDone(u32 status, stl::StringView error) {

        if (!error.empty()) {
            failChat(error);

            return;
        }

        if (status < 200 || status >= 300) {
            errored_ = true;
            // The view points into errorBody_ or into errorText_ used as scratch;
            // it is reported before anything can touch either again.
            deliverErrorText(errorMessage(stl::StringView(errorBody_), errorText_));

            return;
        }

        sse_.finish(*this);

        if (finished_ || errored_) {
            return;
        }

        if (parseFailed_ && !sawChunk_ && !anyContent_) {
            errored_ = true;
            deliverErrorText(stl::StringView(u8"invalid JSON in the event stream"));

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
                deliverErrorText(stl::StringView(u8"invalid JSON in the event stream"));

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
        outcomeError_.reset();
        status_ = 0;
        done_ = false;
        delivered_ = false;
        cancelled_ = false;
        tooLarge_ = false;

        return http_->start(stl::StringView(u8"GET"), baseUrl, stl::StringView(u8"/models"), stl::StringView(), error, *this);
    }

    void ModelsClient::bind(ModelsSink& sink) noexcept {
        if (cancelled_) {
            return;
        }

        sink_ = &sink;
        deliver();
    }

    bool ModelsClient::active() const noexcept {
        return http_->active() && !done_;
    }

    void ModelsClient::cancel() noexcept {
        http_->cancel();
        sink_ = nullptr;
        cancelled_ = true;
        done_ = true;
    }

    void ModelsClient::onHttpBody(stl::StringView bytes) {
        if (cancelled_ || done_ || tooLarge_) {
            return;
        }

        if (body_.used() >= maxModelsBody) {
            tooLarge_ = true;

            return;
        }

        const size_t room = maxModelsBody - body_.used();

        if (bytes.length() > room) {
            body_.append(bytes.data(), room);
            tooLarge_ = true;
        } else {
            body_.append(bytes.data(), bytes.length());
        }
    }

    void ModelsClient::onHttpDone(u32 status, stl::StringView error) {
        if (done_ || cancelled_) {
            return;
        }

        done_ = true;
        status_ = status;
        outcomeError_.reset();

        if (!error.empty()) {
            appendBytes(outcomeError_, error);
        } else if (tooLarge_) {
            appendBytes(outcomeError_, stl::StringView(u8"models response is too large"));
        } else if (status < 200 || status >= 300) {
            appendBytes(outcomeError_, errorMessage(stl::StringView(body_), errorText_));
        }

        deliver();
    }

    void ModelsClient::deliver() {
        if (!done_ || delivered_ || cancelled_ || sink_ == nullptr) {
            return;
        }

        delivered_ = true;

        if (outcomeError_.used() != 0) {
            sink_->onModelsError(stl::StringView(outcomeError_));

            return;
        }

        sink_->onModelsBody(stl::StringView(body_));
    }
}
