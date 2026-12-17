#pragma once

#include <app/chat/md.h>

#include <mol/view/view.h>

namespace chatui {
// The palette-derived colors markdown differs by (links, code cards, quotes).
chatmd::Colors markdownPalette();

// A widget that lays out a parsed markdown document and paints its primitives
// as cxmol drawing commands. The text is rendered after generation finishes;
// while a message streams the transcript keeps the plain Paragraph.
class MarkdownView : public cx::View {
public:
  MarkdownView() noexcept;
  ~MarkdownView() override;

  void setMarkdown(stl::StringView markdown);
  void clear();

  char const *viewKind() const noexcept override;

protected:
  cx::Size measureContent(cx::Constraints constraints) const override;
  void arrangeContent(cx::Rect content) override;
  void paint(cx::DrawList &out) const override;

private:
  void ensureLayout(cx::f32 width) const;

  chatmd::Document doc_{};
  mutable chatmd::Layout layout_{};
  mutable cx::f32 laidWidth_ = -1.0f;
  mutable bool dirty_ = true;
};
} // namespace chatui
