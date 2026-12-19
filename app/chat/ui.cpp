#include <app/chat/ui_impl.h>

#include <mol/bricks/theme.h>
#include <mol/host/clipboard.h>
#include <mol/text/text.h>
#include <mol/time/clock.h>

#include <stdio.h>
#include <stdlib.h>

namespace chatui {
using cx::f32;

cx::Theme chatTheme() {
  cx::Theme theme = cx::darkTheme();

  theme.pageBackground = palette::pageBackground;
  theme.surface = palette::surface;
  theme.text = palette::text;
  theme.muted = palette::tertiary;
  theme.accent = palette::accent;
  theme.focusRing = palette::brandText;
  theme.link = palette::brandText;
  theme.divider = palette::ruleLine;
  theme.selection = cx::rgba(86, 134, 254, 70);
  theme.radius = 12.0f;
  theme.padding = 16.0f;
  theme.gap = 8.0f;
  theme.insetX = 16.0f;
  theme.insetY = 12.0f;

  return theme;
}

ChatUi *ChatUi::create(cx::ViewRoot &root, AppActions &app) {
  ChatRoot *tree = root.make<ChatRoot>();
  tree->build(root, &app);
  return tree;
}




namespace {
cx::f32 lineHeight(cx::View const &owner) {
  return owner.textBackend().metrics(owner.theme().textStyle).lineHeight;
}

cx::TextMetrics metricsOf(cx::View const &owner, f32 size) {
  return owner.textBackend().metrics(cx::TextStyle{size});
}

f32 measureHeight(cx::View *view, f32 width) {
  return view->measure(cx::Constraints{width, cx::unboundedSize}).h;
}

void setMutedLabel(cx::Label *label) { label->setMuted(true); }

// A single clipped line of text inside a box, vertically centred. The custom
// rows below draw their own surface and call this for the label.
void paintLine(cx::View const &owner, cx::DrawList &out, cx::Rect box,
               stl::StringView text, f32 size, cx::Color color, f32 insetX,
               cx::TextAlign align = cx::TextAlign::Start) {
  if (text.empty()) {
    return;
  }

  cx::TextBackend &backend = owner.textBackend();
  const cx::TextStyle style{size};
  const cx::TextMetrics metrics = backend.metrics(style);
  const f32 width = backend.measure(text, style);
  const cx::Rect inner{box.x + insetX, box.y, box.w - 2.0f * insetX, box.h};

  if (inner.w <= 0.0f) {
    return;
  }

  const f32 x =
      inner.x + cx::textAlignOffset(align, cx::textDirection(text), inner.w,
                                    width);
  const f32 lineTop = box.y + (box.h > metrics.lineHeight
                                   ? (box.h - metrics.lineHeight) * 0.5f
                                   : 0.0f);

  out.clip(box);
  out.text(cx::Point{x, lineTop + metrics.ascent}, text, color,
           cx::TextStyle{size});
  out.unclip();
}

// Width of `text` at `size`, capped to `maxWidth` with an ellipsis on a
// cluster boundary, written into a reusable buffer. The caller keeps that
// buffer alive as long as the label points at its StringView.
void fitText(cx::TextBackend &backend, stl::Buffer &out,
             stl::StringView text, f32 size, f32 maxWidth) {
  out.reset();

  if (maxWidth <= 8.0f || text.empty()) {
    return;
  }
  const cx::TextStyle style{size};

  if (backend.shape(text, style).width <= maxWidth) {
    out.append(text.data(), text.length());

    return;
  }

  for (u32 bytes = static_cast<u32>(text.length()); bytes > 1; --bytes) {
    u32 end = 0;

    for (u32 next = cx::nextClusterBoundary(text, 0);
         next != 0 && next <= bytes - 1;
         next = cx::nextClusterBoundary(text, next)) {
      end = next;
    }

    stl::Buffer candidate;

    candidate.append(text.data(), end);
    candidate.append(u8"\xE2\x80\xA6", 3);

    if (backend.shape(stl::StringView(candidate), style).width <= maxWidth) {
      out.append(candidate.data(), candidate.used());

      return;
    }
  }

  out.append(u8"\xE2\x80\xA6", 3);
}

// Sidebar-width label: a long title is cut on an editing-cluster boundary and
// gets an ellipsis, so a row never paints into the delete button next to it.
stl::Buffer shortenLabel(stl::StringView text, u32 maxBytes) {
  if (text.length() <= maxBytes) {
    return stl::Buffer(text);
  }

  u32 end = 0;

  for (u32 next = cx::nextClusterBoundary(text, 0);
       next != 0 && next <= maxBytes;
       next = cx::nextClusterBoundary(text, next)) {
    end = next;
  }

  stl::Buffer out;

  out.append(text.data(), end);
  out.append(u8"\xE2\x80\xA6", 3);

  return out;
}

cx::Color statusTone(bool error) {
  return error ? palette::error : palette::tertiary;
}
} // namespace

// ---- sidebar list --------------------------------------------------------

namespace {
class SidebarList : public cx::Scroll {
public:
  SidebarList() noexcept {
    setClipsChildren(true);
    setPadding(0.0f);
  }

  void paint(cx::DrawList &out) const override {
    const cx::Rect view = bounds();

    out.rect(view, palette::sidebar);

    if (Disabled()) {
      return;
    }

    const cx::Size content = contentSize();

    if (!(content.h > view.h) || !(view.h > 0.0f)) {
      return;
    }

    f32 length = view.h * (view.h / content.h);

    if (length < 24.0f) {
      length = 24.0f;
    }
    if (length > view.h) {
      length = view.h;
    }

    const f32 maxOffset = content.h - view.h;
    f32 t = maxOffset > 0.0f ? scrollOffset().y / maxOffset : 0.0f;

    if (!(t > 0.0f)) {
      t = 0.0f;
    } else if (t > 1.0f) {
      t = 1.0f;
    }

    out.round(cx::Rect{view.right() - 4.0f, view.y + (view.h - length) * t,
                       4.0f, length},
              2.0f, cx::rgba(255, 255, 255, 40));
  }

protected:
  cx::Size measureContent(cx::Constraints constraints) const override {
    const f32 width = constraints.unboundedWidth()
                          ? sidebarWidth - 24.0f
                          : constraints.maxWidth;
    f32 height = 0.0f;

    for (size_t i = 0; i < childCount(); ++i) {
      height += measureHeight(child(i), width) + rowGap;
    }

    if (childCount() > 0) {
      height -= rowGap;
    }

    return cx::clampSize(cx::Size{width, height}, constraints);
  }

  void arrangeContent(cx::Rect content) override {
    f32 y = content.y;

    for (size_t i = 0; i < childCount(); ++i) {
      cx::View *row = child(i);
      const f32 h = measureHeight(row, content.w);

      row->arrange(cx::Rect{content.x, y, content.w, h});
      y += h + rowGap;
    }

    setContentSize(cx::Size{content.w, y - content.y});
  }
};
} // namespace

// ---- buttons -------------------------------------------------------------

NewChatButton::NewChatButton(AppActions *app) : app_(app) {
  setLabel(cx::StringView(u8"+  New chat"));
  setAlign(cx::TextAlign::Center);
  setClick(cx::actionOf(this, &NewChatButton::click));
}

void NewChatButton::click() {
  if (app_ != nullptr) {
    app_->newChat();
  }
}

cx::Size NewChatButton::measureContent(cx::Constraints constraints) const {
  const f32 width =
      constraints.unboundedWidth() ? 200.0f : constraints.maxWidth;

  return cx::clampSize(cx::Size{width, rowButtonHeight}, constraints);
}

void NewChatButton::paint(cx::DrawList &out) const {
  const cx::Theme &theme = this->theme();
  const cx::Rect box = bounds();

  if (focused() && !Disabled()) {
    out.round(cx::Rect{box.x - 2.0f, box.y - 2.0f, box.w + 4.0f, box.h + 4.0f},
              box.h * 0.5f + 2.0f, theme.focusRing);
  }

  out.round(box, box.h * 0.5f,
            Disabled() ? cx::blend(palette::buttonFill,
                                   palette::pageBackground, 0.5f)
                       : palette::buttonFill);
  paintLine(*this, out, box, Label(), 15.0f, palette::text, 8.0f,
            cx::TextAlign::Center);
}

ChatButton::ChatButton(AppActions *app, chat::Conversation *conversation)
    : app_(app), conversation_(conversation) {
  // The label holds a view, and the button is built before it is attached to a
  // root (so there is no pool to intern into yet): it keeps the shortened title
  // itself, which lives exactly as long as the button.
  label_ = shortenLabel(conversation != nullptr
                            ? stl::StringView(conversation->title)
                            : stl::StringView(u8"New chat"),
                        22);

  setLabel(stl::StringView(label_));
  setAlign(cx::TextAlign::Start);
  setClick(cx::actionOf(this, &ChatButton::click));
}

void ChatButton::setConversation(chat::Conversation *conversation) {
  conversation_ = conversation;
  // The button's label points into label_: drop it before replacing the
  // buffer so setLabel() never compares through freed memory.
  setLabel(stl::StringView());
  label_ = shortenLabel(conversation != nullptr
                            ? stl::StringView(conversation->title)
                            : stl::StringView(u8"New chat"),
                        22);
  setLabel(stl::StringView(label_));
  invalidate();
}

chat::Conversation *ChatButton::conversation() const noexcept {
  return conversation_;
}

cx::Size ChatButton::measureContent(cx::Constraints constraints) const {
  const f32 width =
      constraints.unboundedWidth() ? sidebarWidth : constraints.maxWidth;

  return cx::clampSize(cx::Size{width, rowButtonHeight}, constraints);
}

void ChatButton::paint(cx::DrawList &out) const {
  const cx::Theme &theme = this->theme();
  const cx::Rect box = bounds();
  const bool active =
      app_ != nullptr && app_->isActiveChat(conversation_);

  if (active) {
    out.round(box, theme.radius, palette::elevated);
  }

  if (focused() && !Disabled()) {
    out.round(cx::Rect{box.x - 2.0f, box.y - 2.0f, box.w + 4.0f, box.h + 4.0f},
              theme.radius + 2.0f, theme.focusRing);
  }

  paintLine(*this, out, box, Label(), 14.0f, palette::text, 10.0f);
}

void ChatButton::click() {
  if (app_ != nullptr && conversation_ != nullptr) {
    app_->selectChat(conversation_);
  }
}

void DeleteChatButton::setConversation(chat::Conversation *conversation) {
  conversation_ = conversation;
  invalidate();
}

DeleteChatButton::DeleteChatButton(AppActions *app,
                                   chat::Conversation *conversation)
    : app_(app), conversation_(conversation) {
  // The visible mark is painted as three dots (every system has those without
  // asking the symbol face for U+22EF); the label is the accessible name.
  setLabel(cx::StringView(u8"Chat actions"));
  setClick(cx::actionOf(this, &DeleteChatButton::click));
}

cx::Size DeleteChatButton::measureContent(cx::Constraints constraints) const {
  const f32 width =
      constraints.unboundedWidth() ? deleteButtonWidth : constraints.maxWidth;

  return cx::clampSize(cx::Size{width, rowButtonHeight}, constraints);
}

void DeleteChatButton::paint(cx::DrawList &out) const {
  const cx::Theme &theme = this->theme();
  const cx::Rect box = bounds();

  if (focused() && !Disabled()) {
    out.round(box, theme.radius, theme.focusRing);
  }

  const f32 cy = box.y + box.h * 0.5f;
  const f32 cx = box.x + box.w * 0.5f;

  for (int i = -1; i <= 1; ++i) {
    out.round(cx::Rect{cx + static_cast<f32>(i) * 5.0f - 1.5f, cy - 1.5f,
                       3.0f, 3.0f},
              1.5f, palette::caption);
  }
}

void DeleteChatButton::click() {
  if (app_ == nullptr || conversation_ == nullptr) {
    return;
  }

  // The dots open a menu; deletion happens only from its Delete chat item.
  const cx::Rect box = windowBounds();
  app_->openChatMenu(
      conversation_,
      cx::Point{box.x + box.w - contextMenuWidth, box.y + box.h + 4.0f});
}

SettingsButton::SettingsButton(AppActions *app) : app_(app) {
  setLabel(cx::StringView(u8"\xE2\x9A\x99  Settings"));
  setAlign(cx::TextAlign::Start);
  setClick(cx::actionOf(this, &SettingsButton::click));
}

void SettingsButton::click() {
  if (app_ != nullptr) {
    app_->toggleSettings();
  }
}

cx::Size SettingsButton::measureContent(cx::Constraints constraints) const {
  const f32 width =
      constraints.unboundedWidth() ? 200.0f : constraints.maxWidth;

  return cx::clampSize(cx::Size{width, 44.0f}, constraints);
}

void SettingsButton::paint(cx::DrawList &out) const {
  const cx::Theme &theme = this->theme();
  const cx::Rect box = bounds();

  if (focused() && !Disabled()) {
    out.round(box, theme.radius, theme.focusRing);
  }

  paintLine(*this, out, box, Label(), 14.0f, palette::secondary, 8.0f);
}

// ---- small labels --------------------------------------------------------

CaptionLabel::CaptionLabel(cx::f32 size) : size_(size) {}

void CaptionLabel::setTone(cx::Color color) {
  tone_ = color;
  customTone_ = true;
  invalidate();
}

void CaptionLabel::setInset(cx::f32 insetX) {
  insetX_ = insetX;
  invalidate();
}

cx::Size CaptionLabel::measureContent(cx::Constraints constraints) const {
  const cx::TextStyle style{size_};
  const f32 natural = textBackend().measure(Text(), style);
  const f32 width =
      constraints.unboundedWidth() ? natural : constraints.maxWidth;

  return cx::clampSize(
      cx::Size{width, textBackend().metrics(style).lineHeight},
      constraints);
}

void CaptionLabel::paint(cx::DrawList &out) const {
  const cx::Theme &theme = this->theme();
  const cx::Color color =
      customTone_ ? tone_ : (Muted() ? theme.muted : theme.text);

  paintLine(*this, out, bounds(), Text(), size_, color, insetX_, Align());
}

ThoughtButton::ThoughtButton() noexcept {
  setLabel(cx::StringView(u8"Thought"));
}

void ThoughtButton::setCollapsed(bool collapsed) {
  if (collapsed_ == collapsed) {
    return;
  }

  collapsed_ = collapsed;
  invalidate();
}

cx::Size ThoughtButton::measureContent(cx::Constraints constraints) const {
  const f32 width =
      constraints.unboundedWidth() ? 200.0f : constraints.maxWidth;

  return cx::clampSize(cx::Size{width, 22.0f}, constraints);
}

void ThoughtButton::paint(cx::DrawList &out) const {
  const cx::Rect box = bounds();
  cx::TextBackend &backend = textBackend();
  const cx::TextStyle style{13.0f};
  const cx::TextMetrics metrics = backend.metrics(style);
  const stl::StringView label(u8"Thought");
  const f32 labelWidth = backend.measure(label, style);
  const cx::TextStyle chevronStyle{12.0f};
  const stl::StringView chevron =
      collapsed_ ? stl::StringView(u8"\xE2\x96\xB8")
                 : stl::StringView(u8"\xE2\x96\xBE");
  const f32 chevronWidth = backend.measure(chevron, chevronStyle);
  const f32 contentWidth =
      14.0f + labelWidth + 7.0f + chevronWidth + 4.0f;
  const cx::Rect hit{box.x, box.y, contentWidth, box.h};
  const cx::ViewRoot *owner = root();
  const bool hovered = owner != nullptr && owner->hovered() == this;

  if (focused()) {
    out.round(cx::Rect{hit.x - 2.0f, hit.y - 2.0f, hit.w + 4.0f,
                       hit.h + 4.0f},
              8.0f, theme().focusRing);
  }
  if (hovered) {
    out.round(hit, 6.0f,
              cx::blend(palette::pageBackground, palette::text, 0.06f));
  }

  out.round(cx::Rect{box.x + 2.0f, box.y + (box.h - 8.0f) * 0.5f, 8.0f,
                     8.0f},
            4.0f, palette::brandText);

  const f32 lineTop =
      box.y + (box.h > metrics.lineHeight
                   ? (box.h - metrics.lineHeight) * 0.5f
                   : 0.0f);

  out.text(cx::Point{box.x + 14.0f, lineTop + metrics.ascent}, label,
           palette::secondary, style);

  const cx::TextMetrics chevronMetrics = backend.metrics(chevronStyle);
  const f32 chevronTop =
      box.y + (box.h > chevronMetrics.lineHeight
                   ? (box.h - chevronMetrics.lineHeight) * 0.5f
                   : 0.0f);

  out.text(cx::Point{box.x + 14.0f + labelWidth + 7.0f,
                     chevronTop + chevronMetrics.ascent},
           chevron, palette::tertiary, chevronStyle);
}

CopyAnswerButton::CopyAnswerButton() noexcept {
  setLabel(cx::StringView(u8"Copy"));
}

void CopyAnswerButton::markCopied() {
  copiedUntilUs_ = cx::nowUs() + 1000000u;
  invalidate();

  if (root() != nullptr) {
    root()->frame().schedule(copiedUntilUs_);
  }
}

bool CopyAnswerButton::copied() const noexcept {
  return copiedUntilUs_ != 0 && cx::nowUs() < copiedUntilUs_;
}

cx::Size CopyAnswerButton::measureContent(cx::Constraints constraints) const {
  return cx::clampSize(
      cx::Size{copyButtonWidth, copyButtonHeight}, constraints);
}

void CopyAnswerButton::paint(cx::DrawList &out) const {
  const cx::Rect box = bounds();
  const cx::ViewRoot *owner = root();
  const bool hovered = owner != nullptr && owner->hovered() == this;
  const bool active = hovered || focused();
  const cx::Color fill =
      active ? cx::blend(palette::pageBackground, palette::text, 0.06f)
             : palette::pageBackground;
  const cx::Color ink = active ? palette::secondary : palette::tertiary;

  if (focused()) {
    out.round(cx::Rect{box.x - 2.0f, box.y - 2.0f, box.w + 4.0f,
                       box.h + 4.0f},
              box.h * 0.5f + 2.0f, theme().focusRing);
  }
  if (active) {
    out.round(box, box.h * 0.5f, fill);
  }

  if (copied()) {
    const cx::TextBackend &backend = textBackend();
    const cx::TextStyle style{16.0f};
    const cx::TextMetrics metrics = backend.metrics(style);
    const stl::StringView check(u8"\xE2\x9C\x93");
    const f32 checkWidth = backend.measure(check, style);
    const f32 top = box.y + (box.h > metrics.lineHeight
                                 ? (box.h - metrics.lineHeight) * 0.5f
                                 : 0.0f);

    out.text(cx::Point{box.x + (box.w - checkWidth) * 0.5f,
                       top + metrics.ascent},
             check, ink, style);
    return;
  }

  const f32 iconX = box.x + (box.w - 16.0f) * 0.5f;
  const f32 iconY = box.y + (box.h - 16.0f) * 0.5f;

  // Two overlapping sheets, like the demo's 16px copy outline icon.
  out.round(cx::Rect{iconX + 4.0f, iconY, 9.0f, 11.0f}, 2.0f, ink);
  out.round(cx::Rect{iconX, iconY + 4.0f, 9.0f, 11.0f}, 2.0f, ink);
  out.round(cx::Rect{iconX + 1.5f, iconY + 5.5f, 6.0f, 8.0f}, 1.0f, fill);
}

namespace {
void paintActionGlyph(cx::View const &owner, cx::DrawList &out,
                      cx::Rect box, bool hovered, bool focused, bool disabled,
                      stl::StringView glyph) {
  const cx::Theme &theme = owner.theme();
  const bool active = (hovered || focused) && !disabled;
  const cx::Color ink = disabled
                            ? palette::caption
                            : (active ? palette::secondary : palette::tertiary);

  if (focused && !disabled) {
    out.round(cx::Rect{box.x - 2.0f, box.y - 2.0f, box.w + 4.0f,
                       box.h + 4.0f},
              box.h * 0.5f + 2.0f, theme.focusRing);
  }
  if (active) {
    out.round(box, box.h * 0.5f,
              cx::blend(palette::pageBackground, palette::text, 0.06f));
  }

  const cx::TextBackend &backend = owner.textBackend();
  const cx::TextStyle style{16.0f};
  const cx::TextMetrics metrics = backend.metrics(style);
  const f32 width = backend.measure(glyph, style);
  const f32 top = box.y + (box.h > metrics.lineHeight
                               ? (box.h - metrics.lineHeight) * 0.5f
                               : 0.0f);

  out.text(cx::Point{box.x + (box.w - width) * 0.5f, top + metrics.ascent},
           glyph, ink, style);
}
} // namespace

EditButton::EditButton() noexcept {
  setLabel(cx::StringView(u8"Edit"));
}

cx::Size EditButton::measureContent(cx::Constraints constraints) const {
  return cx::clampSize(cx::Size{copyButtonWidth, copyButtonHeight},
                       constraints);
}

void EditButton::paint(cx::DrawList &out) const {
  const cx::ViewRoot *owner = root();
  const bool hovered = owner != nullptr && owner->hovered() == this;

  paintActionGlyph(*this, out, bounds(), hovered, focused(), Disabled(),
                   stl::StringView(u8"\xE2\x9C\x8E"));
}

RegenerateButton::RegenerateButton() noexcept {
  setLabel(cx::StringView(u8"Regenerate"));
}

cx::Size RegenerateButton::measureContent(cx::Constraints constraints) const {
  return cx::clampSize(cx::Size{copyButtonWidth, copyButtonHeight},
                       constraints);
}

void RegenerateButton::paint(cx::DrawList &out) const {
  const cx::ViewRoot *owner = root();
  const bool hovered = owner != nullptr && owner->hovered() == this;

  paintActionGlyph(*this, out, bounds(), hovered, focused(), Disabled(),
                   stl::StringView(u8"\xE2\x86\xBB"));
}

VersionNavButton::VersionNavButton(bool next) noexcept : next_(next) {
  setLabel(next ? cx::StringView(u8"Next version")
                : cx::StringView(u8"Previous version"));
}

cx::Size VersionNavButton::measureContent(cx::Constraints constraints) const {
  return cx::clampSize(
      cx::Size{versionButtonWidth, copyButtonHeight}, constraints);
}

void VersionNavButton::paint(cx::DrawList &out) const {
  const cx::ViewRoot *owner = root();
  const bool hovered = owner != nullptr && owner->hovered() == this;

  paintActionGlyph(*this, out, bounds(), hovered, focused(), Disabled(),
                   next_ ? stl::StringView(u8"\xE2\x80\xBA")
                         : stl::StringView(u8"\xE2\x80\xB9"));
}

ModelPill::ModelPill() noexcept {
  setLabel(cx::StringView());
}

void ModelPill::setText(stl::StringView text) { setLabel(text); }

stl::StringView ModelPill::Text() const noexcept { return Label(); }

cx::Size ModelPill::measureContent(cx::Constraints constraints) const {
  const cx::TextStyle style{13.0f};
  const cx::TextBackend &backend = textBackend();
  const f32 textWidth = backend.measure(Label(), style);
  const f32 chevronWidth =
      backend.measure(stl::StringView(u8"\xE2\x96\xBE"), cx::TextStyle{10.0f});
  const f32 wanted = textWidth + chevronWidth + 32.0f;
  const f32 width = constraints.unboundedWidth()
                        ? wanted
                        : (wanted < constraints.maxWidth ? wanted
                                                         : constraints.maxWidth);

  return cx::clampSize(cx::Size{width, 34.0f}, constraints);
}

void ModelPill::paint(cx::DrawList &out) const {
  const cx::Rect box = bounds();
  const cx::ViewRoot *owner = root();
  const bool hovered = owner != nullptr && owner->hovered() == this;
  const cx::Color fill =
      hovered ? cx::blend(palette::pillFill, palette::text, 0.08f)
              : palette::pillFill;

  if (focused() && !Disabled()) {
    out.round(cx::Rect{box.x - 2.0f, box.y - 2.0f, box.w + 4.0f, box.h + 4.0f},
              box.h * 0.5f + 2.0f, theme().focusRing);
  }

  out.round(box, box.h * 0.5f, palette::pillBorder);
  out.round(box.inset(1.0f), box.h * 0.5f - 1.0f, fill);

  cx::TextBackend &backend = textBackend();
  const cx::TextStyle chevronStyle{10.0f};
  const stl::StringView chevron(u8"\xE2\x96\xBE");
  const cx::TextMetrics chevronMetrics = backend.metrics(chevronStyle);
  const f32 chevronWidth = backend.measure(chevron, chevronStyle);
  const f32 chevronTop =
      box.y + (box.h > chevronMetrics.lineHeight
                   ? (box.h - chevronMetrics.lineHeight) * 0.5f
                   : 0.0f);

  paintLine(*this, out, box, Label(), 13.0f, palette::brandText, 12.0f);
  out.text(cx::Point{box.right() - 12.0f - chevronWidth,
                     chevronTop + chevronMetrics.ascent},
           chevron, palette::brandText, chevronStyle);
}

SecondaryButton::SecondaryButton() noexcept = default;

cx::Size SecondaryButton::measureContent(cx::Constraints constraints) const {
  const f32 width =
      constraints.unboundedWidth() ? 160.0f : constraints.maxWidth;
  const f32 height = lineHeight(*this) + 2.0f * theme().insetY;

  return cx::clampSize(cx::Size{width, height}, constraints);
}

void SecondaryButton::paint(cx::DrawList &out) const {
  const cx::Theme &theme = this->theme();
  const cx::Rect box = bounds();

  if (focused() && !Disabled()) {
    out.round(cx::Rect{box.x - 2.0f, box.y - 2.0f, box.w + 4.0f, box.h + 4.0f},
              theme.radius + 2.0f, theme.focusRing);
  }

  out.round(box, theme.radius, palette::divider);
  out.round(box.inset(1.0f), theme.radius - 1.0f,
            Disabled() ? cx::blend(palette::surface, palette::pageBackground,
                                   0.5f)
                       : palette::surface);
  paintLine(*this, out, box, Label(), 15.0f,
            Disabled() ? palette::caption : palette::text, 8.0f,
            cx::TextAlign::Center);
}

SendButton::SendButton() noexcept = default;

cx::Size SendButton::measureContent(cx::Constraints constraints) const {
  return cx::clampSize(cx::Size{sendButtonSize, sendButtonSize}, constraints);
}

void SendButton::paint(cx::DrawList &out) const {
  const cx::Theme &theme = this->theme();
  const cx::Rect box = bounds();
  const bool stop = Label() == cx::StringView(u8"Stop");

  if (focused() && !Disabled()) {
    out.round(cx::Rect{box.x - 2.0f, box.y - 2.0f, box.w + 4.0f, box.h + 4.0f},
              box.h * 0.5f + 2.0f, theme.focusRing);
  }

  const cx::Color fill =
      Disabled() ? cx::blend(palette::accent, palette::pageBackground, 0.5f)
                 : palette::accent;

  out.round(box, box.h * 0.5f, fill);

  if (stop) {
    const f32 side = 10.0f;

    out.round(cx::Rect{box.x + (box.w - side) * 0.5f,
                       box.y + (box.h - side) * 0.5f, side, side},
              2.0f, palette::text);

    return;
  }

  paintLine(*this, out, box, cx::StringView(u8"\xE2\x86\x91"), 17.0f, palette::text,
            0.0f, cx::TextAlign::Center);
}

// ---- ChatRow -------------------------------------------------------------

ChatRow::ChatRow() noexcept = default;

ChatRow::~ChatRow() = default;

void ChatRow::build(cx::ViewRoot &root, AppActions *app,
                    chat::Conversation *conversation) {
  title_ = root.make<ChatButton>(app, conversation);
  remove_ = root.make<DeleteChatButton>(app, conversation);

  addChild(title_);
  addChild(remove_);
}

void ChatRow::bind(cx::ViewRoot &root, AppActions *app,
                   chat::Conversation *conversation) {
  if (title_ == nullptr || remove_ == nullptr) {
    build(root, app, conversation);
    return;
  }

  title_->setConversation(conversation);
  remove_->setConversation(conversation);
  invalidate();
}

ChatButton *ChatRow::titleButton() const noexcept { return title_; }

DeleteChatButton *ChatRow::deleteButton() const noexcept { return remove_; }

cx::Size ChatRow::measureContent(cx::Constraints constraints) const {
  const f32 width =
      constraints.unboundedWidth() ? sidebarWidth : constraints.maxWidth;

  return cx::clampSize(cx::Size{width, height_}, constraints);
}

void ChatRow::arrangeContent(cx::Rect content) {
  if (title_ == nullptr || remove_ == nullptr) {
    return;
  }

  const f32 gap = 2.0f;
  const f32 deleteWidth = content.w > deleteButtonWidth + gap
                              ? deleteButtonWidth
                              : content.w * 0.3f;
  const f32 titleWidth = content.w - deleteWidth - gap;

  title_->arrange(cx::Rect{content.x, content.y,
                           titleWidth > 1.0f ? titleWidth : 1.0f, content.h});
  remove_->arrange(cx::Rect{content.x + content.w - deleteWidth, content.y,
                            deleteWidth, content.h});
}

// ---- Sidebar -------------------------------------------------------------

Sidebar::Sidebar() noexcept { setPadding(0.0f); }

Sidebar::~Sidebar() = default;

void Sidebar::build(cx::ViewRoot &root, AppActions *app) {
  app_ = app;
  root_ = &root;

  auto *brand = root.make<CaptionLabel>(20.0f);

  brand->setText(cx::StringView(u8"mini-llm-chat"));
  brand->setTone(palette::brandText);

  newChat_ = root.make<NewChatButton>(app);

  list_ = root.make<SidebarList>();

  historyCaption_ = root.make<CaptionLabel>(12.0f);
  historyCaption_->setText(cx::StringView(u8"Today"));
  historyCaption_->setInset(12.0f);
  setMutedLabel(historyCaption_);

  settings_ = root.make<SettingsButton>(app);

  addChild(brand);
  addChild(newChat_);
  addChild(list_);
  addChild(settings_);
}

void Sidebar::setStatus(stl::StringView text) {
  // The status line lives under the composer; the sidebar has no status UI.
  (void)text;
}

cx::Button *Sidebar::newChatButton() const noexcept { return newChat_; }

ChatRow *Sidebar::chatRow(size_t index) const noexcept {
  return index < rows_.length() ? rows_[index] : nullptr;
}

cx::Button *Sidebar::settingsButton() const noexcept { return settings_; }

void Sidebar::sync() {
  if (app_ == nullptr || root_ == nullptr || list_ == nullptr ||
      historyCaption_ == nullptr) {
    return;
  }

  const u64 revision = app_->store().revision();

  if (syncedRevision_ == revision) {
    return;
  }
  syncedRevision_ = revision;

  // Detach the current rows without destroying them; the lists below reuse
  // those views (or the spare lists) instead of allocating a fresh sidebar
  // for every structural change.
  while (list_->childCount() > 0) {
    list_->removeChild(list_->child(0));
  }

  stl::Vector<chat::Conversation *> ordered{};

  for (u32 i = 0; i < app_->store().count(); ++i) {
    ordered.pushBack(app_->store().at(i));
  }

  // Newest activity first: a chat with fewer messages but a newer last
  // message outranks an older long conversation. Insertion sort keeps equal
  // activities in store order (legacy files without timestamps fall back to
  // their array order).
  for (u32 i = 1; i < ordered.length(); ++i) {
    chat::Conversation *key = ordered[i];
    u32 j = i;

    while (j > 0 &&
           ordered[j - 1]->lastActivity < key->lastActivity) {
      ordered.mut(j) = ordered[j - 1];
      --j;
    }

    ordered.mut(j) = key;
  }

  while (rows_.length() > ordered.length()) {
    spareRows_.pushBack(rows_.back());
    rows_.popBack();
  }

  for (size_t i = 0; i < ordered.length(); ++i) {
    ChatRow *row = nullptr;

    if (i < rows_.length()) {
      row = rows_[i];
    } else if (!spareRows_.empty()) {
      row = spareRows_.back();
      spareRows_.popBack();
      rows_.pushBack(row);
    } else {
      row = root_->make<ChatRow>();
      rows_.pushBack(row);
    }

    row->bind(*root_, app_, ordered[i]);
  }

  list_->addChild(historyCaption_);

  for (size_t i = 0; i < rows_.length(); ++i) {
    list_->addChild(rows_[i]);
  }

  invalidate();
}

void Sidebar::paint(cx::DrawList &out) const {
  const cx::Rect box = bounds();

  out.rect(box, palette::sidebar);
  out.rect(cx::Rect{box.right() - 1.0f, box.y, 1.0f, box.h}, palette::divider);
}

cx::Size Sidebar::measureContent(cx::Constraints constraints) const {
  const f32 width =
      constraints.unboundedWidth() ? sidebarWidth : constraints.maxWidth;
  const f32 height =
      constraints.unboundedHeight() ? 700.0f : constraints.maxHeight;

  return cx::clampSize(cx::Size{width, height}, constraints);
}

void Sidebar::arrangeContent(cx::Rect content) {
  if (newChat_ == nullptr || list_ == nullptr || settings_ == nullptr) {
    return;
  }

  const f32 padX = 12.0f;
  const f32 innerX = content.x + padX;
  const f32 innerW = content.w - 2.0f * padX;
  const f32 brandH = 44.0f;
  const f32 brandY = content.y + 6.0f;

  // Children were added in build(): 0 brand, 1 new chat, 2 list, 3 settings.
  if (childCount() > 0) {
    child(0)->arrange(cx::Rect{innerX, brandY, innerW, brandH});
  }

  const f32 newChatY = brandY + brandH;
  const f32 settingsH = 44.0f;
  const f32 settingsY = content.bottom() - 8.0f - settingsH;

  newChat_->arrange(cx::Rect{innerX, newChatY, innerW, rowButtonHeight});

  const f32 listTop = newChatY + rowButtonHeight + 20.0f;
  const f32 listBottom = settingsY - 8.0f;

  list_->arrange(
      cx::Rect{innerX, listTop, innerW,
               listBottom - listTop > 20.0f ? listBottom - listTop : 20.0f});
  settings_->arrange(cx::Rect{innerX, settingsY, innerW, settingsH});
}

// ---- MessageView ---------------------------------------------------------

namespace {
class MessageEditArea : public cx::TextArea {
public:
  void setCancelTarget(MessageView *view) noexcept { view_ = view; }

  bool onKeyDown(cx::Event const &event) override {
    if (event.key == cx::Key::Escape && view_ != nullptr) {
      view_->cancelEditing();
      return true;
    }
    return cx::TextArea::onKeyDown(event);
  }

private:
  MessageView *view_ = nullptr;
};
} // namespace

MessageView::MessageView() noexcept = default;

MessageView::~MessageView() = default;

void MessageView::build(cx::ViewRoot &root, chat::Message *message) {
  message_ = message;
  boundMessageId_ = message != nullptr ? message->id : 0;
  user_ = message != nullptr && message->role == chat::Role::User;
  system_ = message != nullptr && message->role == chat::Role::System;

  text_ = root.make<cx::Paragraph>();
  reasoning_ = root.make<cx::Paragraph>();
  markdownView_ = root.make<cx::MarkdownView>();
  thought_ = root.make<ThoughtButton>();
  copy_ = root.make<CopyAnswerButton>();
  edit_ = root.make<EditButton>();
  regenerate_ = root.make<RegenerateButton>();
  auto *editArea = root.make<MessageEditArea>();
  editArea->setCancelTarget(this);
  editor_ = editArea;
  cancelEdit_ = root.make<SecondaryButton>();
  saveEdit_ = root.make<cx::Button>();
  previousVersionButton_ = root.make<VersionNavButton>(false);
  nextVersionButton_ = root.make<VersionNavButton>(true);
  versionLabel_ = root.make<CaptionLabel>(12.0f);

  thought_->setClick(cx::actionOf<&MessageView::toggleReasoning>(this));
  thought_->setCollapsed(reasoningCollapsed_);
  copy_->setClick(cx::actionOf<&MessageView::copyAnswer>(this));
  edit_->setClick(cx::actionOf<&MessageView::beginEdit>(this));
  regenerate_->setClick(cx::actionOf<&MessageView::regenerate>(this));
  editor_->setFlat(true);
  editor_->setRows(2);
  editor_->setMaxHeight(200.0f);
  editor_->setSubmit(cx::actionOf<&MessageView::submitEdit>(this));
  cancelEdit_->setLabel(cx::StringView(u8"Cancel"));
  cancelEdit_->setClick(cx::actionOf<&MessageView::cancelEdit>(this));
  saveEdit_->setLabel(cx::StringView(u8"Send"));
  saveEdit_->setClick(cx::actionOf<&MessageView::submitEdit>(this));
  previousVersionButton_->setClick(
      cx::actionOf<&MessageView::selectPreviousVersion>(this));
  nextVersionButton_->setClick(
      cx::actionOf<&MessageView::selectNextVersion>(this));
  versionLabel_->setTone(palette::tertiary);
  versionLabel_->setAlign(cx::TextAlign::Center);
  reasoning_->setMuted(true);

  if (system_) {
    text_->setMuted(true);
  }

  addChild(thought_);
  addChild(reasoning_);
  addChild(text_);
  addChild(markdownView_);
  addChild(copy_);
  addChild(edit_);
  addChild(regenerate_);
  addChild(editor_);
  addChild(cancelEdit_);
  addChild(saveEdit_);
  addChild(previousVersionButton_);
  addChild(nextVersionButton_);
  addChild(versionLabel_);

  refresh();
}

void MessageView::bind(cx::ViewRoot &root, chat::Message *message,
                       bool markdown) {
  const u64 messageId = message != nullptr ? message->id : 0;
  const bool newMessage =
      message_ != message || messageId != boundMessageId_;
  if (newMessage) {
    reasoningCollapsed_ = false;
    if (thought_ != nullptr) {
      thought_->setCollapsed(false);
    }
  }
  if (newMessage || message == nullptr ||
      message->role != chat::Role::User) {
    editing_ = false;
  }
  markdown_ = markdown;
  if (text_ == nullptr) {
    build(root, message);
    return;
  }

  message_ = message;
  boundMessageId_ = messageId;
  user_ = message != nullptr && message->role == chat::Role::User;
  system_ = message != nullptr && message->role == chat::Role::System;

  if (text_ != nullptr) {
    text_->setMuted(system_);
  }

  setBusy(busy_);
  mirroredMessage_ = nullptr;
  refresh();
}

chat::Message *MessageView::message() const noexcept { return message_; }

void MessageView::refresh() {
  if (message_ == nullptr || text_ == nullptr || reasoning_ == nullptr ||
      markdownView_ == nullptr) {
    return;
  }

  const bool empty = message_->text.empty() && message_->reasoning.empty();
  const bool useRich =
      markdown_ && !user_ && !system_ && !message_->text.empty();
  const stl::StringView wantedText =
      useRich ? stl::StringView{}
              : (empty ? stl::StringView(u8"\xE2\x80\xA6")
                       : stl::StringView(message_->text));
  const stl::StringView wantedMarkdown =
      useRich ? stl::StringView(message_->text) : stl::StringView{};
  const stl::StringView wantedReasoning(message_->reasoning);
  const bool reasoningPresent =
      !message_->reasoning.empty() && !user_;
  const bool wantCopy = !system_ && !editing_ &&
                        (user_ || markdown_) && !message_->text.empty();
  const bool wantEdit = user_ && !system_ && !editing_;
  const bool wantRegenerate = !user_ && !system_ && markdown_;
  const bool wantVersions =
      versionTotal_ > 1 && (user_ || markdown_) && !editing_;
  const bool mirroredSame =
      mirroredMessage_ == message_ &&
      mirroredTextLength_ == message_->text.size() &&
      mirroredReasoningLength_ == message_->reasoning.size() &&
      mirroredMarkdown_ == useRich;
  const bool changed =
      rich_ != useRich || hasReasoning_ != reasoningPresent ||
      showCopy_ != wantCopy || showEdit_ != wantEdit ||
      showRegenerate_ != wantRegenerate || showVersions_ != wantVersions ||
      !mirroredSame;

  if (!changed) {
    // The frame loop syncs the live message every pass; an unchanged snapshot
    // must not dirty the tree, or the app fiber spins repainting and never
    // yields to the request fiber that would deliver the next token.
    return;
  }

  rich_ = useRich;

  if (useRich) {
    if (markdownView_->Text().data() != wantedMarkdown.data() ||
        markdownView_->Text().length() != wantedMarkdown.length()) {
      text_->setText(stl::StringView{});
      markdownView_->setText(wantedMarkdown);
    }
  } else {
    if (text_->Text().data() != wantedText.data() ||
        text_->Text().length() != wantedText.length()) {
      markdownView_->setText(stl::StringView{});
      text_->setText(wantedText);
    }
  }

  if (reasoning_->Text().data() != wantedReasoning.data() ||
      reasoning_->Text().length() != wantedReasoning.length()) {
    reasoning_->setText(wantedReasoning);
  }
  mirroredMessage_ = message_;
  mirroredTextLength_ = message_->text.size();
  mirroredReasoningLength_ = message_->reasoning.size();
  mirroredMarkdown_ = useRich;
  hasReasoning_ = reasoningPresent;
  showCopy_ = wantCopy;
  showEdit_ = wantEdit;
  showRegenerate_ = wantRegenerate;
  showVersions_ = wantVersions;
  setBusy(busy_);
  invalidate();
}

void MessageView::copyAnswer() {
  if (message_ == nullptr) {
    return;
  }

  clipboard().set(stl::StringView(message_->text));

  if (copy_ != nullptr) {
    copy_->markCopied();
  }
}

void MessageView::setApp(AppActions *app) noexcept {
  app_ = app;
}

void MessageView::setBusy(bool busy) {
  busy_ = busy;

  if (edit_ != nullptr) {
    edit_->setDisabled(busy_);
  }
  if (regenerate_ != nullptr) {
    regenerate_->setDisabled(busy_);
  }
  if (editor_ != nullptr) {
    editor_->setDisabled(busy_);
  }
  if (cancelEdit_ != nullptr) {
    cancelEdit_->setDisabled(busy_);
  }
  if (saveEdit_ != nullptr) {
    saveEdit_->setDisabled(busy_);
  }
  if (previousVersionButton_ != nullptr) {
    previousVersionButton_->setDisabled(busy_ || previousVersion_ == nullptr);
  }
  if (nextVersionButton_ != nullptr) {
    nextVersionButton_->setDisabled(busy_ || nextVersion_ == nullptr);
  }
}

void MessageView::setVersions(u32 index, u32 count, chat::Message *previous,
                              chat::Message *next) {
  versionIndex_ = index;
  versionTotal_ = count > 0 ? count : 1;
  previousVersion_ = previous;
  nextVersion_ = next;
  versionText_.reset();

  if (versionTotal_ > 1 && versionLabel_ != nullptr) {
    char number[48];

    const int length = snprintf(
        number, sizeof(number), "%u / %u", versionIndex_ + 1, versionTotal_);

    if (length > 0 && static_cast<size_t>(length) < sizeof(number)) {
      versionText_.append(number, static_cast<size_t>(length));
    }
    versionLabel_->setText(stl::StringView(versionText_));
  } else if (versionLabel_ != nullptr) {
    versionLabel_->setText(stl::StringView());
  }

  if (previousVersionButton_ != nullptr) {
    previousVersionButton_->setDisabled(busy_ || previousVersion_ == nullptr);
  }
  if (nextVersionButton_ != nullptr) {
    nextVersionButton_->setDisabled(busy_ || nextVersion_ == nullptr);
  }

  refresh();
  invalidate();
}

void MessageView::selectPreviousVersion() {
  if (!busy_ && app_ != nullptr && previousVersion_ != nullptr) {
    (void)app_->selectMessageVersion(previousVersion_);
  }
}

void MessageView::selectNextVersion() {
  if (!busy_ && app_ != nullptr && nextVersion_ != nullptr) {
    (void)app_->selectMessageVersion(nextVersion_);
  }
}

void MessageView::beginEdit() {
  if (busy_ || !user_ || message_ == nullptr || editor_ == nullptr) {
    return;
  }

  editor_->setValue(stl::StringView(message_->text));
  editing_ = true;
  refresh();
  editor_->focus();
  invalidate();
}

void MessageView::cancelEdit() {
  if (!editing_) {
    return;
  }

  editing_ = false;

  if (editor_ != nullptr) {
    editor_->blur();
  }
  refresh();
  invalidate();
}

void MessageView::submitEdit() {
  if (!editing_ || busy_ || app_ == nullptr || message_ == nullptr ||
      editor_ == nullptr) {
    return;
  }

  if (editor_->Value().stripSpace().empty()) {
    return;
  }

  if (!app_->editMessage(message_, stl::StringView(editor_->Value()))) {
    return;
  }

  editing_ = false;
  editor_->blur();
  refresh();
  invalidate();
}

void MessageView::regenerate() {
  if (busy_ || app_ == nullptr || message_ == nullptr) {
    return;
  }

  (void)app_->regenerateMessage(message_);
}

cx::f32 MessageView::editorHeightFor(cx::f32 width) const {
  const f32 innerWidth =
      width > 2.0f * 12.0f ? width - 2.0f * 12.0f : 1.0f;
  const f32 editorHeight =
      editor_ != nullptr ? measureHeight(editor_, innerWidth) : 0.0f;
  const f32 buttonHeight =
      cancelEdit_ != nullptr ? measureHeight(cancelEdit_, 80.0f) : 0.0f;

  return 2.0f * 12.0f + editorHeight + 10.0f + buttonHeight;
}

void MessageView::setMarkdown(bool markdown) {
  markdown_ = markdown;
  refresh();
}

cx::Button *MessageView::reasoningToggle() const noexcept { return thought_; }

bool MessageView::reasoningCollapsed() const noexcept {
  return reasoningCollapsed_;
}

void MessageView::toggleReasoning() {
  reasoningCollapsed_ = !reasoningCollapsed_;

  if (thought_ != nullptr) {
    thought_->setCollapsed(reasoningCollapsed_);
  }
  if (scrollOwner_ != nullptr) {
    // Opening/closing the block changes the transcript height locally; keep
    // the reader's position instead of letting a pinned scroll follow to the
    // new bottom (which would jump past the block they just clicked).
    scrollOwner_->holdScrollOnNextArrange();
  }

  invalidate();
}

void MessageView::setScrollOwner(cx::Scroll *scroll) noexcept {
  scrollOwner_ = scroll;
}

cx::f32 MessageView::bubbleWidthFor(f32 width) const {
  const f32 maxBubble = width > 88.0f ? width - 88.0f : width;
  const f32 maxInner = maxBubble - 2.0f * bubblePaddingX;

  if (text_ == nullptr || maxInner <= 0.0f) {
    return maxBubble > 0.0f ? maxBubble : 0.0f;
  }

  const cx::Size natural =
      text_->measure(cx::Constraints{maxInner, cx::unboundedSize});
  const f32 widthOfText = natural.w + 2.0f * bubblePaddingX;

  return widthOfText < maxBubble ? widthOfText : maxBubble;
}

cx::Size MessageView::measureContent(cx::Constraints constraints) const {
  if (message_ == nullptr) {
    return cx::clampSize(cx::Size{0.0f, 0.0f}, constraints);
  }

  const f32 width =
      constraints.unboundedWidth() ? columnMaxWidth - 2.0f * columnPadding
                                   : constraints.maxWidth;

  if (user_) {
    if (editing_) {
      return cx::clampSize(cx::Size{width, editorHeightFor(width)},
                           constraints);
    }

    const f32 bubbleWidth = bubbleWidthFor(width);
    const f32 inner = bubbleWidth > 2.0f * bubblePaddingX
                          ? bubbleWidth - 2.0f * bubblePaddingX
                          : 1.0f;
    const f32 textHeight =
        text_->measure(cx::Constraints{inner, cx::unboundedSize}).h;
    const bool actions = showCopy_ || showEdit_ || showVersions_;
    const f32 actionsHeight = actions ? 6.0f + copyButtonHeight : 0.0f;

    return cx::clampSize(
        cx::Size{width, textHeight + 2.0f * bubblePaddingY + actionsHeight},
        constraints);
  }

  f32 height = 0.0f;

  if (hasReasoning_) {
    if (reasoningCollapsed_) {
      height += 22.0f + 10.0f;
    } else {
      height += 22.0f + 4.0f;

      const f32 reasoningWidth = width - 14.0f;

      height += measureHeight(
                    reasoning_,
                    reasoningWidth > 1.0f ? reasoningWidth : 1.0f) +
                12.0f;
    }
  }

  cx::View *answer =
      rich_ ? static_cast<cx::View *>(markdownView_)
            : static_cast<cx::View *>(text_);

  height += measureHeight(answer, width > 1.0f ? width : 1.0f);

  if (showCopy_ || showRegenerate_ || showVersions_) {
    height += answerCopyGap + copyButtonHeight;
  }

  return cx::clampSize(cx::Size{width, height}, constraints);
}

void MessageView::arrangeContent(cx::Rect content) {
  if (message_ == nullptr || text_ == nullptr || reasoning_ == nullptr ||
      thought_ == nullptr) {
    return;
  }

  origin_ = cx::Point{content.x, content.y};
  bubble_ = cx::Rect{};
  thoughtRect_ = cx::Rect{};
  reasoningRect_ = cx::Rect{};
  copyRect_ = cx::Rect{};
  editRect_ = cx::Rect{};
  regenerateRect_ = cx::Rect{};
  previousVersionRect_ = cx::Rect{};
  nextVersionRect_ = cx::Rect{};
  versionLabelRect_ = cx::Rect{};
  editorCard_ = cx::Rect{};

  const auto hide = [](cx::View *view) {
    if (view != nullptr) {
      view->arrange(cx::Rect{});
    }
  };
  const auto hideVersions = [&]() {
    hide(previousVersionButton_);
    hide(nextVersionButton_);
    hide(versionLabel_);
  };
  const auto arrangeVersions = [&](f32 x, f32 y) {
    if (!showVersions_ || previousVersionButton_ == nullptr ||
        nextVersionButton_ == nullptr || versionLabel_ == nullptr) {
      hideVersions();
      return;
    }

    previousVersionRect_ =
        cx::Rect{x, y, versionButtonWidth, copyButtonHeight};
    previousVersionButton_->arrange(previousVersionRect_);

    versionLabelRect_ = cx::Rect{
        x + versionButtonWidth + versionControlGap, y, versionLabelWidth,
        copyButtonHeight};
    versionLabel_->arrange(versionLabelRect_);

    nextVersionRect_ =
        cx::Rect{x + versionButtonWidth + versionControlGap +
                     versionLabelWidth + versionControlGap,
                 y, versionButtonWidth, copyButtonHeight};
    nextVersionButton_->arrange(nextVersionRect_);
  };

  if (user_) {
    if (editing_) {
      editorCard_ = content;

      const f32 pad = 12.0f;
      const f32 innerWidth =
          content.w > 2.0f * pad ? content.w - 2.0f * pad : 1.0f;
      const f32 editorHeight =
          editor_ != nullptr ? measureHeight(editor_, innerWidth) : 0.0f;
      const f32 buttonHeight =
          cancelEdit_ != nullptr ? measureHeight(cancelEdit_, 80.0f) : 0.0f;
      const f32 saveWidth = 76.0f;
      const f32 cancelWidth = 84.0f;
      const f32 gap = 8.0f;
      const f32 right = content.x + content.w - pad;
      const f32 buttonsY = content.y + content.h - pad - buttonHeight;

      if (editor_ != nullptr) {
        editor_->arrange(cx::Rect{content.x + pad, content.y + pad,
                                  innerWidth, editorHeight});
      }
      if (saveEdit_ != nullptr) {
        saveEdit_->arrange(cx::Rect{right - saveWidth, buttonsY, saveWidth,
                                    buttonHeight});
      }
      if (cancelEdit_ != nullptr) {
        cancelEdit_->arrange(cx::Rect{right - saveWidth - gap - cancelWidth,
                                      buttonsY, cancelWidth, buttonHeight});
      }

      hide(thought_);
      hide(reasoning_);
      hide(text_);
      hide(markdownView_);
      hide(copy_);
      hide(edit_);
      hide(regenerate_);
      hideVersions();
      return;
    }

    const bool actions = showCopy_ || showEdit_ || showVersions_;
    const f32 actionsHeight = actions ? 6.0f + copyButtonHeight : 0.0f;
    const f32 bubbleHeight =
        content.h > actionsHeight ? content.h - actionsHeight : content.h;
    const f32 bubbleWidth = bubbleWidthFor(content.w);

    bubble_ = cx::Rect{content.x + content.w - bubbleWidth, content.y,
                       bubbleWidth, bubbleHeight};

    const cx::Rect inner{
        bubble_.x + bubblePaddingX, bubble_.y + bubblePaddingY,
        bubble_.w - 2.0f * bubblePaddingX,
        bubble_.h - 2.0f * bubblePaddingY};

    text_->arrange(inner);
    hide(thought_);
    hide(reasoning_);
    hide(markdownView_);
    hide(regenerate_);
    hide(editor_);
    hide(cancelEdit_);
    hide(saveEdit_);

    const u32 actionCount = (showCopy_ ? 1u : 0u) + (showEdit_ ? 1u : 0u);
    const f32 gap = 6.0f;
    const f32 actionWidth = static_cast<f32>(actionCount) * copyButtonWidth +
                            (actionCount > 1 ? gap : 0.0f);
    const f32 versionsWidth =
        showVersions_ ? versionControlWidth : 0.0f;
    const f32 between =
        showVersions_ && actionCount > 0 ? versionActionsGap : 0.0f;
    const f32 actionY = bubble_.y + bubble_.h + 6.0f;
    f32 actionX = content.x + content.w - versionsWidth - between -
                  actionWidth;

    if (copy_ != nullptr) {
      if (showCopy_) {
        copyRect_ = cx::Rect{actionX, actionY, copyButtonWidth,
                             copyButtonHeight};
        copy_->arrange(copyRect_);
        actionX += copyButtonWidth + gap;
      } else {
        hide(copy_);
      }
    }
    if (edit_ != nullptr) {
      if (showEdit_) {
        editRect_ = cx::Rect{actionX, actionY, copyButtonWidth,
                             copyButtonHeight};
        edit_->arrange(editRect_);
      } else {
        hide(edit_);
      }
    }
    if (showVersions_) {
      arrangeVersions(content.x + content.w - versionControlWidth, actionY);
    } else {
      hideVersions();
    }
    return;
  }

  f32 y = content.y;

  if (hasReasoning_) {
    thoughtRect_ = cx::Rect{content.x, y, content.w, 22.0f};
    thought_->arrange(thoughtRect_);

    if (reasoningCollapsed_) {
      y += 22.0f + 10.0f;
      reasoningRect_ = cx::Rect{};
      reasoning_->arrange(cx::Rect{});
    } else {
      y += 22.0f + 4.0f;

      const f32 reasoningWidth = content.w - 14.0f;
      const f32 reasoningHeight = measureHeight(
          reasoning_, reasoningWidth > 1.0f ? reasoningWidth : 1.0f);

      reasoningRect_ =
          cx::Rect{content.x + 14.0f, y, reasoningWidth, reasoningHeight};
      reasoning_->arrange(reasoningRect_);
      y += reasoningHeight + 12.0f;
    }
  } else {
    thoughtRect_ = cx::Rect{};
    reasoningRect_ = cx::Rect{};
    thought_->arrange(cx::Rect{});
    reasoning_->arrange(cx::Rect{});
  }

  cx::View *answer =
      rich_ ? static_cast<cx::View *>(markdownView_)
            : static_cast<cx::View *>(text_);
  cx::View *plain =
      rich_ ? static_cast<cx::View *>(text_)
            : static_cast<cx::View *>(markdownView_);
  const f32 answerHeight =
      measureHeight(answer, content.w > 1.0f ? content.w : 1.0f);

  answer->arrange(cx::Rect{content.x, y, content.w, answerHeight});
  plain->arrange(cx::Rect{});

  hide(edit_);
  hide(editor_);
  hide(cancelEdit_);
  hide(saveEdit_);

  if (showCopy_ || showRegenerate_ || showVersions_) {
    y += answerHeight + answerCopyGap;

    f32 actionX = content.x - 6.0f;

    if (showVersions_) {
      arrangeVersions(actionX, y);
      actionX += versionControlWidth;
      if (showCopy_ || showRegenerate_) {
        actionX += versionActionsGap;
      }
    } else {
      hideVersions();
    }

    if (copy_ != nullptr) {
      if (showCopy_) {
        copyRect_ = cx::Rect{actionX, y, copyButtonWidth, copyButtonHeight};
        copy_->arrange(copyRect_);
        actionX += copyButtonWidth + 6.0f;
      } else {
        hide(copy_);
      }
    }
    if (regenerate_ != nullptr) {
      if (showRegenerate_) {
        regenerateRect_ = cx::Rect{actionX, y, copyButtonWidth,
                                   copyButtonHeight};
        regenerate_->arrange(regenerateRect_);
      } else {
        hide(regenerate_);
      }
    }
  } else {
    hide(copy_);
    hide(regenerate_);
    hideVersions();
  }
}

void MessageView::paint(cx::DrawList &out) const {
  if (message_ == nullptr) {
    return;
  }

  // The stored rectangles are in arranged coordinates; inside a scrolled list
  // bounds() is translated by the scroll offset, so shift them the same way or
  // the bubble/rule stay behind while their text scrolls.
  const cx::Rect own = bounds();
  const f32 dx = own.x - origin_.x;
  const f32 dy = own.y - origin_.y;

  if (user_) {
    if (editing_) {
      const cx::Rect card = cx::Rect{editorCard_.x + dx, editorCard_.y + dy,
                                     editorCard_.w, editorCard_.h};

      out.round(card, 22.0f, palette::pillBorder);
      out.round(card.inset(1.0f), 21.0f, palette::pageBackground);
      return;
    }

    out.round(cx::Rect{bubble_.x + dx, bubble_.y + dy, bubble_.w, bubble_.h},
              20.0f, palette::bubble);

    return;
  }

  if (hasReasoning_ && !reasoningCollapsed_) {
    // The vertical rule sets the muted reasoning apart from the answer, like
    // the demo's "Thought" block; the header button paints the brand dot.
    const cx::Rect reasoning{reasoningRect_.x + dx, reasoningRect_.y + dy,
                             reasoningRect_.w, reasoningRect_.h};

    out.rect(cx::Rect{reasoning.x - 11.0f, reasoning.y, 1.0f, reasoning.h},
             palette::ruleLine);
  }
}

// ---- MessageList ---------------------------------------------------------

u32 SelectableTextTarget::length() const {
  if (paragraph != nullptr) {
    return paragraph->selectableLength();
  }
  if (markdown != nullptr) {
    return markdown->selectableLength();
  }
  return 0;
}

u32 SelectableTextTarget::hit(cx::Point windowPoint) const {
  if (paragraph != nullptr) {
    return paragraph->textOffsetAt(windowPoint);
  }
  if (markdown != nullptr) {
    return markdown->textOffsetAt(windowPoint);
  }
  return 0;
}

void SelectableTextTarget::wordRangeAt(cx::Point windowPoint, u32 &start,
                                        u32 &end) const {
  start = 0;
  end = 0;
  if (paragraph != nullptr) {
    paragraph->wordRangeAt(windowPoint, start, end);
  } else if (markdown != nullptr) {
    markdown->wordRangeAt(windowPoint, start, end);
  }
}

void SelectableTextTarget::paragraphRangeAt(cx::Point windowPoint, u32 &start,
                                             u32 &end) const {
  start = 0;
  end = 0;
  if (paragraph != nullptr) {
    paragraph->paragraphRangeAt(windowPoint, start, end);
  } else if (markdown != nullptr) {
    markdown->paragraphRangeAt(windowPoint, start, end);
  }
}

bool SelectableTextTarget::hasSelection() const {
  if (paragraph != nullptr) {
    return paragraph->hasSelection();
  }
  if (markdown != nullptr) {
    return markdown->hasSelection();
  }
  return false;
}

void SelectableTextTarget::setSelection(u32 start, u32 end) const {
  if (paragraph != nullptr) {
    paragraph->setSelection(start, end);
  } else if (markdown != nullptr) {
    markdown->setSelection(start, end);
  }
}

void SelectableTextTarget::clearSelection() const {
  if (paragraph != nullptr) {
    paragraph->clearSelection();
  } else if (markdown != nullptr) {
    markdown->clearSelection();
  }
}

void SelectableTextTarget::appendSelectedText(stl::Buffer &out) const {
  if (paragraph != nullptr) {
    paragraph->appendSelectedText(out);
  } else if (markdown != nullptr) {
    markdown->appendSelectedText(out);
  }
}

MessageList::MessageList() noexcept {
  setClipsChildren(true);
  setPadding(0.0f);
  setCanFocus(true);
}

MessageList::~MessageList() = default;

void MessageList::build(cx::ViewRoot &root) { root_ = &root; }

void MessageList::setApp(AppActions *app) noexcept { app_ = app; }

void MessageList::sync(chat::ChatStore &store) {
  if (root_ == nullptr) {
    return;
  }

  chat::Conversation const *conversation = store.activeConversation();
  const size_t count =
      conversation != nullptr ? conversation->messages.length() : 0;

  bool sameStructure =
      conversation != nullptr && conversation == syncedConversation_ &&
      conversation->identity == syncedConversationIdentity_ &&
      conversation->messageRevision == syncedMessageRevision_ &&
      count == childCount();

  if (sameStructure) {
    for (size_t i = 0; i < count; ++i) {
      auto *bubble = static_cast<MessageView *>(child(i));
      if (conversation->messages[i] == nullptr ||
          bubble->message() != conversation->messages[i]) {
        sameStructure = false;
        break;
      }
    }
  }

  // Settings/title/model revisions leave the transcript nodes untouched.
  // Keep the reader's selection and scroll offset instead of treating every
  // revision as a new transcript.
  if (sameStructure) {
    return;
  }

  syncedConversation_ = conversation;
  syncedConversationIdentity_ =
      conversation != nullptr ? conversation->identity : 0;
  syncedMessageRevision_ =
      conversation != nullptr ? conversation->messageRevision : 0;
  (void)clearSelection();
  live_ = nullptr;
  lastClickValid_ = false;
  lastClickView_ = nullptr;
  clickCount_ = 1;
  baseAnchorView_ = nullptr;
  baseFocusView_ = nullptr;

  // Keep the message views that are already attached and reuse detached ones
  // from the spare list; a structural sync must not grow the root pool by a
  // whole transcript.
  while (childCount() > count) {
    cx::View *extra = child(childCount() - 1);

    removeChild(extra);
    spare_.pushBack(static_cast<MessageView *>(extra));
  }

  for (size_t i = 0; i < count; ++i) {
    chat::Message *message = conversation->messages[i];
    MessageView *bubble = nullptr;

    if (i < childCount()) {
      bubble = static_cast<MessageView *>(child(i));
    } else if (!spare_.empty()) {
      bubble = spare_.back();

      spare_.popBack();
      addChild(bubble);
    } else {
      bubble = root_->make<MessageView>();

      addChild(bubble);
    }

    bubble->setScrollOwner(this);
    bubble->setApp(app_);
    const bool isLive =
        message->role == chat::Role::Assistant &&
        i + 1 == conversation->messages.length();
    bubble->bind(*root_, message,
                 message->role == chat::Role::Assistant &&
                     !(streaming_ && isLive));
    bubble->setBusy(streaming_);

    const chat::MessageVersions versions = store.versionsOf(message);

    bubble->setVersions(versions.index, versions.count, versions.previous,
                        versions.next);

    if (isLive) {
      live_ = bubble;
    }
  }

  setStickToBottom(true);
  invalidate();
}

bool MessageList::selectionTouchesLive() const noexcept {
  if (live_ == nullptr) {
    return false;
  }

  auto touches = [this](cx::View *view) {
    return view != nullptr &&
           (view == live_->text_ || view == live_->reasoning_ ||
            view == live_->markdownView_);
  };

  return touches(selectionAnchorView_) || touches(selectionFocusView_);
}

void MessageList::updateLive(stl::StringView text, stl::StringView reasoning) {
  if (live_ == nullptr) {
    return;
  }

  // Streaming tokens reflow only the live answer. A selection in an older
  // message must survive every token (copying an older prompt while the model
  // is still answering is common); only a selection inside the live bubble is
  // invalidated by refresh().
  if (hasSelectionState() && selectionTouchesLive()) {
    clearSelection();
  }

  // The controller passes the deltas for tests; the message pointer the
  // bubble holds already carries the accumulated text, so refresh() is the
  // single source of truth.
  (void)text;
  (void)reasoning;

  live_->refresh();
}

void MessageList::setStreaming(bool streaming) {
  // Stopping turns the live answer into markdown and changes its layout, so a
  // selection inside it must go; selections in earlier messages are still
  // valid and stay highlighted.
  if (streaming_ != streaming && hasSelectionState() && selectionTouchesLive()) {
    clearSelection();
  }

  streaming_ = streaming;

  for (size_t i = 0; i < childCount(); ++i) {
    auto *message = static_cast<MessageView *>(child(i));

    if (message != nullptr) {
      message->setBusy(streaming_);
    }
  }

  if (live_ != nullptr) {
    live_->setMarkdown(!streaming_);
  }
}

namespace {
cx::Rect columnOf(cx::Rect content) {
  f32 width = content.w - 40.0f;

  if (width > columnMaxWidth - 2.0f * columnPadding) {
    width = columnMaxWidth - 2.0f * columnPadding;
  }
  if (width < 1.0f) {
    width = 1.0f;
  }

  return cx::Rect{content.x + (content.w - width) * 0.5f, content.y, width,
                  content.h};
}
} // namespace

void MessageList::collectSelectable(
    stl::Vector<SelectableTextTarget> &out) const {
  out.clear();

  for (size_t i = 0; i < childCount(); ++i) {
    auto *message = static_cast<MessageView *>(child(i));

    if (message == nullptr || message->editing_) {
      continue;
    }

    if (message->hasReasoning_ && !message->reasoningCollapsed_ &&
        message->reasoning_ != nullptr) {
      SelectableTextTarget target;
      target.view = message->reasoning_;
      target.paragraph = message->reasoning_;
      if (target.length() > 0) {
        out.pushBack(target);
      }
    }

    cx::View *answer = message->rich_
                           ? static_cast<cx::View *>(message->markdownView_)
                           : static_cast<cx::View *>(message->text_);
    if (answer == nullptr) {
      continue;
    }

    SelectableTextTarget target;
    target.view = answer;
    if (message->rich_) {
      target.markdown = message->markdownView_;
    } else {
      target.paragraph = message->text_;
    }
    if (target.length() > 0) {
      out.pushBack(target);
    }
  }
}

bool MessageList::hasSelectionState() const noexcept {
  if (selectionAnchorView_ == nullptr || selectionFocusView_ == nullptr) {
    return false;
  }
  return selectionAnchorView_ != selectionFocusView_ ||
         selectionAnchorOffset_ != selectionFocusOffset_;
}

bool MessageList::hasSelection() const noexcept { return hasSelectionState(); }

bool MessageList::selectionDragging() const noexcept { return selecting_; }

void MessageList::applySelection() {
  stl::Vector<SelectableTextTarget> targets;
  collectSelectable(targets);

  u32 anchorIndex = 0;
  u32 focusIndex = 0;
  bool foundAnchor = false;
  bool foundFocus = false;

  for (u32 i = 0; i < targets.length(); ++i) {
    if (targets[i].view == selectionAnchorView_) {
      anchorIndex = i;
      foundAnchor = true;
    }
    if (targets[i].view == selectionFocusView_) {
      focusIndex = i;
      foundFocus = true;
    }
  }

  if (!foundAnchor || !foundFocus) {
    for (u32 i = 0; i < targets.length(); ++i) {
      targets[i].clearSelection();
    }
    selectionAnchorView_ = nullptr;
    selectionFocusView_ = nullptr;
    selectionAnchorOffset_ = 0;
    selectionFocusOffset_ = 0;
    selecting_ = false;
    baseAnchorView_ = nullptr;
    baseFocusView_ = nullptr;
    return;
  }

  u32 anchorOffset = selectionAnchorOffset_;
  u32 focusOffset = selectionFocusOffset_;
  const u32 length = targets[anchorIndex].length();
  if (anchorOffset > length) {
    anchorOffset = length;
  }
  const u32 focusLength = targets[focusIndex].length();
  if (focusOffset > focusLength) {
    focusOffset = focusLength;
  }

  if (anchorIndex > focusIndex) {
    const u32 swapIndex = anchorIndex;
    anchorIndex = focusIndex;
    focusIndex = swapIndex;
    const u32 swapOffset = anchorOffset;
    anchorOffset = focusOffset;
    focusOffset = swapOffset;
  }

  for (u32 i = 0; i < targets.length(); ++i) {
    const u32 targetLength = targets[i].length();
    u32 start = 0;
    u32 end = targetLength;

    if (anchorIndex == focusIndex) {
      if (i != anchorIndex) {
        targets[i].clearSelection();
        continue;
      }
      start = anchorOffset < focusOffset ? anchorOffset : focusOffset;
      end = anchorOffset < focusOffset ? focusOffset : anchorOffset;
    } else if (i == anchorIndex) {
      start = anchorOffset;
      end = targetLength;
    } else if (i == focusIndex) {
      start = 0;
      end = focusOffset;
    } else if (i < anchorIndex || i > focusIndex) {
      targets[i].clearSelection();
      continue;
    }

    if (start > targetLength) {
      start = targetLength;
    }
    if (end > targetLength) {
      end = targetLength;
    }
    if (start >= end) {
      targets[i].clearSelection();
    } else {
      targets[i].setSelection(start, end);
    }
  }
}

bool MessageList::clearSelection() {
  stl::Vector<SelectableTextTarget> targets;
  collectSelectable(targets);

  for (u32 i = 0; i < targets.length(); ++i) {
    targets[i].clearSelection();
  }

  const bool had = selectionAnchorView_ != nullptr || selectionFocusView_ != nullptr;
  selectionAnchorView_ = nullptr;
  selectionFocusView_ = nullptr;
  selectionAnchorOffset_ = 0;
  selectionFocusOffset_ = 0;
  selecting_ = false;
  baseAnchorView_ = nullptr;
  baseFocusView_ = nullptr;
  return had;
}

bool MessageList::selectionMouseDown(cx::Event const &event) {
  if (event.button != cx::MouseButton::Left) {
    return false;
  }

  stl::Vector<SelectableTextTarget> targets;
  collectSelectable(targets);

  for (u32 i = 0; i < targets.length(); ++i) {
    const cx::Rect box = targets[i].view->windowBounds();
    if (box.w <= 0.0f || box.h <= 0.0f) {
      continue;
    }
    if (event.pos.x < box.x || event.pos.x >= box.x + box.w ||
        event.pos.y < box.y || event.pos.y >= box.y + box.h) {
      continue;
    }

    const u64 now = cx::nowUs();
    bool repeated = false;

    if (lastClickValid_ && lastClickView_ == targets[i].view &&
        now >= lastClickUs_ && now - lastClickUs_ <= 450000) {
      const f32 dx = event.pos.x - lastClickPoint_.x;
      const f32 dy = event.pos.y - lastClickPoint_.y;
      // 6 logical pixels of slop, like the platform double-click box.
      if (dx * dx + dy * dy <= 36.0f) {
        repeated = true;
      }
    }

    if (!repeated) {
      clickCount_ = 1;
    } else if (clickCount_ < 3) {
      ++clickCount_;
    }

    clearSelection();

    if (clickCount_ == 2 || clickCount_ == 3) {
      u32 start = 0;
      u32 end = 0;
      if (clickCount_ == 2) {
        targets[i].wordRangeAt(event.pos, start, end);
      } else {
        targets[i].paragraphRangeAt(event.pos, start, end);
      }
      selectionAnchorView_ = targets[i].view;
      selectionFocusView_ = targets[i].view;
      selectionAnchorOffset_ = start;
      selectionFocusOffset_ = end;
      selecting_ = true;
      // Keep the base range: every MouseMove during this press unions it with
      // the pointer instead of letting the drag cut the selected word/block.
      baseAnchorView_ = selectionAnchorView_;
      baseAnchorOffset_ = start;
      baseFocusView_ = selectionFocusView_;
      baseFocusOffset_ = end;
      applySelection();
    } else {
      selectionAnchorView_ = targets[i].view;
      selectionFocusView_ = targets[i].view;
      selectionAnchorOffset_ = targets[i].hit(event.pos);
      selectionFocusOffset_ = selectionAnchorOffset_;
      selecting_ = true;
      baseAnchorView_ = nullptr;
      baseFocusView_ = nullptr;
    }

    lastClickValid_ = true;
    lastClickView_ = targets[i].view;
    lastClickPoint_ = event.pos;
    lastClickUs_ = now;
    return true;
  }

  lastClickValid_ = false;
  lastClickView_ = nullptr;
  clickCount_ = 1;
  baseAnchorView_ = nullptr;
  baseFocusView_ = nullptr;

  if (hasSelectionState()) {
    clearSelection();
    return true;
  }
  return false;
}

bool MessageList::selectionPointTarget(cx::Point point, cx::View *&view,
                                        u32 &offset) const {
  stl::Vector<SelectableTextTarget> targets;
  collectSelectable(targets);

  if (targets.empty()) {
    return false;
  }

  u32 best = 0;
  bool found = false;

  for (u32 i = 0; i < targets.length(); ++i) {
    const cx::Rect box = targets[i].view->windowBounds();
    if (point.x >= box.x && point.x < box.x + box.w && point.y >= box.y &&
        point.y < box.y + box.h) {
      best = i;
      found = true;
      break;
    }
  }

  if (!found) {
    f32 bestDistance = 1.0e30f;
    for (u32 i = 0; i < targets.length(); ++i) {
      const cx::Rect box = targets[i].view->windowBounds();
      const f32 distance = point.y < box.y
                               ? box.y - point.y
                               : (point.y >= box.y + box.h
                                      ? point.y - (box.y + box.h)
                                      : 0.0f);
      if (distance < bestDistance) {
        bestDistance = distance;
        best = i;
      }
    }
  }

  const cx::Rect box = targets[best].view->windowBounds();

  view = targets[best].view;
  if (point.y < box.y) {
    offset = 0;
  } else if (point.y >= box.y + box.h) {
    offset = targets[best].length();
  } else {
    offset = targets[best].hit(point);
  }
  return true;
}

bool MessageList::updateSelectionFocus(cx::Point point) {
  cx::View *view = nullptr;
  u32 offset = 0;

  if (!selectionPointTarget(point, view, offset)) {
    return false;
  }

  selectionFocusView_ = view;
  selectionFocusOffset_ = offset;
  applySelection();
  return true;
}

void MessageList::extendSelectionFromBase(cx::Point point) {
  cx::View *view = nullptr;
  u32 offset = 0;

  if (!selectionPointTarget(point, view, offset)) {
    return;
  }

  stl::Vector<SelectableTextTarget> targets;
  collectSelectable(targets);

  u32 baseAnchorIndex = 0;
  u32 baseFocusIndex = 0;
  u32 dragIndex = 0;
  bool foundAnchor = false;
  bool foundFocus = false;
  bool foundDrag = false;

  for (u32 i = 0; i < targets.length(); ++i) {
    if (targets[i].view == baseAnchorView_) {
      baseAnchorIndex = i;
      foundAnchor = true;
    }
    if (targets[i].view == baseFocusView_) {
      baseFocusIndex = i;
      foundFocus = true;
    }
    if (targets[i].view == view) {
      dragIndex = i;
      foundDrag = true;
    }
  }

  if (!foundAnchor || !foundFocus || !foundDrag) {
    return;
  }

  u32 startIndex = baseAnchorIndex;
  u32 startOffset = baseAnchorOffset_;
  u32 endIndex = baseFocusIndex;
  u32 endOffset = baseFocusOffset_;

  if (startIndex > endIndex ||
      (startIndex == endIndex && startOffset > endOffset)) {
    const u32 ti = startIndex;
    startIndex = endIndex;
    endIndex = ti;
    const u32 to = startOffset;
    startOffset = endOffset;
    endOffset = to;
  }

  const bool before =
      dragIndex < startIndex ||
      (dragIndex == startIndex && offset < startOffset);
  const bool after = dragIndex > endIndex ||
                     (dragIndex == endIndex && offset > endOffset);

  if (before) {
    selectionAnchorView_ = view;
    selectionAnchorOffset_ = offset;
    selectionFocusView_ = targets[endIndex].view;
    selectionFocusOffset_ = endOffset;
  } else if (after) {
    selectionAnchorView_ = targets[startIndex].view;
    selectionAnchorOffset_ = startOffset;
    selectionFocusView_ = view;
    selectionFocusOffset_ = offset;
  } else {
    selectionAnchorView_ = targets[startIndex].view;
    selectionAnchorOffset_ = startOffset;
    selectionFocusView_ = targets[endIndex].view;
    selectionFocusOffset_ = endOffset;
  }

  applySelection();
}

bool MessageList::selectionMouseMove(cx::Event const &event) {
  if (!selecting_) {
    return false;
  }

  if (baseAnchorView_ != nullptr) {
    extendSelectionFromBase(event.pos);
    return true;
  }

  (void)updateSelectionFocus(event.pos);
  return true;
}

bool MessageList::selectionMouseUp(cx::Event const &event) {
  if (!selecting_) {
    return false;
  }
  if (event.button == cx::MouseButton::Left && baseAnchorView_ == nullptr) {
    (void)updateSelectionFocus(event.pos);
  }
  baseAnchorView_ = nullptr;
  baseFocusView_ = nullptr;
  selecting_ = false;
  return true;
}

bool MessageList::handleSelectionDrag(cx::Event const &event) {
  if (event.type == cx::EventType::MouseMove) {
    return selectionMouseMove(event);
  }
  if (event.type == cx::EventType::MouseUp) {
    return selectionMouseUp(event);
  }
  return false;
}

bool MessageList::onEvent(cx::Event const &event) {
  switch (event.type) {
  case cx::EventType::MouseDown:
    return selectionMouseDown(event);
  case cx::EventType::MouseMove:
    return selectionMouseMove(event);
  case cx::EventType::MouseUp:
    return selectionMouseUp(event);
  default:
    return false;
  }
}

void MessageList::copySelection() {
  stl::Vector<SelectableTextTarget> targets;
  collectSelectable(targets);

  stl::Buffer out;

  for (u32 i = 0; i < targets.length(); ++i) {
    if (!targets[i].hasSelection()) {
      continue;
    }

    stl::Buffer part;
    targets[i].appendSelectedText(part);
    if (part.used() == 0) {
      continue;
    }
    if (out.used() > 0 && static_cast<const u8 *>(out.data())[out.used() - 1] != u8'\n') {
      out.append(u8"\n", 1);
    }
    out.append(part.data(), part.used());
  }

  if (out.used() > 0) {
    clipboard().set(stl::StringView(out));
  }
}

void MessageList::selectAllText() {
  stl::Vector<SelectableTextTarget> targets;
  collectSelectable(targets);

  if (targets.empty()) {
    clearSelection();
    return;
  }

  clearSelection();
  selectionAnchorView_ = targets[0].view;
  selectionAnchorOffset_ = 0;
  selectionFocusView_ = targets[targets.length() - 1].view;
  selectionFocusOffset_ = targets[targets.length() - 1].length();
  applySelection();
}

bool MessageList::onKeyDown(cx::Event const &event) {
  const bool ctrl = cx::hasMod(event.mods, cx::Mods::Ctrl);

  if (ctrl && event.key == cx::Key::C) {
    if (hasSelectionState()) {
      copySelection();
      return true;
    }
    return false;
  }

  if (ctrl && event.key == cx::Key::A) {
    selectAllText();
    return true;
  }

  if (event.key == cx::Key::Escape && hasSelectionState()) {
    clearSelection();
    return true;
  }

  return false;
}

void MessageList::paint(cx::DrawList &out) const {
  out.rect(bounds(), palette::pageBackground);
  paintIndicators(out);

  if (childCount() != 0) {
    return;
  }

  const cx::Rect column = columnOf(bounds());
  const cx::TextStyle style{15.0f};
  const cx::TextMetrics metrics = textBackend().metrics(style);

  out.clip(bounds());
  out.text(cx::Point{column.x + 4.0f, column.y + 40.0f + metrics.ascent},
           cx::StringView(u8"Start the conversation: type a message below and "
                          u8"press Enter."),
           palette::tertiary, style);
  out.unclip();
}

cx::Size MessageList::measureContent(cx::Constraints constraints) const {
  const f32 width =
      constraints.unboundedWidth() ? 919.0f : constraints.maxWidth;
  const cx::Rect column = columnOf(cx::Rect{0.0f, 0.0f, width, 0.0f});
  f32 height = 24.0f + 24.0f;

  for (size_t i = 0; i < childCount(); ++i) {
    height += measureHeight(child(i), column.w);

    if (i + 1 < childCount()) {
      height += messageGap;
    }
  }

  return cx::clampSize(cx::Size{width, height},
                       cx::Constraints{width, constraints.maxHeight});
}

void MessageList::arrangeChildren(cx::Rect content) {
  const cx::Rect column = columnOf(content);

  f32 y = content.y + 24.0f;

  for (size_t i = 0; i < childCount(); ++i) {
    cx::View *bubble = child(i);
    const f32 bubbleHeight = measureHeight(bubble, column.w);

    bubble->arrange(cx::Rect{column.x, y, column.w, bubbleHeight});
    y += bubbleHeight + messageGap;
  }

  const f32 total =
      y - content.y + 24.0f - (childCount() > 0 ? messageGap : 0.0f);

  setContentSize(cx::Size{content.w, total});
}

// ---- ContextMenu ---------------------------------------------------------

namespace {
stl::StringView contextMenuItemLabel(u32 index, bool inputTarget) noexcept {
  if (inputTarget) {
    switch (index) {
    case 0:
      return stl::StringView(u8"Cut");
    case 1:
      return stl::StringView(u8"Copy");
    case 2:
      return stl::StringView(u8"Paste");
    default:
      return stl::StringView(u8"Select all");
    }
  }

  switch (index) {
  case 0:
    return stl::StringView(u8"Copy");
  case 1:
    return stl::StringView(u8"Select all");
  default:
    return stl::StringView(u8"Clear selection");
  }
}
} // namespace

namespace {
u32 effortOptionCount(AppActions *app) {
  if (app != nullptr) {
    const u32 count = app->reasoningEffortCount();

    if (count > 0) {
      return count;
    }
  }
  return 3;
}

stl::StringView effortOptionAt(AppActions *app, u32 index) {
  if (app != nullptr && index < app->reasoningEffortCount()) {
    return app->reasoningEffortAt(index);
  }

  switch (index) {
  case 0:
    return stl::StringView(u8"low");
  case 1:
    return stl::StringView(u8"medium");
  default:
    return stl::StringView(u8"high");
  }
}
} // namespace

ContextMenu::ContextMenu() noexcept = default;

ContextMenu::~ContextMenu() = default;

bool ContextMenu::isOpen() const noexcept { return open_; }

void ContextMenu::openTranscript(cx::Point anchor, MessageList *list) {
  list_ = list;
  input_ = nullptr;
  app_ = nullptr;
  conversation_ = nullptr;
  target_ = Target::Transcript;
  anchor_ = anchor;
  hover_ = -1;
  scrollTop_ = 0;
  open_ = true;
  setCanFocus(true);
  invalidate();
}

void ContextMenu::openInput(cx::Point anchor, cx::TextArea *input) {
  list_ = nullptr;
  input_ = input;
  app_ = nullptr;
  conversation_ = nullptr;
  target_ = Target::Input;
  anchor_ = anchor;
  hover_ = -1;
  scrollTop_ = 0;
  open_ = true;
  setCanFocus(true);
  clipboard().refresh();
  invalidate();
}

void ContextMenu::openRow(cx::Point anchor, AppActions *app,
                          chat::Conversation *conversation) {
  list_ = nullptr;
  input_ = nullptr;
  app_ = app;
  conversation_ = conversation;
  target_ = Target::Row;
  anchor_ = anchor;
  hover_ = -1;
  scrollTop_ = 0;
  open_ = true;
  setCanFocus(true);
  invalidate();
}

void ContextMenu::openModel(cx::Point anchor, AppActions *app) {
  list_ = nullptr;
  input_ = nullptr;
  app_ = app;
  conversation_ = nullptr;
  target_ = Target::Model;
  anchor_ = anchor;
  hover_ = -1;
  scrollTop_ = 0;
  open_ = true;
  setCanFocus(true);

  const u32 count = itemCount();

  for (u32 i = 0; i < count; ++i) {
    if (itemSelected(i)) {
      hover_ = static_cast<int>(i);
      break;
    }
  }
  ensureVisible(hover_);
  invalidate();
}

void ContextMenu::openEffort(cx::Point anchor, AppActions *app) {
  list_ = nullptr;
  input_ = nullptr;
  app_ = app;
  conversation_ = nullptr;
  target_ = Target::Effort;
  anchor_ = anchor;
  hover_ = -1;
  scrollTop_ = 0;
  open_ = true;
  setCanFocus(true);

  const u32 count = itemCount();

  for (u32 i = 0; i < count; ++i) {
    if (itemSelected(i)) {
      hover_ = static_cast<int>(i);
      break;
    }
  }
  ensureVisible(hover_);
  invalidate();
}

void ContextMenu::close() {
  if (!open_) {
    return;
  }

  open_ = false;
  hover_ = -1;
  invalidate();

  cx::View *restore = nullptr;
  if (target_ == Target::Input) {
    restore = input_;
  } else if (target_ == Target::Transcript) {
    restore = list_;
  }
  if (restore != nullptr) {
    restore->focus();
  }
  // A closed overlay is not a Tab stop.
  setCanFocus(false);
}

u32 ContextMenu::itemCount() const noexcept {
  switch (target_) {
  case Target::Input:
    return 4u;
  case Target::Row:
    return 1u;
  case Target::Model: {
    const u32 count = app_ != nullptr ? app_->modelCount() : 0u;
    return count > 0 ? count : 1u;
  }
  case Target::Effort:
    return 1u + effortOptionCount(app_);
  default:
    return 3u;
  }
}

stl::StringView ContextMenu::itemLabel(u32 index) const noexcept {
  if (target_ == Target::Row) {
    return index == 0 ? stl::StringView(u8"Delete chat")
                      : stl::StringView();
  }
  if (target_ == Target::Model) {
    if (app_ != nullptr && app_->modelCount() > 0) {
      return app_->modelAt(index);
    }
    return app_ != nullptr ? app_->store().model() : stl::StringView();
  }
  if (target_ == Target::Effort) {
    return index == 0 ? stl::StringView(u8"Default")
                      : effortOptionAt(app_, index - 1u);
  }
  return contextMenuItemLabel(index, target_ == Target::Input);
}

u32 ContextMenu::visibleCount() const noexcept {
  const u32 count = itemCount();

  if (target_ != Target::Model && target_ != Target::Effort) {
    return count;
  }

  const cx::Rect full = bounds();
  u32 limit = 10u;

  if (full.h > 60.0f) {
    const f32 room = full.h - 40.0f - 2.0f * contextMenuPadding;
    const u32 fit = room > 0.0f
                        ? static_cast<u32>(room / contextMenuItemHeight)
                        : 1u;

    if (fit > 0u && fit < limit) {
      limit = fit;
    }
  }

  return count < limit ? count : limit;
}

bool ContextMenu::itemSelected(u32 index) const noexcept {
  if (app_ == nullptr) {
    return false;
  }
  if (target_ == Target::Model) {
    return itemLabel(index) == app_->store().model();
  }
  if (target_ == Target::Effort) {
    const stl::StringView current = app_->store().reasoningEffort();

    if (index == 0) {
      return current.empty();
    }
    return itemLabel(index) == current;
  }
  return false;
}

void ContextMenu::ensureVisible(int index) noexcept {
  if (index < 0 ||
      (target_ != Target::Model && target_ != Target::Effort)) {
    return;
  }

  const u32 visible = visibleCount();

  if (visible == 0u) {
    return;
  }

  const u32 item = static_cast<u32>(index);

  if (item < scrollTop_) {
    scrollTop_ = item;
  } else if (item >= scrollTop_ + visible) {
    scrollTop_ = item + 1u - visible;
  }

  const u32 count = itemCount();
  const u32 maxScroll = count > visible ? count - visible : 0u;

  if (scrollTop_ > maxScroll) {
    scrollTop_ = maxScroll;
  }
}

cx::Rect ContextMenu::box() const {
  const cx::Rect full = bounds();
  const bool picker = target_ == Target::Model || target_ == Target::Effort;
  const f32 w = picker ? 260.0f : contextMenuWidth;
  const f32 h = 2.0f * contextMenuPadding +
                static_cast<f32>(visibleCount()) * contextMenuItemHeight;
  f32 x = anchor_.x;
  f32 y = picker ? anchor_.y - h : anchor_.y;

  if (x + w > full.x + full.w) {
    x = full.x + full.w - w;
  }
  if (x < full.x) {
    x = full.x;
  }
  if (y + h > full.y + full.h) {
    y = full.y + full.h - h;
  }
  if (y < full.y) {
    y = full.y;
  }

  return cx::Rect{x, y, w, h};
}

cx::Rect ContextMenu::itemBounds(u32 index) const {
  if (!open_ || index >= itemCount()) {
    return cx::Rect{};
  }

  const cx::Rect b = box();
  const u32 visible = visibleCount();

  if (index < scrollTop_ || index >= scrollTop_ + visible) {
    return cx::Rect{};
  }

  const u32 row = index - scrollTop_;

  return cx::Rect{b.x + contextMenuPadding,
                  b.y + contextMenuPadding +
                      static_cast<f32>(row) * contextMenuItemHeight,
                  b.w - 2.0f * contextMenuPadding, contextMenuItemHeight};
}

int ContextMenu::itemAt(cx::Point point) const {
  if (!open_) {
    return -1;
  }

  const cx::Rect b = box();

  if (point.x < b.x + contextMenuPadding ||
      point.x >= b.x + b.w - contextMenuPadding ||
      point.y < b.y + contextMenuPadding ||
      point.y >= b.y + b.h - contextMenuPadding) {
    return -1;
  }

  const u32 row = static_cast<u32>((point.y - (b.y + contextMenuPadding)) /
                                   contextMenuItemHeight);
  const u32 index = scrollTop_ + row;

  return row < visibleCount() && index < itemCount()
             ? static_cast<int>(index)
             : -1;
}

bool ContextMenu::itemEnabled(u32 index) const {
  if (target_ == Target::Model) {
    return index < itemCount() &&
           (app_ == nullptr || app_->modelCount() == 0u ||
            index < app_->modelCount());
  }
  if (target_ == Target::Effort) {
    return index < itemCount();
  }

  if (target_ == Target::Row) {
    return index == 0 && app_ != nullptr && conversation_ != nullptr;
  }

  if (target_ == Target::Input) {
    if (input_ == nullptr) {
      return false;
    }
    switch (index) {
    case 0:
    case 1:
      return input_->hasSelection();
    case 2:
      return !clipboard().empty();
    default:
      return true;
    }
  }

  if (index == 1) {
    return true;
  }
  return list_ != nullptr && list_->hasSelection();
}

void ContextMenu::activate(u32 index) {
  if (index >= itemCount() || !itemEnabled(index)) {
    return;
  }

  if (target_ == Target::Model || target_ == Target::Effort) {
    stl::Buffer chosen;

    if (!(target_ == Target::Effort && index == 0)) {
      chosen = stl::Buffer(itemLabel(index));
    }

    close();
    if (app_ == nullptr) {
      return;
    }
    if (target_ == Target::Model) {
      app_->selectModel(stl::StringView(chosen));
    } else {
      app_->selectReasoningEffort(stl::StringView(chosen));
    }
    return;
  }

  if (target_ == Target::Row) {
    AppActions *app = app_;
    chat::Conversation *conversation = conversation_;

    close();
    if (app != nullptr && conversation != nullptr) {
      app->deleteChat(conversation);
    }
    return;
  }

  if (target_ == Target::Input) {
    if (input_ == nullptr) {
      return;
    }

    switch (index) {
    case 0:
      input_->cutSelection();
      break;
    case 1:
      input_->copySelection();
      break;
    case 2:
      input_->paste();
      break;
    default:
      input_->selectAll();
      break;
    }

    close();
    return;
  }

  if (list_ == nullptr) {
    return;
  }

  switch (index) {
  case 0:
    list_->copySelection();
    break;
  case 1:
    list_->selectAllText();
    break;
  default:
    (void)list_->clearSelection();
    break;
  }

  close();
}

cx::View *ContextMenu::hitTest(cx::Point point) {
  if (!open_) {
    return nullptr;
  }

  const cx::Rect b = bounds();

  if (point.x < b.x || point.x >= b.x + b.w || point.y < b.y ||
      point.y >= b.y + b.h) {
    return nullptr;
  }
  return this;
}

cx::Cursor ContextMenu::cursor() const {
  if (open_ && hover_ >= 0 && itemEnabled(static_cast<u32>(hover_))) {
    return cx::Cursor::Hand;
  }
  return cx::Cursor::Arrow;
}

bool ContextMenu::onEvent(cx::Event const &event) {
  if (!open_) {
    return false;
  }

  switch (event.type) {
  case cx::EventType::Wheel:
    if (target_ == Target::Model || target_ == Target::Effort) {
      const int step = event.wheel.y > 0.0f ? -1 : 1;
      const u32 visible = visibleCount();
      const u32 count = itemCount();
      const u32 maxScroll = count > visible ? count - visible : 0u;
      const int next = static_cast<int>(scrollTop_) + step;
      const u32 clamped = next < 0
                              ? 0u
                              : (static_cast<u32>(next) > maxScroll
                                     ? maxScroll
                                     : static_cast<u32>(next));

      if (clamped != scrollTop_) {
        scrollTop_ = clamped;
        invalidate();
      }
      return true;
    }
    return false;
  case cx::EventType::MouseDown:
    if (event.button == cx::MouseButton::Left) {
      const int item = itemAt(event.pos);
      if (item >= 0) {
        if (itemEnabled(static_cast<u32>(item))) {
          activate(static_cast<u32>(item));
        }
        return true;
      }
      close();
      return true;
    }
    if (event.button == cx::MouseButton::Right) {
      close();
      return true;
    }
    return true;
  case cx::EventType::MouseMove: {
    int item = itemAt(event.pos);
    if (item >= 0 && !itemEnabled(static_cast<u32>(item))) {
      item = -1;
    }
    if (item != hover_) {
      hover_ = item;
      invalidate();
    }
    return true;
  }
  case cx::EventType::MouseUp:
    return true;
  default:
    return false;
  }
}

bool ContextMenu::onWheel(cx::Event const &event) {
  if (!open_ || (target_ != Target::Model && target_ != Target::Effort)) {
    return false;
  }

  const int step = event.wheel.y > 0.0f ? -1 : 1;
  const u32 visible = visibleCount();
  const u32 count = itemCount();
  const u32 maxScroll = count > visible ? count - visible : 0u;
  const int next = static_cast<int>(scrollTop_) + step;
  const u32 clamped =
      next < 0 ? 0u
               : (static_cast<u32>(next) > maxScroll
                      ? maxScroll
                      : static_cast<u32>(next));

  if (clamped != scrollTop_) {
    scrollTop_ = clamped;
    invalidate();
  }
  return true;
}

bool ContextMenu::onKeyDown(cx::Event const &event) {
  if (!open_) {
    return false;
  }

  const bool ctrl = cx::hasMod(event.mods, cx::Mods::Ctrl);
  const u32 count = itemCount();

  if (event.key == cx::Key::Escape) {
    close();
    return true;
  }
  if (event.key == cx::Key::Tab) {
    // The menu is a modal overlay: Tab/Shift+Tab must not move focus to a
    // widget underneath it. Swallow the key and keep focus where it is.
    return true;
  }
  const bool textMenu =
      target_ == Target::Transcript || target_ == Target::Input;

  if (textMenu && ctrl && event.key == cx::Key::C) {
    // Input menu order is Cut, Copy, Paste, Select all; transcript is Copy,
    // Select all, Clear selection.
    activate(target_ == Target::Input ? 1u : 0u);
    return true;
  }
  if (textMenu && ctrl && event.key == cx::Key::A) {
    activate(target_ == Target::Input ? 3u : 1u);
    return true;
  }
  if (event.key == cx::Key::Enter || event.key == cx::Key::Space) {
    u32 item = hover_ >= 0 ? static_cast<u32>(hover_) : 0u;
    if (!itemEnabled(item)) {
      for (u32 i = 0; i < count; ++i) {
        if (itemEnabled(i)) {
          item = i;
          break;
        }
      }
    }
    activate(item);
    return true;
  }
  if (event.key == cx::Key::Up || event.key == cx::Key::Down) {
    const bool up = event.key == cx::Key::Up;
    const int step = up ? -1 : 1;
    int item = hover_;

    for (u32 attempts = 0; attempts < count; ++attempts) {
      item += step;
      if (item < 0) {
        item = static_cast<int>(count) - 1;
      }
      if (item >= static_cast<int>(count)) {
        item = 0;
      }
      if (itemEnabled(static_cast<u32>(item))) {
        if (item != hover_) {
          hover_ = item;
          ensureVisible(hover_);
          invalidate();
        }
        break;
      }
    }
    return true;
  }
  return false;
}

void ContextMenu::paint(cx::DrawList &out) const {
  if (!open_) {
    return;
  }

  const cx::Rect b = box();
  const cx::TextStyle style = theme().textStyle;
  const cx::TextMetrics metrics = textBackend().metrics(style);
  const u32 visible = visibleCount();
  const bool picker = target_ == Target::Model || target_ == Target::Effort;

  out.round(cx::Rect{b.x - 1.0f, b.y - 1.0f, b.w + 2.0f, b.h + 2.0f},
            11.0f, palette::ruleLine);
  out.round(b, 10.0f, palette::elevated);
  out.clip(cx::Rect{b.x + 1.0f, b.y + 1.0f, b.w - 2.0f, b.h - 2.0f});

  for (u32 k = 0; k < visible; ++k) {
    const u32 i = scrollTop_ + k;
    const cx::Rect item = itemBounds(i);
    const bool enabled = itemEnabled(i);

    if (hover_ == static_cast<int>(i) && enabled) {
      out.round(item, 6.0f, palette::buttonFill);
    }

    const f32 baseline =
        item.y + (item.h - metrics.lineHeight) * 0.5f + metrics.ascent;
    const stl::StringView label = itemLabel(i);

    out.text(cx::Point{item.x + 10.0f, baseline}, label,
             enabled ? palette::text : palette::caption, style);

    if (picker && itemSelected(i)) {
      const cx::TextStyle checkStyle{13.0f};
      const stl::StringView check(u8"\xE2\x9C\x93");
      const f32 checkWidth =
          textBackend().measure(check, checkStyle);

      out.text(cx::Point{item.right() - 10.0f - checkWidth, baseline}, check,
               palette::brandText, checkStyle);
    }
  }
  out.unclip();
}

// ---- SettingsPane --------------------------------------------------------

SettingsPane::SettingsPane() noexcept { setPadding(24.0f); }

SettingsPane::~SettingsPane() = default;

void SettingsPane::build(cx::ViewRoot &root, AppActions *app,
                         chat::ChatStore &store) {
  app_ = app;

  heading_ = root.make<cx::Label>();

  heading_->setText(cx::StringView(u8"Settings"));

  titleCaption_ = root.make<CaptionLabel>(12.0f);
  titleCaption_->setText(cx::StringView(u8"Chat title"));
  titleCaption_->setMuted(true);

  title_ = root.make<cx::String>();
  title_->setHint(cx::StringView(u8"Chat title"));
  title_->setSubmit(cx::actionOf(this, &SettingsPane::apply));

  promptCaption_ = root.make<CaptionLabel>(12.0f);
  promptCaption_->setText(
      cx::StringView(u8"System prompt (sent with every request)"));
  promptCaption_->setMuted(true);

  prompt_ = root.make<cx::TextArea>();
  prompt_->setHint(cx::StringView(u8"e.g. Answer in Russian, be concise."));
  prompt_->setRows(6);

  apply_ = root.make<cx::Button>();
  apply_->setLabel(cx::StringView(u8"Save"));
  apply_->setClick(cx::actionOf(this, &SettingsPane::apply));

  back_ = root.make<SecondaryButton>();
  back_->setLabel(cx::StringView(u8"Back"));
  back_->setClick(cx::actionOf(this, &SettingsPane::close));

  clear_ = root.make<SecondaryButton>();
  clear_->setLabel(cx::StringView(u8"Clear chat"));
  clear_->setClick(cx::actionOf(this, &SettingsPane::clear));

  addChild(heading_);
  addChild(titleCaption_);
  addChild(title_);
  addChild(promptCaption_);
  addChild(prompt_);
  addChild(apply_);
  addChild(back_);
  addChild(clear_);

  reload(store);
}

void SettingsPane::reload(chat::ChatStore &store) {
  chat::Conversation const *conversation = store.activeConversation();

  if (title_ != nullptr) {
    title_->setValue(conversation != nullptr
                         ? stl::StringView(conversation->title)
                         : stl::StringView(u8""));
  }
  if (prompt_ != nullptr) {
    prompt_->setValue(store.systemPrompt());
  }
}

cx::TextArea *SettingsPane::systemPromptField() const noexcept {
  return prompt_;
}

cx::String *SettingsPane::titleField() const noexcept { return title_; }

cx::Button *SettingsPane::clearButton() const noexcept { return clear_; }

void SettingsPane::apply() {
  if (app_ == nullptr || title_ == nullptr || prompt_ == nullptr) {
    return;
  }

  app_->applySettings(title_->Value(), prompt_->Value());
}

void SettingsPane::close() {
  if (app_ != nullptr) {
    app_->toggleSettings();
  }
}

void SettingsPane::clear() {
  if (app_ != nullptr) {
    app_->clearChat();
    // Clear chat resets the title and may bump the store; reread the fields so
    // an unsaved old title cannot be written back by a later Save.
    reload(app_->store());
  }
}

cx::Size SettingsPane::measureContent(cx::Constraints constraints) const {
  const f32 width =
      constraints.unboundedWidth() ? 640.0f : constraints.maxWidth;

  return cx::clampSize(cx::Size{width, constraints.unboundedHeight()
                                           ? 480.0f
                                           : constraints.maxHeight},
                       constraints);
}

void SettingsPane::arrangeContent(cx::Rect content) {
  f32 y = content.y;

  heading_->arrange(cx::Rect{content.x, y, content.w, lineHeight(*this)});
  y += lineHeight(*this) + 14.0f;

  titleCaption_->arrange(cx::Rect{content.x, y, content.w, 18.0f});
  y += 18.0f + 4.0f;

  title_->arrange(cx::Rect{content.x, y, content.w,
                           lineHeight(*this) + 2.0f * theme().insetY});
  y += title_->bounds().h + 16.0f;

  promptCaption_->arrange(cx::Rect{content.x, y, content.w, 18.0f});
  y += 18.0f + 4.0f;

  const f32 buttonsHeight = lineHeight(*this) + 2.0f * theme().insetY;
  const f32 promptHeight = content.bottom() - y - 16.0f - buttonsHeight;

  prompt_->arrange(cx::Rect{content.x, y, content.w,
                            promptHeight > 60.0f ? promptHeight : 60.0f});
  y = content.bottom() - buttonsHeight;

  const f32 gap = 8.0f;
  const f32 buttonWidth = (content.w - 2.0f * gap) > 60.0f
                              ? (content.w - 2.0f * gap) / 3.0f
                              : 60.0f;

  clear_->arrange(cx::Rect{content.x, y, buttonWidth, buttonsHeight});
  back_->arrange(
      cx::Rect{content.x + buttonWidth + gap, y, buttonWidth, buttonsHeight});
  apply_->arrange(cx::Rect{content.x + 2.0f * (buttonWidth + gap), y,
                           buttonWidth, buttonsHeight});
}

// ---- MainPane ------------------------------------------------------------

MainPane::MainPane() noexcept { setPadding(0.0f); }

MainPane::~MainPane() = default;

void MainPane::build(cx::ViewRoot &root, AppActions *app) {
  app_ = app;
  root_ = &root;

  auto *title = root.make<CaptionLabel>(15.0f);

  title->setText(cx::StringView(u8"mini-llm-chat"));
  title->setTone(palette::text);
  title_ = title;

  model_ = root.make<ModelPill>();
  model_->setClick(cx::actionOf(this, &MainPane::openModelPicker));

  reasoning_ = root.make<ReasoningPill>();
  reasoning_->setClick(cx::actionOf(this, &MainPane::openEffortPicker));

  auto *status = root.make<CaptionLabel>(12.0f);

  status->setMuted(true);
  status->setAlign(cx::TextAlign::Center);
  status_ = status;

  messages_ = root.make<MessageList>();
  messages_->build(root);
  messages_->setApp(app);

  settings_ = root.make<SettingsPane>();
  settings_->build(root, app, app->store());

  input_ = root.make<cx::TextArea>();
  input_->setFlat(true);
  input_->setHint(cx::StringView(u8"Enter a message"));
  input_->setRows(1);
  input_->setMaxHeight(footerMaxHeight);
  input_->setSubmit(cx::actionOf(this, &MainPane::submitInput));

  send_ = root.make<SendButton>();
  send_->setLabel(cx::StringView(u8"Send"));
  send_->setClick(cx::actionOf(this, &MainPane::submit));

  addChild(title_);
  addChild(model_);
  addChild(reasoning_);
  addChild(status_);
  addChild(messages_);
  addChild(input_);
  addChild(send_);
}

MessageList *MainPane::messages() const noexcept { return messages_; }

cx::TextArea *MainPane::input() const noexcept { return input_; }

cx::Button *MainPane::sendButton() const noexcept { return send_; }

cx::Button *MainPane::modelPill() const noexcept { return model_; }

cx::Button *MainPane::reasoningPill() const noexcept { return reasoning_; }

cx::Button *MainPane::effortPill() const noexcept { return reasoning_; }

SettingsPane *MainPane::settings() const noexcept { return settings_; }

bool MainPane::settingsVisible() const noexcept { return settingsVisible_; }

void MainPane::submit() {
  if (app_ == nullptr) {
    return;
  }

  if (streaming_) {
    app_->stop();
  } else {
    app_->submit();
  }
}

void MainPane::submitInput() {
  if (app_ != nullptr) {
    app_->submit();
  }
}

void MainPane::focusInput() {
  if (input_ != nullptr) {
    input_->focus();
  }
}

void MainPane::openModelPicker() {
  if (app_ == nullptr || model_ == nullptr) {
    return;
  }

  const cx::Rect box = model_->windowBounds();
  const cx::Point anchor{box.x, box.y - 6.0f};

  app_->openModelMenu(anchor);
  // A controller that does not implement the picker hook (older test doubles)
  // still gets the menu when the root is a ChatRoot.
  if (root_ != nullptr) {
    auto *chatRoot = dynamic_cast<ChatRoot *>(root_->root());

    if (chatRoot != nullptr && chatRoot->contextMenu() != nullptr &&
        !chatRoot->contextMenu()->isOpen()) {
      chatRoot->openModelMenu(anchor);
    }
  }
}

void MainPane::openEffortPicker() {
  if (app_ == nullptr || reasoning_ == nullptr) {
    return;
  }

  const cx::Rect box = reasoning_->windowBounds();
  const cx::Point anchor{box.x, box.y - 6.0f};

  app_->openEffortMenu(anchor);
  if (root_ != nullptr) {
    auto *chatRoot = dynamic_cast<ChatRoot *>(root_->root());

    if (chatRoot != nullptr && chatRoot->contextMenu() != nullptr &&
        !chatRoot->contextMenu()->isOpen()) {
      chatRoot->openEffortMenu(anchor);
    }
  }
}

void MainPane::applyHeaderText() {
  // Fit each value once per text/width change into a persistent buffer owned
  // by this pane. Labels hold a StringView, so a per-frame intern() would grow
  // the root pool by three strings on every streaming frame.
  if (title_ != nullptr) {
    if (titleDirty_ || titleFittedWidth_ != titleWidth_) {
      // The label points into titleShown_: clear it before a refit can grow
      // and replace that buffer.
      title_->setText(stl::StringView());
      fitText(textBackend(), titleShown_, stl::StringView(titleText_), 15.0f, titleWidth_);
      titleDirty_ = false;
      titleFittedWidth_ = titleWidth_;
    }
    title_->setText(stl::StringView(titleShown_));
  }
  if (model_ != nullptr) {
    const f32 width = modelWidth_ > 60.0f ? modelWidth_ - 44.0f : 16.0f;

    if (modelDirty_ || modelFittedWidth_ != width) {
      model_->setText(stl::StringView());
      fitText(textBackend(), modelShown_, stl::StringView(modelText_), 13.0f, width);
      modelDirty_ = false;
      modelFittedWidth_ = width;
    }
    model_->setText(stl::StringView(modelShown_));
  }
  if (reasoning_ != nullptr) {
    const f32 width = effortWidth_ > 60.0f ? effortWidth_ - 44.0f : 16.0f;

    if (effortDirty_ || effortFittedWidth_ != width) {
      reasoning_->setText(stl::StringView());
      fitText(textBackend(), effortShown_, stl::StringView(effortText_), 13.0f, width);
      effortDirty_ = false;
      effortFittedWidth_ = width;
    }
    reasoning_->setText(stl::StringView(effortShown_));
  }
  if (status_ != nullptr) {
    if (statusDirty_ || statusFittedWidth_ != statusWidth_) {
      status_->setText(stl::StringView());
      fitText(textBackend(), statusShown_, stl::StringView(statusText_), 12.0f, statusWidth_);
      statusDirty_ = false;
      statusFittedWidth_ = statusWidth_;
    }
    status_->setText(stl::StringView(statusShown_));
  }
}

void MainPane::setStatus(stl::StringView text, bool error) {
  statusText_ = stl::Buffer(text);
  statusDirty_ = true;

  if (status_ != nullptr) {
    auto *caption = static_cast<CaptionLabel *>(status_);

    caption->setTone(statusTone(error));
  }

  applyHeaderText();
}

void MainPane::setStreaming(bool streaming) {
  streaming_ = streaming;

  if (messages_ != nullptr) {
    messages_->setStreaming(streaming);
  }
  if (send_ != nullptr) {
    send_->setLabel(streaming ? cx::StringView(u8"Stop")
                              : cx::StringView(u8"Send"));
  }
  if (input_ != nullptr) {
    input_->setDisabled(streaming);
  }
}

void MainPane::sync(chat::ChatStore &store, bool settingsVisible) {
  chat::Conversation const *conversation = store.activeConversation();

  titleText_ =
      stl::Buffer(conversation != nullptr ? stl::StringView(conversation->title)
                                          : stl::StringView(u8"mini-llm-chat"));
  modelText_ = stl::Buffer(store.model());
  effortText_.reset();
  effortText_.append(u8"Reasoning: ", 11);
  if (store.reasoningEffort().empty()) {
    effortText_.append(u8"default", 7);
  } else {
    effortText_.append(store.reasoningEffort().data(),
                       store.reasoningEffort().length());
  }
  titleDirty_ = true;
  modelDirty_ = true;
  effortDirty_ = true;
  applyHeaderText();

  if (settingsVisible != settingsVisible_) {
    settingsVisible_ = settingsVisible;

    if (settingsVisible_) {
      removeChild(messages_);
      addChild(settings_);
      settings_->reload(store);
      settingsConversation_ = conversation;
      settingsTitle_ = stl::Buffer(
          conversation != nullptr ? stl::StringView(conversation->title)
                                  : stl::StringView(u8""));
    } else {
      removeChild(settings_);
      addChild(messages_);
      settingsConversation_ = nullptr;
      settingsTitle_.reset();
    }

    invalidate();
  } else if (settingsVisible_ && settings_ != nullptr) {
    const stl::StringView title =
        conversation != nullptr ? stl::StringView(conversation->title)
                                : stl::StringView(u8"");
    if (conversation != settingsConversation_ ||
        title != stl::StringView(settingsTitle_)) {
      settings_->reload(store);
      settingsConversation_ = conversation;
      settingsTitle_ = stl::Buffer(title);
      invalidate();
    }
  }

  if (messages_ != nullptr) {
    messages_->sync(store);
  }
}

void MainPane::syncLive(chat::ChatStore &store) {
  chat::Conversation const *conversation = store.activeConversation();

  if (messages_ == nullptr || conversation == nullptr ||
      conversation->messages.empty()) {
    return;
  }

  chat::Message const *last = conversation->messages.back();

  if (last->role == chat::Role::Assistant) {
    messages_->updateLive(stl::StringView(last->text),
                          stl::StringView(last->reasoning));
  }
}

cx::Size MainPane::measureContent(cx::Constraints constraints) const {
  const f32 width =
      constraints.unboundedWidth() ? 800.0f : constraints.maxWidth;
  const f32 height =
      constraints.unboundedHeight() ? 700.0f : constraints.maxHeight;

  return cx::clampSize(cx::Size{width, height}, constraints);
}

void MainPane::arrangeContent(cx::Rect content) {
  const f32 header = headerHeight;
  const f32 side = 24.0f;
  const f32 titleInset = 30.0f;
  const f32 titleY = content.y + (header - metricsOf(*this, 15.0f).lineHeight) * 0.5f;

  titleWidth_ = content.w - 2.0f * titleInset;

  if (title_ != nullptr) {
    title_->arrange(cx::Rect{content.x + titleInset, titleY, titleWidth_,
                             metricsOf(*this, 15.0f).lineHeight});
  }

  const f32 available = content.w - 2.0f * side;
  const f32 composerWidth =
      available < composerMaxWidth ? available : composerMaxWidth;
  const f32 composerX = content.x + (content.w - composerWidth) * 0.5f;

  cx::f32 inputHeight = 56.0f;

  if (input_ != nullptr) {
    const f32 measured =
        input_->measure(cx::Constraints{composerWidth, footerMaxHeight}).h;

    inputHeight = measured > 56.0f ? measured : 56.0f;
  }

  const f32 rowHeight = 34.0f;
  const f32 composerHeight = inputHeight + 6.0f + rowHeight + 12.0f;
  const f32 statusHeight = 18.0f;
  const f32 statusGap = 6.0f;
  const f32 bottomPad = 10.0f;
  const f32 statusY = content.bottom() - bottomPad - statusHeight;
  const f32 composerY = statusY - statusGap - composerHeight;

  composer_ = cx::Rect{composerX, composerY, composerWidth, composerHeight};

  if (input_ != nullptr) {
    input_->arrange(cx::Rect{composerX, composerY, composerWidth, inputHeight});
  }

  composerRow_ = cx::Rect{composerX, composerY + inputHeight + 6.0f,
                          composerWidth, rowHeight};

  const f32 sendX = composerX + composerWidth - 12.0f - sendButtonSize;
  const f32 pillsLeft = composerX + 12.0f;
  const f32 pillsRight = sendX - 8.0f;
  const f32 pillsAvailable = pillsRight - pillsLeft > 80.0f
                                 ? pillsRight - pillsLeft
                                 : 80.0f;
  const f32 modelMax = pillsAvailable * 0.62f;
  const f32 effortMax = pillsAvailable - modelMax - 8.0f;

  modelWidth_ = modelMax > 40.0f ? modelMax : 40.0f;
  effortWidth_ = effortMax > 40.0f ? effortMax : 40.0f;
  statusWidth_ = composerWidth;
  applyHeaderText();

  f32 modelPillWidth = 0.0f;

  if (model_ != nullptr) {
    const f32 pillWidth =
        model_->measure(cx::Constraints{modelWidth_, rowHeight}).w;
    modelPillWidth = pillWidth > 24.0f ? pillWidth : 24.0f;
    if (modelPillWidth > modelWidth_) {
      modelPillWidth = modelWidth_;
    }

    model_->arrange(cx::Rect{pillsLeft, composerRow_.y, modelPillWidth,
                             rowHeight});
  }

  if (reasoning_ != nullptr) {
    const f32 effortX = pillsLeft + modelPillWidth + 8.0f;
    const f32 effortRoom = pillsRight - effortX;
    const f32 effortLimit = effortRoom > 24.0f ? effortRoom : 24.0f;
    const f32 wanted =
        reasoning_->measure(cx::Constraints{effortLimit, rowHeight}).w;
    const f32 effortPillWidth =
        wanted > 24.0f ? (wanted < effortLimit ? wanted : effortLimit) : 24.0f;

    reasoning_->arrange(cx::Rect{effortX, composerRow_.y, effortPillWidth,
                                 rowHeight});
  }

  if (send_ != nullptr) {
    send_->arrange(cx::Rect{sendX, composerRow_.y, sendButtonSize,
                            sendButtonSize});
  }

  if (status_ != nullptr) {
    status_->arrange(
        cx::Rect{composerX, statusY, composerWidth, statusHeight});
  }

  const f32 bodyTop = content.y + header;
  const f32 bodyBottom = composerY - 12.0f;
  const f32 bodyHeight = bodyBottom - bodyTop;

  const cx::Rect body{content.x, bodyTop, content.w,
                      bodyHeight > 40.0f ? bodyHeight : 40.0f};

  if (settingsVisible_) {
    settings_->arrange(body);
  } else {
    messages_->arrange(body);
  }

  footerHeight_ = composerHeight + statusGap + statusHeight + bottomPad;

  // Shift+Enter grows the composer and shrinks/moves the transcript viewport.
  // Repainting only the input's old rectangle would leave stale transcript /
  // composer pixels in the band the footer just claimed (or gave back); a
  // geometry change therefore damages the whole main pane. Unchanged layouts
  // (including a status-only frame) must not be damaged here.
  const bool bodyChanged = body_.x != body.x || body_.y != body.y ||
                           body_.w != body.w || body_.h != body.h;
  const bool composerChanged = composer_.x != composerX ||
                               composer_.y != composerY ||
                               composer_.w != composerWidth ||
                               composer_.h != composerHeight;

  body_ = body;

  if (hasLayout_ && (bodyChanged || composerChanged)) {
    invalidate();
  }
  hasLayout_ = true;
}

void MainPane::paint(cx::DrawList &out) const {
  out.rect(bounds(), palette::pageBackground);

  if (composer_.w <= 0.0f || composer_.h <= 0.0f) {
    return;
  }

  const bool focusedInput = input_ != nullptr && input_->focused();
  const cx::Color border =
      focusedInput ? palette::pillBorder : palette::divider;

  out.round(cx::Rect{composer_.x - 1.0f, composer_.y - 1.0f,
                     composer_.w + 2.0f, composer_.h + 2.0f},
            25.0f, border);
  out.round(composer_, 24.0f, palette::surface);
}

// ---- ChatRoot ------------------------------------------------------------

ChatRoot::ChatRoot() noexcept = default;

ChatRoot::~ChatRoot() = default;

void ChatRoot::build(cx::ViewRoot &root, AppActions *app) {
  app_ = app;
  sidebar_ = root.make<Sidebar>();
  sidebar_->build(root, app);

  main_ = root.make<MainPane>();
  main_->build(root, app);

  addChild(sidebar_);
  addChild(main_);

  menu_ = root.make<ContextMenu>();
  addChild(menu_);
}

cx::View *ChatRoot::view() noexcept { return this; }

void ChatRoot::arrange(cx::Rect bounds) { cx::View::arrange(bounds); }

Sidebar *ChatRoot::sidebar() const noexcept { return sidebar_; }

MainPane *ChatRoot::main() const noexcept { return main_; }

ContextMenu *ChatRoot::contextMenu() const noexcept { return menu_; }

void ChatRoot::openChatMenu(chat::Conversation *conversation,
                            cx::Point anchor) {
  if (menu_ == nullptr || app_ == nullptr || conversation == nullptr) {
    return;
  }

  menu_->openRow(anchor, app_, conversation);
  menu_->focus();
}

void ChatRoot::openModelMenu(cx::Point anchor) {
  if (menu_ == nullptr || app_ == nullptr) {
    return;
  }

  menu_->openModel(anchor, app_);
  menu_->focus();
}

void ChatRoot::openEffortMenu(cx::Point anchor) {
  if (menu_ == nullptr || app_ == nullptr) {
    return;
  }

  menu_->openEffort(anchor, app_);
  menu_->focus();
}

bool ChatRoot::onEvent(cx::Event const &event) {
  if (event.type == cx::EventType::MouseDown &&
      event.button == cx::MouseButton::Right && menu_ != nullptr &&
      main_ != nullptr) {
    if (main_->messages() != nullptr && !main_->settingsVisible()) {
      const cx::Rect box = main_->messages()->windowBounds();

      if (event.pos.x >= box.x && event.pos.x < box.x + box.w &&
          event.pos.y >= box.y && event.pos.y < box.y + box.h) {
        menu_->openTranscript(event.pos, main_->messages());
        menu_->focus();
        return true;
      }
    }

    if (main_->input() != nullptr) {
      const cx::Rect box = main_->input()->windowBounds();

      if (event.pos.x >= box.x && event.pos.x < box.x + box.w &&
          event.pos.y >= box.y && event.pos.y < box.y + box.h) {
        menu_->openInput(event.pos, main_->input());
        menu_->focus();
        return true;
      }
    }
  }

  if ((event.type == cx::EventType::MouseMove ||
       event.type == cx::EventType::MouseUp) &&
      main_ != nullptr && main_->input() != nullptr &&
      main_->input()->selectionDragging()) {
    return main_->input()->handleSelectionDrag(event);
  }

  if ((event.type == cx::EventType::MouseMove ||
       event.type == cx::EventType::MouseUp) &&
      main_ != nullptr && main_->messages() != nullptr &&
      main_->messages()->selectionDragging()) {
    return main_->messages()->handleSelectionDrag(event);
  }
  return false;
}

cx::Size ChatRoot::measureContent(cx::Constraints constraints) const {
  const f32 width =
      constraints.unboundedWidth() ? 1200.0f : constraints.maxWidth;
  const f32 height =
      constraints.unboundedHeight() ? 800.0f : constraints.maxHeight;

  return cx::clampSize(cx::Size{width, height}, constraints);
}

void ChatRoot::paint(cx::DrawList &out) const {
  // The two panes paint their own surfaces, but the seam between them is
  // backgroundless: without this a window that reuses its canvas keeps the
  // previous frame's text under the new one.
  out.rect(bounds(), palette::pageBackground);
  cx::View::paint(out);
}

void ChatRoot::arrangeContent(cx::Rect content) {
  sidebar_->arrange(cx::Rect{content.x, content.y, sidebarWidth, content.h});
  main_->arrange(cx::Rect{content.x + sidebarWidth, content.y,
                          content.w - sidebarWidth, content.h});
  if (menu_ != nullptr) {
    menu_->arrange(content);
  }
}
} // namespace chatui
