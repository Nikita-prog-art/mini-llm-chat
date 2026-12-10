#include "json.h"

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/tst/ut.h>
#include <std/sys/types.h>

using namespace stl;
using namespace chat;

namespace {
    bool same(StringView left, StringView right) {
        return left == right;
    }
}

STD_TEST_SUITE(Json) {
    STD_TEST(ParsesNestedStructures) {
        JsonDoc doc(u8"{\"a\":[1,2,{\"b\":true}],\"c\":{\"d\":null},\"e\":\"hi\"}");

        STD_INSIST(doc.ok());
        STD_INSIST(doc.errorOffset() == 0);

        auto root = doc.root();

        STD_INSIST(root != nullptr);
        STD_INSIST(root->type() == JsonType::Object);
        STD_INSIST(root->size() == 3);

        auto a = doc.get(u8"a");

        STD_INSIST(a && a->type() == JsonType::Array && a->size() == 3);
        STD_INSIST(a->at(0)->number() == 1);
        STD_INSIST(a->at(1)->number() == 2);
        STD_INSIST(a->at(2)->type() == JsonType::Object);
        STD_INSIST(a->at(2)->member(u8"b")->boolean() == true);
        STD_INSIST(a->at(3) == nullptr);

        auto d = doc.get(u8"c/d");

        STD_INSIST(d && d->type() == JsonType::Null);

        auto e = doc.get(u8"e");

        STD_INSIST(e && e->type() == JsonType::String);
        STD_INSIST(same(e->string(), u8"hi"));

        STD_INSIST(doc.get(u8"c/d/x") == nullptr);
        STD_INSIST(doc.get(u8"a/0/x") == nullptr);
        STD_INSIST(doc.get(u8"nope") == nullptr);
    }

    STD_TEST(MemberNamesAndValues) {
        JsonDoc doc(u8"{\"first\":1,\"second\":\"two\"}");

        STD_INSIST(doc.ok());

        auto root = doc.root();

        STD_INSIST(root->size() == 2);
        STD_INSIST(same(root->memberName(0), u8"first"));
        STD_INSIST(root->memberValue(0)->number() == 1);
        STD_INSIST(same(root->memberName(1), u8"second"));
        STD_INSIST(same(root->memberValue(1)->string(), u8"two"));
        STD_INSIST(root->memberName(2).empty());
        STD_INSIST(root->memberValue(2) == nullptr);
    }

    STD_TEST(StringEscapesAndUnicode) {
        JsonDoc doc(u8"{\"s\":\"a\\nb\\t\\\"q\\\\ \\/ \\u0041 \\u00e9 \\uD83D\\uDE00\"}");

        STD_INSIST(doc.ok());

        auto s = doc.get(u8"s");

        STD_INSIST(s && s->type() == JsonType::String);
        STD_INSIST(same(s->string(), u8"a\nb\t\"q\\ / A \u00E9 \U0001F600"));
    }

    STD_TEST(StringWithEscapedNul) {
        JsonDoc doc(u8"{\"s\":\"a\\u0000b\"}");

        STD_INSIST(doc.ok());
        STD_INSIST(doc.get(u8"s")->string().length() == 3);
        STD_INSIST(doc.get(u8"s")->string()[0] == (u8)'a');
        STD_INSIST(doc.get(u8"s")->string()[1] == (u8)0);
        STD_INSIST(doc.get(u8"s")->string()[2] == (u8)'b');
    }

    STD_TEST(Numbers) {
        JsonDoc doc(u8"[0,-1,3.5,1e3,-2.5E-2,1.0,123456789]");

        STD_INSIST(doc.ok());

        auto root = doc.root();

        STD_INSIST(root->size() == 7);
        STD_INSIST(root->at(0)->number() == 0);
        STD_INSIST(root->at(1)->number() == -1);
        STD_INSIST(root->at(2)->number() == 3.5);
        STD_INSIST(root->at(3)->number() == 1000);
        STD_INSIST(root->at(4)->number() == -0.025);
        STD_INSIST(root->at(5)->number() == 1);
        STD_INSIST(root->at(6)->number() == 123456789);
        STD_INSIST(root->at(0)->type() == JsonType::Number);
        STD_INSIST(root->at(0)->boolean() == false);
    }

    STD_TEST(NullAndBool) {
        JsonDoc doc(u8"{\"n\":null,\"t\":true,\"f\":false}");

        STD_INSIST(doc.ok());
        STD_INSIST(doc.get(u8"n")->type() == JsonType::Null);
        STD_INSIST(doc.get(u8"t")->type() == JsonType::Bool);
        STD_INSIST(doc.get(u8"t")->boolean() == true);
        STD_INSIST(doc.get(u8"f")->boolean() == false);
        STD_INSIST(doc.get(u8"n")->string().empty());
        STD_INSIST(doc.get(u8"t")->number() == 0);
    }

    STD_TEST(EmptyAndWhitespace) {
        JsonDoc empty;

        STD_INSIST(empty.ok());
        STD_INSIST(empty.root() == nullptr);
        STD_INSIST(empty.get(u8"") == nullptr);

        JsonDoc nothing(u8"");

        STD_INSIST(!nothing.ok());

        JsonDoc spaces(u8"  \n\t\r ");

        STD_INSIST(!spaces.ok());

        JsonDoc nullDoc(u8"null");

        STD_INSIST(nullDoc.ok());
        STD_INSIST(nullDoc.root()->type() == JsonType::Null);

        JsonDoc padded(u8" \n[1] \t");

        STD_INSIST(padded.ok());
        STD_INSIST(padded.root()->at(0)->number() == 1);
    }

    STD_TEST(MalformedOffsets) {
        {
            JsonDoc doc(u8"{\"a\":}");

            STD_INSIST(!doc.ok());
            STD_INSIST(doc.errorOffset() == 5);
            STD_INSIST(doc.root() == nullptr);
        }

        {
            JsonDoc doc(u8"{\"a\" 1}");

            STD_INSIST(!doc.ok());
            STD_INSIST(doc.errorOffset() == 5);
        }

        {
            JsonDoc doc(u8"[1,]");

            STD_INSIST(!doc.ok());
            STD_INSIST(doc.errorOffset() == 3);
        }

        {
            JsonDoc doc(u8"{\"a\":1,}");

            STD_INSIST(!doc.ok());
            STD_INSIST(doc.errorOffset() == 7);
        }

        {
            JsonDoc doc(u8"true false");

            STD_INSIST(!doc.ok());
            STD_INSIST(doc.errorOffset() == 5);
        }

        {
            JsonDoc doc(u8"\"abc");

            STD_INSIST(!doc.ok());
            STD_INSIST(doc.errorOffset() == 4);
        }

        {
            JsonDoc doc(u8"01");

            STD_INSIST(!doc.ok());
            STD_INSIST(doc.errorOffset() == 1);
        }

        {
            JsonDoc doc(u8"tru");

            STD_INSIST(!doc.ok());
            STD_INSIST(doc.errorOffset() == 3);
        }

        {
            JsonDoc doc(u8"{\"a\":\"x\\qy\"}");

            STD_INSIST(!doc.ok());
            STD_INSIST(doc.errorOffset() == 8);
        }

        {
            JsonDoc doc(u8"{\"a\":\"\\uD83Dx\"}");

            STD_INSIST(!doc.ok());
        }
    }

    STD_TEST(DepthLimit) {
        {
            Buffer text;

            for (u32 i = 0; i < 64; ++i) {
                text.append(u8"[", 1);
            }

            text.append(u8"0", 1);

            for (u32 i = 0; i < 64; ++i) {
                text.append(u8"]", 1);
            }

            JsonDoc doc{StringView(text)};

            STD_INSIST(doc.ok());

            auto cur = doc.root();

            for (u32 i = 0; i < 64; ++i) {
                STD_INSIST(cur && cur->type() == JsonType::Array);
                cur = cur->at(0);
            }

            STD_INSIST(cur && cur->number() == 0);
        }

        {
            Buffer text;

            for (u32 i = 0; i < 65; ++i) {
                text.append(u8"[", 1);
            }

            text.append(u8"0", 1);

            for (u32 i = 0; i < 65; ++i) {
                text.append(u8"]", 1);
            }

            JsonDoc doc{StringView(text)};

            STD_INSIST(!doc.ok());
            STD_INSIST(doc.errorOffset() == 64);
        }
    }

    STD_TEST(EscapingRoundTrip) {
        const StringView original = u8"a\"b\\c\n\t\x01 \xC3\xA9";

        Buffer escaped;

        jsonAppendString(escaped, original);

        STD_INSIST(!escaped.empty());
        STD_INSIST(((const u8*)escaped.data())[0] == (u8)'"');
        STD_INSIST(((const u8*)escaped.data())[escaped.used() - 1] == (u8)'"');

        StringView escapedView(escaped);

        STD_INSIST(escapedView.search(u8"\\u0001") != nullptr);
        STD_INSIST(escapedView.search(u8"\\n") != nullptr);
        STD_INSIST(escapedView.search(u8"\\t") != nullptr);
        STD_INSIST(escapedView.search(u8"\\\"") != nullptr);
        STD_INSIST(escapedView.search(u8"\\\\") != nullptr);
        STD_INSIST(escapedView.search(u8"\xC3\xA9") != nullptr);

        Buffer wrapped;

        wrapped.append(u8"{\"v\":", 5);
        wrapped.append(escaped.data(), escaped.used());
        wrapped.append(u8"}", 1);

        JsonDoc doc{StringView(wrapped)};

        STD_INSIST(doc.ok());
        STD_INSIST(same(doc.get(u8"v")->string(), original));
    }

    STD_TEST(InvalidUtf8BecomesReplacement) {
        Buffer escaped;

        jsonAppendString(
            escaped,
            u8"ok\xFF"
            u8"bad"
        );

        Buffer wrapped;

        wrapped.append(u8"{\"v\":", 5);
        wrapped.append(escaped.data(), escaped.used());
        wrapped.append(u8"}", 1);

        JsonDoc doc{StringView(wrapped)};

        STD_INSIST(doc.ok());
        STD_INSIST(same(
            doc.get(u8"v")->string(),
            u8"ok\xEF\xBF\xBD"
            u8"bad"
        ));
    }

    STD_TEST(ControlByteEscapes) {
        Buffer escaped;

        jsonAppendString(escaped, u8"\x1F");

        STD_INSIST(same(StringView(escaped), u8"\"\\u001F\""));
    }
}
