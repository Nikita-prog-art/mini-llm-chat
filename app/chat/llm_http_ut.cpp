// build.py compiles only *_ut.cpp files into the test binary and libmol does
// not carry app sources, so the implementations under test are pulled in here.
// Exactly one test TU includes each module, keeping one copy of every symbol.

#include "llm_client.h"
#include "llm_http.h"

#include <std/lib/buffer.h>
#include <std/mem/obj_pool.h>
#include <std/thr/coro.h>
#include <std/str/view.h>
#include <std/sys/crt.h>
#include <std/sys/plat.h>
#include <std/thr/runable.h>
#include <std/thr/thread.h>
#include <std/tst/ut.h>

#include <stdio.h>
#include <stdlib.h>

using namespace stl;
using namespace chat;

namespace {
    void sleepMs(u32 ms) {
#if defined(_WIN32)
        ::Sleep((DWORD)ms);
#else
        ::usleep((useconds_t)(ms * 1000));
#endif
    }

    struct BodySink: public HttpSink {
        Buffer body;
        Buffer error;
        u32 status = 0;
        u32 doneCount = 0;

        void onHttpBody(StringView bytes) override {
            body.append(bytes.data(), bytes.length());
        }

        void onHttpDone(u32 code, StringView message) override {
            status = code;
            error.append(message.data(), message.length());
            ++doneCount;
        }

        StringView view() const {
            return StringView(body);
        }

        StringView message() const {
            return StringView(error);
        }
    };

    // One request on its own single-worker executor. The fiber runs on that
    // worker while the test thread polls, exactly like the app's frame loop
    // ticks its executor, so the tests exercise the shipped path.
    struct Runtime {
        ObjPool::Ref pool = ObjPool::fromMemory();
        CoroExecutor* exec = CoroExecutor::create(pool.mutPtr(), 1);

        Runtime() = default;

        Runtime(Runtime const&) = delete;
        Runtime& operator=(Runtime const&) = delete;

        ~Runtime() {
            exec->join();
        }
    };

    // The request reports from the moment it starts, so a fast loopback answer
    // can land before the test binds a sink. This fixture buffers and replays,
    // which is exactly what the app's clients do with a late bind.
    struct LocalClient: private HttpSink {
        ObjPool::Ref pool = ObjPool::fromMemory();
        CoroExecutor* exec = CoroExecutor::create(pool.mutPtr(), 1);
        HttpRequest* http = HttpRequest::create(pool.mutPtr(), exec);
        Buffer seen;
        Buffer seenError;
        u32 seenStatus = 0;
        bool seenDone = false;
        size_t forwardedBytes = 0;
        bool forwardedDone = false;
        HttpSink* out = nullptr;

        LocalClient() = default;

        LocalClient(LocalClient const&) = delete;
        LocalClient& operator=(LocalClient const&) = delete;

        // The request object and its state live in the pool and the fiber runs on
        // the executor: both must be gone before the pool dies.
        ~LocalClient() {
            http->cancel();
            exec->join();
        }

        bool start(StringView method, StringView baseUrl, StringView path, StringView body, Buffer& error) {
            return http->start(method, baseUrl, path, body, error, *this);
        }

        void onHttpBody(StringView bytes) override {
            seen.append(bytes.data(), bytes.length());
        }

        void onHttpDone(u32 status, StringView error) override {
            seenStatus = status;
            seenError.append(error.data(), error.length());
            seenDone = true;

            if (out != nullptr) {
                bind(*out);
            }
        }

        // Everything the request reported since the last bind, then the
        // completion once: a test that binds late still sees the whole answer.
        void bind(HttpSink& sink) {
            out = &sink;

            if (seen.used() > forwardedBytes) {
                auto* bytes = static_cast<const u8*>(seen.data());
                sink.onHttpBody(StringView(bytes + forwardedBytes, seen.used() - forwardedBytes));
                forwardedBytes = seen.used();
            }

            if (seenDone && !forwardedDone) {
                forwardedDone = true;
                sink.onHttpDone(seenStatus, StringView(seenError));
            }
        }

        void pump(HttpSink& sink) {
            bind(sink);
        }

        bool active() {
            return http->active();
        }

        void cancel() {
            http->cancel();
        }

        u32 status() {
            return http->status();
        }

        size_t bodyBytes() {
            return http->bodyBytes();
        }
    };

    bool pumpUntilDone(LocalClient& client, BodySink& sink, u32 timeoutMs) {
        const u64 deadline = monotonicNowUs() + (u64)timeoutMs * 1000;

        while (monotonicNowUs() < deadline) {
            client.bind(sink);

            if (sink.doneCount == 1) {
                return true;
            }

            sleepMs(1);
        }

        return false;
    }

    u16 bindEphemeral(int& fd) {
        fd = stdSocket(AF_INET, SOCK_STREAM, 0);
        STD_INSIST(fd >= 0);

        int one = 1;
        STD_INSIST(stdSetSockOpt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) == 0);

        sockaddr_in addr = {};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        STD_INSIST(stdBind(fd, (const sockaddr*)&addr, sizeof(addr)) == 0);
        STD_INSIST(stdListen(fd, 1) == 0);

        sockaddr_in bound = {};
        socklen_t boundLen = sizeof(bound);
#ifdef _WIN32
        // On Windows an fd is a library descriptor, not the native SOCKET the
        // Win32 call expects.
        const int nativeFd = static_cast<int>(stdToNativeSocket(fd));
#else
        const int nativeFd = fd;
#endif
        STD_INSIST(::getsockname(nativeFd, (sockaddr*)&bound, &boundLen) == 0);

        return ntohs(bound.sin_port);
    }

    struct ServerRun: public Runable {
        int listenFd;
        Buffer response;
        size_t piece;
        bool hangBeforeResponse;
        bool holdAfterResponse;
        bool peerClosed = false;
        Buffer request;

        ServerRun(int fd, StringView bytes, size_t pieceSize,
                  bool hang = false, bool hold = false)
            : listenFd(fd)
            , response(bytes)
            , piece(pieceSize ? pieceSize : 1)
            , hangBeforeResponse(hang)
            , holdAfterResponse(hold) {
        }

        int acceptWithin(u64 deadline) {
            while (monotonicNowUs() < deadline) {
                StdPollFD pfd{listenFd, stdPollIn, 0};
                const int ready = stdPoll(&pfd, 1, 10);

                if (ready > 0 && (pfd.revents & stdPollIn)) {
                    sockaddr_in peer = {};
                    socklen_t peerLen = sizeof(peer);

                    return stdAccept(listenFd, (sockaddr*)&peer, &peerLen);
                }
            }

            return -1;
        }

        void readRequest(int fd, u64 deadline) {
            request.reset();
            u8 tmp[1024];
            bool headersDone = false;
            size_t headerEnd = 0;
            size_t contentLength = 0;

            while (monotonicNowUs() < deadline) {
                StdPollFD pfd{fd, stdPollIn, 0};
                const int ready = stdPoll(&pfd, 1, 10);

                if (ready <= 0) {
                    continue;
                }

                const ssize_t got = stdRecv(fd, tmp, sizeof(tmp), 0);

                if (got <= 0) {
                    return;
                }

                request.append(tmp, (size_t)got);

                if (!headersDone) {
                    const StringView seen(request);

                    if (const u8* marker = seen.search(u8"\r\n\r\n")) {
                        headersDone = true;
                        headerEnd = (size_t)(marker - seen.data()) + 4;
                        const StringView headers(seen.data(), headerEnd);

                        if (const u8* length =
                                headers.search(u8"Content-Length: ")) {
                            const u8* p = length + 16;

                            while (p < seen.data() + headerEnd &&
                                   *p >= u8'0' && *p <= u8'9') {
                                contentLength =
                                    contentLength * 10 + (size_t)(*p - u8'0');
                                ++p;
                            }
                        }
                    }
                }

                if (headersDone && request.used() >= headerEnd + contentLength) {
                    return;
                }
            }
        }

        void sendResponse(int fd, u64 deadline) {
            size_t offset = 0;

            while (offset < response.used() && monotonicNowUs() < deadline) {
                const size_t left = response.used() - offset;
                const size_t want = left < piece ? left : piece;
                const ssize_t sent = stdSend(fd, (const u8*)response.data() + offset, want, MSG_NOSIGNAL);

                if (sent > 0) {
                    offset += (size_t)sent;
                    sleepMs(2);

                    continue;
                }

                if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
                    StdPollFD pfd{fd, stdPollOut, 0};
                    stdPoll(&pfd, 1, 10);

                    continue;
                }

                return;
            }
        }

        void waitForPeerClose(int fd, u64 deadline) {
            while (monotonicNowUs() < deadline) {
                StdPollFD pfd{fd, stdPollIn, 0};
                const int ready = stdPoll(&pfd, 1, 10);

                if (ready > 0) {
                    // Windows WSAPoll may wake with only HUP/ERR rather than
                    // POLLIN on a graceful close; any readiness gets a recv.
                    u8 byte = 0;
                    const ssize_t got = stdRecv(fd, &byte, 1, 0);

                    if (got == 0 ||
                        (got < 0 && errno != EAGAIN && errno != EWOULDBLOCK &&
                         errno != EINTR)) {
                        peerClosed = true;
                        return;
                    }
                }
            }
        }

        void run() override {
            const u64 deadline = monotonicNowUs() + 5000000;
            const int fd = acceptWithin(deadline);

            if (fd < 0) {
                return;
            }

            readRequest(fd, deadline);

            if (hangBeforeResponse) {
                waitForPeerClose(fd, deadline);
                stdClose(fd);
                return;
            }

            sendResponse(fd, deadline);

            if (holdAfterResponse) {
                waitForPeerClose(fd, deadline);
            }

            stdClose(fd);
        }
    };

    void appendText(Buffer& out, StringView text) {
        out.append(text.data(), text.length());
    }

    struct RunningServer {
        struct ListenPair {
            int fd;
            u16 port;
        };

        ListenPair listener;
        ObjPool::Ref pool;
        ServerRun runnable;
        Thread* thread;

        bool joined = false;

        RunningServer(StringView response, size_t piece,
                      bool hangBeforeResponse = false,
                      bool holdAfterResponse = false)
            : listener(listenOnce())
            , pool(ObjPool::fromMemory())
            , runnable(listener.fd, response, piece, hangBeforeResponse,
                       holdAfterResponse)
            , thread(nullptr) {
            thread = Thread::create(pool.mutPtr(), runnable);
        }

        void finish() {
            if (!joined) {
                thread->join();
                joined = true;
            }
        }

        ~RunningServer() {
            finish();
            stdClose(listener.fd);
        }

        u16 port() const {
            return listener.port;
        }

        StringView request() {
            finish();
            return StringView(runnable.request);
        }

        static ListenPair listenOnce() {
            ListenPair pair{0, 0};
            pair.port = bindEphemeral(pair.fd);

            return pair;
        }
    };

    Buffer makeUrl(u16 port) {
        Buffer url;
        appendText(url, u8"http://127.0.0.1:");

        char digits[8];
        size_t len = 0;
        u32 value = port;

        if (value == 0) {
            digits[len++] = '0';
        } else {
            while (value > 0) {
                digits[len++] = (char)('0' + (value % 10));
                value /= 10;
            }
        }

        while (len > 0) {
            url.append(&digits[--len], 1);
        }

        return url;
    }

    struct LiveChatSink {
        Buffer content;
        Buffer reasoning;
        Buffer finish;
        Buffer error;
        u32 finishedCount = 0;
        u32 errorCount = 0;
    };

    struct TestModelsSink {
        Buffer body;
        Buffer error;
        u32 bodyCount = 0;
        u32 errorCount = 0;
    };

    void appendNumber(Buffer& out, u64 value) {
        char digits[24];
        size_t len = 0;

        if (value == 0) {
            digits[len++] = '0';
        } else {
            while (value > 0) {
                digits[len++] = (char)('0' + (value % 10));
                value /= 10;
            }
        }

        while (len > 0) {
            out.append(&digits[--len], 1);
        }
    }

    Buffer jsonResponse(StringView statusLine, StringView body) {
        Buffer response;

        appendText(response, statusLine);
        appendText(response, u8"\r\nContent-Length: ");
        appendNumber(response, body.length());
        appendText(response, u8"\r\n\r\n");
        response.append(body.data(), body.length());

        return response;
    }

    void drainChat(ChatClient& client, LiveChatSink& sink) {
        ChatDelta delta;

        while (client.poll(delta)) {
            if (!delta.reasoning.empty()) {
                sink.reasoning.append(delta.reasoning.data(), delta.reasoning.length());
            }
            if (!delta.content.empty()) {
                sink.content.append(delta.content.data(), delta.content.length());
            }
        }
    }

    bool takeChatResult(ChatClient& client, LiveChatSink& sink) {
        ChatResult const* result = client.result();

        if (result == nullptr) {
            return false;
        }

        if (result->ok) {
            sink.finish.append(result->finishReason.data(), result->finishReason.length());
            ++sink.finishedCount;
        } else {
            sink.error.append(result->error.data(), result->error.length());
            ++sink.errorCount;
        }

        return true;
    }

    bool pumpChatUntilDone(ChatClient& client, LiveChatSink& sink, u32 timeoutMs) {
        const u64 deadline = monotonicNowUs() + (u64)timeoutMs * 1000;

        while (monotonicNowUs() < deadline) {
            drainChat(client, sink);

            if (takeChatResult(client, sink)) {
                return true;
            }

            sleepMs(1);
        }

        drainChat(client, sink);

        return takeChatResult(client, sink);
    }

    bool pumpModelsUntilDone(ModelsClient& client, TestModelsSink& sink, u32 timeoutMs) {
        const u64 deadline = monotonicNowUs() + (u64)timeoutMs * 1000;

        while (monotonicNowUs() < deadline) {
            ModelsResult const* result = client.result();

            if (result != nullptr) {
                if (result->ok) {
                    sink.body.append(result->body.data(), result->body.length());
                    ++sink.bodyCount;
                } else {
                    sink.error.append(result->error.data(), result->error.length());
                    ++sink.errorCount;
                }

                return true;
            }

            sleepMs(1);
        }

        ModelsResult const* result = client.result();

        if (result != nullptr) {
            if (result->ok) {
                sink.body.append(result->body.data(), result->body.length());
                ++sink.bodyCount;
            } else {
                sink.error.append(result->error.data(), result->error.length());
                ++sink.errorCount;
            }

            return true;
        }

        return false;
    }
}

STD_TEST_SUITE(LlmHttp) {
    STD_TEST(ChunkedBodyIsDecodedIncrementally) {
        Buffer response;
        appendText(response, u8"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nTransfer-Encoding: chunked\r\n\r\n");
        appendText(response, u8"5\r\nhello\r\n6;ext=1\r\n world\r\n0\r\nX-Trailer: v\r\n\r\n");

        RunningServer server(StringView(response), 7);
        Buffer url = makeUrl(server.port());
        LocalClient client;
        Buffer error;

        STD_INSIST(client.start(u8"GET", StringView(url), u8"/stream", StringView(), error));
        STD_INSIST(client.active());

        BodySink sink;

        STD_INSIST(pumpUntilDone(client, sink, 5000));
        STD_INSIST(sink.doneCount == 1);
        STD_INSIST(sink.status == 200);
        STD_INSIST(sink.message().empty());
        STD_INSIST(sink.view() == u8"hello world");
        STD_INSIST(!client.active());
        STD_INSIST(client.bodyBytes() == 11);
        STD_INSIST(client.status() == 200);
    }

    STD_TEST(ContentLengthBody) {
        Buffer response;
        appendText(response, u8"HTTP/1.1 200 OK\r\nContent-Length: 11\r\n\r\nhello world");

        RunningServer server(StringView(response), 3);
        Buffer url = makeUrl(server.port());
        LocalClient client;
        Buffer error;

        STD_INSIST(client.start(u8"GET", StringView(url), u8"/thing", StringView(), error));

        BodySink sink;

        STD_INSIST(pumpUntilDone(client, sink, 5000));
        STD_INSIST(sink.doneCount == 1);
        STD_INSIST(sink.status == 200);
        STD_INSIST(sink.message().empty());
        STD_INSIST(sink.view() == u8"hello world");
    }

    STD_TEST(RefusedConnectionFails) {
        int listener = -1;
        const u16 port = bindEphemeral(listener);

        // Close the listener: the port is now refused, like a proxy that is not
        // running. The client must fail instead of staying active forever.
        stdClose(listener);

        char url[64];
        snprintf(url, sizeof(url), "http://127.0.0.1:%u", (unsigned)port);

        LocalClient client;
        BodySink sink;
        Buffer error;

        STD_INSIST(client.start(StringView(u8"GET"), StringView(url), StringView(u8"/x"), StringView(), error));
        STD_INSIST(pumpUntilDone(client, sink, 3000));
        STD_INSIST(sink.doneCount == 1);
        STD_INSIST(sink.status == 0);
        STD_INSIST(!sink.message().empty());
    }

    STD_TEST(ConnectionCloseBody) {
        Buffer response;
        appendText(response, u8"HTTP/1.0 200 OK\r\n\r\nclose delimited body");

        RunningServer server(StringView(response), 5);
        Buffer url = makeUrl(server.port());
        LocalClient client;
        Buffer error;

        STD_INSIST(client.start(u8"GET", StringView(url), u8"/close", StringView(), error));

        BodySink sink;

        STD_INSIST(pumpUntilDone(client, sink, 5000));
        STD_INSIST(sink.doneCount == 1);
        STD_INSIST(sink.status == 200);
        STD_INSIST(sink.message().empty());
        STD_INSIST(sink.view() == u8"close delimited body");
    }

    STD_TEST(ErrorStatusDeliversBody) {
        Buffer response;
        appendText(response, u8"HTTP/1.1 400 Bad Request\r\nContent-Length: 27\r\n\r\n{\"error\":{\"message\":\"bad\"}}");

        RunningServer server(StringView(response), 4);
        Buffer url = makeUrl(server.port());
        LocalClient client;
        Buffer error;

        STD_INSIST(client.start(u8"POST", StringView(url), u8"/v1/chat/completions", u8"{}", error));

        BodySink sink;

        STD_INSIST(pumpUntilDone(client, sink, 5000));
        STD_INSIST(sink.doneCount == 1);
        STD_INSIST(sink.status == 400);
        STD_INSIST(sink.message().empty());
        STD_INSIST(sink.view() == u8"{\"error\":{\"message\":\"bad\"}}");
    }

    STD_TEST(TruncatedContentLengthIsAnError) {
        Buffer response;
        appendText(response, u8"HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\nshort");

        RunningServer server(StringView(response), 4);
        Buffer url = makeUrl(server.port());
        LocalClient client;
        Buffer error;

        STD_INSIST(client.start(u8"GET", StringView(url), u8"/truncated", StringView(), error));

        BodySink sink;

        STD_INSIST(pumpUntilDone(client, sink, 5000));
        STD_INSIST(sink.doneCount == 1);
        STD_INSIST(sink.status == 200);
        STD_INSIST(!sink.message().empty());
        STD_INSIST(sink.view() == u8"short");
    }

    STD_TEST(TruncatedChunkedIsAnError) {
        Buffer response;
        appendText(response, u8"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhel");

        RunningServer server(StringView(response), 4);
        Buffer url = makeUrl(server.port());
        LocalClient client;
        Buffer error;

        STD_INSIST(client.start(u8"GET", StringView(url), u8"/truncated-chunked", StringView(), error));

        BodySink sink;

        STD_INSIST(pumpUntilDone(client, sink, 5000));
        STD_INSIST(sink.doneCount == 1);
        STD_INSIST(!sink.message().empty());
    }

    STD_TEST(RejectsInvalidUrls) {
        LocalClient client;
        Buffer error;

        STD_INSIST(!client.start(u8"GET", u8"https://127.0.0.1:8787", u8"/v1/models", StringView(), error));
        STD_INSIST(!error.empty());

        STD_INSIST(!client.start(u8"GET", u8"http://", u8"/v1/models", StringView(), error));
        STD_INSIST(!error.empty());

        STD_INSIST(!client.start(u8"GET", u8"http://127.0.0.1:notaport", u8"/v1/models", StringView(), error));
        STD_INSIST(!error.empty());

        STD_INSIST(!client.start(u8"GET", u8"http://127.0.0.1:99999", u8"/v1/models", StringView(), error));
        STD_INSIST(!error.empty());
        STD_INSIST(!client.active());
    }

    STD_TEST(ConnectionRefusedIsReported) {
        int probeFd = -1;
        const u16 port = bindEphemeral(probeFd);
        stdClose(probeFd);

        Buffer url = makeUrl(port);
        LocalClient client;
        Buffer error;

        const bool started = client.start(u8"GET", StringView(url), u8"/v1/models", StringView(), error);

        if (!started) {
            STD_INSIST(!error.empty());
            STD_INSIST(!client.active());

            return;
        }

        BodySink sink;

        STD_INSIST(pumpUntilDone(client, sink, 3000));
        STD_INSIST(sink.doneCount == 1);
        STD_INSIST(sink.status == 0);
        STD_INSIST(!sink.message().empty());
        STD_INSIST(!client.active());
    }

    STD_TEST(CancelStopsFurtherCallbacks) {
        Buffer response;
        appendText(response, u8"HTTP/1.1 200 OK\r\nContent-Length: 11\r\n\r\nhello world");

        RunningServer server(StringView(response), 4);
        Buffer url = makeUrl(server.port());
        LocalClient client;
        Buffer error;

        STD_INSIST(client.start(u8"GET", StringView(url), u8"/cancel", StringView(), error));

        BodySink sink;

        client.cancel();
        STD_INSIST(!client.active());

        client.bind(sink);

        STD_INSIST(sink.doneCount == 0);
        STD_INSIST(sink.body.empty());
    }

    STD_TEST(LiveSafeproxyStream) {
        if (!::getenv("CHAT_LLM_TEST")) {
            return;
        }

        WireMessage message{StringView(u8"user"), StringView(u8"Reply with exactly: pong")};
        Runtime rt;
        ChatClient client(rt.pool.mutPtr(), rt.exec);
        Buffer error;

        STD_INSIST(client.start(u8"http://127.0.0.1:8787", u8"deepseek-v4.1-flash", StringView(), &message, 1, error));

        LiveChatSink sink;

        pumpChatUntilDone(client, sink, 90000000);

        printf("[live] status=%u reasoning=%.*s content=%.*s finish=%.*s error=%.*s\n", client.status(), (int)sink.reasoning.used(), (const char*)sink.reasoning.data(), (int)sink.content.used(), (const char*)sink.content.data(), (int)sink.finish.used(), (const char*)sink.finish.data(), (int)sink.error.used(), (const char*)sink.error.data());
        fflush(stdout);

        STD_INSIST(sink.errorCount == 0);
        STD_INSIST(sink.finishedCount == 1);
        STD_INSIST(!sink.content.empty());
    }

    STD_TEST(ChatStreamsDeltas) {
        Buffer body;

        appendText(body, u8"data: {\"choices\":[{\"delta\":{\"reasoning_content\":\"think \"}}]}\n\n");
        appendText(body, u8"data: {\"choices\":[{\"delta\":{\"content\":\"hel\"}}]}\n\n");
        appendText(body, u8"data: {\"choices\":[{\"delta\":{\"content\":\"lo\"},\"finish_reason\":null}]}\n\n");
        appendText(body, u8"data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n");
        appendText(body, u8"data: [DONE]\n\n");

        Buffer response = jsonResponse(u8"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream", StringView(body));

        RunningServer server(StringView(response), 13);
        Buffer url = makeUrl(server.port());

        appendText(url, u8"/v1");

        WireMessage message{StringView(u8"user"), StringView(u8"hi")};
        Runtime rt;
        ChatClient client(rt.pool.mutPtr(), rt.exec);
        Buffer error;

        STD_INSIST(client.start(StringView(url), u8"deepseek-v4.1-flash", u8"be nice", &message, 1, error));

        LiveChatSink sink;

        STD_INSIST(pumpChatUntilDone(client, sink, 5000));
        STD_INSIST(sink.errorCount == 0);
        STD_INSIST(sink.finishedCount == 1);
        STD_INSIST(StringView(sink.reasoning) == u8"think ");
        STD_INSIST(StringView(sink.content) == u8"hello");
        STD_INSIST(StringView(sink.finish) == u8"stop");
        STD_INSIST(client.status() == 200);
    }

    STD_TEST(ChatRequestCarriesReasoningEffortOnlyWhenSet) {
        Buffer body;

        appendText(body, u8"data: {\"choices\":[{\"delta\":{\"content\":\"ok\"}}]}\n\n");
        appendText(body, u8"data: [DONE]\n\n");
        Buffer response = jsonResponse(u8"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream", StringView(body));

        RunningServer server(StringView(response), 13);
        Buffer url = makeUrl(server.port());
        WireMessage message{StringView(u8"user"), StringView(u8"hi")};
        Runtime rt;
        ChatClient client(rt.pool.mutPtr(), rt.exec);
        Buffer error;

        STD_INSIST(client.start(StringView(url), u8"deepseek-v4-pro", StringView(), &message, 1, error, StringView(u8"high")));

        LiveChatSink sink;

        STD_INSIST(pumpChatUntilDone(client, sink, 5000));
        STD_INSIST(sink.errorCount == 0);
        const StringView seen = server.request();

        STD_INSIST(seen.search(u8"\"reasoning_effort\":\"high\"") != nullptr);

        RunningServer plainServer(StringView(response), 13);
        Buffer plainUrl = makeUrl(plainServer.port());
        ChatClient plainClient(rt.pool.mutPtr(), rt.exec);

        STD_INSIST(plainClient.start(StringView(plainUrl), u8"deepseek-v4-pro", StringView(), &message, 1, error));

        LiveChatSink plainSink;

        STD_INSIST(pumpChatUntilDone(plainClient, plainSink, 5000));
        const StringView plainSeen = plainServer.request();

        STD_INSIST(plainSeen.search(u8"reasoning_effort") == nullptr);
        STD_INSIST(plainSeen.search(u8"\"stream\":true") != nullptr);
    }

    STD_TEST(ChatErrorBodyIsReported) {
        const StringView body = u8"{\"error\":{\"message\":\"no such model\"}}";
        Buffer response = jsonResponse(u8"HTTP/1.1 404 Not Found", body);

        RunningServer server(StringView(response), 9);
        Buffer url = makeUrl(server.port());

        WireMessage message{StringView(u8"user"), StringView(u8"hi")};
        Runtime rt;
        ChatClient client(rt.pool.mutPtr(), rt.exec);
        Buffer error;

        STD_INSIST(client.start(StringView(url), u8"nope", StringView(), &message, 1, error));

        LiveChatSink sink;

        STD_INSIST(pumpChatUntilDone(client, sink, 5000));
        STD_INSIST(sink.errorCount == 1);
        STD_INSIST(sink.finishedCount == 0);
        STD_INSIST(StringView(sink.error) == u8"no such model");
        STD_INSIST(client.status() == 404);
    }

    STD_TEST(ChatGarbageStreamIsReported) {
        Buffer body;

        appendText(body, u8"data: not-json\n\ndata: [DONE]\n\n");

        Buffer response = jsonResponse(u8"HTTP/1.1 200 OK", StringView(body));

        RunningServer server(StringView(response), 11);
        Buffer url = makeUrl(server.port());

        WireMessage message{StringView(u8"user"), StringView(u8"hi")};
        Runtime rt;
        ChatClient client(rt.pool.mutPtr(), rt.exec);
        Buffer error;

        STD_INSIST(client.start(StringView(url), u8"m", StringView(), &message, 1, error));

        LiveChatSink sink;

        STD_INSIST(pumpChatUntilDone(client, sink, 5000));
        STD_INSIST(sink.errorCount == 1);
        STD_INSIST(sink.finishedCount == 0);
        STD_INSIST(!sink.error.empty());
    }

    STD_TEST(ModelsListBody) {
        const StringView body = u8"{\"data\":[{\"id\":\"deepseek-v4.1-flash\"}]}";
        Buffer response = jsonResponse(u8"HTTP/1.1 200 OK", body);

        RunningServer server(StringView(response), 5);
        Buffer url = makeUrl(server.port());

        Runtime rt;
        ModelsClient client(rt.pool.mutPtr(), rt.exec);
        Buffer error;

        STD_INSIST(client.start(StringView(url), error));

        TestModelsSink sink;

        STD_INSIST(pumpModelsUntilDone(client, sink, 5000));
        STD_INSIST(sink.errorCount == 0);
        STD_INSIST(sink.bodyCount == 1);
        STD_INSIST(StringView(sink.body) == body);
    }

    STD_TEST(ModelsErrorIsReported) {
        const StringView body = u8"{\"error\":\"nope\"}";
        Buffer response = jsonResponse(u8"HTTP/1.1 500 Internal Server Error", body);

        RunningServer server(StringView(response), 5);
        Buffer url = makeUrl(server.port());

        Runtime rt;
        ModelsClient client(rt.pool.mutPtr(), rt.exec);
        Buffer error;

        STD_INSIST(client.start(StringView(url), error));

        TestModelsSink sink;

        STD_INSIST(pumpModelsUntilDone(client, sink, 5000));
        STD_INSIST(sink.errorCount == 1);
        STD_INSIST(sink.bodyCount == 0);
        STD_INSIST(StringView(sink.error) == u8"nope");
    }

    STD_TEST(CancelThenImmediateSecondRequestIsIsolated) {
        RunningServer hanging(StringView(), 4, true);
        RunningServer good(StringView(u8"HTTP/1.1 200 OK\r\nContent-Length: 11\r\n\r\nhello world"), 4);
        Buffer hangUrl = makeUrl(hanging.port());
        Buffer goodUrl = makeUrl(good.port());

        Runtime rt;
        HttpRequest* http = HttpRequest::create(rt.pool.mutPtr(), rt.exec);
        Buffer error;

        BodySink first;

        STD_INSIST(http->start(u8"GET", StringView(hangUrl), u8"/hang",
                               StringView(), error, first));
        sleepMs(30);
        http->cancel();
        STD_INSIST(!http->active());

        // Start the second request at once, while the first fiber may still be
        // parked in the reactor.
        BodySink second;

        STD_INSIST(http->start(u8"GET", StringView(goodUrl), u8"/ok",
                               StringView(), error, second));

        const u64 deadline = monotonicNowUs() + 3000000;

        while (second.doneCount == 0 && monotonicNowUs() < deadline) {
            sleepMs(2);
        }

        STD_INSIST(second.doneCount == 1);
        STD_INSIST(second.status == 200);
        STD_INSIST(second.view() == StringView(u8"hello world"));
        STD_INSIST(first.doneCount == 0);
        STD_INSIST(first.body.empty());
        STD_INSIST(!http->active());

        hanging.finish();
        STD_INSIST(hanging.runnable.peerClosed);
    }

    STD_TEST(ChatDoneCancelsUnderlyingConnection) {
        Buffer body;

        appendText(body, u8"data: {\"choices\":[{\"delta\":{\"content\":\"hi\"}}]}\n\n");
        appendText(body, u8"data: [DONE]\n\n");

        Buffer response = jsonResponse(u8"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream", StringView(body));
        RunningServer server(StringView(response), 13, false, true);
        Buffer url = makeUrl(server.port());

        WireMessage message{StringView(u8"user"), StringView(u8"hi")};
        Runtime rt;
        ChatClient client(rt.pool.mutPtr(), rt.exec);
        Buffer error;

        STD_INSIST(client.start(StringView(url), u8"m", StringView(), &message, 1, error));

        LiveChatSink sink;

        STD_INSIST(pumpChatUntilDone(client, sink, 5000));
        STD_INSIST(sink.errorCount == 0);
        STD_INSIST(sink.finishedCount == 1);
        STD_INSIST(StringView(sink.content) == u8"hi");

        // The server deliberately keeps the TCP connection open after [DONE];
        // the client must cancel its HTTP fiber so the peer sees the close.
        server.finish();
        STD_INSIST(server.runnable.peerClosed);
    }

    STD_TEST(ChatCompletesBeforeBindReplaysAnswer) {
        Buffer body;

        appendText(body, u8"data: {\"choices\":[{\"delta\":{\"content\":\"late\"}}]}\n\n");
        appendText(body, u8"data: [DONE]\n\n");

        Buffer response = jsonResponse(u8"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream", StringView(body));
        RunningServer server(StringView(response), 13);
        Buffer url = makeUrl(server.port());

        WireMessage message{StringView(u8"user"), StringView(u8"hi")};
        Runtime rt;
        ChatClient client(rt.pool.mutPtr(), rt.exec);
        Buffer error;

        STD_INSIST(client.start(StringView(url), u8"m", StringView(), &message, 1, error));

        const u64 deadline = monotonicNowUs() + 3000000;

        while (client.active() && monotonicNowUs() < deadline) {
            sleepMs(2);
        }
        STD_INSIST(!client.active());

        LiveChatSink sink;

        STD_INSIST(pumpChatUntilDone(client, sink, 100));
        STD_INSIST(sink.errorCount == 0);
        STD_INSIST(sink.finishedCount == 1);
        STD_INSIST(StringView(sink.content) == u8"late");
    }

    STD_TEST(CancelledChatClearsPendingAndAllowsNextRequest) {
        RunningServer hanging(StringView(), 4, true);

        Buffer body;
        appendText(body, u8"data: {\"choices\":[{\"delta\":{\"content\":\"next\"}}]}\n\n");
        appendText(body, u8"data: [DONE]\n\n");
        Buffer response = jsonResponse(u8"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream", StringView(body));
        RunningServer good(StringView(response), 7);

        Buffer hangUrl = makeUrl(hanging.port());
        Buffer goodUrl = makeUrl(good.port());

        Runtime rt;
        ChatClient client(rt.pool.mutPtr(), rt.exec);
        WireMessage message{StringView(u8"user"), StringView(u8"hi")};
        Buffer error;

        STD_INSIST(client.start(StringView(hangUrl), u8"m", StringView(), &message, 1, error));
        STD_INSIST(client.active());
        STD_INSIST(client.pending());

        client.cancel();
        STD_INSIST(!client.active());
        STD_INSIST(!client.pending());
        STD_INSIST(client.result() == nullptr);

        // The next request must not be blocked by the cancelling request's
        // pending Future.
        STD_INSIST(client.start(StringView(goodUrl), u8"m", StringView(), &message, 1, error));

        LiveChatSink sink;

        STD_INSIST(pumpChatUntilDone(client, sink, 5000));
        STD_INSIST(sink.errorCount == 0);
        STD_INSIST(sink.finishedCount == 1);
        STD_INSIST(StringView(sink.content) == u8"next");
    }

    STD_TEST(ModelsCompletesBeforeBindReplaysBody) {
        const StringView body = u8"{\"data\":[{\"id\":\"late-model\"}]}";
        Buffer response = jsonResponse(u8"HTTP/1.1 200 OK", body);
        RunningServer server(StringView(response), 5);
        Buffer url = makeUrl(server.port());

        Runtime rt;
        ModelsClient client(rt.pool.mutPtr(), rt.exec);
        Buffer error;

        STD_INSIST(client.start(StringView(url), error));

        const u64 deadline = monotonicNowUs() + 3000000;

        while (client.active() && monotonicNowUs() < deadline) {
            sleepMs(2);
        }
        STD_INSIST(!client.active());

        TestModelsSink sink;

        STD_INSIST(pumpModelsUntilDone(client, sink, 100));
        STD_INSIST(sink.errorCount == 0);
        STD_INSIST(sink.bodyCount == 1);
        STD_INSIST(StringView(sink.body) == body);
    }
}
