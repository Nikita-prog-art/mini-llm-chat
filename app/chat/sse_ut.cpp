#include "sse.h"

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/tst/ut.h>
#include <std/sys/types.h>

using namespace stl;
using namespace chat;

namespace {
    struct Collector: public SseSink {
        Buffer log;
        u32 count = 0;

        void onSseData(StringView data) override {
            if (count) {
                log.append(u8"|", 1);
            }

            ++count;
            log.append(data.data(), data.length());
        }

        StringView view() const {
            return StringView(log);
        }
    };
}

STD_TEST_SUITE(Sse) {
    STD_TEST(OneEventPerBlankLine) {
        Collector sink;
        SseDecoder decoder;

        decoder.feed(u8"data: hello\n\n", sink);

        STD_INSIST(sink.count == 1);
        STD_INSIST(sink.view() == u8"hello");
    }

    STD_TEST(SplitAtEveryByteBoundary) {
        Collector sink;
        SseDecoder decoder;
        const StringView input = u8"data: hel";
        const StringView middle = u8"lo\ndata: wor";
        const StringView tail = u8"ld\n\n";

        for (u8 ch : input) {
            decoder.feed(StringView(&ch, 1), sink);
        }

        for (u8 ch : middle) {
            decoder.feed(StringView(&ch, 1), sink);
        }

        for (u8 ch : tail) {
            decoder.feed(StringView(&ch, 1), sink);
        }

        STD_INSIST(sink.count == 1);
        STD_INSIST(sink.view() == u8"hello\nworld");
    }

    STD_TEST(MultipleDataLinesAreJoined) {
        Collector sink;
        SseDecoder decoder;

        decoder.feed(u8"data: a\ndata: b\n\n", sink);

        STD_INSIST(sink.count == 1);
        STD_INSIST(sink.view() == u8"a\nb");
    }

    STD_TEST(CrLfLineEndings) {
        Collector sink;
        SseDecoder decoder;

        decoder.feed(u8"data: one\r\n\r\ndata: two\r\n\r\n", sink);

        STD_INSIST(sink.count == 2);
        STD_INSIST(sink.view() == u8"one|two");
    }

    STD_TEST(CrLfSplitAcrossChunks) {
        Collector sink;
        SseDecoder decoder;

        decoder.feed(u8"data: hi\r", sink);
        decoder.feed(u8"\n\r", sink);
        decoder.feed(u8"\n", sink);

        STD_INSIST(sink.count == 1);
        STD_INSIST(sink.view() == u8"hi");
    }

    STD_TEST(CommentsAndOtherFieldsAreIgnored) {
        Collector sink;
        SseDecoder decoder;

        decoder.feed(u8": keepalive\nevent: message\nid: 7\nretry: 100\ndata: payload\n\n", sink);

        STD_INSIST(sink.count == 1);
        STD_INSIST(sink.view() == u8"payload");
    }

    STD_TEST(MultipleEventsAndDone) {
        Collector sink;
        SseDecoder decoder;

        decoder.feed(u8"data: a\n\ndata: b\n\ndata: [DONE]\n\n", sink);

        STD_INSIST(sink.count == 3);
        STD_INSIST(sink.view() == u8"a|b|[DONE]");
    }

    STD_TEST(EmptyDataLineIsDelivered) {
        Collector sink;
        SseDecoder decoder;

        decoder.feed(u8"data:\n\n", sink);

        STD_INSIST(sink.count == 1);
        STD_INSIST(sink.view().empty());
    }

    STD_TEST(OneSpaceAfterColonIsStripped) {
        Collector sink;
        SseDecoder decoder;

        decoder.feed(u8"data:  x\n\n", sink);

        STD_INSIST(sink.count == 1);
        STD_INSIST(sink.view() == u8" x");
    }

    STD_TEST(FieldWithoutColon) {
        Collector sink;
        SseDecoder decoder;

        decoder.feed(u8"data\n\n", sink);

        STD_INSIST(sink.count == 1);
        STD_INSIST(sink.view().empty());
    }

    STD_TEST(FinishFlushesTrailingEvent) {
        Collector sink;
        SseDecoder decoder;

        decoder.feed(u8"data: tail", sink);

        STD_INSIST(sink.count == 0);

        decoder.finish(sink);

        STD_INSIST(sink.count == 1);
        STD_INSIST(sink.view() == u8"tail");

        decoder.finish(sink);

        STD_INSIST(sink.count == 1);
    }

    STD_TEST(FinishFlushesMultiLineTrailingEvent) {
        Collector sink;
        SseDecoder decoder;

        decoder.feed(u8"data: a\ndata: b", sink);
        decoder.finish(sink);

        STD_INSIST(sink.count == 1);
        STD_INSIST(sink.view() == u8"a\nb");
    }

    STD_TEST(ResetDropsPartialState) {
        Collector sink;
        SseDecoder decoder;

        decoder.feed(u8"data: old\npartial", sink);
        decoder.reset();
        decoder.feed(u8"data: new\n\n", sink);

        STD_INSIST(sink.count == 1);
        STD_INSIST(sink.view() == u8"new");
    }

    STD_TEST(BlankLinesWithoutDataAreNotEvents) {
        Collector sink;
        SseDecoder decoder;

        decoder.feed(u8"\n\n\n", sink);

        STD_INSIST(sink.count == 0);
    }
}
