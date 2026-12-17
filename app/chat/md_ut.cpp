#include <app/chat/md.h>

#include <mol/bricks/theme.h>

#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
chatmd::Colors testColors() {
  chatmd::Colors c{};

  c.text = cx::rgb(240, 240, 240);
  c.muted = cx::rgb(160, 160, 160);
  c.link = cx::rgb(1, 2, 3);
  c.codeBackground = cx::rgb(40, 40, 40);
  c.codeText = cx::rgb(200, 200, 200);
  c.rule = cx::rgb(70, 70, 70);
  c.heading = cx::rgb(255, 255, 255);
  c.quoteBar = cx::rgb(90, 90, 90);
  c.quoteText = cx::rgb(180, 180, 180);
  c.inlineCodeBackground = cx::rgb(50, 50, 50);
  c.inlineCodeText = cx::rgb(210, 210, 210);

  return c;
}

bool sameColor(cx::Color a, cx::Color b) {
  return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

const chatmd::Prim *findText(const chatmd::Layout &layout, StringView text) {
  for (size_t i = 0; i < layout.prims.length(); ++i) {
    const chatmd::Prim &prim = layout.prims[i];

    if (prim.kind == chatmd::Prim::Kind::Text && prim.text == text) {
      return &prim;
    }
  }

  return nullptr;
}

size_t countKind(const chatmd::Layout &layout, chatmd::Prim::Kind kind) {
  size_t count = 0;

  for (size_t i = 0; i < layout.prims.length(); ++i) {
    if (layout.prims[i].kind == kind) {
      ++count;
    }
  }

  return count;
}

size_t countBlock(const chatmd::Document &doc, chatmd::BlockKind kind) {
  size_t count = 0;

  for (size_t i = 0; i < doc.blocks.length(); ++i) {
    if (doc.blocks[i].kind == kind) {
      ++count;
    }
  }

  return count;
}
} // namespace

STD_TEST_SUITE(ChatMarkdown) {
  STD_TEST(InlineStylesBecomeStyledPrims) {
    cx::setBricksTextBackend(nullptr);

    chatmd::Document doc;
    chatmd::parse(
        StringView(u8"plain **bold** *italic* `code` [link](https://example.com)"),
        doc);

    const chatmd::Span *bold = nullptr;
    const chatmd::Span *italic = nullptr;
    const chatmd::Span *code = nullptr;
    const chatmd::Span *link = nullptr;

    for (size_t i = 0; i < doc.spans.length(); ++i) {
      const chatmd::Span &span = doc.spans[i];

      if (span.text == StringView(u8"bold")) {
        bold = &span;
      } else if (span.text == StringView(u8"italic")) {
        italic = &span;
      } else if (span.text == StringView(u8"code")) {
        code = &span;
      } else if (span.text == StringView(u8"link")) {
        link = &span;
      }
    }

    STD_INSIST(bold != nullptr && bold->bold);
    STD_INSIST(italic != nullptr && italic->italic);
    STD_INSIST(code != nullptr && code->kind == chatmd::SpanKind::Code);
    STD_INSIST(link != nullptr && link->link);
    STD_INSIST(link->url == StringView("https://example.com"));

    const chatmd::Colors colors = testColors();
    chatmd::Layout layout;

    chatmd::layout(doc, 600.0f, colors, layout);

    const chatmd::Prim *boldPrim = findText(layout, StringView(u8"bold"));
    const chatmd::Prim *italicPrim = findText(layout, StringView(u8"italic"));
    const chatmd::Prim *codePrim = findText(layout, StringView(u8"code"));
    const chatmd::Prim *linkPrim = findText(layout, StringView(u8"link"));

    STD_INSIST(boldPrim != nullptr && boldPrim->style.weight == 700.0f);
    STD_INSIST(italicPrim != nullptr && italicPrim->style.italic);
    STD_INSIST(codePrim != nullptr &&
               codePrim->style.family == cx::FontFamily::Mono);
    STD_INSIST(linkPrim != nullptr && sameColor(linkPrim->color, colors.link));
    STD_INSIST(countKind(layout, chatmd::Prim::Kind::Round) >= 1);
  }

  STD_TEST(HeadingsListsAndRulesHaveTheirBlocks) {
    cx::setBricksTextBackend(nullptr);

    chatmd::Document doc;
    chatmd::parse(
        StringView(u8"# Title\n\nSome text\n\n- one\n- two\n\n1. first\n2. "
                   u8"second\n\n---"),
        doc);

    STD_INSIST(countBlock(doc, chatmd::BlockKind::Heading) == 1);
    STD_INSIST(countBlock(doc, chatmd::BlockKind::Paragraph) == 1);
    STD_INSIST(countBlock(doc, chatmd::BlockKind::List) == 1);
    STD_INSIST(doc.items.length() == 4);
    STD_INSIST(countBlock(doc, chatmd::BlockKind::Rule) == 1);
    STD_INSIST(doc.blocks[0].kind == chatmd::BlockKind::Heading);
    STD_INSIST(doc.blocks[0].level == 1);

    const chatmd::Colors colors = testColors();
    chatmd::Layout layout;

    chatmd::layout(doc, 500.0f, colors, layout);

    const chatmd::Prim *title = findText(layout, StringView(u8"Title"));

    STD_INSIST(title != nullptr);
    STD_INSIST(title->style.weight == 700.0f);
    STD_INSIST(title->style.size > 16.0f);
    STD_INSIST(findText(layout, StringView(u8"one")) != nullptr);
    STD_INSIST(findText(layout, StringView(u8"two")) != nullptr);
    STD_INSIST(findText(layout, StringView(u8"first")) != nullptr);
    STD_INSIST(findText(layout, StringView(u8"second")) != nullptr);
    STD_INSIST(findText(layout, StringView(u8"1.")) != nullptr);
    STD_INSIST(findText(layout, StringView(u8"2.")) != nullptr);

    size_t bullets = 0;
    size_t rules = 0;

    for (size_t i = 0; i < layout.prims.length(); ++i) {
      const chatmd::Prim &prim = layout.prims[i];

      if (prim.kind == chatmd::Prim::Kind::Text &&
          prim.text == StringView(u8"\xE2\x80\xA2")) {
        ++bullets;
      }
      if (prim.kind == chatmd::Prim::Kind::Rect && prim.w == 500.0f) {
        ++rules;
      }
    }

    STD_INSIST(bullets == 2);
    STD_INSIST(rules >= 1);
  }

  STD_TEST(CodeBlockDrawsACardWithMonospaceLines) {
    cx::setBricksTextBackend(nullptr);

    chatmd::Document doc;
    chatmd::parse(
        StringView(u8"```cpp\nint a = 1;\nlong b = 2;\n```"), doc);

    STD_INSIST(doc.blocks.length() == 1);
    STD_INSIST(doc.blocks[0].kind == chatmd::BlockKind::Code);

    const chatmd::Colors colors = testColors();
    chatmd::Layout layout;

    chatmd::layout(doc, 480.0f, colors, layout);

    const chatmd::Prim *line0 = findText(layout, StringView(u8"int a = 1;"));
    const chatmd::Prim *line1 = findText(layout, StringView(u8"long b = 2;"));

    STD_INSIST(line0 != nullptr && line1 != nullptr);
    STD_INSIST(line0->style.family == cx::FontFamily::Mono);
    STD_INSIST(line1->y > line0->y);
    STD_INSIST(countKind(layout, chatmd::Prim::Kind::Round) >= 1);

    bool card = false;

    for (size_t i = 0; i < layout.prims.length(); ++i) {
      const chatmd::Prim &prim = layout.prims[i];

      if (prim.kind == chatmd::Prim::Kind::Round && prim.w == 480.0f &&
          prim.h > 30.0f && sameColor(prim.color, colors.codeBackground)) {
        card = true;
      }
    }

    STD_INSIST(card);
  }

  STD_TEST(QuoteDrawsABarAndUsesQuoteColors) {
    cx::setBricksTextBackend(nullptr);

    chatmd::Document doc;
    chatmd::parse(StringView(u8"> quoted **text**"), doc);

    STD_INSIST(doc.blocks.length() == 1);
    STD_INSIST(doc.blocks[0].kind == chatmd::BlockKind::Quote);

    const chatmd::Colors colors = testColors();
    chatmd::Layout layout;

    chatmd::layout(doc, 400.0f, colors, layout);

    const chatmd::Prim *quoted = findText(layout, StringView(u8"quoted"));
    const chatmd::Prim *text = findText(layout, StringView(u8"text"));

    STD_INSIST(quoted != nullptr);
    STD_INSIST(text != nullptr);
    STD_INSIST(sameColor(quoted->color, colors.quoteText));
    STD_INSIST(text->style.weight == 700.0f);
    STD_INSIST(sameColor(text->color, colors.quoteText));

    bool bar = false;

    for (size_t i = 0; i < layout.prims.length(); ++i) {
      const chatmd::Prim &prim = layout.prims[i];

      if (prim.kind == chatmd::Prim::Kind::Rect && prim.w == 2.0f &&
          prim.h > 4.0f && sameColor(prim.color, colors.quoteBar)) {
        bar = true;
      }
    }

    STD_INSIST(bar);
  }

  STD_TEST(DisplayMathRendersAndUnsupportedFallsBackToSource) {
    cx::setBricksTextBackend(nullptr);

    chatmd::Document doc;
    chatmd::parse(
        StringView(u8"$$\\frac{1}{2}$$\n\n$$\\nope{x}$$"), doc);

    STD_INSIST(doc.blocks.length() == 2);
    STD_INSIST(doc.blocks[0].kind == chatmd::BlockKind::DisplayMath);
    STD_INSIST(doc.blocks[1].kind == chatmd::BlockKind::Paragraph);
    STD_INSIST(doc.texBoxes.length() == 1);

    const chatmd::Colors colors = testColors();
    chatmd::Layout layout;

    chatmd::layout(doc, 500.0f, colors, layout);

    STD_INSIST(findText(layout, StringView(u8"1")) != nullptr);
    STD_INSIST(findText(layout, StringView(u8"2")) != nullptr);
    STD_INSIST(findText(layout, StringView(u8"$$\\nope{x}$$")) != nullptr);
    STD_INSIST(countKind(layout, chatmd::Prim::Kind::Rect) >= 1);
  }

  STD_TEST(InlineMathUsesSmallerScriptsAndFallsBack) {
    cx::setBricksTextBackend(nullptr);

    chatmd::Document doc;
    chatmd::parse(StringView(u8"value $x^2$ and $\\nope$"), doc);

    STD_INSIST(doc.blocks.length() == 1);
    STD_INSIST(doc.texBoxes.length() == 1);

    const chatmd::Colors colors = testColors();
    chatmd::Layout layout;

    chatmd::layout(doc, 500.0f, colors, layout);

    const chatmd::Prim *sup = findText(layout, StringView(u8"2"));

    STD_INSIST(sup != nullptr);
    STD_INSIST(sup->style.size < 16.0f);
    STD_INSIST(findText(layout, StringView(u8"$\\nope$")) != nullptr);
  }

  STD_TEST(AlignedMathColumnsLineUpThroughMarkdown) {
    cx::setBricksTextBackend(nullptr);

    chatmd::Document doc;
    chatmd::parse(
        StringView(u8"$$\n\\begin{aligned} x &= y \\\\ aa &= b \\end{aligned}\n$$"),
        doc);

    STD_INSIST(doc.blocks.length() == 1);
    STD_INSIST(doc.blocks[0].kind == chatmd::BlockKind::DisplayMath);

    const chatmd::Colors colors = testColors();
    chatmd::Layout layout;

    chatmd::layout(doc, 500.0f, colors, layout);

    const chatmd::Prim *eq0 = nullptr;
    const chatmd::Prim *eq1 = nullptr;

    for (size_t i = 0; i < layout.prims.length(); ++i) {
      const chatmd::Prim &prim = layout.prims[i];

      if (prim.kind == chatmd::Prim::Kind::Text &&
          prim.text == StringView(u8"=")) {
        if (eq0 == nullptr) {
          eq0 = &prim;
        } else {
          eq1 = &prim;
        }
      }
    }

    STD_INSIST(eq0 != nullptr && eq1 != nullptr);
    STD_INSIST(eq0->x == eq1->x);
  }
}
