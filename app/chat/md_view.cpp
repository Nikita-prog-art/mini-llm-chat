#include <app/chat/md_view.h>

#include <mol/paint/draw_list.h>

namespace chatui {

MarkdownView::MarkdownView() noexcept { setPadding(0.0f); }

MarkdownView::~MarkdownView() = default;

void MarkdownView::setMarkdown(stl::StringView markdown) {
  if (stl::StringView(doc_.source) == markdown) {
    return;
  }

  chatmd::parse(markdown, doc_);
  dirty_ = true;
  laidWidth_ = -1.0f;
  invalidate();
}

void MarkdownView::clear() {
  if (doc_.blocks.empty() && doc_.source.empty()) {
    return;
  }

  doc_.clear();
  layout_.prims.clear();
  layout_.height = 0.0f;
  dirty_ = false;
  laidWidth_ = -1.0f;
  invalidate();
}

void MarkdownView::ensureLayout(cx::f32 width) const {
  if (!dirty_ && laidWidth_ == width) {
    return;
  }

  chatmd::layout(doc_, width, markdownPalette(), layout_);
  laidWidth_ = width;
  dirty_ = false;
}

cx::Size MarkdownView::measureContent(cx::Constraints constraints) const {
  const cx::f32 width =
      constraints.unboundedWidth() ? 600.0f : constraints.maxWidth;

  ensureLayout(width);

  return cx::clampSize(cx::Size{width, layout_.height}, constraints);
}

void MarkdownView::arrangeContent(cx::Rect content) {
  ensureLayout(content.w > 1.0f ? content.w : 1.0f);
}

void MarkdownView::paint(cx::DrawList &out) const {
  if (doc_.blocks.empty()) {
    return;
  }

  const cx::Rect box = bounds();

  ensureLayout(box.w);

  for (size_t i = 0; i < layout_.prims.length(); ++i) {
    const chatmd::Prim &prim = layout_.prims[i];

    switch (prim.kind) {
    case chatmd::Prim::Kind::Text:
      out.text(cx::Point{box.x + prim.x, box.y + prim.y}, prim.text,
               prim.color, prim.style);
      break;
    case chatmd::Prim::Kind::Rect:
      out.rect(cx::Rect{box.x + prim.x, box.y + prim.y, prim.w, prim.h},
               prim.color);
      break;
    case chatmd::Prim::Kind::Round:
      out.round(cx::Rect{box.x + prim.x, box.y + prim.y, prim.w, prim.h},
                prim.radius, prim.color);
      break;
    }
  }
}

char const *MarkdownView::viewKind() const noexcept { return "markdown"; }

} // namespace chatui
