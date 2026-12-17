#pragma once

// Markdown + TeX for assistant answers: a block/inline parser and a layout pass
// that turns a parsed document into drawing primitives. The view wraps this in
// a cx::View; the parser and layout are independent of the widget tree so tests
// can inspect them directly.

#include <app/chat/tex.h>

#include <mol/paint/geom.h>
#include <mol/text/text.h>

#include <std/lib/buffer.h>
#include <std/lib/vector.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace chatmd {
using cx::f32;

enum class SpanKind : u8 { Text, Code, Math };

struct Span {
  stl::StringView text{}; // visible text; for Math the raw source with delimiters
  stl::StringView tex{};  // Math: the formula between the delimiters
  stl::StringView url{};  // link target
  SpanKind kind = SpanKind::Text;
  bool bold = false;
  bool italic = false;
  bool link = false;
  u32 math = 0xFFFFFFFFu; // TexBox index
};

enum class BlockKind : u8 {
  Paragraph,
  Heading,
  Code,
  List,
  Quote,
  DisplayMath,
  Rule,
};

struct ListItem {
  u32 spanFirst = 0;
  u32 spanCount = 0;
  u32 level = 0;
  u32 number = 0; // 0 = bullet
  stl::StringView marker{}; // ordered marker ("12.") into the source
};

struct Block {
  BlockKind kind = BlockKind::Paragraph;
  u8 level = 0; // heading 1..6
  u32 spanFirst = 0;
  u32 spanCount = 0;
  u32 itemFirst = 0;
  u32 itemCount = 0;
  u32 math = 0xFFFFFFFFu; // DisplayMath TexBox index
};

struct TexBox {
  f32 width = 0.0f;
  f32 ascent = 0.0f;
  f32 descent = 0.0f;
  u32 first = 0;
  u32 count = 0;
};

struct Document {
  stl::Buffer source{};
  stl::Vector<Block> blocks{};
  stl::Vector<Span> spans{};
  stl::Vector<ListItem> items{};
  stl::Vector<chattex::Prim> texPrims{};
  stl::Vector<TexBox> texBoxes{};

  void clear() noexcept;
  Span const *span(u32 index) const noexcept;
};

// Parses `markdown` into `out`; the document's source buffer owns the text all
// spans point into.
void parse(stl::StringView markdown, Document &out) noexcept;

struct Prim {
  enum class Kind : u8 { Text, Rect, Round };

  Kind kind = Kind::Text;
  f32 x = 0.0f;
  f32 y = 0.0f;
  f32 w = 0.0f;
  f32 h = 0.0f;
  f32 radius = 0.0f;
  cx::TextStyle style{};
  cx::Color color{};
  stl::StringView text{};
};

struct Colors {
  cx::Color text{};
  cx::Color muted{};
  cx::Color link{};
  cx::Color codeBackground{};
  cx::Color codeText{};
  cx::Color rule{};
  cx::Color heading{};
  cx::Color quoteBar{};
  cx::Color quoteText{};
  cx::Color inlineCodeBackground{};
  cx::Color inlineCodeText{};
};

struct Layout {
  f32 height = 0.0f;
  stl::Vector<Prim> prims{};
};

// Lays the document out in a column `width` pixels wide starting at (0, 0).
// Text prims use baseline origins like cx::DrawList; rect/round prims use
// top-left corners.
void layout(Document const &doc, f32 width, Colors const &colors,
            Layout &out) noexcept;
} // namespace chatmd
