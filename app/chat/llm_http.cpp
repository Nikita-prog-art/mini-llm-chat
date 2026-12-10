#include "llm_http.h"

#include <std/sys/crt.h>
#include <std/sys/plat.h>

#include <string.h>

namespace chat {
    namespace {
        constexpr size_t maxHeadBytes = 65536;
        constexpr size_t maxChunkLineBytes = 65536;
        // No human waits two minutes for a proxy that is not there.
        constexpr u64 connectTimeoutUs = 10000000;

        void httpAppendBytes(stl::Buffer& out, stl::StringView text) {
            out.append(text.data(), text.length());
        }

        void httpAppendByte(stl::Buffer& out, u8 ch) {
            out.append(&ch, 1);
        }

        void appendDec(stl::Buffer& out, u64 value) {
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

        char* writeDec(char* out, u32 value) {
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

        bool parseDec(stl::StringView text, u64& out) noexcept {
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

        bool nextLine(stl::StringView& rest, stl::StringView& line) noexcept {
            if (rest.empty()) {
                return false;
            }

            const u8* nl = rest.memChr('\n');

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

        const u8* findByte(const u8* data, size_t len, u8 ch) noexcept {
            for (size_t i = 0; i < len; ++i) {
                if (data[i] == ch) {
                    return data + i;
                }
            }

            return nullptr;
        }

        bool findHeadEnd(const stl::Buffer& inbox, size_t& end, size_t& sepLen) noexcept {
            static const u8 crlf[] = u8"\r\n\r\n";
            static const u8 lf[] = u8"\n\n";

            if (auto at = stl::stdMemMem(inbox.data(), inbox.used(), crlf, sizeof(crlf) - 1)) {
                end = (size_t)((const u8*)at - (const u8*)inbox.data());
                sepLen = sizeof(crlf) - 1;

                return true;
            }

            if (auto at = stl::stdMemMem(inbox.data(), inbox.used(), lf, sizeof(lf) - 1)) {
                end = (size_t)((const u8*)at - (const u8*)inbox.data());
                sepLen = sizeof(lf) - 1;

                return true;
            }

            return false;
        }

        bool parseChunkSize(stl::StringView line, u64& out) noexcept {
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
    }

    HttpClient::HttpClient() noexcept {
    }

    HttpClient::~HttpClient() {
        closeFd();
    }

    void HttpClient::closeFd() noexcept {
        if (fd_ >= 0) {
            stl::stdClose(fd_);
            fd_ = -1;
        }
    }

    void HttpClient::cancel() noexcept {
        closeFd();
        state_ = State::Idle;
    }

    bool HttpClient::active() const noexcept {
        return state_ == State::Connecting || state_ == State::Sending || state_ == State::Receiving;
    }

    HttpClient::State HttpClient::state() const noexcept {
        return state_;
    }

    u32 HttpClient::status() const noexcept {
        return status_;
    }

    size_t HttpClient::bodyBytes() const noexcept {
        return bodyBytes_;
    }

    bool HttpClient::start(stl::StringView method, stl::StringView baseUrl, stl::StringView path, stl::StringView body, stl::Buffer& error) {
        cancel();
        error.reset();
        status_ = 0;
        bodyBytes_ = 0;
        request_.reset();
        sendOffset_ = 0;
        inbox_.reset();
        errorText_.reset();
        headerDone_ = false;
        doneNotified_ = false;
        framing_ = BodyFraming::None;
        chunk_ = ChunkState::Size;
        remaining_ = 0;

        if (!baseUrl.startsWith(stl::StringView(u8"http://"))) {
            httpAppendBytes(error, u8"only http:// URLs are supported");

            return false;
        }

        const u8* urlBegin = baseUrl.data();
        const u8* urlEnd = urlBegin + baseUrl.length();
        const u8* cursor = urlBegin + 7;
        const u8* slash = findByte(cursor, (size_t)(urlEnd - cursor), '/');
        const u8* authEnd = slash ? slash : urlEnd;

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
        const u8* colon = findByte(authority.data(), authority.length(), ':');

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
                if (fullPath.empty() || *(const u8*)fullPath.current() != '/') {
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

        addrinfo* resolved = nullptr;

        if (::getaddrinfo(host, portText, &hints, &resolved) != 0 || !resolved) {
            httpAppendBytes(error, u8"cannot resolve host");

            if (resolved) {
                ::freeaddrinfo(resolved);
            }

            return false;
        }

        bool connected = false;
        int lastErr = 0;

        for (addrinfo* ai = resolved; ai; ai = ai->ai_next) {
            const int fd = stl::stdSocket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);

            if (fd < 0) {
                lastErr = errno;

                continue;
            }

            if (stl::stdConnect(fd, ai->ai_addr, ai->ai_addrlen) == 0) {
                fd_ = fd;
                state_ = State::Sending;
                connected = true;

                break;
            }

            const int err = errno;

            if (err == EINPROGRESS || err == EWOULDBLOCK || err == EINTR) {
                fd_ = fd;
                state_ = State::Connecting;
                connectStartedUs_ = stl::monotonicNowUs();
                connected = true;

                break;
            }

            lastErr = err;
            stl::stdClose(fd);
        }

        ::freeaddrinfo(resolved);

        if (!connected) {
            errorText_.reset();
            httpAppendBytes(errorText_, u8"cannot connect to host");

            if (lastErr) {
                httpAppendBytes(errorText_, u8" (errno ");
                appendDec(errorText_, (u64)lastErr);
                httpAppendByte(errorText_, ')');
            }

            httpAppendBytes(error, stl::StringView(errorText_));

            return false;
        }

        request_.reset();
        httpAppendBytes(request_, method);
        httpAppendByte(request_, ' ');
        httpAppendBytes(request_, stl::StringView((const u8*)fullPath.data(), fullPath.used()));
        httpAppendBytes(request_, u8" HTTP/1.1\r\nHost: ");
        httpAppendBytes(request_, stl::StringView((const u8*)host, hostPart.length()));

        if (port != 80) {
            httpAppendByte(request_, ':');
            appendDec(request_, port);
        }

        httpAppendBytes(request_, u8"\r\nConnection: close\r\nContent-Length: ");
        appendDec(request_, body.length());

        if (!body.empty()) {
            httpAppendBytes(request_, u8"\r\nContent-Type: application/json");
        }

        const stl::StringView fullPathView((const u8*)fullPath.data(), fullPath.used());

        if (fullPathView.endsWith(stl::StringView(u8"chat/completions"))) {
            httpAppendBytes(request_, u8"\r\nAccept: text/event-stream");
        } else {
            httpAppendBytes(request_, u8"\r\nAccept: application/json");
        }

        httpAppendBytes(request_, u8"\r\n\r\n");
        httpAppendBytes(request_, body);

        return true;
    }

    void HttpClient::consume(size_t len) noexcept {
        const size_t used = inbox_.used();

        if (len >= used) {
            inbox_.reset();

            return;
        }

        if (len > 0) {
            ::memmove(inbox_.mutData(), (const u8*)inbox_.data() + len, used - len);
        }

        inbox_.seekAbsolute(used - len);
    }

    bool HttpClient::parseHead(stl::StringView block) noexcept {
        status_ = 0;
        framing_ = BodyFraming::None;
        chunk_ = ChunkState::Size;
        remaining_ = 0;

        stl::StringView rest = block;
        stl::StringView statusLine;

        if (!nextLine(rest, statusLine)) {
            return false;
        }

        if (!statusLine.startsWith(stl::StringView(u8"HTTP/"))) {
            return false;
        }

        const u8* space = statusLine.memChr(' ');

        if (!space) {
            return false;
        }

        stl::StringView code(space + 1, statusLine.end());
        const u8* digits = code.data();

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
            framing_ = BodyFraming::None;
        } else if (chunked) {
            framing_ = BodyFraming::Chunked;
            chunk_ = ChunkState::Size;
        } else if (hasLength) {
            framing_ = BodyFraming::ContentLength;
            remaining_ = length;
        } else {
            framing_ = BodyFraming::UntilClose;
        }

        return true;
    }

    bool HttpClient::bodyComplete() const noexcept {
        switch (framing_) {
            case BodyFraming::None:
                return true;

            case BodyFraming::ContentLength:
                return remaining_ == 0;

            case BodyFraming::Chunked:
                return chunk_ == ChunkState::Done;

            case BodyFraming::UntilClose:
                return false;
        }

        return false;
    }

    void HttpClient::complete(HttpSink& sink) {
        if (doneNotified_) {
            return;
        }

        closeFd();
        state_ = State::Done;
        doneNotified_ = true;
        sink.onHttpDone(status_, stl::StringView());
    }

    void HttpClient::fail(HttpSink& sink, stl::StringView message) {
        if (doneNotified_) {
            return;
        }

        closeFd();
        state_ = State::Failed;
        doneNotified_ = true;
        sink.onHttpDone(status_, message);
    }

    void HttpClient::failErrno(HttpSink& sink, stl::StringView what, int err) {
        errorText_.reset();
        httpAppendBytes(errorText_, what);
        httpAppendBytes(errorText_, u8" (errno ");
        appendDec(errorText_, (u64)(err < 0 ? -err : err));
        httpAppendByte(errorText_, ')');
        fail(sink, stl::StringView(errorText_));
    }

    bool HttpClient::chunkStep(HttpSink& sink, bool& progress) {
        progress = false;

        while (state_ == State::Receiving) {
            switch (chunk_) {
                case ChunkState::Size: {
                    const u8* data = (const u8*)inbox_.data();
                    const size_t used = inbox_.used();
                    const u8* nl = findByte(data, used, '\n');

                    if (!nl) {
                        if (used > maxChunkLineBytes) {
                            fail(sink, u8"malformed chunked body");

                            return false;
                        }

                        return true;
                    }

                    stl::StringView line(data, (size_t)(nl - data));

                    if (!line.empty() && line.back() == '\r') {
                        line = line.prefix(line.length() - 1);
                    }

                    u64 size = 0;

                    if (!parseChunkSize(line, size)) {
                        fail(sink, u8"malformed chunk size");

                        return false;
                    }

                    consume((size_t)(nl - data) + 1);
                    progress = true;

                    if (size == 0) {
                        chunk_ = ChunkState::Trailers;
                    } else {
                        remaining_ = size;
                        chunk_ = ChunkState::Data;
                    }

                    continue;
                }

                case ChunkState::Data: {
                    if (remaining_ == 0) {
                        chunk_ = ChunkState::DataCrlf;

                        continue;
                    }

                    const size_t used = inbox_.used();

                    if (used == 0) {
                        return true;
                    }

                    const size_t take = used < (size_t)remaining_ ? used : (size_t)remaining_;

                    sink.onHttpBody(stl::StringView((const u8*)inbox_.data(), take));
                    bodyBytes_ += take;
                    consume(take);
                    remaining_ -= take;
                    progress = true;

                    if (state_ != State::Receiving) {
                        return false;
                    }

                    if (remaining_ == 0) {
                        chunk_ = ChunkState::DataCrlf;
                    }

                    continue;
                }

                case ChunkState::DataCrlf: {
                    const u8* data = (const u8*)inbox_.data();
                    const size_t used = inbox_.used();
                    const u8* nl = findByte(data, used, '\n');

                    if (!nl) {
                        if (used > 16) {
                            fail(sink, u8"malformed chunked body");

                            return false;
                        }

                        return true;
                    }

                    stl::StringView line(data, (size_t)(nl - data));

                    if (!line.empty() && line.back() == '\r') {
                        line = line.prefix(line.length() - 1);
                    }

                    if (!line.empty()) {
                        fail(sink, u8"malformed chunk terminator");

                        return false;
                    }

                    consume((size_t)(nl - data) + 1);
                    chunk_ = ChunkState::Size;
                    progress = true;

                    continue;
                }

                case ChunkState::Trailers: {
                    const u8* data = (const u8*)inbox_.data();
                    const size_t used = inbox_.used();
                    const u8* nl = findByte(data, used, '\n');

                    if (!nl) {
                        if (used > maxChunkLineBytes) {
                            fail(sink, u8"malformed chunked trailers");

                            return false;
                        }

                        return true;
                    }

                    stl::StringView line(data, (size_t)(nl - data));

                    if (!line.empty() && line.back() == '\r') {
                        line = line.prefix(line.length() - 1);
                    }

                    consume((size_t)(nl - data) + 1);
                    progress = true;

                    if (line.empty()) {
                        chunk_ = ChunkState::Done;

                        return true;
                    }

                    continue;
                }

                case ChunkState::Done:
                    return true;
            }

            return true;
        }

        return false;
    }

    bool HttpClient::processInbox(HttpSink& sink) {
        while (state_ == State::Receiving) {
            if (!headerDone_) {
                size_t end = 0;
                size_t sepLen = 0;

                if (!findHeadEnd(inbox_, end, sepLen)) {
                    if (inbox_.used() > maxHeadBytes) {
                        fail(sink, u8"response headers too large");

                        return false;
                    }

                    return true;
                }

                const stl::StringView block((const u8*)inbox_.data(), end);
                const bool headOk = parseHead(block);

                consume(end + sepLen);

                if (!headOk) {
                    fail(sink, u8"malformed HTTP response");

                    return false;
                }

                headerDone_ = true;

                if (status_ >= 100 && status_ < 200) {
                    headerDone_ = false;

                    continue;
                }

                if (bodyComplete()) {
                    complete(sink);

                    return false;
                }

                continue;
            }

            if (framing_ == BodyFraming::ContentLength) {
                const size_t used = inbox_.used();
                const size_t take = used < (size_t)remaining_ ? used : (size_t)remaining_;

                if (take) {
                    sink.onHttpBody(stl::StringView((const u8*)inbox_.data(), take));
                    bodyBytes_ += take;
                    consume(take);
                    remaining_ -= take;

                    if (state_ != State::Receiving) {
                        return false;
                    }
                }

                if (remaining_ == 0) {
                    complete(sink);

                    return false;
                }

                if (take == 0) {
                    return true;
                }

                continue;
            }

            if (framing_ == BodyFraming::Chunked) {
                bool progress = false;

                if (!chunkStep(sink, progress)) {
                    return false;
                }

                if (chunk_ == ChunkState::Done) {
                    complete(sink);

                    return false;
                }

                if (!progress) {
                    return true;
                }

                continue;
            }

            if (framing_ == BodyFraming::UntilClose) {
                const size_t used = inbox_.used();

                if (used == 0) {
                    return true;
                }

                sink.onHttpBody(stl::StringView((const u8*)inbox_.data(), used));
                bodyBytes_ += used;
                consume(used);

                if (state_ != State::Receiving) {
                    return false;
                }

                return true;
            }

            complete(sink);

            return false;
        }

        return false;
    }

    bool HttpClient::handleEof(HttpSink& sink) {
        if (!headerDone_) {
            fail(sink, u8"connection closed before response headers");

            return false;
        }

        if (framing_ == BodyFraming::UntilClose || bodyComplete()) {
            complete(sink);

            return false;
        }

        fail(sink, u8"connection closed before the response body was complete");

        return false;
    }

    void HttpClient::pump(HttpSink& sink) {
        while (state_ == State::Connecting || state_ == State::Sending || state_ == State::Receiving) {
            if (state_ == State::Connecting) {
                if (stl::monotonicNowUs() - connectStartedUs_ >= connectTimeoutUs) {
                    fail(sink, u8"connect timed out");

                    return;
                }

                stl::StdPollFD pfd{fd_, stl::stdPollOut, 0};
                const int ready = stl::stdPoll(&pfd, 1, 0);

                if (ready == 0) {
                    return;
                }

                if (ready < 0) {
                    if (errno == EINTR) {
                        return;
                    }

                    failErrno(sink, u8"connect poll failed", errno);

                    return;
                }

                int soError = 0;
                socklen_t soLen = sizeof(soError);

                if (stl::stdGetSockOpt(fd_, SOL_SOCKET, SO_ERROR, &soError, &soLen) < 0) {
                    failErrno(sink, u8"connect check failed", errno);

                    return;
                }

                if (soError != 0) {
                    failErrno(sink, u8"connection failed", soError);

                    return;
                }

                if (pfd.revents & (POLLERR | POLLNVAL | POLLHUP)) {
                    fail(sink, u8"connection closed during connect");

                    return;
                }

                state_ = State::Sending;

                continue;
            }

            if (state_ == State::Sending) {
                const size_t used = request_.used();

                if (sendOffset_ >= used) {
                    state_ = State::Receiving;

                    continue;
                }

                const ssize_t sent = stl::stdSend(fd_, (const u8*)request_.data() + sendOffset_, used - sendOffset_, MSG_NOSIGNAL);

                if (sent < 0) {
                    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                        return;
                    }

                    failErrno(sink, u8"send failed", errno);

                    return;
                }

                if (sent == 0) {
                    fail(sink, u8"connection closed while sending the request");

                    return;
                }

                sendOffset_ += (size_t)sent;

                continue;
            }

            const ssize_t got = stl::stdRecv(fd_, rx_, sizeof(rx_), 0);

            if (got < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    return;
                }

                if (errno == EINTR) {
                    continue;
                }

                failErrno(sink, u8"recv failed", errno);

                return;
            }

            if (got == 0) {
                handleEof(sink);

                return;
            }

            inbox_.append(rx_, (size_t)got);

            if (!processInbox(sink)) {
                return;
            }
        }
    }
}
