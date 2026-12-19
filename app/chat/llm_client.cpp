#include "llm_client.h"

#include "json.h"

#include <std/mem/obj_pool.h>
#include <std/sys/crt.h>
#include <std/thr/async.h>
#include <std/thr/semaphore.h>

namespace chat {
    namespace {
        constexpr size_t maxErrorBody = 65536;
        constexpr size_t maxErrorText = 500;
        constexpr size_t maxModelsBody = 4u << 20;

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

    // The outcome lives in the caller's pool and is filled before its semaphore
    // is posted. The Future producer captures only this object and the
    // semaphore, so a client that is destroyed while the producer is parked
    // cannot leave the producer reading freed client memory.
    struct ChatClient::Outcome {
        bool ok = false;
        stl::Buffer error;
        stl::Buffer finishReason;
    };

    ChatClient::ChatClient(stl::ObjPool* pool, stl::CoroExecutor* exec) noexcept
        : http_(HttpRequest::create(pool, exec))
        , pool_(pool)
        , exec_(exec) {
        if (pool != nullptr) {
            json_ = pool->make<JsonDoc>();
        }
    }

    ChatClient::~ChatClient() {
        cancel();
    }

    bool ChatClient::start(stl::StringView baseUrl, stl::StringView model, stl::StringView systemPrompt, WireMessage const* messages, size_t count, stl::Buffer& error, stl::StringView reasoningEffort) {
        cancel();
        sse_.reset();
        future_ = {};
        hasFuture_ = false;
        requestPool_.reset();
        outcome_ = nullptr;
        done_ = nullptr;
        notified_ = false;
        finished_ = false;
        errored_ = false;
        cancelled_ = false;
        sawChunk_ = false;
        parseFailed_ = false;
        anyContent_ = false;
        exposedReasoning_ = 0;
        exposedContent_ = 0;
        reasoning_.reset();
        content_.reset();
        errorBody_.reset();
        errorText_.reset();
        finishReason_.reset();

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

        if (exec_ != nullptr) {
            requestPool_ = stl::ObjPool::fromMemory();
            outcome_ = requestPool_->make<Outcome>();
            done_ = stl::Semaphore::create(requestPool_.mutPtr(), 0, exec_);
        }
        notified_ = false;

        if (!http_->start(stl::StringView(u8"POST"), baseUrl, stl::StringView(u8"/chat/completions"), stl::StringView(body), error, *this)) {
            outcome_ = nullptr;
            done_ = nullptr;
            requestPool_.reset();

            return false;
        }

        Outcome* outcome = outcome_;
        stl::Semaphore* sem = done_;
        stl::ObjPool::Ref keepAlive = requestPool_;
        future_ = stl::async(exec_, [outcome, sem, keepAlive] {
            sem->wait();
            ChatResult result;
            result.ok = outcome->ok;
            result.error = stl::StringView(outcome->error);
            result.finishReason = stl::StringView(outcome->finishReason);

            return result;
        });
        hasFuture_ = true;

        return true;
    }

    bool ChatClient::poll(ChatDelta& out) noexcept {
        const size_t reasoningUsed = reasoning_.used();
        const size_t contentUsed = content_.used();

        out.reasoning = reasoningUsed > exposedReasoning_
                            ? stl::StringView((const u8*)reasoning_.data() + exposedReasoning_, reasoningUsed - exposedReasoning_)
                            : stl::StringView();
        out.content = contentUsed > exposedContent_
                          ? stl::StringView((const u8*)content_.data() + exposedContent_, contentUsed - exposedContent_)
                          : stl::StringView();
        exposedReasoning_ = reasoningUsed;
        exposedContent_ = contentUsed;

        return !out.reasoning.empty() || !out.content.empty();
    }

    ChatResult const* ChatClient::result() noexcept {
        if (!hasFuture_) {
            return nullptr;
        }

        ChatResult* result = future_.posted();

        if (result == nullptr) {
            return nullptr;
        }

        resultCache_ = *result;
        hasFuture_ = false;
        future_ = {};

        return &resultCache_;
    }

    bool ChatClient::active() const noexcept {
        return http_->active() && !finished_ && !errored_ && !cancelled_;
    }

    bool ChatClient::pending() const noexcept {
        return hasFuture_;
    }

    void ChatClient::cancel() noexcept {
        http_->cancel();
        cancelled_ = true;

        if (!finished_ && !errored_ && !notified_) {
            finished_ = true;
            errored_ = true;
            completeOutcome(false, stl::StringView(u8"cancelled"), stl::StringView());
        }

        // Drop the pending Future right away. Its producer still owns the
        // outcome/semaphore captured from the arena and will finish on the
        // executor, but cancellation must not leave a result that blocks the
        // next request or keeps the app busy for a frame.
        future_ = {};
        hasFuture_ = false;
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
        completeOutcome(true, stl::StringView(), stl::StringView(finishReason_));
    }

    void ChatClient::completeOutcome(bool ok, stl::StringView error, stl::StringView finishReason) {
        if (notified_ || outcome_ == nullptr) {
            return;
        }

        notified_ = true;
        outcome_->ok = ok;
        outcome_->error.reset();
        if (!error.empty()) {
            appendBytes(outcome_->error, error);
        }
        outcome_->finishReason.reset();
        if (!finishReason.empty()) {
            appendBytes(outcome_->finishReason, finishReason);
        }

        if (done_ != nullptr) {
            done_->post();
        }
    }

    void ChatClient::deliverErrorText(stl::StringView message) {
        if (finished_ || notified_) {
            return;
        }

        errored_ = true;
        http_->cancel();
        completeOutcome(false, message, stl::StringView());
    }

    void ChatClient::failChat(stl::StringView message) {
        if (finished_ || errored_) {
            return;
        }

        errored_ = true;
        http_->cancel();
        completeOutcome(false, message.empty() ? stl::StringView(u8"transport error") : message,
                        stl::StringView());
    }

    void ChatClient::onHttpBody(stl::StringView bytes) {
        if (finished_ || errored_ || cancelled_) {
            return;
        }

        const u32 code = http_->status();

        if (code < 200 || code >= 300) {
            // An error body is not an event stream: it is parsed once the status
            // says the request failed.
            if (errorBody_.used() < maxErrorBody) {
                const size_t room = maxErrorBody - errorBody_.used();
                appendBytes(errorBody_, stl::StringView(bytes.data(), bytes.length() < room ? bytes.length() : room));
            }

            return;
        }

        sse_.feed(bytes, *this);
    }

    void ChatClient::onHttpDone(u32 status, stl::StringView error) {
        if (finished_ || errored_ || cancelled_) {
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
            // it is copied into the outcome before anything can touch either.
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
        if (finished_ || errored_ || cancelled_) {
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

        if (json_ == nullptr) {
            parseFailed_ = true;

            return;
        }

        json_->parse(data);
        JsonDoc& doc = *json_;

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
            appendBytes(reasoning_, reasoning->string());
        }

        JsonNode const* content = doc.get(u8"choices/0/delta/content");

        if (content && content->type() == JsonType::String && !content->string().empty()) {
            anyContent_ = true;
            appendBytes(content_, content->string());
        }
    }

    struct ModelsClient::Outcome {
        bool ok = false;
        stl::Buffer body;
        stl::Buffer error;
    };

    ModelsClient::ModelsClient(stl::ObjPool* pool, stl::CoroExecutor* exec) noexcept
        : http_(HttpRequest::create(pool, exec))
        , pool_(pool)
        , exec_(exec) {
    }

    ModelsClient::~ModelsClient() {
        cancel();
    }

    bool ModelsClient::start(stl::StringView baseUrl, stl::Buffer& error) {
        cancel();
        future_ = {};
        hasFuture_ = false;
        requestPool_.reset();
        outcome_ = nullptr;
        sem_ = nullptr;
        notified_ = false;
        errorText_.reset();
        status_ = 0;
        done_ = false;
        cancelled_ = false;
        tooLarge_ = false;

        if (exec_ != nullptr) {
            requestPool_ = stl::ObjPool::fromMemory();
            outcome_ = requestPool_->make<Outcome>();
            sem_ = stl::Semaphore::create(requestPool_.mutPtr(), 0, exec_);
        }

        if (!http_->start(stl::StringView(u8"GET"), baseUrl, stl::StringView(u8"/models"), stl::StringView(), error, *this)) {
            outcome_ = nullptr;
            sem_ = nullptr;
            requestPool_.reset();

            return false;
        }

        Outcome* outcome = outcome_;
        stl::Semaphore* sem = sem_;
        stl::ObjPool::Ref keepAlive = requestPool_;
        future_ = stl::async(exec_, [outcome, sem, keepAlive] {
            sem->wait();
            ModelsResult result;
            result.ok = outcome->ok;
            result.body = stl::StringView(outcome->body);
            result.error = stl::StringView(outcome->error);

            return result;
        });
        hasFuture_ = true;

        return true;
    }

    ModelsResult const* ModelsClient::result() noexcept {
        if (!hasFuture_) {
            return nullptr;
        }

        ModelsResult* result = future_.posted();

        if (result == nullptr) {
            return nullptr;
        }

        resultCache_ = *result;
        hasFuture_ = false;
        future_ = {};

        return &resultCache_;
    }

    bool ModelsClient::active() const noexcept {
        return http_->active() && !done_ && !cancelled_;
    }

    bool ModelsClient::pending() const noexcept {
        return hasFuture_;
    }

    void ModelsClient::cancel() noexcept {
        http_->cancel();
        cancelled_ = true;
        done_ = true;

        if (!notified_ && outcome_ != nullptr) {
            completeOutcome(false, stl::StringView(u8"cancelled"));
        }
    }

    u32 ModelsClient::status() const noexcept {
        return status_;
    }

    void ModelsClient::completeOutcome(bool ok, stl::StringView error) {
        if (notified_ || outcome_ == nullptr) {
            return;
        }

        notified_ = true;
        outcome_->ok = ok;
        outcome_->error.reset();
        if (!error.empty()) {
            appendBytes(outcome_->error, error);
        }

        if (sem_ != nullptr) {
            sem_->post();
        }
    }

    void ModelsClient::onHttpBody(stl::StringView bytes) {
        if (cancelled_ || done_ || tooLarge_ || outcome_ == nullptr) {
            return;
        }

        if (outcome_->body.used() >= maxModelsBody) {
            tooLarge_ = true;

            return;
        }

        const size_t room = maxModelsBody - outcome_->body.used();

        if (bytes.length() > room) {
            outcome_->body.append(bytes.data(), room);
            tooLarge_ = true;
        } else {
            outcome_->body.append(bytes.data(), bytes.length());
        }
    }

    void ModelsClient::onHttpDone(u32 status, stl::StringView error) {
        if (done_ || cancelled_) {
            return;
        }

        done_ = true;
        status_ = status;

        if (!error.empty()) {
            completeOutcome(false, error);
        } else if (tooLarge_) {
            completeOutcome(false, stl::StringView(u8"models response is too large"));
        } else if (status < 200 || status >= 300) {
            completeOutcome(false, errorMessage(stl::StringView(outcome_->body), errorText_));
        } else {
            completeOutcome(true, stl::StringView());
        }
    }
}
