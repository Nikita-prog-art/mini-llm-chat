#include "sse.h"

namespace chat {
    SseDecoder::SseDecoder() noexcept {
    }

    void SseDecoder::reset() noexcept {
        line_.reset();
        data_.reset();
        hasData_ = false;
    }

    void SseDecoder::feed(stl::StringView bytes, SseSink& sink) {
        const u8* p = bytes.data();
        const u8* end = p + bytes.length();

        while (p < end) {
            const u8* nl = stl::StringView(p, (size_t)(end - p)).memChr('\n');

            if (!nl) {
                line_.append(p, (size_t)(end - p));

                return;
            }

            line_.append(p, (size_t)(nl - p));
            processLine(sink);
            p = nl + 1;
        }
    }

    void SseDecoder::finish(SseSink& sink) {
        if (line_.used()) {
            processLine(sink);
        }

        dispatch(sink);
        line_.reset();
    }

    void SseDecoder::processLine(SseSink& sink) {
        stl::StringView line(line_);

        if (!line.empty() && line.back() == '\r') {
            line = line.prefix(line.length() - 1);
        }

        if (line.empty()) {
            dispatch(sink);
            line_.reset();

            return;
        }

        if (line[0] == ':') {
            line_.reset();

            return;
        }

        stl::StringView field;
        stl::StringView value;

        if (!line.split(':', field, value)) {
            field = line;
            value = stl::StringView();
        }

        if (!value.empty() && value[0] == ' ') {
            value = value.suffix(value.length() - 1);
        }

        if (field == stl::StringView(u8"data")) {
            if (hasData_) {
                data_.append(u8"\n", 1);
            }

            data_.append(value.data(), value.length());
            hasData_ = true;
        }

        line_.reset();
    }

    void SseDecoder::dispatch(SseSink& sink) {
        if (!hasData_) {
            return;
        }

        const size_t len = data_.used();

        sink.onSseData(stl::StringView((const u8*)data_.data(), len));

        data_.reset();
        hasData_ = false;
    }
}
