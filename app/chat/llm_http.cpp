#include "llm_http.h"

#include <std/lib/vector.h>
#include <std/mem/obj_pool.h>
#include <std/sys/crt.h>
#include <std/sys/plat.h>
#include <std/thr/coro.h>
#include <std/thr/io_reactor.h>

#include <errno.h>
#include <string.h>

namespace chat {
    namespace {
        constexpr size_t maxHeadBytes = 65536;
        constexpr size_t maxChunkLineBytes = 65536;
        constexpr size_t recvChunkBytes = 8192;
        // The safeproxy is on loopback: a connect that takes ten seconds is not
        // coming, and a stream that goes quiet for a minute is dead.
        constexpr u64 connectTimeoutUs = 10000000;
        constexpr u64 idleTimeoutUs = 60000000;

        void httpAppendBytes(stl::Buffer &out, stl::StringView text) {
            out.append(text.data(), text.length());
        }

        void httpAppendByte(stl::Buffer &out, u8 ch) {
            out.append(&ch, 1);
        }

        void appendDec(stl::Buffer &out, u64 value) {
            u8 tmp[20];
            size_t len = 0;

            if (value == 0) {
                tmp[len++] = '0';
            } else {
                while (value > 0) {
                    tmp[len++] = (u8)('0' + (value % 10));
                    value /= 10;
                }
            }

            while (len > 0) {
                httpAppendByte(out, tmp[--len]);
            }
        }

        char *writeDec(char *out, u32 value) {
            char tmp[20];
            size_t len = 0;

            if (value == 0) {
                tmp[len++] = '0';
            } else {
                while (value > 0) {
                    tmp[len++] = (char)('0' + (value % 10));
                    value /= 10;
                }
            }

            while (len > 0) {
                *out++ = tmp[--len];
            }

            *out = '\0';

            return out;
        }

        bool parseDec(stl::StringView text, u64 &out) noexcept {
            if (text.empty()) {
                return false;
            }

            u64 value = 0;

            for (size_t i = 0; i < text.length(); ++i) {
                const u8 ch = text[i];

                if (ch < '0' || ch > '9') {
                    return false;
                }

                const u64 digit = (u64)(ch - '0');

                if (value > (0xFFFFFFFFFFFFFFFFull - digit) / 10) {
                    return false;
                }

                value = value * 10 + digit;
            }

            out = value;

            return true;
        }

        int httpHexValue(u8 ch) noexcept {
            if (ch >= '0' && ch <= '9') {
                return ch - '0';
            }

            if (ch >= 'a' && ch <= 'f') {
                return ch - 'a' + 10;
            }

            if (ch >= 'A' && ch <= 'F') {
                return ch - 'A' + 10;
            }

            return -1;
        }

        u8 asciiLower(u8 ch) noexcept {
            return (ch >= 'A' && ch <= 'Z') ? (u8)(ch + ('a' - 'A')) : ch;
        }

        bool equalsLower(stl::StringView name, stl::StringView lower) noexcept {
            if (name.length() != lower.length()) {
                return false;
            }

            for (size_t i = 0; i < name.length(); ++i) {
                if (asciiLower(name[i]) != lower[i]) {
                    return false;
                }
            }

            return true;
        }

        bool containsLower(stl::StringView hay, stl::StringView needle) noexcept {
            if (needle.length() > hay.length()) {
                return false;
            }

            for (size_t i = 0; i + needle.length() <= hay.length(); ++i) {
                bool same = true;

                for (size_t j = 0; j < needle.length(); ++j) {
                    if (asciiLower(hay[i + j]) != needle[j]) {
                        same = false;

                        break;
                    }
                }

                if (same) {
                    return true;
                }
            }

            return false;
        }

        bool nextLine(stl::StringView &rest, stl::StringView &line) noexcept {
            if (rest.empty()) {
                return false;
            }

            const u8 *nl = rest.memChr('\n');

            if (nl) {
                line = stl::StringView(rest.data(), nl);
                rest = stl::StringView(nl + 1, rest.end());
            } else {
                line = rest;
                rest = stl::StringView();
            }

            if (!line.empty() && line.back() == '\r') {
                line = line.prefix(line.length() - 1);
            }

            return true;
        }

        const u8 *findByte(const u8 *data, size_t len, u8 ch) noexcept {
            for (size_t i = 0; i < len; ++i) {
                if (data[i] == ch) {
                    return data + i;
                }
            }

            return nullptr;
        }

        bool findHeadEnd(const stl::Buffer &inbox, size_t &end, size_t &sepLen) noexcept {
            static const u8 crlf[] = u8"\r\n\r\n";
            static const u8 lf[] = u8"\n\n";

            if (auto at = stl::stdMemMem(inbox.data(), inbox.used(), crlf, sizeof(crlf) - 1)) {
                end = (size_t)((const u8 *)at - (const u8 *)inbox.data());
                sepLen = sizeof(crlf) - 1;

                return true;
            }

            if (auto at = stl::stdMemMem(inbox.data(), inbox.used(), lf, sizeof(lf) - 1)) {
                end = (size_t)((const u8 *)at - (const u8 *)inbox.data());
                sepLen = sizeof(lf) - 1;

                return true;
            }

            return false;
        }

        bool parseChunkSize(stl::StringView line, u64 &out) noexcept {
            u64 value = 0;
            size_t i = 0;

            for (; i < line.length(); ++i) {
                const int digit = httpHexValue(line[i]);

                if (digit < 0) {
                    break;
                }

                if (value > (0xFFFFFFFFFFFFFFFFull - (u64)digit) / 16) {
                    return false;
                }

                value = value * 16 + (u64)digit;
            }

            if (i == 0) {
                return false;
            }

            if (i < line.length()) {
                const u8 rest = line[i];

                if (rest != ';' && rest != ' ' && rest != '\t') {
                    return false;
                }
            }

            out = value;

            return true;
        }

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
    }

    // The request as the fiber sees it: the socket, the bytes received so far and
    // the framing state. It is a Runable, so it *is* the fiber body.
    struct HttpRequest::Impl final: public stl::Runable {
        HttpRequest *owner = nullptr;
        Impl *next = nullptr;
        HttpSink *sink_ = nullptr;
        stl::Buffer request;
        stl::Buffer inbox;
        stl::Buffer errorText;
        // getaddrinfo can return both ::1 and 127.0.0.1 for localhost; try
        // every resolved address instead of committing to the first one.
        stl::Vector<sockaddr_storage> addrs{};
        stl::Vector<u32> addrLens{};
        int fd = -1;

        BodyFraming framing = BodyFraming::None;
        ChunkState chunk = ChunkState::Size;
        u64 remaining = 0;
        bool headerDone = false;
        bool finished = false;
        bool active_ = false;
        bool cancelled_ = false;
        bool running = false;
        u32 status_ = 0;
        size_t bodyBytes_ = 0;

        stl::IoReactor *io() const noexcept {
            return owner->exec_->io();
        }

        void run() override;
        void runFiber();

        void closeFd() noexcept {
            if (fd >= 0) {
                stl::stdClose(fd);
                fd = -1;
            }

            // The request stops being active the moment its socket goes away,
            // so a cancel() is visible to the frame loop on the same tick.
            active_ = false;
        }

        bool cancelled() const noexcept {
            return cancelled_;
        }

        void consume(size_t len) noexcept {
            const size_t used = inbox.used();

            if (len >= used) {
                inbox.reset();

                return;
            }

            if (len > 0) {
                ::memmove(inbox.mutData(), (const u8 *)inbox.data() + len, used - len);
            }

            inbox.seekAbsolute(used - len);
        }

        void complete() {
            if (finished) {
                return;
            }

            finished = true;
            closeFd();

            if (!cancelled() && sink_ != nullptr) {
                sink_->onHttpDone(status_, stl::StringView());
            }
        }

        void fail(stl::StringView message) {
            if (finished) {
                return;
            }

            finished = true;
            closeFd();

            if (!cancelled() && sink_ != nullptr) {
                sink_->onHttpDone(status_, message);
            }
        }

        void failErrno(stl::StringView what, int err) {
            errorText.reset();
            httpAppendBytes(errorText, what);
            httpAppendBytes(errorText, u8" (errno ");
            appendDec(errorText, (u64)(err < 0 ? -err : err));
            httpAppendByte(errorText, ')');
            fail(stl::StringView(errorText));
        }

        void emit(stl::StringView bytes) {
            if (bytes.empty() || cancelled() || sink_ == nullptr) {
                return;
            }

            bodyBytes_ += bytes.length();
            sink_->onHttpBody(bytes);
        }

        bool parseHead(stl::StringView block) noexcept {
            status_ = 0;
            framing = BodyFraming::None;
            chunk = ChunkState::Size;
            remaining = 0;

            stl::StringView rest = block;
            stl::StringView statusLine;

            if (!nextLine(rest, statusLine)) {
                return false;
            }

            if (!statusLine.startsWith(stl::StringView(u8"HTTP/"))) {
                return false;
            }

            const u8 *space = statusLine.memChr(' ');

            if (!space) {
                return false;
            }

            stl::StringView code(space + 1, statusLine.end());
            const u8 *digits = code.data();

            while (digits < code.end() && *digits == ' ') {
                ++digits;
            }

            u32 value = 0;
            size_t count = 0;

            while (digits < code.end() && *digits >= '0' && *digits <= '9' && count < 3) {
                value = value * 10 + (u32)(*digits - '0');
                ++digits;
                ++count;
            }

            if (count != 3) {
                return false;
            }

            status_ = value;

            bool hasLength = false;
            u64 length = 0;
            bool chunked = false;

            stl::StringView line;

            while (nextLine(rest, line)) {
                if (line.empty()) {
                    continue;
                }

                stl::StringView name;
                stl::StringView headerValue;

                if (!line.split(':', name, headerValue)) {
                    continue;
                }

                name = name.stripSpace();
                headerValue = headerValue.stripSpace();

                if (equalsLower(name, stl::StringView(u8"content-length"))) {
                    if (!parseDec(headerValue, length)) {
                        return false;
                    }

                    hasLength = true;
                } else if (equalsLower(name, stl::StringView(u8"transfer-encoding"))) {
                    if (containsLower(headerValue, stl::StringView(u8"chunked"))) {
                        chunked = true;
                    }
                }
            }

            if (status_ == 204 || status_ == 304) {
                framing = BodyFraming::None;
            } else if (chunked) {
                framing = BodyFraming::Chunked;
                chunk = ChunkState::Size;
            } else if (hasLength) {
                framing = BodyFraming::ContentLength;
                remaining = length;
            } else {
                framing = BodyFraming::UntilClose;
            }

            return true;
        }

        bool bodyComplete() const noexcept {
            switch (framing) {
                case BodyFraming::None:
                    return true;

                case BodyFraming::ContentLength:
                    return remaining == 0;

                case BodyFraming::Chunked:
                    return chunk == ChunkState::Done;

                case BodyFraming::UntilClose:
                    return false;
            }

            return false;
        }

        // 1: consumed something (call again), 0: needs more bytes from the
        // socket, -1: failed.
        int chunkStep() {
            for (;;) {
                switch (chunk) {
                    case ChunkState::Size: {
                        const u8 *data = (const u8 *)inbox.data();
                        const size_t used = inbox.used();
                        const u8 *nl = findByte(data, used, '\n');

                        if (!nl) {
                            if (used > maxChunkLineBytes) {
                                fail(u8"malformed chunked body");

                                return -1;
                            }

                            return 0;
                        }

                        stl::StringView line(data, (size_t)(nl - data));

                        if (!line.empty() && line.back() == '\r') {
                            line = line.prefix(line.length() - 1);
                        }

                        u64 size = 0;

                        if (!parseChunkSize(line, size)) {
                            fail(u8"malformed chunk size");

                            return -1;
                        }

                        consume((size_t)(nl - data) + 1);

                        if (size == 0) {
                            chunk = ChunkState::Trailers;
                        } else {
                            remaining = size;
                            chunk = ChunkState::Data;
                        }

                        continue;
                    }

                    case ChunkState::Data: {
                        if (remaining == 0) {
                            chunk = ChunkState::DataCrlf;

                            continue;
                        }

                        const size_t used = inbox.used();

                        if (used == 0) {
                            return 0;
                        }

                        const size_t take = used < (size_t)remaining ? used : (size_t)remaining;

                        emit(stl::StringView((const u8 *)inbox.data(), take));
                        consume(take);
                        remaining -= take;

                        if (finished || cancelled()) {
                            return -1;
                        }

                        if (remaining == 0) {
                            chunk = ChunkState::DataCrlf;
                        }

                        continue;
                    }

                    case ChunkState::DataCrlf: {
                        const u8 *data = (const u8 *)inbox.data();
                        const size_t used = inbox.used();
                        const u8 *nl = findByte(data, used, '\n');

                        if (!nl) {
                            if (used > 16) {
                                fail(u8"malformed chunked body");

                                return -1;
                            }

                            return 0;
                        }

                        stl::StringView line(data, (size_t)(nl - data));

                        if (!line.empty() && line.back() == '\r') {
                            line = line.prefix(line.length() - 1);
                        }

                        if (!line.empty()) {
                            fail(u8"malformed chunk terminator");

                            return -1;
                        }

                        consume((size_t)(nl - data) + 1);
                        chunk = ChunkState::Size;

                        continue;
                    }

                    case ChunkState::Trailers: {
                        const u8 *data = (const u8 *)inbox.data();
                        const size_t used = inbox.used();
                        const u8 *nl = findByte(data, used, '\n');

                        if (!nl) {
                            if (used > maxChunkLineBytes) {
                                fail(u8"malformed chunked trailers");

                                return -1;
                            }

                            return 0;
                        }

                        stl::StringView line(data, (size_t)(nl - data));

                        if (!line.empty() && line.back() == '\r') {
                            line = line.prefix(line.length() - 1);
                        }

                        consume((size_t)(nl - data) + 1);

                        if (line.empty()) {
                            chunk = ChunkState::Done;

                            return 1;
                        }

                        continue;
                    }

                    case ChunkState::Done:
                        return 1;
                }
            }
        }

        // Pulls body bytes out of the inbox. Returns false once the response is
        // finished (complete/fail already notified the sink).
        bool drain() {
            for (;;) {
                if (!headerDone) {
                    size_t end = 0;
                    size_t sepLen = 0;

                    if (!findHeadEnd(inbox, end, sepLen)) {
                        if (inbox.used() > maxHeadBytes) {
                            fail(u8"response headers too large");

                            return false;
                        }

                        return true;
                    }

                    const stl::StringView block((const u8 *)inbox.data(), end);
                    const bool headOk = parseHead(block);

                    consume(end + sepLen);

                    if (!headOk) {
                        fail(u8"malformed HTTP response");

                        return false;
                    }

                    headerDone = true;

                    if (status_ >= 100 && status_ < 200) {
                        headerDone = false;

                        continue;
                    }

                    if (bodyComplete()) {
                        complete();

                        return false;
                    }

                    continue;
                }

                if (framing == BodyFraming::ContentLength) {
                    const size_t used = inbox.used();
                    const size_t take = used < (size_t)remaining ? used : (size_t)remaining;

                    if (take != 0) {
                        emit(stl::StringView((const u8 *)inbox.data(), take));
                        consume(take);
                        remaining -= take;

                        if (finished || cancelled()) {
                            return false;
                        }
                    }

                    if (remaining == 0) {
                        complete();

                        return false;
                    }

                    return true;
                }

                if (framing == BodyFraming::Chunked) {
                    const int step = chunkStep();

                    if (step < 0) {
                        return false;
                    }

                    if (chunk == ChunkState::Done) {
                        complete();

                        return false;
                    }

                    if (step == 0) {
                        return true;
                    }

                    continue;
                }

                if (framing == BodyFraming::UntilClose) {
                    const size_t used = inbox.used();

                    if (used != 0) {
                        emit(stl::StringView((const u8 *)inbox.data(), used));
                        consume(used);
                    }

                    return !finished && !cancelled();
                }

                complete();

                return false;
            }
        }

        void handleEof() {
            if (!headerDone) {
                fail(u8"connection closed before response headers");

                return;
            }

            if (framing == BodyFraming::UntilClose || bodyComplete()) {
                complete();

                return;
            }

            fail(u8"connection closed before the response body was complete");
        }
    };

    void HttpRequest::Impl::runFiber() {
        stl::IoReactor *reactor = io();

        if (reactor == nullptr) {
            fail(u8"this executor has no IO reactor");

            return;
        }

        bool connected = false;
        int lastRc = 0;
        bool lastWasSocket = false;

        for (size_t i = 0; i < addrs.length(); ++i) {
            if (cancelled()) {
                closeFd();

                return;
            }

            if (i > 0) {
                fd = stl::stdSocket(addrs[i].ss_family, SOCK_STREAM, 0);

                if (fd < 0) {
                    lastRc = errno;
                    lastWasSocket = true;
                    continue;
                }

                stl::stdSetNonBlocking(fd);
            }

            const int rc =
                reactor->connect(fd, (const sockaddr *)&addrs[i],
                                 (socklen_t)addrLens[i],
                                 stl::monotonicNowUs() + connectTimeoutUs);

            if (rc == 0) {
                connected = true;
                break;
            }

            lastRc = rc;
            lastWasSocket = false;
            stl::stdClose(fd);
            fd = -1;
        }

        if (!connected) {
            if (lastWasSocket) {
                failErrno(u8"cannot create a socket", lastRc);
            } else if (lastRc == EAGAIN || lastRc == ETIMEDOUT) {
                fail(u8"connect timed out");
            } else {
                failErrno(u8"cannot connect to host", lastRc);
            }

            return;
        }

        size_t sent = 0;

        while (sent < request.used()) {
            if (cancelled()) {
                closeFd();

                return;
            }

            size_t written = 0;
            const int rc = reactor->send(fd, &written, (const u8 *)request.data() + sent, request.used() - sent, stl::monotonicNowUs() + idleTimeoutUs);

            if (rc != 0) {
                if (rc == EAGAIN || rc == ETIMEDOUT) {
                    fail(u8"request send timed out");
                } else {
                    failErrno(u8"request send failed", rc);
                }

                return;
            }

            sent += written;
        }

        for (;;) {
            if (cancelled()) {
                closeFd();

                return;
            }

            u8 buf[recvChunkBytes];
            size_t got = 0;
            const int rc = reactor->recv(fd, &got, buf, sizeof(buf), stl::monotonicNowUs() + idleTimeoutUs);

            if (cancelled()) {
                closeFd();

                return;
            }

            if (rc != 0) {
                if (rc == EAGAIN || rc == ETIMEDOUT) {
                    fail(u8"response timed out");
                } else {
                    failErrno(u8"response read failed", rc);
                }

                return;
            }

            if (got == 0) {
                handleEof();

                return;
            }

            inbox.append(buf, got);

            if (!drain()) {
                return;
            }
        }
    }

    void HttpRequest::Impl::run() {
        runFiber();
        closeFd();
        active_ = false;
        running = false;
    }

    HttpRequest::HttpRequest(stl::ObjPool *pool, stl::CoroExecutor *exec) noexcept
        : pool_(pool)
        , exec_(exec) {
    }

    HttpRequest *HttpRequest::create(stl::ObjPool *pool, stl::CoroExecutor *exec) {
        return pool->make<HttpRequest>(pool, exec);
    }

    bool HttpRequest::start(stl::StringView method, stl::StringView baseUrl, stl::StringView path, stl::StringView body, stl::Buffer &error, HttpSink &sink) {
        cancel();
        error.reset();

        if (exec_ == nullptr) {
            httpAppendBytes(error, u8"no executor for the request");

            return false;
        }

        Impl *impl_ = nullptr;

        for (Impl *it = all_; it != nullptr; it = it->next) {
            if (!it->running) {
                impl_ = it;

                break;
            }
        }

        if (impl_ == nullptr) {
            impl_ = pool_->make<Impl>();
            impl_->owner = this;
            impl_->next = all_;
            all_ = impl_;
        }

        current_ = impl_;
        impl_->sink_ = &sink;
        error.reset();
        impl_->active_ = false;
        impl_->cancelled_ = false;
        impl_->status_ = 0;
        impl_->bodyBytes_ = 0;
        impl_->finished = false;
        impl_->headerDone = false;
        impl_->framing = BodyFraming::None;
        impl_->chunk = ChunkState::Size;
        impl_->remaining = 0;
        impl_->request.reset();
        impl_->inbox.reset();
        impl_->errorText.reset();
        impl_->closeFd();

        if (!baseUrl.startsWith(stl::StringView(u8"http://"))) {
            httpAppendBytes(error, u8"only http:// URLs are supported");

            return false;
        }

        const u8 *urlBegin = baseUrl.data();
        const u8 *urlEnd = urlBegin + baseUrl.length();
        const u8 *cursor = urlBegin + 7;
        const u8 *slash = findByte(cursor, (size_t)(urlEnd - cursor), '/');
        const u8 *authEnd = slash ? slash : urlEnd;

        if (authEnd == cursor) {
            httpAppendBytes(error, u8"URL has an empty host");

            return false;
        }

        stl::StringView authority(cursor, authEnd);
        stl::StringView basePath = slash ? stl::StringView(slash, urlEnd) : stl::StringView();

        for (size_t i = 0; i < authority.length(); ++i) {
            const u8 ch = authority[i];

            if (ch == '?' || ch == '#' || ch == '@' || ch == '[' || ch == ']') {
                httpAppendBytes(error, u8"unsupported URL authority");

                return false;
            }
        }

        stl::StringView hostPart = authority;
        stl::StringView portPart;
        const u8 *colon = findByte(authority.data(), authority.length(), ':');

        if (colon) {
            hostPart = stl::StringView(authority.data(), colon);

            if (findByte(colon + 1, (size_t)(authority.end() - (colon + 1)), ':')) {
                httpAppendBytes(error, u8"invalid URL port");

                return false;
            }

            portPart = stl::StringView(colon + 1, authority.end());
        }

        if (hostPart.empty()) {
            httpAppendBytes(error, u8"URL has an empty host");

            return false;
        }

        char host[256];

        if (hostPart.length() >= sizeof(host)) {
            httpAppendBytes(error, u8"URL host is too long");

            return false;
        }

        for (size_t i = 0; i < hostPart.length(); ++i) {
            host[i] = (char)hostPart[i];
        }

        host[hostPart.length()] = '\0';

        u32 port = 80;

        if (colon) {
            u64 parsed = 0;

            if (!parseDec(portPart, parsed) || parsed == 0 || parsed > 65535) {
                httpAppendBytes(error, u8"invalid URL port");

                return false;
            }

            port = (u32)parsed;
        }

        while (!basePath.empty() && basePath.back() == '/') {
            basePath = basePath.prefix(basePath.length() - 1);
        }

        stl::Buffer fullPath;
        httpAppendBytes(fullPath, basePath);

        if (!path.empty()) {
            if (path[0] == '/') {
                httpAppendBytes(fullPath, path);
            } else {
                if (fullPath.empty() || *(const u8 *)fullPath.current() != '/') {
                    httpAppendByte(fullPath, '/');
                }

                httpAppendBytes(fullPath, path);
            }
        }

        if (fullPath.empty()) {
            httpAppendByte(fullPath, '/');
        }

        char portText[16];
        writeDec(portText, port);

        stl::stdWsaInit();

        addrinfo hints = {};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;

        addrinfo *resolved = nullptr;

        if (::getaddrinfo(host, portText, &hints, &resolved) != 0 || !resolved) {
            httpAppendBytes(error, u8"cannot resolve host");

            if (resolved) {
                ::freeaddrinfo(resolved);
            }

            return false;
        }

        impl_->addrs.clear();
        impl_->addrLens.clear();

        for (addrinfo *item = resolved; item != nullptr; item = item->ai_next) {
            if (item->ai_addr == nullptr ||
                item->ai_addrlen > sizeof(sockaddr_storage)) {
                continue;
            }

            sockaddr_storage storage = {};
            ::memcpy(&storage, item->ai_addr, item->ai_addrlen);
            impl_->addrs.pushBack(storage);
            impl_->addrLens.pushBack((u32)item->ai_addrlen);
        }

        ::freeaddrinfo(resolved);

        if (impl_->addrs.empty()) {
            httpAppendBytes(error, u8"URL host is too long");

            return false;
        }

        httpAppendBytes(impl_->request, method);
        httpAppendByte(impl_->request, ' ');
        httpAppendBytes(impl_->request, stl::StringView((const u8 *)fullPath.data(), fullPath.used()));
        httpAppendBytes(impl_->request, u8" HTTP/1.1\r\nHost: ");
        httpAppendBytes(impl_->request, stl::StringView((const u8 *)host, hostPart.length()));

        if (port != 80) {
            httpAppendByte(impl_->request, ':');
            appendDec(impl_->request, port);
        }

        httpAppendBytes(impl_->request, u8"\r\nConnection: close\r\nContent-Length: ");
        appendDec(impl_->request, body.length());

        if (!body.empty()) {
            httpAppendBytes(impl_->request, u8"\r\nContent-Type: application/json");
        }

        const stl::StringView fullPathView((const u8 *)fullPath.data(), fullPath.used());

        if (fullPathView.endsWith(stl::StringView(u8"chat/completions"))) {
            httpAppendBytes(impl_->request, u8"\r\nAccept: text/event-stream");
        } else {
            httpAppendBytes(impl_->request, u8"\r\nAccept: application/json");
        }

        httpAppendBytes(impl_->request, u8"\r\n\r\n");
        httpAppendBytes(impl_->request, body);

        impl_->fd = stl::stdSocket(impl_->addrs[0].ss_family, SOCK_STREAM, 0);

        if (impl_->fd < 0) {
            httpAppendBytes(error, u8"cannot create a socket");

            return false;
        }

        stl::stdSetNonBlocking(impl_->fd);

        impl_->active_ = true;

        // The fiber allocates its own stack on the heap, and it is freed when the
        // request finishes: a long chat must not grow the app's pool by a stack
        // per message.
        impl_->running = true;
        exec_->spawnRun(stl::SpawnParams().setStackSize(256u << 10).setRunablePtr(impl_));

        return true;
    }

    bool HttpRequest::active() const noexcept {
        return current_ != nullptr && current_->active_;
    }

    u32 HttpRequest::status() const noexcept {
        return current_ != nullptr ? current_->status_ : 0;
    }

    size_t HttpRequest::bodyBytes() const noexcept {
        return current_ != nullptr ? current_->bodyBytes_ : 0;
    }

    void HttpRequest::cancel() noexcept {
        Impl *impl_ = current_;

        if (impl_ == nullptr) {
            return;
        }

        impl_->cancelled_ = true;
        impl_->sink_ = nullptr;

        if (impl_->active_) {
            impl_->active_ = false;

            if (impl_->fd >= 0) {
                stl::stdShutdown(impl_->fd, 2);
            }
        }
    }
}
